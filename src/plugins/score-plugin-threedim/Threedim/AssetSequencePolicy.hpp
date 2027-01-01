#pragma once
#include <ossia/detail/flat_map.hpp>
#include <ossia/detail/small_vector.hpp>
#include <ossia/math/safe_math.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <utility>

namespace Threedim
{
struct sequence_settings
{
  // Frames in the sequence.
  int count{};
  // Their numbers, growing: the time each has, counted in frames. A number
  // that is missing is the time of the frame before it, which stays. Empty
  // when none is missing.
  std::span<const int64_t> numbers;
  bool loop{};
  // Frames kept ready after the one playback is at, in the direction it goes.
  int ahead{};
  // Most frames parsed at once.
  int parallel{1};
  // Most bytes of parsed frames kept; 0 for no limit. The frame on screen and
  // the next one are kept whatever they weigh.
  uint64_t budget{};
};

// Which frames of a sequence to parse, keep and show: the decisions of Asset
// Sequence, without the files. `T` is a parsed frame.
//
// Playback is followed tick by tick: its direction, and how many frames it
// moves while one frame is parsed. From these:
//  - The frame shown is the parsed frame nearest behind playback, in the
//    direction it goes: the one of this time when it is ready, the latest one
//    that is ready otherwise. A parsed frame is never dropped while nothing
//    nearer can be shown.
//  - Frames are requested in the window after playback, nearest first,
//    leaving out the ones playback will have passed before they are parsed.
//    When the whole window is out of reach, the furthest frame of it is
//    requested: it is shown late, but shown.
//  - No more than `parallel` frames are parsed at once, and none is started
//    that would take the frames kept over `budget`: one at a time until the
//    first one tells what a frame weighs. The frame playback is at has room
//    made for it, the frames furthest ahead are dropped.
template <typename T>
class sequence_schedule
{
public:
  using requests = ossia::small_vector<int, 8>;

  // Another sequence: nothing is known, kept or awaited.
  void reset()
  {
    m_cache.clear();
    m_pending.clear();
    m_bytes = 0;
    m_frame_bytes = 0;
    m_shown = -1;
    m_ticked = false;
    m_direction = 1;
    m_turn = 0;
    m_late = 0.;
    m_has_late = false;
  }

  // The frame at `position`, a number of frames from the first one that
  // grows with time without bounds. The missing ones count.
  static int frame_at(double position, const sequence_settings& s) noexcept
  {
    return s.count > 0 ? frame_of(slot_at(position, s), s) : -1;
  }

  // One tick of playback at `position`. Returns the frames to parse now,
  // which are awaited from here on; shown() is the frame to have on screen.
  requests tick(double position, const sequence_settings& s)
  {
    requests out;
    if(s.count <= 0)
      return out;

    bool moving = false;
    if(m_ticked && position != m_position)
    {
      moving = true;
      // The direction turns when playback went the other way twice in a
      // row: one tick the other way is a seek.
      const int way = position < m_position ? -1 : 1;
      if(way == m_direction)
        m_turn = 0;
      else if(++m_turn >= 2)
      {
        m_direction = way;
        m_turn = 0;
      }
    }
    m_ticked = true;
    m_position = position;

    const int64_t slot = slot_at(position, s);
    const int frame = frame_of(slot, s);
    const int ahead = std::clamp(s.ahead, 0, s.count - 1);

    // How many frames after `frame` k is, in playback order. Without loop,
    // negative for a frame playback has passed.
    const auto distance = [&](int k) {
      int d = (k - frame) * m_direction;
      if(s.loop)
        d = ((d % s.count) + s.count) % s.count;
      return d;
    };
    // How many frames behind playback k is; -1 for a frame that is ahead.
    const auto lag = [&](int k) {
      const int d = distance(k);
      if(d == 0)
        return 0;
      if(s.loop)
        return d <= ahead ? -1 : s.count - d;
      return d > 0 ? -1 : -d;
    };

    // What to show: the frame on screen stays unless one is nearer behind
    // playback. A frame on screen that is not behind playback (after a
    // seek) gives way to any that is.
    {
      constexpr int never = std::numeric_limits<int>::max();
      int best = -1, best_lag = never;
      if(auto it = m_cache.find(m_shown); it != m_cache.end() && it->second.ok)
      {
        best = m_shown;
        const int l = lag(m_shown);
        best_lag = l < 0 ? never - 1 : l;
      }
      for(const auto& [k, e] : m_cache)
      {
        if(!e.ok)
          continue;
        const int l = lag(k);
        if(l >= 0 && l < best_lag)
        {
          best = k;
          best_lag = l;
        }
      }
      m_shown = best;
    }

    // What is kept: the frame on screen and the window.
    for(auto it = m_cache.begin(); it != m_cache.end();)
    {
      const int d = distance(it->first);
      if(it->first != m_shown && (d < 0 || d > ahead))
      {
        m_bytes -= it->second.bytes;
        it = m_cache.erase(it);
      }
      else
      {
        ++it;
      }
    }

    // How long, in frames of time, until the last moment of the frame at
    // distance d: the frames missing after it are its time too.
    const auto reach = [&](int d) {
      int k = frame + d * m_direction;
      if(s.loop)
        k = ((k % s.count) + s.count) % s.count;
      const int64_t until
          = m_direction > 0
                ? (k + 1 < s.count ? number(k + 1, s) - number(0, s) : length(s)) - 1 - slot
                : slot - (number(k, s) - number(0, s));
      return double(until < 0 ? until + length(s) : until);
    };
    // While playback stands still every frame is in reach.
    const double late = moving ? m_late : 0.;
    int free = std::max(s.parallel, 1) - int(m_pending.size());

    // The frame playback is at is not there and is about to be asked, as after
    // a small step back: it goes before all that is ahead.
    const bool missing = free > 0 && !kept(frame) && !awaited(frame) && reach(0) >= late;
    const uint64_t room = missing ? (m_pending.size() + 1) * m_frame_bytes : 0;

    // Over the budget, the frames furthest ahead go first; the nearest one
    // stays, or playback would have nothing to go to.
    bool has_next = false;
    for(;;)
    {
      int others = 0, farthest = -1, far_distance = -1;
      for(const auto& [k, e] : m_cache)
      {
        if(k == m_shown || !e.ok)
          continue;
        others++;
        const int d = distance(k);
        if(d > far_distance)
        {
          far_distance = d;
          farthest = k;
        }
      }
      has_next = others > 0;
      if(s.budget == 0 || m_bytes + room <= s.budget || others <= (missing ? 0 : 1))
        break;
      auto it = m_cache.find(farthest);
      m_bytes -= it->second.bytes;
      m_cache.erase(it);
    }

    // What to parse.
    const auto fits = [&] {
      if(s.budget == 0)
        return true;
      if(m_frame_bytes == 0)
        return m_pending.empty();
      if(m_bytes + (m_pending.size() + 1) * m_frame_bytes <= s.budget)
        return true;
      // Whatever the frames weigh, playback goes on: one frame is parsed
      // when there is none to show next.
      return m_pending.empty() && !has_next;
    };
    const auto request = [&](int d) {
      int k = frame + d * m_direction;
      if(s.loop)
        k = ((k % s.count) + s.count) % s.count;
      if(m_cache.find(k) != m_cache.end() || m_pending.find(k) != m_pending.end())
        return;
      if(free <= 0 || !fits())
        return;
      m_pending.emplace(k, position);
      out.push_back(k);
      free--;
    };

    // The window ends with the sequence when it does not loop.
    int farthest = ahead;
    if(!s.loop)
      farthest = std::min(ahead, m_direction > 0 ? s.count - 1 - frame : frame);
    m_window = std::max(double(ahead), reach(farthest));
    if(reach(farthest) >= late)
    {
      for(int d = 0; d <= farthest; d++)
        if(reach(d) >= late)
          request(d);
    }
    else
    {
      request(farthest);
    }
    return out;
  }

  // The parse of `frame` ended: `value` weighs `bytes`; `ok` is false for a
  // frame that could not be read, which is remembered so that it is not
  // asked again at every tick.
  void finished(int frame, T value, uint64_t bytes, bool ok)
  {
    if(auto it = m_pending.find(frame); it != m_pending.end())
    {
      // How far playback went meanwhile. Beyond the window the number says
      // nothing more, and a seek must not weigh on what follows it.
      const double late
          = std::min(std::abs(m_position - it->second), m_window + 1.);
      m_late = m_has_late ? 0.5 * (m_late + late) : late;
      m_has_late = true;
      m_pending.erase(it);
    }
    if(!ok)
      bytes = 0;
    else
      m_frame_bytes = m_frame_bytes ? (m_frame_bytes + bytes) / 2 : bytes;

    auto it = m_cache.find(frame);
    if(it == m_cache.end())
      it = m_cache.emplace(frame, entry{}).first;
    else
      m_bytes -= it->second.bytes;
    it->second = entry{std::move(value), bytes, ok};
    m_bytes += bytes;
  }

  // The frame to have on screen, -1 for none.
  int shown() const noexcept { return m_shown; }

  // The parsed frame, null when it is not kept or could not be read.
  const T* value(int frame) const noexcept
  {
    auto it = m_cache.find(frame);
    return it != m_cache.end() && it->second.ok ? &it->second.value : nullptr;
  }

  bool kept(int frame) const noexcept { return m_cache.find(frame) != m_cache.end(); }
  bool awaited(int frame) const noexcept
  {
    return m_pending.find(frame) != m_pending.end();
  }
  std::size_t awaited() const noexcept { return m_pending.size(); }
  std::size_t kept() const noexcept { return m_cache.size(); }
  uint64_t bytes() const noexcept { return m_bytes; }
  int direction() const noexcept { return m_direction; }

private:
  static int64_t number(int frame, const sequence_settings& s) noexcept
  {
    return s.numbers.empty() ? frame : s.numbers[frame];
  }

  // Frames of time in the sequence, the missing ones included.
  static int64_t length(const sequence_settings& s) noexcept
  {
    return number(s.count - 1, s) - number(0, s) + 1;
  }

  // The frame of time at `position`, from the first one.
  static int64_t slot_at(double position, const sequence_settings& s) noexcept
  {
    const double size = double(length(s));
    const double at = ossia::safe_isfinite(position) ? std::floor(position) : 0.;
    if(s.loop)
    {
      const double m = std::fmod(at, size);
      return int64_t(m < 0. ? m + size : m) % length(s);
    }
    return int64_t(std::clamp(at, 0., size - 1.));
  }

  // The frame shown then: the last one whose time has come.
  static int frame_of(int64_t slot, const sequence_settings& s) noexcept
  {
    if(s.numbers.empty())
      return int(slot);
    const auto after = std::upper_bound(
        s.numbers.begin(), s.numbers.end(), s.numbers.front() + slot);
    return int(after - s.numbers.begin()) - 1;
  }

  struct entry
  {
    T value{};
    uint64_t bytes{};
    bool ok{};
  };

  ossia::flat_map<int, entry> m_cache;
  // The frames being parsed, with where playback was when each was asked.
  ossia::flat_map<int, double> m_pending;
  uint64_t m_bytes{};
  // What a parsed frame weighs, from the ones seen.
  uint64_t m_frame_bytes{};
  int m_shown{-1};

  bool m_ticked{};
  double m_position{};
  int m_direction{1};
  int m_turn{};
  // How far the frames kept go, in frames of time.
  double m_window{};
  // Frames playback moves while one frame is parsed.
  double m_late{};
  bool m_has_late{};
};
}
