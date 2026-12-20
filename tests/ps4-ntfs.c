// SPDX-License-Identifier: GPL-2.0-or-later
#include "ntfs-reader.h"
#include <assert.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
static int visit(void *ctx, const char *name, int directory)
{
  if (!strcmp(name, "Zażółć 100% #1.mkv") && !directory) ++*(int*)ctx;
  return 0;
}
int main(int argc, char **argv)
{
  assert(argc == 3);
  const char *file = "Zażółć 100% #1.mkv";
  int image = open(argv[1], O_RDONLY);
  int ref = open(argv[2], O_RDONLY);
  assert(image >= 0 && ref >= 0);
  assert(!ps4_ntfs_open(ref, "", 1));
  assert(!ps4_ntfs_open(image, "missing", 0));
  assert(!ps4_ntfs_open(image, file, 1));
  struct ps4_ntfs *fs = ps4_ntfs_open(image, "", 1);
  int found = 0;
  assert(fs && ps4_ntfs_list(fs, visit, &found) == 0 && found == 1);
  ps4_ntfs_close(fs);
  fs = ps4_ntfs_open(image, file, 0);
  assert(fs && ps4_ntfs_size(fs) == 251*5000);
  char a[155001], b[155001];
  const int offsets[] = {1, 1200327, 0, 131070, 4095, 1255000};
  for (int i = 0; i < 6; ++i)
  {
    ssize_t expected = pread(ref, a, sizeof(a), offsets[i]);
    assert(expected >= 0 && ps4_ntfs_read(fs, offsets[i], b, sizeof(b)) == expected);
    assert(memcmp(a, b, expected) == 0);
  }
  assert(ps4_ntfs_read(fs, -1, a, 1) == -1);
  ps4_ntfs_close(fs);
  close(image);
  close(ref);
}
