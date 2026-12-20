// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
struct ps4_ntfs;
typedef int (*ps4_ntfs_callback)(void*, const char*, int);
struct ps4_ntfs* ps4_ntfs_open(int fd, const char* path, int directory);
void ps4_ntfs_close(struct ps4_ntfs* fs);
int64_t ps4_ntfs_size(struct ps4_ntfs* fs);
int64_t ps4_ntfs_read(struct ps4_ntfs* fs, int64_t offset, void* data, size_t count);
int ps4_ntfs_list(struct ps4_ntfs* fs, ps4_ntfs_callback callback, void* opaque);
#ifdef __cplusplus
}
#endif
