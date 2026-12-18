// SPDX-License-Identifier: GPL-2.0-or-later
#include "PS4PluginInput.h"

#include <cassert>
#include <thread>

using namespace std::chrono_literals;

int main()
{
  using namespace PS4PluginInput;
  Tracker state;
  constexpr int window = 10025;
  const auto before = Clock::now();
  {
    Tracker::Click launch(state, window, "Search");
    assert(state.Start(11));
    std::thread service([&] { assert(!state.Start(12)); });
    service.join();
  }
  assert(!state.Start(13)); // unrelated script on the same thread
  assert(state.PendingLabel(window, before).empty());
  assert(state.PendingLabel(window, Clock::now() + 2s) == "Search");
  assert(state.PendingLabel(window, Clock::now() + 3s).empty());

  // A slow action asks for input after Back and a second menu selection.
  state.Leave(window);
  {
    Tracker::Click launch(state, window, "Latest");
    assert(state.Start(14));
  }
  std::thread late([&] {
    auto decision = state.Input(11);
    assert(decision.tracked && decision.suppress);
    assert(state.Suppressed(11));
  });
  const auto current = state.Input(14);
  assert(current.tracked && !current.suppress);
  late.join();
  assert(!state.Suppressed(14));
  assert(!state.Input(12).suppress);
  assert(!state.Input(13).suppress);
  assert(!state.Input(14).suppress); // further input in a normal conversation
  state.Finish(11);
  assert(!state.Suppressed(11));

  // An interpreter can be reused. It must not inherit cancelled input.
  {
    Tracker::Click launch(state, window, "Search");
    assert(state.Start(11));
  }
  assert(!state.Input(11, true).tracked); // unrelated progress window
  state.Leave(window + 1);
  assert(!state.Input(11).suppress);
  state.Leave(window);
  assert(!state.Suppressed(11));
  assert(state.PendingLabel(window, Clock::now() + 2s).empty());
  state.Finish(11);

  // The XML action closes Kodi's settings and schedules RunPlugin.
  {
    Tracker::Click launch(state, window, "Configuration", true);
    assert(state.Start(20));
  }
  assert(state.PendingLabel(window, Clock::now() + 2s) == "Configuration");
  state.Leave(window);
  assert(state.Input(20, true).suppress); // delayed show()
  assert(state.Input(20, true).suppress); // followed by doModal()
  state.Finish(20);
  {
    Tracker::Click launch(state, window, "Configuration", true);
    assert(state.Start(20));
  }
  const auto modal = state.Input(20, true);
  assert(modal.tracked && !modal.suppress);
  state.Leave(window);
  assert(!state.Input(20, true).tracked); // legitimate nested dialog
  state.Finish(20);
}
