#pragma once
#include <Recording/Engine/StartGate.hpp>
#include <Recording/Engine/Take.hpp>

#include <ossia/dataflow/graph_node.hpp>

#include <algorithm>
#include <cmath>

namespace Recording
{
//! A span of a tick of the box a take records, and what of it is recorded
struct TakeSpan
{
  const ossia::token_request& tk;
  //! Its first sample in the buffer, and how many it has
  int64_t start{};
  int64_t length{};
  //! The first span of the tick, its last
  bool first{};
  bool last{};
  //! The samples of it that are recorded: [from, until)
  int64_t from{};
  int64_t until{};

  //! The date in the box of a sample of the span
  int64_t dateAt(int64_t in_span) const noexcept
  {
    return tk.prev_date.impl
           + int64_t(double(in_span) / length * double((tk.date - tk.prev_date).impl));
  }
  //! Its musical position, in quarters
  double positionAt(int64_t in_span) const noexcept
  {
    return tk.musical_start_position
           + double(in_span) / length
                 * (tk.musical_end_position - tk.musical_start_position);
  }
};

/**
 * How a take goes through the ticks of its box, whatever it records. It starts
 * when asked: at once, on a line of the grid once the count-in is over, or on
 * its first event. It ends when asked, after its length or its bars, when its
 * box stops playing, or when the box jumps (a seek, a loop going round). It
 * keeps the tempo and the meter it started with, and says when they changed.
 *
 * A recorder says what it records of a span and what it does once the take is
 * over; nothing here allocates or locks.
 */
class TakeClock
{
  struct NothingAfter
  {
    bool operator()() const noexcept { return false; }
  };

public:
  /**
   * One tick of the recorder's node.
   * - `firstEvent(span)`: the sample of the span its first event is on, or
   *   `span.length` when it has none; only asked when `startOnFirstEvent`.
   * - `record(span)`: records the samples [from, until) of the span.
   * - `ended()`: the take is over, before it is said to be.
   * - `goesOn()`: the take ends by itself, not asked to, after what was
   *   recorded. When true, the recorder goes on alone, and says when it is over.
   */
  template <
      typename FirstEvent, typename Record, typename Ended,
      typename GoesOn = NothingAfter>
  void run(
      TakeState& take, const ossia::graph_node* clock, double ratio,
      bool startOnFirstEvent, FirstEvent&& firstEvent, Record&& record,
      Ended&& ended, GoesOn&& goesOn = {}) noexcept
  {
    int st = take.state.load(std::memory_order_acquire);
    const auto done = [&] {
      ended();
      take.state.store(TakeState::Done, std::memory_order_release);
    };

    if(take.stopRequested.exchange(false))
    {
      // Also before it was ever started: a session stopped at once ends
      if(st != TakeState::Done)
      {
        take.startRequested.store(false);
        done();
      }
      return;
    }
    if(take.startRequested.exchange(false) && st == TakeState::Idle)
    {
      m_gate.reset();
      m_leadOver = false;
      take.leadOver.store(false, std::memory_order_relaxed);
      st = TakeState::Waiting;
      take.state.store(st, std::memory_order_release);
    }
    if(st != TakeState::Waiting && st != TakeState::Recording)
      return;

    // The box does not play: nothing of it to record
    if(!clock || clock->requested_tokens.empty())
    {
      // Its box stopped (its end, a trigger): the take ends where it was
      if(st == TakeState::Recording && ++m_idleTicks >= 2 && !goesOn())
        done();
      return;
    }
    m_idleTicks = 0;

    const auto& tokens = clock->requested_tokens;
    for(const auto& tk : tokens)
    {
      // Only forward time is recorded
      if(tk.date.impl <= tk.prev_date.impl)
        continue;
      // A seek, or the box going back round: the take ends where it was
      if(st == TakeState::Recording
         && std::abs(tk.prev_date.impl - take.endDate.load(std::memory_order_relaxed))
                > seek_tolerance)
      {
        if(!goesOn())
          done();
        return;
      }
      TakeSpan span{
          .tk = tk,
          .start = tk.physical_start(ratio),
          .length = tk.physical_write_duration(ratio),
          .first = &tk == &tokens.front(),
          .last = &tk == &tokens.back()};
      if(span.length <= 0)
        continue;

      if(st == TakeState::Waiting)
      {
        if(!start(take, span, ratio, startOnFirstEvent, firstEvent))
          continue;
        st = TakeState::Recording;
        take.state.store(st, std::memory_order_release);
      }

      span.until = span.length;
      bool ends = false;
      int64_t end_date = 0;
      const int64_t length = take.length.load(std::memory_order_relaxed);
      const int64_t start_date = take.startDate.load(std::memory_order_relaxed);
      if(m_endPosition >= 0.)
      {
        if(tk.musical_end_position >= m_endPosition)
        {
          const int64_t end_in_span = tk.musical_end_position == m_endPosition
                                          ? span.length
                                          : tk.physical_position(m_endPosition, ratio);
          span.until = end_in_span;
          end_date = span.dateAt(end_in_span);
          ends = true;
        }
      }
      else if(length > 0 && tk.date.impl >= start_date + length)
      {
        span.until = sample_in_tick(tk, start_date + length, ratio) - span.start;
        end_date = start_date + length;
        ends = true;
      }
      span.until = std::clamp<int64_t>(span.until, span.from, span.length);

      record(span);

      if(ends)
      {
        take.endDate.store(end_date, std::memory_order_relaxed);
        if(!goesOn())
          done();
        return;
      }
      // The tempo is how fast the box goes through its music, its speed
      // included: a take has the one it started at
      if(std::abs(tk.tempo - take.tempo.load(std::memory_order_relaxed)) > 1e-6)
        take.tempoChanged.store(true, std::memory_order_relaxed);
      if(tk.signature.upper != take.meterNumerator.load(std::memory_order_relaxed)
         || tk.signature.lower != take.meterDenominator.load(std::memory_order_relaxed))
        take.meterChanged.store(true, std::memory_order_relaxed);
      take.endDate.store(tk.date.impl, std::memory_order_relaxed);
    }
  }

private:
  //! Starts the take in the span if it starts there: sets its `from`
  template <typename FirstEvent>
  bool start(
      TakeState& take, TakeSpan& span, double ratio, bool startOnFirstEvent,
      FirstEvent& firstEvent) noexcept
  {
    const auto& tk = span.tk;
    if(startOnFirstEvent)
    {
      // Counted in: the first event from the bar line after the count-in's
      // bars, not one played over the clicks
      if(const double lead = take.leadBars.load(std::memory_order_relaxed);
         lead > 0. && !m_leadOver)
      {
        m_gate.waitFrom(tk);
        const auto pt = tk.get_quantification_point(1.);
        if(!pt || !m_gate.accepts(pt->position, lead, tk.signature))
          return false;
        m_leadOver = true;
        take.leadOver.store(true, std::memory_order_relaxed);
        span.from = std::clamp<int64_t>(tk.physical_position(pt->position, ratio), 0, span.length);
      }
      // The first event of this span starts the take
      const int64_t first = firstEvent(span);
      if(first >= span.length)
        return false;
      span.from = std::max<int64_t>(0, first);
      take.startDate.store(span.dateAt(span.from), std::memory_order_relaxed);
      take.startPosition.store(span.positionAt(span.from), std::memory_order_relaxed);
    }
    else if(const double rate = take.startRate.load(std::memory_order_relaxed); rate > 0.)
    {
      m_gate.waitFrom(tk);
      const auto pt = tk.get_quantification_point(rate);
      if(!pt
         || !m_gate.accepts(
             pt->position, take.leadBars.load(std::memory_order_relaxed), tk.signature))
        return false;
      span.from = tk.physical_position(pt->position, ratio);
      take.startDate.store(date_at_position(tk, pt->position), std::memory_order_relaxed);
      take.startPosition.store(pt->position, std::memory_order_relaxed);
    }
    else
    {
      take.startDate.store(tk.prev_date.impl, std::memory_order_relaxed);
      take.startPosition.store(tk.musical_start_position, std::memory_order_relaxed);
    }
    take.tempo.store(tk.tempo, std::memory_order_relaxed);
    take.meterNumerator.store(tk.signature.upper, std::memory_order_relaxed);
    take.meterDenominator.store(tk.signature.lower, std::memory_order_relaxed);
    m_endPosition = -1.;
    if(const double bars = take.lengthBars.load(std::memory_order_relaxed); bars > 0.)
    {
      const auto sig = tk.signature;
      const double quarters_per_bar
          = (sig.upper > 0 && sig.lower > 0) ? 4. * sig.upper / sig.lower : 4.;
      m_endPosition
          = take.startPosition.load(std::memory_order_relaxed) + bars * quarters_per_bar;
    }
    return true;
  }

  StartGate m_gate;
  //! Counted in and waiting for the first event: the count-in is over
  bool m_leadOver{};
  //! Where the take ends musically, in quarters; < 0: not by bars
  double m_endPosition{-1.};
  //! Ticks its box did not play, while it recorded
  int m_idleTicks{};
};
}
