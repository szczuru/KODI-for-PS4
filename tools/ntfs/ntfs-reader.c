// SPDX-License-Identifier: GPL-2.0-or-later
// Private NTFS-3G bridge. Calls are serialized by Kodi's PS4 VFS.
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef PS4_NTFS_TARGET
#include <orbis/libkernel.h>
#endif
#include <volume.h>
#include <cache.h>
#include <dir.h>
#include <unistr.h>
#include "ntfs-reader.h"

#define WINDOW 131072
struct ps4_ntfs {
  int fd;
  unsigned block;
  int64_t cursor, base;
  size_t cached;
  uint8_t *buffer;
  ntfs_volume *vol;
  ntfs_inode *inode;
  ntfs_attr *data;
};

static int start(struct ntfs_device *dev, int flags)
{
  if (flags != O_RDONLY) { errno = EROFS; return -1; }
  NDevSetReadOnly(dev);
  NDevSetOpen(dev);
  return 0;
}

static int finish(struct ntfs_device *dev)
{
  NDevClearOpen(dev);
  return 0;
}

static s64 device_seek(struct ntfs_device *dev, s64 delta, int whence)
{
  struct ps4_ntfs *fs = dev->d_private;
  int64_t pos;
  if ((whence != SEEK_SET && whence != SEEK_CUR) ||
      __builtin_add_overflow(whence == SEEK_SET ? 0 : fs->cursor, delta, &pos) || pos < 0)
  { errno = EINVAL; return -1; }
  return fs->cursor = pos;
}

// PS4 devices can require aligned I/O even for small metadata reads.
static s64 read_at(struct ntfs_device *dev, void *dst, s64 count, s64 pos)
{
  struct ps4_ntfs *fs = dev->d_private;
  if (!dst || pos < 0 || count < 0 || pos > INT64_MAX - count)
  { errno = EINVAL; return -1; }
  s64 done = 0;
  while (done < count)
  {
    if (pos < fs->base || (uint64_t)(pos - fs->base) >= fs->cached)
    {
      fs->cached = 0;
      fs->base = pos - pos % fs->block;
      size_t size = count - done >= 16384 ? WINDOW : 4096;
      for (;;)
      {
#ifdef PS4_NTFS_TARGET
        if (sceKernelLseek(fs->fd, fs->base, SEEK_SET) != fs->base)
        { errno = EIO; return -1; }
        size_t got = sceKernelRead(fs->fd, fs->buffer, size);
#else
        size_t got = (size_t)pread(fs->fd, fs->buffer, size, fs->base);
#endif
        if (got && got <= size) { fs->cached = got; break; }
        if (size == fs->block) { errno = EIO; return -1; }
        size = fs->block;
      }
    }
    const size_t offset = pos - fs->base;
    if (offset >= fs->cached) { errno = EIO; return -1; }
    size_t take = fs->cached - offset;
    if (take > (size_t)(count - done)) take = (size_t)(count - done);
    memcpy((uint8_t*)dst + done, fs->buffer + offset, take);
    done += take;
    pos += take;
  }
  return done;
}

static s64 device_read(struct ntfs_device *dev, void *dst, s64 count)
{
  struct ps4_ntfs *fs = dev->d_private;
  s64 got = read_at(dev, dst, count, fs->cursor);
  if (got > 0) fs->cursor += got;
  return got;
}
static s64 deny(struct ntfs_device *dev, const void *buf, s64 count)
{ (void)dev; (void)buf; (void)count; errno = EROFS; return -1; }
static s64 deny_at(struct ntfs_device *dev, const void *buf, s64 count, s64 pos)
{ (void)pos; return deny(dev, buf, count); }
static int sync_ro(struct ntfs_device *dev) { (void)dev; return 0; }
static int stat_ro(struct ntfs_device *dev, struct stat *st)
{ return fstat(((struct ps4_ntfs*)dev->d_private)->fd, st); }
static int no_ioctl(struct ntfs_device *dev, unsigned long op, void *buf)
{ (void)dev; (void)op; (void)buf; errno = ENOTTY; return -1; }
static struct ntfs_device_operations ops = {
  start, finish, device_seek, device_read, deny, read_at, deny_at, sync_ro, stat_ro, no_ioctl
};

void ps4_ntfs_close(struct ps4_ntfs *fs)
{
  if (!fs) return;
  if (fs->data) ntfs_attr_close(fs->data);
  if (fs->inode) ntfs_inode_close(fs->inode);
  if (fs->vol) ntfs_umount(fs->vol, FALSE);
  free(fs->buffer);
  free(fs);
}

// Caller owns a read-only fd and keeps it open until ps4_ntfs_close.
struct ps4_ntfs *ps4_ntfs_open(int fd, const char *path, int directory)
{
  struct ps4_ntfs *fs = calloc(1, sizeof(*fs));
  if (!fs) return NULL;
  fs->fd = fd;
  fs->block = 4096;
  if (posix_memalign((void**)&fs->buffer, 4096, WINDOW)) { errno = ENOMEM; goto fail; }
  ntfs_set_char_encoding("UTF-8");
  struct ntfs_device *dev = ntfs_device_alloc("USB", 0, &ops, fs);
  if (!dev) goto fail;
  unsigned char boot[512];
  if (read_at(dev, boot, sizeof(boot), 0) != sizeof(boot) ||
      memcmp(boot + 3, "NTFS    ", 8) || boot[510] != 0x55 || boot[511] != 0xaa)
  {
    ntfs_device_free(dev);
    errno = EINVAL;
    goto fail;
  }
  fs->block = boot[11] | (boot[12] << 8);
  if (fs->block < 512 || fs->block > 4096 || (fs->block & (fs->block - 1)))
  {
    ntfs_device_free(dev);
    errno = EINVAL;
    goto fail;
  }
  fs->vol = ntfs_device_mount(dev, NTFS_MNT_RDONLY | NTFS_MNT_FORENSIC);
  if (!fs->vol)
  {
    int saved = errno;
    ntfs_device_free(dev);
    errno = saved;
    goto fail;
  }
  ntfs_create_lru_caches(fs->vol);
  NVolClearShowSysFiles(fs->vol);
  fs->inode = *path ? ntfs_pathname_to_inode(fs->vol, NULL, path) :
                      ntfs_inode_open(fs->vol, FILE_root);
  if (!fs->inode) goto fail;
  if ((fs->inode->flags & FILE_ATTR_REPARSE_POINT) ||
      (fs->inode->mft_no < FILE_first_user && fs->inode->mft_no != FILE_root))
  { errno = EACCES; goto fail; }
  if (!!(fs->inode->mrec->flags & MFT_RECORD_IS_DIRECTORY) != !!directory)
  { errno = directory ? ENOTDIR : EISDIR; goto fail; }
  if (!directory)
  {
    fs->data = ntfs_attr_open(fs->inode, AT_DATA, AT_UNNAMED, 0);
    if (!fs->data || fs->data->data_size < 0) goto fail;
  }
  return fs;
fail:
  {
    int saved = errno;
    ps4_ntfs_close(fs);
    errno = saved;
    return NULL;
  }
}

struct listing { ps4_ntfs_callback callback; void *opaque; };
static int entry(void *opaque, const ntfschar *name, const int size, const int type,
                 const s64 pos, const MFT_REF mref, const unsigned dt)
{
  (void)pos;
  if (type == FILE_NAME_DOS || MREF(mref) < FILE_first_user ||
      (dt != NTFS_DT_REG && dt != NTFS_DT_DIR) || size <= 0 || size > 255)
    return 0;
  char *utf8 = NULL;
  int length = ntfs_ucstombs(name, size, &utf8, 0);
  struct listing *list = opaque;
  int result = 0;
  if (length > 0 && (size_t)length == strlen(utf8) && strcmp(utf8, ".") &&
      strcmp(utf8, "..") && !strpbrk(utf8, "/\\:"))
    result = list->callback(list->opaque, utf8, dt == NTFS_DT_DIR);
  free(utf8);
  return result;
}

int ps4_ntfs_list(struct ps4_ntfs *fs, ps4_ntfs_callback cb, void *opaque)
{
  struct listing list = {cb, opaque};
  s64 pos = 0;
  return ntfs_readdir(fs->inode, &pos, &list, entry);
}

int64_t ps4_ntfs_size(struct ps4_ntfs *fs) { return fs->data->data_size; }
int64_t ps4_ntfs_read(struct ps4_ntfs *fs, int64_t offset, void *data, size_t count)
{
  int64_t size = ps4_ntfs_size(fs);
  if (offset < 0) { errno = EINVAL; return -1; }
  if (!count || offset >= size) return 0;
  if (count > (size_t)(size - offset)) count = size - offset;
  return ntfs_attr_pread(fs->data, offset, count, data);
}
