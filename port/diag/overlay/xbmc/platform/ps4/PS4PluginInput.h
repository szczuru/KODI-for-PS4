// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <chrono>
#include <map>
#include <mutex>
#include <string>
#include <thread>

namespace PS4PluginInput
{
// A non-playable plugin item starts asynchronously. Keep only the identity
// of the originating click, never a pointer to a window or a Python object.
using Clock = std::chrono::system_clock;

struct Request
{
  int window;
  std::string label;
  Clock::time_point started;
  bool settings{false};
  bool left{false};
  bool suppressed{false};
  bool notified{false};
};

struct Decision
{
  bool tracked{};
  bool suppress{};
  long long elapsedMs{};
};

class Tracker
{
public:
  // Only an invoker scheduled synchronously by the clicked item is bound.
  // Concurrent services and directory listings stay independent.
  class Click
  {
  public:
    Click(Tracker& tracker, int window, const std::string& label, bool settings = false)
      : m_tracker(tracker), m_request{window, label, Clock::now(), settings}
    {
      std::lock_guard lock(m_tracker.mutex);
      auto& slot = m_tracker.clicks[m_thread];
      m_previous = slot;
      slot = this;
    }
    ~Click()
    {
      std::lock_guard lock(m_tracker.mutex);
      if (m_previous)
        m_tracker.clicks[m_thread] = m_previous;
      else
        m_tracker.clicks.erase(m_thread);
    }
    Click(const Click&) = delete;
    Click& operator=(const Click&) = delete;

  private:
    friend class Tracker;
    Tracker& m_tracker;
    Request m_request;
    const std::thread::id m_thread{std::this_thread::get_id()};
    Click* m_previous{};
  };

  bool Start(int id)
  {
    std::lock_guard lock(mutex);
    requests.erase(id); // the interpreter can be reused with the same id
    const auto click = clicks.find(std::this_thread::get_id());
    if (click == clicks.end())
      return false;
    requests.emplace(id, click->second->m_request);
    return true;
  }

  void Finish(int id)
  {
    std::lock_guard lock(mutex);
    requests.erase(id);
  }

  void Leave(int window)
  {
    std::lock_guard lock(mutex);
    for (auto& entry : requests)
      if (entry.second.window == window)
        entry.second.left = true;
  }

  Decision Input(int id, bool customDialog = false)
  {
    std::lock_guard lock(mutex);
    auto it = requests.find(id);
    if (it == requests.end())
      return {};
    auto& request = it->second;
    // A progress dialog must not consume a pending search keyboard.
    if (customDialog && !request.settings)
      return {};
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        Clock::now() - request.started);
    const Decision result{true, request.left, elapsed.count()};
    if (request.left)
      request.suppressed = true;
    else
      requests.erase(it); // interactive now, including normal Back/cancel
    return result;
  }

  bool Suppressed(int id)
  {
    std::lock_guard lock(mutex);
    const auto it = requests.find(id);
    return it != requests.end() && it->second.suppressed;
  }

  std::string PendingLabel(int window, Clock::time_point now)
  {
    std::lock_guard lock(mutex);
    for (auto& entry : requests)
    {
      auto& request = entry.second;
      if (request.window == window && !request.left && !request.notified &&
          now - request.started >= std::chrono::milliseconds(1500))
      {
        request.notified = true;
        return request.label;
      }
    }
    return {};
  }

private:
  std::mutex mutex;
  std::map<std::thread::id, Click*> clicks;
  std::map<int, Request> requests;
};

inline Tracker tracker;
} // namespace PS4PluginInput
