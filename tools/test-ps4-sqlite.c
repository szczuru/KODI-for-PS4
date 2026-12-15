// SPDX-License-Identifier: GPL-2.0-or-later
// Exercise the exact VFS compiled for Kodi against real SQLite pager/WAL calls.
#include <assert.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

void ps4_register_trace_vfs(void);
void sceKernelSync(void) {}  // The host child VFS already fsyncs.

static sqlite3* connect_db(const char* path)
{
    sqlite3* db = NULL;
    int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE;
    assert(sqlite3_open_v2(path, &db, flags, "ps4-trace") == SQLITE_OK);
    return db;
}

static void sql(sqlite3* db, const char* text)
{
    if (sqlite3_exec(db, text, NULL, NULL, NULL) != SQLITE_OK) {
        fprintf(stderr, "%s: %s\n", text, sqlite3_errmsg(db));
        abort();
    }
}

static void expect(sqlite3* db, const char* text, const char* result)
{
    sqlite3_stmt* stmt;
    assert(sqlite3_prepare_v2(db, text, -1, &stmt, NULL) == SQLITE_OK);
    assert(sqlite3_step(stmt) == SQLITE_ROW);
    assert(strcmp((const char*)sqlite3_column_text(stmt, 0), result) == 0);
    assert(sqlite3_finalize(stmt) == SQLITE_OK);
}

int main(void)
{
    ps4_register_trace_vfs();
    assert(sqlite3_vfs_find("unix-dotfile"));
    const char* path = "profile-addon-data-0123456789012345678901234567890123456789"
                       "012345678901234567890123456789012345678901234567890123456789";
    sqlite3* a = connect_db(path);
    expect(a, "PRAGMA journal_mode=WAL", "wal");
    sql(a, "CREATE TABLE t(v); INSERT INTO t VALUES(1)");
    sqlite3* b = connect_db(path);
    sql(b, "BEGIN");
    expect(b, "SELECT sum(v) FROM t", "1");
    sql(a, "BEGIN IMMEDIATE; INSERT INTO t VALUES(2)");
    assert(sqlite3_exec(b, "INSERT INTO t VALUES(9)", NULL, NULL, NULL) == SQLITE_BUSY);
    sql(a, "COMMIT");
    expect(b, "SELECT sum(v) FROM t", "1");
    sql(b, "ROLLBACK");
    expect(b, "SELECT sum(v) FROM t", "3");
    assert(sqlite3_close(a) == SQLITE_OK);
    sql(b, "INSERT INTO t VALUES(4); PRAGMA wal_checkpoint(TRUNCATE)");
    assert(sqlite3_close(b) == SQLITE_OK);

    // Loss of the process also loses the in-memory index. Recover committed
    // frames from disk and ignore the unfinished transaction on the next boot.
    pid_t pid = fork();
    assert(pid >= 0);
    if (!pid) {
        sqlite3* child = connect_db(path);
        sql(child, "INSERT INTO t VALUES(8); BEGIN; INSERT INTO t VALUES(16)");
        _exit(0);
    }
    int status;
    assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    a = connect_db(path);
    expect(a, "SELECT sum(v) FROM t", "15");
    expect(a, "PRAGMA integrity_check", "ok");
    expect(a, "PRAGMA journal_mode=DELETE", "delete");
    b = connect_db(path);
    sql(a, "BEGIN IMMEDIATE");
    assert(sqlite3_exec(b, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_BUSY);
    sql(a, "ROLLBACK");
    sql(b, "BEGIN IMMEDIATE; COMMIT");
    assert(sqlite3_close(a) == SQLITE_OK);
    assert(sqlite3_close(b) == SQLITE_OK);

    // Paths differ only after byte 96. Exercise more than 8 simultaneous
    // WAL databases and more than 16 readers of the same database.
    sqlite3* dbs[24];
    sqlite3* readers[24];
    char file[200];
    for (int i = 0; i < 24; ++i) {
        snprintf(file, sizeof(file), "%s-%d.db", path, i);
        dbs[i] = connect_db(file);
        expect(dbs[i], "PRAGMA journal_mode=WAL", "wal");
        sql(dbs[i], "CREATE TABLE s(x); INSERT INTO s VALUES(1); BEGIN IMMEDIATE");
    }
    snprintf(file, sizeof(file), "%s-0.db", path);
    for (int i = 0; i < 24; ++i) {
        readers[i] = connect_db(file);
        sql(readers[i], "BEGIN");
        expect(readers[i], "SELECT x FROM s", "1");
    }
    for (int i = 0; i < 24; ++i) {
        assert(sqlite3_close(readers[i]) == SQLITE_OK);
        sql(dbs[i], "COMMIT");
        assert(sqlite3_close(dbs[i]) == SQLITE_OK);
    }
    puts("PS4 SQLite WAL and rollback journal tests passed");
}
