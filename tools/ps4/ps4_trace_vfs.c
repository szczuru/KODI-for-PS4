/* Trace VFS: wraps the dotfile VFS and logs every VFS call (open/delete/
 * access/fullpath) plus the per-file I/O (read/write/sync/truncate/size/
 * lock) into /data/kodi/sqlite-vfs.log, so a failure can be pinned to
 * the exact call — including what a fresh descriptor sees of a database
 * another connection just wrote (file size + first bytes of page 1).
 */
#include "sqlite3.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <pthread.h>

/* The VFS keeps the reliable file-size tracking unconditionally, but the
 * verbose trace is diagnostic only.  Without this gate every SQLite read
 * formatted and opened a log file; on the console that was 89k lines and
 * 1.7k opens in one boot and made PVR/navigation visibly slower. */
static int ps4_trace_verbose(void)
{
    static int enabled = -1;
    if (enabled < 0) {
        if (getenv("PS4_SQLITE_TRACE") != NULL)
            enabled = 1;
        else
            enabled = access("/data/kodi/sqlite-trace", F_OK) == 0;
    }
    return enabled;
}

static void ps4_trace_raw(const char* line, int n)
{
    static size_t trace_bytes;
    static pthread_mutex_t log_mutex = PTHREAD_MUTEX_INITIALIZER;
    int fd;
    if (!ps4_trace_verbose() || n <= 0)
        return;
    fd = open("/data/kodi/sqlite-vfs.log",
              O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd >= 0) {
        (void)write(fd, line, (size_t)n);
        pthread_mutex_lock(&log_mutex);
        trace_bytes += (size_t)n;
        if (trace_bytes > 4u * 1024u * 1024u) {
            (void)ftruncate(fd, 0);
            trace_bytes = 0;
        }
        pthread_mutex_unlock(&log_mutex);
        (void)close(fd);
    }
}

static void ps4_trace_log(const char* op, int rc, const char* path)
{
    char line[512];
    int n;
    if (!ps4_trace_verbose())
        return;
    n = snprintf(line, sizeof(line), "%s rc=%d err=%d errx=%s file=%s\n",
                 op, rc, errno, strerror(errno), path ? path : "");
    ps4_trace_raw(line, n < (int)sizeof(line) ? n : (int)sizeof(line) - 1);
}

typedef struct {
    sqlite3_vfs base;
    sqlite3_vfs* child;
} ps4_trace_vfs;

/* File shim: the io methods delegate to the child file and the interesting
 * ones are logged.  The child file object lives right after the shim struct
 * in the block SQLite allocates (base.szOsFile covers both). */
typedef struct ps4_wal_page {
    struct ps4_wal_page* next;
    int index;
    int bytes;
    unsigned char data[];
} ps4_wal_page;

typedef struct {
    ps4_wal_page* pages;
    unsigned refs;
} ps4_wal;

typedef struct ps4_trace_file {
    sqlite3_file base;
    sqlite3_file* child;
    unsigned serial;
    /* SQLite guarantees xOpen's full filename through xClose. Do not truncate
     * it: a database, its WAL and distinct addons can share a long prefix. */
    const char* name;
    struct ps4_trace_file* next;
    int level;
    unsigned shared, exclusive;
    ps4_wal* wal;
} ps4_trace_file;

static pthread_mutex_t files_mutex = PTHREAD_MUTEX_INITIALIZER;
static ps4_trace_file* open_files;
static void ps4_detach_wal(ps4_trace_file* p);

static int ps4_trace_xclose(sqlite3_file* f);
static int ps4_trace_xread(sqlite3_file* f, void* buf, int amt, sqlite3_int64 ofst);
static int ps4_trace_xwrite(sqlite3_file* f, const void* buf, int amt,
                            sqlite3_int64 ofst);
static int ps4_trace_xtruncate(sqlite3_file* f, sqlite3_int64 size);
static int ps4_trace_xsync(sqlite3_file* f, int flags);
static int ps4_trace_xfilesize(sqlite3_file* f, sqlite3_int64* size);
static int ps4_trace_xlock(sqlite3_file* f, int level);
static int ps4_trace_xunlock(sqlite3_file* f, int level);
static int ps4_trace_xcheckreservedlock(sqlite3_file* f, int* res);
static int ps4_trace_xfilecontrol(sqlite3_file* f, int op, void* arg);
static int ps4_trace_xsectorsize(sqlite3_file* f);
static int ps4_trace_xdevicechar(sqlite3_file* f);
static int ps4_trace_xshmmap(sqlite3_file* f, int region, int sz, int w,
                             volatile void** pm);
static int ps4_trace_xshmlock(sqlite3_file* f, int off, int n, int flags);
static void ps4_trace_xshmbarrier(sqlite3_file* f);
static int ps4_trace_xshmunmap(sqlite3_file* f, int region);
/* Version 2 provides WAL, without claiming child mmap/fetch support. */
static const sqlite3_io_methods g_ps4_trace_io = {
    2,
    ps4_trace_xclose,
    ps4_trace_xread,
    ps4_trace_xwrite,
    ps4_trace_xtruncate,
    ps4_trace_xsync,
    ps4_trace_xfilesize,
    ps4_trace_xlock,
    ps4_trace_xunlock,
    ps4_trace_xcheckreservedlock,
    ps4_trace_xfilecontrol,
    ps4_trace_xsectorsize,
    ps4_trace_xdevicechar,
    ps4_trace_xshmmap,
    ps4_trace_xshmlock,
    ps4_trace_xshmbarrier,
    ps4_trace_xshmunmap,
    NULL, NULL,
};

static unsigned g_ps4_trace_serial;

/* PS4: fstat() reports stale file sizes (a fresh descriptor sees the size of
 * an old on-disk state even though write()+fsync() succeeded and read()
 * returns the written bytes).  SQLite needs a trustworthy xFileSize to
 * validate the page count in the header, so track the end of every write
 * per path and report the maximum of both. */
typedef struct {
    char path[1024];
    sqlite3_int64 size;
} ps4_size_entry;

static ps4_size_entry g_ps4_sizes[128];

static pthread_mutex_t size_mutex = PTHREAD_MUTEX_INITIALIZER;

static sqlite3_int64 size_lookup_locked(const char* path)
{
    int i;
    for (i = 0; i < 128; i++)
        if (g_ps4_sizes[i].path[0] && strcmp(g_ps4_sizes[i].path, path) == 0)
            return g_ps4_sizes[i].size;
    return 0;
}

static sqlite3_int64 ps4_size_lookup(const char* path)
{
    pthread_mutex_lock(&size_mutex);
    sqlite3_int64 size = size_lookup_locked(path);
    pthread_mutex_unlock(&size_mutex);
    return size;
}

static void size_update_locked(const char* path, sqlite3_int64 end, int truncate)
{
    if (!path || !*path || strlen(path) >= sizeof(g_ps4_sizes[0].path))
        return;
    ps4_size_entry* free_slot = NULL;
    int i;
    for (i = 0; i < 128; i++) {
        if (g_ps4_sizes[i].path[0] && strcmp(g_ps4_sizes[i].path, path) == 0) {
            if (truncate || end > g_ps4_sizes[i].size)
                g_ps4_sizes[i].size = end;
            return;
        }
        if (!free_slot && !g_ps4_sizes[i].path[0])
            free_slot = &g_ps4_sizes[i];
    }
    if (free_slot) {
        snprintf(free_slot->path, sizeof(free_slot->path), "%s", path);
        free_slot->size = end;
    }
    else {
        static int full_logged;
        if (!full_logged) {
            full_logged = 1;
            ps4_trace_raw("size-table-full\n", 16);
        }
    }
}

static void ps4_size_update(const char* path, sqlite3_int64 end)
{
    pthread_mutex_lock(&size_mutex);
    size_update_locked(path, end, 0);
    pthread_mutex_unlock(&size_mutex);
}

static void ps4_size_clear(const char* path)
{
    pthread_mutex_lock(&size_mutex);
    int i;
    for (i = 0; i < 128; i++)
        if (g_ps4_sizes[i].path[0] && strcmp(g_ps4_sizes[i].path, path) == 0)
            g_ps4_sizes[i].path[0] = 0;
    pthread_mutex_unlock(&size_mutex);
}

/* A database opened from a previous run is not in the write-tracking table.
 * fstat() on the fresh descriptor lies (typically 0 or 128), so seed the
 * tracked size from the path before SQLite validates the page count.
 * stat()/lseek() normally see the real directory/inode size; if both lie,
 * fall back to reading the file once. */
static void ps4_size_init_from_path(const char* path)
{
    struct stat st;
    sqlite3_int64 size = 0;
    if (!path || !path[0])
        return;
    /* Re-opening a database within the same process must not read the whole
     * file again: the size table already has the trusted value. */
    if (ps4_size_lookup(path) > 0)
        return;
    if (stat(path, &st) == 0 && st.st_size > 0)
        size = st.st_size;
    /* stat() and lseek() lie on PS4 (a fresh descriptor sees the size of an
     * old on-disk state).  Always count the bytes by reading the file once;
     * the databases here are small and this is the only trustworthy size. */
    {
        int fd = open(path, O_RDONLY);
        if (fd >= 0) {
            char buf[65536];
            ssize_t n;
            sqlite3_int64 readsize = 0;
            while ((n = read(fd, buf, sizeof(buf))) > 0)
                readsize += n;
            close(fd);
            if (readsize > size)
                size = readsize;
        }
    }
    if (size > 0) {
        char line[256];
        int n;
        ps4_size_update(path, size);
        n = snprintf(line, sizeof(line), "size-init size=%lld file=%s\n",
                     (long long)size, path);
        ps4_trace_raw(line, n < (int)sizeof(line) ? n : (int)sizeof(line) - 1);
    }
}

static void ps4_trace_flog(ps4_trace_file* p, const char* op, int rc,
                           long long a, long long b)
{
    char line[512];
    int n;
    if (!ps4_trace_verbose())
        return;
    n = snprintf(line, sizeof(line), "f=%u %s rc=%d a=%lld b=%lld file=%s\n",
                 p->serial, op, rc, a, b, p->name);
    ps4_trace_raw(line, n < (int)sizeof(line) ? n : (int)sizeof(line) - 1);
}

static int ps4_trace_xclose(sqlite3_file* f)
{
    ps4_trace_file* p = (ps4_trace_file*)f;
    int rc = SQLITE_OK;
    pthread_mutex_lock(&files_mutex);
    ps4_detach_wal(p);
    ps4_trace_file** link = &open_files;
    while (*link && *link != p)
        link = &(*link)->next;
    if (*link)
        *link = p->next;
    pthread_mutex_unlock(&files_mutex);
    if (p->child->pMethods)
        rc = p->child->pMethods->xClose(p->child);
    ps4_trace_flog(p, "xclose", rc, 0, 0);
    return rc;
}

static int ps4_trace_xread(sqlite3_file* f, void* buf, int amt, sqlite3_int64 ofst)
{
    ps4_trace_file* p = (ps4_trace_file*)f;
    int rc = p->child->pMethods->xRead(p->child, buf, amt, ofst);
    if (!ps4_trace_verbose())
        return rc;
    if (ofst == 0 || rc != SQLITE_OK) {
        char head[49];
        char* h = head;
        const unsigned char* b = (const unsigned char*)buf;
        int i;
        int headn = amt < 16 ? amt : 16;
        if (headn < 0 || buf == NULL)
            headn = 0;
        for (i = 0; i < headn; i++)
            h += snprintf(h, 4, "%02x", b[i]);
        *h = '\0';
        {
            char line[640];
            int n = snprintf(line, sizeof(line),
                             "f=%u xread rc=%d amt=%d ofst=%lld head=%s file=%s\n",
                             p->serial, rc, amt, ofst, head, p->name);
            ps4_trace_raw(line, n < (int)sizeof(line) ? n : (int)sizeof(line) - 1);
        }
    }
    else {
        ps4_trace_flog(p, "xread", rc, amt, ofst);
    }
    return rc;
}

static int ps4_trace_xwrite(sqlite3_file* f, const void* buf, int amt,
                            sqlite3_int64 ofst)
{
    ps4_trace_file* p = (ps4_trace_file*)f;
    int rc = p->child->pMethods->xWrite(p->child, buf, amt, ofst);
    if (rc == SQLITE_OK)
        ps4_size_update(p->name, ofst + amt);
    /* Do not call sceKernelSync() for every page: with 395 PVR channels this
     * turned a 395-row persist into a 9 s stall.  xSync() below still kicks
     * the kernel flush once per transaction. */
    ps4_trace_flog(p, "xwrite", rc, amt, ofst);
    return rc;
}

static int ps4_trace_xtruncate(sqlite3_file* f, sqlite3_int64 size)
{
    ps4_trace_file* p = (ps4_trace_file*)f;
    int rc = p->child->pMethods->xTruncate(p->child, size);
    if (rc == SQLITE_OK) {
        pthread_mutex_lock(&size_mutex);
        size_update_locked(p->name, size, 1);
        pthread_mutex_unlock(&size_mutex);
    }
    ps4_trace_flog(p, "xtruncate", rc, size, 0);
    return rc;
}

static int ps4_trace_xsync(sqlite3_file* f, int flags)
{
    ps4_trace_file* p = (ps4_trace_file*)f;
    int rc = p->child->pMethods->xSync(p->child, flags);
    ps4_trace_flog(p, "xsync-child", rc, flags, 0);
    /* PS4: fsync() returns 0 but files can still be truncated after a
     * crash (dirty page cache lost).  Keep one kernel flush per SQLite
     * transaction, not per written page. */
    {
        extern void sceKernelSync(void);
        sceKernelSync();
    }
    ps4_trace_flog(p, "xsync", rc, flags, 0);
    return rc;
}

static int ps4_trace_xfilesize(sqlite3_file* f, sqlite3_int64* size)
{
    ps4_trace_file* p = (ps4_trace_file*)f;
    int rc = p->child->pMethods->xFileSize(p->child, size);
    sqlite3_int64 tracked;
    if (rc != SQLITE_OK) {
        ps4_trace_flog(p, "xfilesize-fail", rc, 0, 0);
        return rc;
    }
    tracked = ps4_size_lookup(p->name);
    if (tracked > *size) {
        *size = tracked;
        ps4_trace_flog(p, "xfilesize-tracked", rc, *size, 0);
    }
    else {
        ps4_trace_flog(p, "xfilesize", rc, *size, 0);
    }
    return SQLITE_OK;
}

/* One Kodi process owns the profile, including Python subinterpreters.
 * As in washaka81/KODI-for-PS4 59ab555, coordinate connections in-process:
 * unix-dotfile only has one exclusive lock, and no xShm* callbacks.
 * Track ownership on the actual file objects, with no fixed slot limit. */
static int peer(const ps4_trace_file* p, const ps4_trace_file* q)
{
    return p != q && *p->name && strcmp(p->name, q->name) == 0;
}

static int ps4_trace_xlock(sqlite3_file* f, int level)
{
    ps4_trace_file* p = (ps4_trace_file*)f;
    int rc = SQLITE_OK;
    pthread_mutex_lock(&files_mutex);
    if (level > p->level) {
        int other = SQLITE_LOCK_NONE;
        for (ps4_trace_file* q = open_files; q; q = q->next)
            if (q->level > other && peer(p, q))
                other = q->level;

        if ((level == SQLITE_LOCK_SHARED && other >= SQLITE_LOCK_PENDING) ||
            (level >= SQLITE_LOCK_RESERVED && other >= SQLITE_LOCK_RESERVED)) {
            rc = SQLITE_BUSY;
        } else if (level == SQLITE_LOCK_EXCLUSIVE && other != SQLITE_LOCK_NONE) {
            /* Stop new readers while an existing reader finishes. */
            p->level = SQLITE_LOCK_PENDING;
            rc = SQLITE_BUSY;
        } else {
            p->level = level;
        }
    }
    pthread_mutex_unlock(&files_mutex);
    return rc;
}

static int ps4_trace_xunlock(sqlite3_file* f, int level)
{
    ps4_trace_file* p = (ps4_trace_file*)f;
    pthread_mutex_lock(&files_mutex);
    if (p->level > level)
        p->level = level;
    pthread_mutex_unlock(&files_mutex);
    return SQLITE_OK;
}

static int ps4_trace_xcheckreservedlock(sqlite3_file* f, int* res)
{
    ps4_trace_file* p = (ps4_trace_file*)f;
    pthread_mutex_lock(&files_mutex);
    *res = p->level >= SQLITE_LOCK_RESERVED;
    for (ps4_trace_file* q = open_files; !*res && q; q = q->next)
        if (q->level >= SQLITE_LOCK_RESERVED && peer(p, q))
            *res = 1;
    pthread_mutex_unlock(&files_mutex);
    return SQLITE_OK;
}

static int ps4_trace_xfilecontrol(sqlite3_file* f, int op, void* arg)
{
    ps4_trace_file* p = (ps4_trace_file*)f;
    if (op == SQLITE_FCNTL_LOCKSTATE) {
        *(int*)arg = p->level;
        return SQLITE_OK;
    }
    return p->child->pMethods->xFileControl(p->child, op, arg);
}

static int ps4_trace_xsectorsize(sqlite3_file* f)
{
    ps4_trace_file* p = (ps4_trace_file*)f;
    return p->child->pMethods->xSectorSize(p->child);
}

static int ps4_trace_xdevicechar(sqlite3_file* f)
{
    ps4_trace_file* p = (ps4_trace_file*)f;
    return p->child->pMethods->xDeviceCharacteristics(p->child);
}

/* Only the rebuildable WAL index lives in memory. The database and its
 * write-ahead log still use the real xWrite/xSync path. Both helpers below
 * run under files_mutex. Attach even on read-only probes of a missing page. */
static int ps4_attach_wal(ps4_trace_file* p)
{
    if (p->wal)
        return SQLITE_OK;
    for (ps4_trace_file* q = open_files; q; q = q->next) {
        if (q->wal && peer(p, q)) {
            p->wal = q->wal;
            ++p->wal->refs;
            return SQLITE_OK;
        }
    }
    p->wal = calloc(1, sizeof(*p->wal));
    if (!p->wal)
        return SQLITE_NOMEM;
    p->wal->refs = 1;
    return SQLITE_OK;
}

static void ps4_detach_wal(ps4_trace_file* p)
{
    ps4_wal* wal = p->wal;
    p->shared = p->exclusive = 0;
    p->wal = NULL;
    if (wal && --wal->refs == 0) {
        while (wal->pages) {
            ps4_wal_page* page = wal->pages;
            wal->pages = page->next;
            free(page);
        }
        free(wal);
    }
}

static int ps4_trace_xshmmap(sqlite3_file* f, int region, int sz, int extend,
                             volatile void** out)
{
    ps4_trace_file* p = (ps4_trace_file*)f;
    *out = NULL;
    if (region < 0 || sz <= 0 || sz > (1 << 20))
        return SQLITE_IOERR_SHMMAP;
    pthread_mutex_lock(&files_mutex);
    int rc = ps4_attach_wal(p);
    if (rc == SQLITE_OK) {
        ps4_wal_page* page = p->wal->pages;
        while (page && page->index != region)
            page = page->next;
        if (!page && extend) {
            page = calloc(1, sizeof(*page) + (size_t)sz);
            if (!page) {
                rc = SQLITE_NOMEM;
            } else {
                page->index = region;
                page->bytes = sz;
                page->next = p->wal->pages;
                p->wal->pages = page;
            }
        }
        if (page) {
            if (page->bytes != sz)
                rc = SQLITE_IOERR_SHMMAP;
            else
                *out = page->data;
        }
    }
    pthread_mutex_unlock(&files_mutex);
    return rc;
}

static int ps4_trace_xshmlock(sqlite3_file* f, int off, int n, int flags)
{
    ps4_trace_file* p = (ps4_trace_file*)f;
    if (off < 0 || n <= 0 || n > SQLITE_SHM_NLOCK || off > SQLITE_SHM_NLOCK - n)
        return SQLITE_IOERR_SHMLOCK;
    const unsigned mask = ((1u << n) - 1) << off;
    const int exclusive = flags & SQLITE_SHM_EXCLUSIVE;
    unsigned* held = exclusive ? &p->exclusive : &p->shared;
    pthread_mutex_lock(&files_mutex);
    int rc = SQLITE_OK;
    if (flags & SQLITE_SHM_UNLOCK) {
        *held &= ~mask;
    } else if ((rc = ps4_attach_wal(p)) == SQLITE_OK) {
        /* Validate the entire range before taking any lock. */
        for (ps4_trace_file* q = open_files; q; q = q->next) {
            if (q != p && q->wal == p->wal &&
                ((q->exclusive | (exclusive ? q->shared : 0)) & mask)) {
                rc = SQLITE_BUSY;
                break;
            }
        }
        if (rc == SQLITE_OK)
            *held |= mask;
    }
    pthread_mutex_unlock(&files_mutex);
    return rc;
}

static void ps4_trace_xshmbarrier(sqlite3_file* f)
{
    (void)f;
    __sync_synchronize();
}

static int ps4_trace_xshmunmap(sqlite3_file* f, int remove)
{
    (void)remove;
    pthread_mutex_lock(&files_mutex);
    ps4_detach_wal((ps4_trace_file*)f);
    pthread_mutex_unlock(&files_mutex);
    return SQLITE_OK;
}

static int ps4_trace_open(sqlite3_vfs* v, const char* zName, sqlite3_file* f,
                          int flags, int* zRes)
{
    ps4_trace_vfs* self = (ps4_trace_vfs*)v;
    sqlite3_file* childf = (sqlite3_file*)((char*)f + sizeof(ps4_trace_file));
    int rc = self->child->xOpen(self->child, zName, childf, flags, zRes);
    ps4_trace_log("open", rc, zName);
    if (rc == SQLITE_OK && childf->pMethods) {
        ps4_trace_file* p = (ps4_trace_file*)f;
        memset(p, 0, sizeof(*p));
        p->child = childf;
        p->name = zName ? zName : "";
        pthread_mutex_lock(&files_mutex);
        p->serial = ++g_ps4_trace_serial;
        p->next = open_files;
        open_files = p;
        pthread_mutex_unlock(&files_mutex);
        ps4_size_init_from_path(zName);
        f->pMethods = &g_ps4_trace_io;
    }
    return rc;
}

static int ps4_trace_delete(sqlite3_vfs* v, const char* zName, int sync)
{
    ps4_trace_vfs* self = (ps4_trace_vfs*)v;
    int rc = self->child->xDelete(self->child, zName, sync);
    ps4_trace_log("delete", rc, zName);
    if (rc == SQLITE_OK && zName)
        ps4_size_clear(zName);
    return rc;
}

static int ps4_trace_access(sqlite3_vfs* v, const char* zName, int flags, int* res)
{
    ps4_trace_vfs* self = (ps4_trace_vfs*)v;
    int rc = self->child->xAccess(self->child, zName, flags, res);
    ps4_trace_log("access", rc, zName);
    return rc;
}

static int ps4_trace_fullpath(sqlite3_vfs* v, const char* zName, int nOut, char* zOut)
{
    ps4_trace_vfs* self = (ps4_trace_vfs*)v;
    int rc = self->child->xFullPathname(self->child, zName, nOut, zOut);
    ps4_trace_log("fullpath", rc, zName);
    return rc;
}

static ps4_trace_vfs g_ps4_trace_vfs;

void ps4_register_trace_vfs(void)
{
    if (g_ps4_trace_vfs.child)
        return;
    if (ps4_trace_verbose()) {
        (void)rename("/data/kodi/sqlite-vfs.log",
                     "/data/kodi/sqlite-vfs.old.log");
    }
    sqlite3_vfs* child = sqlite3_vfs_find("unix-dotfile");
    if (!child)
        child = sqlite3_vfs_find("unix");
    if (!child)
        return;
    memset(&g_ps4_trace_vfs, 0, sizeof(g_ps4_trace_vfs));
    g_ps4_trace_vfs.child = child;
    g_ps4_trace_vfs.base = *child;
    g_ps4_trace_vfs.base.zName = "ps4-trace";
    g_ps4_trace_vfs.base.pAppData = &g_ps4_trace_vfs;
    g_ps4_trace_vfs.base.szOsFile = child->szOsFile + (int)sizeof(ps4_trace_file);
    g_ps4_trace_vfs.base.xOpen = ps4_trace_open;
    g_ps4_trace_vfs.base.xDelete = ps4_trace_delete;
    g_ps4_trace_vfs.base.xAccess = ps4_trace_access;
    g_ps4_trace_vfs.base.xFullPathname = ps4_trace_fullpath;
    sqlite3_vfs_register(&g_ps4_trace_vfs.base, 0);
}


void ps4_lstat_probe(const char* path)
{
    struct stat st;
    memset(&st, 0, sizeof(st));
    errno = 0;
    int rc = lstat(path, &st);
    ps4_trace_log("lstat", rc, path);
}
