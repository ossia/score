#pragma once
#include <Process/StepGrid/StepGrid.hpp>

#include <score_lib_process_export.h>

#include <QPointF>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace Process
{
/**
 * Where the editors of the step sequencers draw the steps of the lanes, each
 * with its own length and rate, and what these play.
 */

//! What a lane goes through before it starts again.
struct StepLoop
{
  int length{};
  int division{};

  //! In quarters
  double unit() const noexcept { return 4. / std::max(1, division); }
  double duration() const noexcept { return length * unit(); }
  //! How many steps start within `span` quarters
  int stepsIn(double span) const noexcept
  {
    return int(std::ceil(span / unit() - 1e-6));
  }
};

//! Below this width a step is hard to aim at: the lanes stop lining up in time.
inline constexpr double min_aligned_step = 6.;

//! Whether the steps of all the lanes are at least `minStep` wide when `span`
//! quarters, the longest of them, take `width`. Otherwise each lane spreads its
//! own loop over all of it.
SCORE_LIB_PROCESS_EXPORT
bool linesUp(
    std::span<const StepLoop> lanes, double span, double width, double minStep) noexcept;

//! Among the steps drawn for a lane, the one that plays when it played this many
//! before: on repeats, the one the time falls on. A span of 0: there are none.
SCORE_LIB_PROCESS_EXPORT
int playedCell(int64_t played, StepLoop lane, double span) noexcept;

//! What is between two positions of the mouse, the last one included: a fast
//! gesture goes over steps without a move on them.
void alongDrag(QPointF from, QPointF to, auto&& visit)
{
  const QPointF d = to - from;
  const int n = std::max(1, int(std::ceil(std::max(std::abs(d.x()), std::abs(d.y())))));
  for(int i = 1; i < n; i++)
    visit(from + d * (double(i) / n));
  visit(to);
}

//! The bars drawn by a move of the mouse, from left to right or back: the one it
//! is on now has its value, those it went over have the one of the line at their
//! middle, and the one it left keeps its own. barAt: < 0 for none
void alongBars(QPointF from, QPointF to, auto&& barAt, auto&& draw)
{
  int bar = barAt(from);
  QPointF first = from, last = from;
  bool left = true;
  alongDrag(from, to, [&](QPointF on) {
    if(const int next = barAt(on); next != bar)
    {
      if(!std::exchange(left, false) && bar >= 0)
        draw(bar, (first + last) / 2.);
      bar = next;
      first = on;
    }
    last = on;
  });
  if(bar >= 0)
    draw(bar, to);
}

/**
 * What is left between two steps of this width: a pixel of the screen at least,
 * whatever the view is scaled by, so that steps next to each other are not taken
 * for a long one. Nothing when there is no room for both.
 */
inline double stepGap(double width, double scale) noexcept
{
  const double pixel = scale > 0. ? 1. / scale : 1.;
  return width >= 2. * std::max(1., pixel) ? std::max(1., pixel)
         : width >= 2. * pixel             ? pixel
                                           : 0.;
}

//! What a step plays of its cell, moved by `offset`: it stays in the cell, and is
//! seen however late it is.
inline std::pair<double, double>
noteSpan(double left, double right, double offset, double width, double scale) noexcept
{
  const double pixel = std::min(right - left, scale > 0. ? 1. / scale : 1.);
  const double end = std::min(right, std::max(left + offset + width, left + pixel));
  return {std::max(left, std::min(left + offset, end - pixel)), end};
}

/**
 * The right edge of a block of steps, dragged: over the steps after it, which it
 * then holds, or back. A block that it reaches becomes the end of it. State is
 * what the sequencer has for its steps, with the values of StepState.
 */
template <typename State>
struct BlockEndDrag
{
  //! What the loop of the lane had when the drag started
  std::vector<State> before;
  int lane{-1};
  //! The last step of the block, and the cell where it was taken: a lane that
  //! repeats has several for a step.
  int step{-1};
  int cell{-1};
  //! Until then it is a click on the step.
  bool moved{};

  static constexpr State off{int(StepState::Off)};
  static constexpr State tie{int(StepState::Tie)};

  //! How much of a cell of this width takes the edge, from its right. None when
  //! the step would be hard to click.
  static double grip(double width) noexcept
  {
    return width < min_aligned_step ? 0. : std::clamp(width * 0.3, 2., 6.);
  }
  static bool isEnd(std::span<const State> steps, int step) noexcept
  {
    const int n = int(steps.size());
    return step >= 0 && step < n && steps[step] != off
           && (step + 1 == n || steps[step + 1] != tie);
  }

  explicit operator bool() const noexcept { return lane >= 0; }

  //! The steps of the loop when the edge is after this cell, nothing if it did
  //! not move yet.
  std::optional<std::vector<State>> to(int cell)
  {
    moved |= cell != this->cell;
    if(!moved)
      return std::nullopt;
    int first = step;
    while(first > 0 && before[first] == tie)
      first--;
    const int last = std::clamp(step + cell - this->cell, first, int(before.size()) - 1);
    auto steps = before;
    for(int i = step + 1; i <= last; i++)
      steps[i] = tie;
    for(int i = last + 1; i <= step; i++)
      steps[i] = off;
    return steps;
  }
};

/**
 * The height of a step of a lane, dragged up or down, and of others with it.
 */
class StepHeightDrag
{
public:
  struct Step
  {
    int step{};
    float height{};
  };

  //! What a press on a step is for, once the mouse went this far from it.
  enum class Way : uint8_t
  {
    Unknown,
    Vertical,
    Sideways
  };
  static Way way(QPointF by) noexcept
  {
    if(by.manhattanLength() <= 4.)
      return Way::Unknown;
    return std::abs(by.y()) > std::abs(by.x()) ? Way::Vertical : Way::Sideways;
  }

  //! A press on a step of a lane which has \p length. \p head: the step which
  //! has the height of another one, or less than 0. With the step pressed go all
  //! those of the lane, or those selected when it is among them.
  void start(int pressed, int length, bool all, auto&& selected, auto&& head, auto&& height)
  {
    m_steps.clear();
    const int block = head(pressed);
    if(block < 0)
      return;
    m_start = height(block);
    const bool some = selected(pressed);
    for(int i = 0; i < length; i++)
      if(const int s = head(i); s >= 0)
        if(all || (some ? selected(i) : s == block))
          if(m_steps.empty() || m_steps.back().step != s)
            m_steps.push_back({s, height(s)});
  }
  void stop() noexcept { m_steps.clear(); }
  explicit operator bool() const noexcept { return !m_steps.empty(); }

  [[nodiscard]] bool contains(int step) const noexcept
  {
    return std::ranges::find(m_steps, step, &Step::step) != m_steps.end();
  }

  //! f(step, height) for each. The others move along, until they reach an end.
  void move(double up, double cellHeight, auto&& f) const
  {
    // As far as the cell is high, but for small ones
    const double travel = std::max(cellHeight, 60.);
    const float to = std::clamp(float(m_start + up / travel), 0.f, 1.f);
    for(const auto& s : m_steps)
      f(s.step, std::clamp(s.height + (to - m_start), 0.f, 1.f));
  }

private:
  std::vector<Step> m_steps;
  float m_start{};
};

//! The beats and the bars of the steps of a lane: none when a beat is not a
//! whole number of steps.
struct StepBeats
{
  int perBeat{};
  int perBar{};

  static StepBeats of(int division, int upper = 4, int lower = 4) noexcept
  {
    const int beat = lower > 0 && division % lower == 0 ? division / lower : 0;
    return {beat, beat * upper};
  }
  bool startsBeat(int step) const noexcept { return perBeat > 0 && step % perBeat == 0; }
  bool startsBar(int step) const noexcept { return perBar > 0 && step % perBar == 0; }
  int beat(int step) const noexcept { return perBar > 0 ? (step % perBar) / perBeat : 0; }
  //! Beats alternate between two tones, or bars when a step lasts a beat.
  int shade(int step) const noexcept
  {
    return perBeat > 1 ? beat(step) % 2 : perBar > 0 ? (step / perBar) % 2 : 0;
  }
};

//! Calls f(start, end) for what each hit of a step lasts, over [from; to]: a
//! gate shortens each of them without moving any, and at least `gap` is left
//! between two. False, without any call, when they are too thin to be told apart.
template <typename F>
bool eachHit(const StepTrig& t, double from, double to, double gap, F&& f)
{
  if(t.ratchet <= 1 || to - from < 2. * gap * t.ratchet)
    return false;
  const double bend = std::exp2(-2. * t.pace);
  const double gate = std::clamp(t.gate, 0.05f, 1.f);
  double start = from;
  for(int k = 1; k <= t.ratchet; k++)
  {
    const double next = from + std::pow(double(k) / t.ratchet, bend) * (to - from);
    const double length = next - start;
    f(start, start + std::max(gap, std::min(length * gate, length - gap)));
    start = next;
  }
  return true;
}
}
