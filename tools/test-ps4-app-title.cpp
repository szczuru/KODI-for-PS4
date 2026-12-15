// SPDX-License-Identifier: GPL-2.0-or-later
#include "PS4AppTitle.h"
#include <cassert>
#include <initializer_list>

int main(int argc, char** argv)
{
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
