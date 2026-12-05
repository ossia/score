#pragma once

#include <ossia/network/value/value.hpp>

#include <halp/audio.hpp>
#include <halp/controls.hpp>
#include <halp/meta.hpp>
#include <halp/sample_accurate_controls.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <vector>

namespace avnd_tools
{
/**
 * Measures how often messages arrive on its input.
 *
 * Arrival times are counted in samples since the object started: a message
 * lands at the start of its tick plus its frame in the buffer, so two messages
 * that a cable delivers within one buffer still get their own times.
 *
 * Every arrival inside the window is kept. The rate is the number of intervals
 * over the time they span, which is exact for a regular stream instead of
 * being rounded to a whole count per window.
 */
struct MessageRate
{
  enum class rate_unit
  {
    per_second,
    per_minute,
    per_hour
  };

  halp_meta(name, "Message rate")
  halp_meta(c_name, "avnd_message_rate")
  halp_meta(author, "ossia team")
  halp_meta(category, "Monitoring/Control")
  halp_meta(
      description,
      "Measure the rate at which messages arrive, with the interval between "
      "them and its jitter")
  halp_meta(uuid, "e96ff8f6-4d86-495b-8378-59571eeafa5c")

  struct input_port : halp::accurate_span<halp::val_port<"Input", ossia::value>>
  {
    halp_meta(
        description,
        "Any message. Only its arrival time is used. Messages coming from a "
        "cable keep their position in the buffer; messages from a device "
        "address all arrive at the start of the buffer, so their jitter "
        "cannot be finer than the buffer size, but their rate stays exact "
        "over the window.")
    // Bound to an address, receive the messages it gets rather than its
    // value at every tick.
    static constexpr bool event = true;
  };

  struct
  {
    input_port input;

    struct : halp::spinbox_f32<"Window", halp::range{0.01, 60., 1.}>
    {
      halp_meta(unit, "s")
      halp_meta(
          description,
          "Measurement window in seconds. Longer windows give a steadier "
          "reading and react more slowly.")
    } window;

    struct : halp::combobox_t<"Unit", rate_unit>
    {
      halp_meta(description, "Unit of the Rate output.")
      struct range
      {
        std::string_view values[3]{"Per second (Hz)", "Per minute", "Per hour"};
        rate_unit init{rate_unit::per_second};
      };
    } unit;

    struct : halp::impulse_button<"Reset">
    {
      halp_meta(description, "Forget every message received so far.")
    } reset;
  } inputs;

  struct
  {
    struct : halp::val_port<"Rate", double>
    {
      halp_meta(
          description,
          "Messages over the window, per second, minute or hour as chosen in "
          "Unit. Falls towards zero once messages are later than the measured "
          "interval.")
    } rate;

    struct : halp::val_port<"Interval", double>
    {
      halp_meta(
          description,
          "Average time between messages over the window, in milliseconds.")
    } interval;

    struct : halp::val_port<"Jitter", double>
    {
      halp_meta(
          description,
          "Standard deviation of the intervals in the window, in milliseconds.")
    } jitter;

    struct : halp::val_port<"Count", int>
    {
      halp_meta(description, "Messages received in the window.")
    } count;
  } outputs;

  halp::setup setup;
  void prepare(halp::setup s)
  {
    setup = s;
    m_times.reserve(4096);
    clear();
  }

  using tick = halp::tick;
  void operator()(halp::tick tk)
  {
    if(setup.rate <= 0. || tk.frames <= 0)
      return;

    if(inputs.reset.value)
    {
      inputs.reset.value.reset();
      clear();
    }

    for(const auto& tv : inputs.input.values)
      push(m_now + std::clamp(tv.frame, 0, tk.frames - 1));

    m_now += tk.frames;

    const auto window = std::max<int64_t>(1, std::llround(inputs.window * setup.rate));
    evict(m_now - window);

    publish();
  }

private:
  void clear() noexcept
  {
    m_times.clear();
    m_head = 0;
    m_sum_sq = 0;
    m_distinct = 0;
    m_now = 0;
  }

  std::size_t size() const noexcept { return m_times.size() - m_head; }

  void push(int64_t t)
  {
    if(size() > 0)
    {
      const int64_t iv = t - m_times.back();
      m_sum_sq += iv * iv;
      if(iv != 0)
        ++m_distinct;
    }
    else
    {
      m_distinct = 1;
    }
    m_times.push_back(t);
  }

  void evict(int64_t cut) noexcept
  {
    while(size() > 0 && m_times[m_head] < cut)
    {
      if(size() > 1)
      {
        const int64_t iv = m_times[m_head + 1] - m_times[m_head];
        m_sum_sq -= iv * iv;
        if(iv != 0)
          --m_distinct;
      }
      else
      {
        m_distinct = 0;
      }
      ++m_head;
    }

    // Keeps the storage bounded by twice what the window holds, without
    // moving it on every tick.
    if(m_head > 0 && m_head >= size())
    {
      m_times.erase(m_times.begin(), m_times.begin() + m_head);
      m_head = 0;
    }
  }

  void publish() noexcept
  {
    const auto n = size();
    outputs.count.value = int(n);

    const int64_t first = n > 0 ? m_times[m_head] : 0;
    const int64_t last = n > 0 ? m_times.back() : 0;

    // Messages that share the oldest time came in during the buffer before it
    // and are stamped at its start: none of them closes an interval inside
    // the span. With one message per frame this is n - 1.
    std::size_t tied = 0;
    while(tied < n && m_times[m_head + tied] == first)
      ++tied;
    const auto intervals = double(n - tied);

    if(intervals < 1.)
    {
      outputs.rate.value = 0.;
      outputs.interval.value = 0.;
      outputs.jitter.value = 0.;
      return;
    }

    const double sr = setup.rate;
    const double span = double(last - first);
    const double mean = span / intervals;

    // While messages keep coming the span is the time base. Once the next one
    // is overdue, the wait past the expected gap counts as well, so the rate
    // decays instead of holding its last reading. Messages bunched on one
    // frame are expected as often as their bunches, not as their mean.
    const double gap = m_distinct > 1 ? span / double(m_distinct - 1) : mean;
    const double overdue = double(m_now - first) - std::max(mean, gap);
    const double base = std::max(span, overdue);
    outputs.rate.value = unit_scale() * intervals * sr / base;
    outputs.interval.value = 1000. * base / intervals / sr;

    // Over every consecutive pair, ties included: messages bunched at the start
    // of a buffer show up here. The window holds at most a minute at 192 kHz,
    // so the integer sum of squares is exact.
    const double pairs = double(n - 1);
    const double pair_mean = span / pairs;
    const double var = std::max(0., double(m_sum_sq) / pairs - pair_mean * pair_mean);
    outputs.jitter.value = 1000. * std::sqrt(var) / sr;
  }

  double unit_scale() const noexcept
  {
    switch(inputs.unit.value)
    {
      case rate_unit::per_minute:
        return 60.;
      case rate_unit::per_hour:
        return 3600.;
      default:
        return 1.;
    }
  }

  std::vector<int64_t> m_times;
  std::size_t m_head{};
  int64_t m_sum_sq{};
  // Different arrival times in the window.
  std::size_t m_distinct{};
  int64_t m_now{};
};
}
