#pragma once
#include <Process/StepGrid/StepFields.hpp>
#include <Process/StepGrid/StepGrid.hpp>

#include <algorithm>
#include <vector>

namespace Process
{
/**
 * What changed between two versions of the patterns of a sequencer, as the undo
 * history says it: the same words for the same edits in all of them.
 */
struct SCORE_LIB_PROCESS_EXPORT StepEdits
{
  //! By what matters most: the text is that of the first there is.
  enum What : uint32_t
  {
    PatternName = 1 << 0,
    PatternLength = 1 << 1,
    PatternRate = 1 << 2,
    LaneAdded = 1 << 3,
    LaneRemoved = 1 << 4,
    LaneMoved = 1 << 5,
    LaneNote = 1 << 6,
    LaneMute = 1 << 7,
    LaneSolo = 1 << 8,
    LaneLength = 1 << 9,
    LaneRate = 1 << 10,
    LaneVelocity = 1 << 11,
    LaneRandom = 1 << 12,
    Drawn = 1 << 13,
    Erased = 1 << 14,
    Tied = 1 << 15,
    Condition = 1 << 16
  };
  uint32_t what{};
  //! A bit for each StepField
  uint32_t fields{};

  void set(What w, bool changed) noexcept { what |= changed ? uint32_t(w) : 0u; }
  void compare(const StepTrig& a, const StepTrig& b) noexcept;
  [[nodiscard]] QString text(StepsOf of = StepsOf::Notes) const;

  static QString patternAdded();
  static QString patternDuplicated();
  static QString patternRemoved();
  static QString patternsReplaced();
};

namespace detail
{
const auto& stepsOf(const auto& lane) noexcept
{
  if constexpr(requires { lane.steps; })
    return lane.steps;
  else
    return lane.pattern;
}
const auto& trigsOf(const auto& lane) noexcept
{
  if constexpr(requires { lane.trigs; })
    return lane.trigs;
  else
    return lane.params;
}

template <typename Lane>
void compareLanes(StepEdits& e, const Lane& a, const Lane& b) noexcept
{
  using enum StepEdits::What;
  e.set(LaneLength, a.length != b.length);
  e.set(LaneRate, a.division != b.division);
  e.set(LaneRandom, a.randomPerHit != b.randomPerHit);
  if constexpr(requires { a.note; })
  {
    e.set(LaneNote, a.note != b.note);
    e.set(LaneMute, a.mute != b.mute);
    e.set(LaneSolo, a.solo != b.solo);
    e.set(LaneVelocity, a.velocity != b.velocity);
  }
  const auto &sa = stepsOf(a), &sb = stepsOf(b);
  using step = std::remove_cvref_t<decltype(sa[0])>;
  for(std::size_t i = 0, n = std::max(sa.size(), sb.size()); i < n; i++)
  {
    const auto from = i < sa.size() ? sa[i] : step{};
    const auto to = i < sb.size() ? sb[i] : step{};
    if(from != to)
      e.set(from == step{} ? Drawn : to == step{} ? Erased : Tied, true);
  }
  const auto &ta = trigsOf(a), &tb = trigsOf(b);
  using trig = std::remove_cvref_t<decltype(ta[0])>;
  static const trig none;
  for(std::size_t i = 0, n = std::max(ta.size(), tb.size()); i < n; i++)
  {
    const trig& from = i < ta.size() ? ta[i] : none;
    const trig& to = i < tb.size() ? tb[i] : none;
    e.compare(from, to);
    if constexpr(requires { from.pitch; })
    {
      e.fields |= uint32_t(from.pitch != to.pitch) << 8;
      e.fields |= uint32_t(from.pitchRandom != to.pitchRandom) << 9;
    }
  }
}

template <typename Pattern>
void comparePatterns(StepEdits& e, const Pattern& a, const Pattern& b)
{
  using enum StepEdits::What;
  e.set(PatternName, a.name != b.name);
  e.set(PatternLength, a.length != b.length);
  e.set(PatternRate, a.division != b.division);
  using lane = std::remove_cvref_t<decltype(a.lanes[0])>;
  if constexpr(requires(lane l) { l.lane; })
  {
    // By id: one that is not there has all its steps off
    static const lane none;
    for(auto& l : b.lanes)
      if(const auto before = a.find(l.lane); !before || *before != l)
        compareLanes(e, before ? *before : none, l);
    for(auto& l : a.lanes)
      if(!b.find(l.lane))
        compareLanes(e, l, none);
  }
  else if(a.lanes.size() != b.lanes.size())
  {
    e.set(a.lanes.size() < b.lanes.size() ? LaneAdded : LaneRemoved, true);
  }
  else if(a.lanes != b.lanes)
  {
    if(std::ranges::is_permutation(a.lanes, b.lanes))
      e.set(LaneMoved, true);
    else
      for(std::size_t i = 0; i < a.lanes.size(); i++)
        compareLanes(e, a.lanes[i], b.lanes[i]);
  }
}
}

template <typename Pattern>
QString stepEditsText(
    const std::vector<Pattern>& before, const std::vector<Pattern>& after,
    StepsOf of = StepsOf::Notes)
{
  if(before.size() == after.size())
  {
    StepEdits e;
    for(std::size_t i = 0; i < before.size(); i++)
      if(before[i] != after[i])
        detail::comparePatterns(e, before[i], after[i]);
    return e.text(of);
  }
  if(after.size() + 1 == before.size())
    return StepEdits::patternRemoved();
  if(after.size() != before.size() + 1)
    return StepEdits::patternsReplaced();
  const auto at = std::ranges::mismatch(before, after).in2 - after.begin();
  if(at == 0)
    return StepEdits::patternAdded();
  Pattern copy = after[at];
  copy.name = after[at - 1].name;
  copy.id = after[at - 1].id;
  return copy == after[at - 1] ? StepEdits::patternDuplicated()
                               : StepEdits::patternAdded();
}
}
