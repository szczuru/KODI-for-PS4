// SPDX-License-Identifier: GPL-2.0-or-later
#include "PS4AppTitle.h"
#include "PS4AppIcons.h"
#include <cassert>
#include <initializer_list>

static void TestIcons()
{
  PS4AppIcons::Snapshot store;
  unsigned char png[] = {
      137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13,
      73, 72, 68, 82, 0, 0, 0, 1, 0, 0, 0, 1,
      8, 4, 0, 0, 0, 181, 28, 12, 2, 0, 0, 0,
      11, 73, 68, 65, 84, 120, 218, 99, 100, 248, 15, 0,
      1, 5, 1, 1, 39, 24, 227, 102, 0, 0, 0, 0,
      73, 69, 78, 68, 174, 66, 96, 130,
  };
  const char* path = "/user/appmeta/CUSA12345/icon0.png";
  unsigned char buffer[sizeof(png)];
  auto allocate = [&](size_t n) { assert(n == sizeof(buffer)); return buffer; };
  assert(!store.Find(path));
  for (size_t size = 0; size < sizeof(png); ++size)
    assert(!store.Add(path, png, size, allocate));
  assert(!store.Add(path, png, PS4AppIcons::MAX_BYTES + 1, allocate));
  png[16] = 1;
  assert(!store.Add(path, png, sizeof(png), allocate));
  png[16] = 0;
  assert(!store.Add(path, png, sizeof(png), [](size_t) -> void* { return nullptr; }));
  assert(store.Add(path, png, sizeof(png), allocate));
  png[0] = 0;
  const auto* icon = store.Find(path);
  assert(icon && icon->data[0] == 137 && icon->size == sizeof(png));
  assert(!store.Find("/user/appmeta/CUSA12346/icon0.png"));
  assert(!store.Find("/user/appmeta/CUSA12345/icon1.png"));
  assert(store.count == 1 && store.used == sizeof(png));
  png[0] = 137;
  store.used = PS4AppIcons::BUDGET;
  assert(!store.Add(path, png, sizeof(png), allocate));
}

int main(int argc, char** argv)
{
  TestIcons();
  unsigned char data[80] = {0,'P','S','F', 1,1,0,0, 36,0,0,0, 44,0,0,0, 1,0,0,0,
                            0,0,4,2, 24,0,0,0, 36,0,0,0, 0,0,0,0};
  std::memcpy(data + 36, "TITLE", 6);
  std::memcpy(data + 44, "Gry \"A\"\n\xc5\x81\\B", 13);
  char title[32]{};
  for (size_t n = 0; n < 68; ++n)
    assert(!PS4AppTitle::Parse(data, n, title, sizeof(title)));
  assert(!PS4AppTitle::Parse(data, sizeof(data), title, 4));
  assert(PS4AppTitle::Parse(data, sizeof(data), title, sizeof(title)));
  FILE* f = std::tmpfile();
  assert(f);
  PS4AppTitle::WriteName(f, title);
  std::rewind(f);
  char line[64]{};
  assert(std::fgets(line, sizeof(line), f));
  assert(!std::strcmp(line, ",\"name\":\"Gry \\\"A\\\" \xc5\x81\\\\B\""));
  std::fclose(f);
  for (int i : {8,12,16,20,24,32,44})
  {
    const auto saved = data[i];
    data[i] = 255;
    assert(!PS4AppTitle::Parse(data, sizeof(data), title, sizeof(title)));
    data[i] = saved;
  }

  // Reject TITLE_ID but accept localized titles when no TITLE is present.
  data[12] = 48;
  std::memcpy(data + 36, "TITLE_ID", 9);
  std::memcpy(data + 48, "Test", 5);
  assert(!PS4AppTitle::Parse(data, sizeof(data), title, sizeof(title)));
  std::memcpy(data + 36, "TITLE_01", 9);
  assert(PS4AppTitle::Parse(data, sizeof(data), title, sizeof(title)));
  assert(!std::strcmp(title, "Test"));

  unsigned char buf[64 * 1024];
  char name[512]{};
  PS4AppTitle::Stats stats;
  assert(PS4AppTitle::Load("tools/gnm-engine/sce_sys/param.sfo", false, buf, sizeof(buf),
                           name, sizeof(name), stats));
  assert(!std::strcmp(name, "Kodi GNM Splash Engine"));
  assert(stats.opened == 1 && stats.parsed == 1);
  if (argc > 1)
  {
    assert(PS4AppTitle::Load(argv[1], true, buf, sizeof(buf), name, sizeof(name), stats));
    assert(!std::strcmp(name, "KODI"));
    std::printf("Package metadata verified: %s\n", name);
  }
}
