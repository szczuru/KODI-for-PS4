// SPDX-License-Identifier: GPL-2.0-or-later
#include "PS4AppTitle.h"
#include <cassert>
#include <initializer_list>

int main()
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
}
