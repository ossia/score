#include "Rows.hpp"

#include <Clips/Track/TrackClip.hpp>

#include <ossia/detail/algorithms.hpp>

#include <algorithm>
#include <bit>
#include <limits>
#include <tuple>
#include <utility>

namespace Clips::Track
{
namespace
{
constexpr int32_t none = std::numeric_limits<int32_t>::min();

//! Whether `b` is what comes after `a` in a clip that was cut inside of a fade
bool goesOn(const RowItem& a, const RowItem& b) noexcept
{
  constexpr auto zero = TimeVal::zero();
  return a.end == b.start && a.layer == b.layer
         && ((a.fadeInAfter > zero && a.fadeInAfter == b.fadeIn + b.fadeInAfter
              && b.fadeInBefore == a.fadeInBefore + a.fadeIn)
             || (a.fadeOutAfter > zero && a.fadeOutAfter == b.fadeOut + b.fadeOutAfter
                 && b.fadeOutBefore == a.fadeOutBefore + a.fadeOut));
}
}

RowItem rowItem(const Placement& p, int32_t id, const TrackClip* clip) noexcept
{
  return {
      .clip = clip,
      .start = p.start,
      // A cue has a place too.
      .end = std::max(p.end(), TimeVal{p.start.impl + 1}),
      .fadeIn = p.settings.fadeIn,
      .fadeOut = p.settings.fadeOut,
      .fadeInBefore = p.settings.fadeInBefore,
      .fadeInAfter = p.settings.fadeInAfter,
      .fadeOutBefore = p.settings.fadeOutBefore,
      .fadeOutAfter = p.settings.fadeOutAfter,
      .id = id,
      .layer = p.layer};
}

bool isBelow(const RowItem& lhs, const RowItem& rhs) noexcept
{
  return std::pair{lhs.layer, lhs.id} < std::pair{rhs.layer, rhs.id};
}

bool overlap(const RowItem& lhs, const RowItem& rhs) noexcept
{
  return lhs.start < rhs.end && rhs.start < lhs.end;
}

void RowLayout::clear(int32_t value)
{
  m_leaves = int32_t(std::bit_ceil(m_dates.size()));
  m_tree.assign(std::size_t(m_leaves) * 2, Cell{value, value});
}

void RowLayout::raise(int32_t from, int32_t to, int32_t value)
{
  const auto cover = [&](int32_t node) {
    m_tree[node].highest = std::max(m_tree[node].highest, value);
    m_tree[node].whole = std::max(m_tree[node].whole, value);
  };
  const int32_t first = from + m_leaves, last = to + m_leaves - 1;
  for(int32_t l = first, r = last + 1; l < r; l >>= 1, r >>= 1)
  {
    if(l & 1)
      cover(l++);
    if(r & 1)
      cover(--r);
  }
  for(int32_t node : {first >> 1, last >> 1})
    for(; node > 0; node >>= 1)
      m_tree[node].highest = std::max(m_tree[node].highest, value);
}

int32_t RowLayout::highest(int32_t from, int32_t to) const
{
  int32_t res = none;
  if(from >= to)
    return res;
  const int32_t first = from + m_leaves, last = to + m_leaves - 1;
  for(int32_t l = first, r = last + 1; l < r; l >>= 1, r >>= 1)
  {
    if(l & 1)
      res = std::max(res, m_tree[l++].highest);
    if(r & 1)
      res = std::max(res, m_tree[--r].highest);
  }
  for(int32_t node : {first >> 1, last >> 1})
    for(; node > 0; node >>= 1)
      res = std::max(res, m_tree[node].whole);
  return res;
}

void RowLayout::findCrossfades(std::vector<RowItem>& items)
{
  m_byFade.clear();
  for(std::size_t i = 0; i < items.size(); i++)
    if(items[i].fadeOut > TimeVal::zero())
      m_byFade.push_back(int32_t(i));
  if(m_byFade.empty())
    return;
  const auto fades = [&](int32_t i) { return items[i].end - items[i].fadeOut; };
  std::ranges::sort(m_byFade, {}, fades);

  // Those which are fading out, the first to end on top
  const auto endsLater
      = [&](int32_t lhs, int32_t rhs) { return items[lhs].end > items[rhs].end; };
  m_fading.clear();
  auto next = m_byFade.begin();
  for(const int32_t i : m_byStart)
  {
    auto& b = items[i];
    for(; next != m_byFade.end() && fades(*next) <= b.start; ++next)
    {
      m_fading.push_back(*next);
      std::ranges::push_heap(m_fading, endsLater);
    }
    const auto pop = [&] {
      std::ranges::pop_heap(m_fading, endsLater);
      m_fading.pop_back();
    };
    while(!m_fading.empty() && items[m_fading.front()].end <= b.start)
      pop();
    if(m_fading.empty())
      continue;
    auto& a = items[m_fading.front()];
    if(a.start < b.start && a.end < b.end && a.end - b.start <= b.fadeIn)
    {
      a.next = i;
      b.previous = m_fading.front();
      pop();
    }
  }
}

void RowLayout::findClusters(std::vector<RowItem>& items)
{
  auto first = m_byStart.begin();
  int32_t cluster = 0;
  while(first != m_byStart.end())
  {
    auto last = first;
    TimeVal end = items[*first].end;
    int32_t top = 0;
    for(; last != m_byStart.end() && (last == first || items[*last].start < end); ++last)
    {
      end = std::max(end, items[*last].end);
      top = std::max(top, m_levels[*last]);
    }
    for(; first != last; ++first)
    {
      auto& item = items[*first];
      item.cluster = cluster;
      item.rows = top + 1;
      item.row = top - m_levels[*first];
    }
    cluster++;
  }
}

void RowLayout::operator()(std::vector<RowItem>& items)
{
  std::ranges::sort(items, isBelow);
  for(auto& item : items)
    item.inside = false;
  if(!findPieces(items))
    return layout(items);
  do
  {
    joinPieces(items);
    layout(m_wholes);
  } while(separate(items));
  placePieces(items);
}

bool RowLayout::findPieces(const std::vector<RowItem>& items)
{
  constexpr auto zero = TimeVal::zero();
  m_after.assign(items.size(), -1);
  m_joined.assign(items.size(), false);
  m_order.clear();
  for(std::size_t i = 0; i < items.size(); i++)
    if(items[i].fadeInBefore > zero || items[i].fadeOutBefore > zero)
      m_order.push_back(int32_t(i));
  if(m_order.empty())
    return false;
  const auto start = [&](int32_t i) { return items[i].start; };
  std::ranges::sort(m_order, {}, [&](int32_t i) { return std::pair{start(i), i}; });

  bool any = false;
  for(std::size_t i = 0; i < items.size(); i++)
  {
    if(items[i].fadeInAfter <= zero && items[i].fadeOutAfter <= zero)
      continue;
    for(const int32_t j : std::ranges::equal_range(m_order, items[i].end, {}, start))
      if(!m_joined[j] && goesOn(items[i], items[j]))
      {
        m_after[i] = j;
        m_joined[j] = true;
        any = true;
        break;
      }
  }
  return any;
}

void RowLayout::joinPieces(const std::vector<RowItem>& items)
{
  const auto n = int32_t(items.size());
  m_wholeOf.assign(n, -1);
  // The lowest piece of each clip gives it its place
  m_order.resize(n);
  m_joined.assign(n, false);
  for(int32_t i = 0; i < n; i++)
  {
    m_order[i] = i;
    if(const auto j = m_after[i]; j >= 0)
      m_joined[i] = m_joined[j] = true;
  }
  for(bool changed = true; std::exchange(changed, false);)
    for(int32_t i = 0; i < n; i++)
      if(const auto j = m_after[i]; j >= 0 && m_order[i] != m_order[j])
      {
        m_order[i] = m_order[j] = std::min(m_order[i], m_order[j]);
        changed = true;
      }

  m_wholes.clear();
  m_wholes.reserve(n);
  for(int32_t i = 0; i < n; i++)
  {
    if(m_order[i] != i)
    {
      m_wholeOf[i] = m_wholeOf[m_order[i]];
      continue;
    }
    m_wholeOf[i] = int32_t(m_wholes.size());
    m_wholes.push_back(items[i]);
  }
  for(int32_t i = 0; i < n; i++)
  {
    auto& whole = m_wholes[m_wholeOf[i]];
    const auto& piece = items[i];
    if(!m_joined[i])
      continue;
    if(piece.start <= whole.start)
    {
      whole.start = piece.start;
      whole.fadeIn = piece.fadeIn + piece.fadeInAfter;
    }
    if(piece.end >= whole.end)
    {
      whole.end = piece.end;
      whole.fadeOut = piece.fadeOut + piece.fadeOutBefore;
    }
  }
}

//! What is between two pieces, from the bottom to the top, is seen between them:
//! these have a place each.
bool RowLayout::separate(const std::vector<RowItem>& items)
{
  const auto n = int32_t(items.size());
  bool any = false;
  for(int32_t i = 0; i < n; i++)
  {
    const auto j = m_after[i];
    if(j < 0)
      continue;
    const auto wrong = [&](int32_t piece) {
      const auto& a = m_wholes[m_wholeOf[piece]];
      for(int32_t k = 0; k < n; k++)
      {
        const auto& b = m_wholes[m_wholeOf[k]];
        if(a.cluster == b.cluster && a.row != b.row && overlap(items[piece], items[k])
           && (k < piece) != (b.row > a.row))
          return true;
      }
      return false;
    };
    if(wrong(i) || wrong(j))
    {
      m_after[i] = -1;
      any = true;
    }
  }
  return any;
}

void RowLayout::placePieces(std::vector<RowItem>& items)
{
  const auto n = int32_t(items.size());
  for(int32_t i = 0; i < n; i++)
    m_order[i] = i;
  std::ranges::sort(m_order, {}, [&](int32_t i) {
    return std::tuple{m_wholeOf[i], items[i].start, i};
  });
  m_sorted.clear();
  m_sorted.reserve(n);
  m_levels.assign(m_wholes.size(), 0);
  for(const int32_t i : m_order)
  {
    const auto whole = m_wholeOf[i];
    m_levels[whole]++;
    m_sorted.push_back(items[i]);
    auto& item = m_sorted.back();
    item.row = m_wholes[whole].row;
    item.rows = m_wholes[whole].rows;
    item.cluster = m_wholes[whole].cluster;
    // For now, which clip they cross with
    item.previous = m_wholes[whole].previous;
    item.next = m_wholes[whole].next;
  }
  // Where the pieces of each clip start
  int32_t first = 0;
  for(auto& count : m_levels)
    first += std::exchange(count, first);

  const auto pieces = [&](int32_t whole) {
    const auto to
        = whole + 1 < std::ssize(m_levels) ? m_levels[whole + 1] : n;
    return std::pair{m_levels[whole], to};
  };
  for(auto& item : m_sorted)
  {
    const auto start = item.start, end = item.end;
    if(const auto to = std::exchange(item.next, -1); to >= 0 && end > m_wholes[to].start)
    {
      item.next = pieces(to).first;
      item.inside = start >= m_wholes[to].start;
    }
    if(const auto from = std::exchange(item.previous, -1);
       from >= 0 && start < m_wholes[from].end)
    {
      item.previous = pieces(from).second - 1;
      item.inside |= end <= m_wholes[from].end;
    }
  }
  std::swap(items, m_sorted);
}

void RowLayout::layout(std::vector<RowItem>& items)
{
  const auto n = items.size();
  m_dates.clear();
  m_dates.reserve(2 * n);
  m_byStart.resize(n);
  m_spans.resize(n);
  m_levels.assign(n, 0);
  for(std::size_t i = 0; i < n; i++)
  {
    items[i].previous = items[i].next = -1;
    m_byStart[i] = int32_t(i);
    m_dates.push_back(items[i].start);
    m_dates.push_back(items[i].end);
  }
  if(items.empty())
    return;
  std::ranges::sort(m_byStart, {}, [&](int32_t i) {
    return std::pair{items[i].start, i};
  });
  ossia::sort(m_dates);
  m_dates.erase(std::unique(m_dates.begin(), m_dates.end()), m_dates.end());
  const auto at = [&](TimeVal t) {
    return int32_t(std::ranges::lower_bound(m_dates, t) - m_dates.begin());
  };
  for(std::size_t i = 0; i < n; i++)
    m_spans[i] = {at(items[i].start), at(items[i].end)};

  findCrossfades(items);

  // Where it only overlaps the one it crossfades with, nothing else is at the
  // level of that one: anything further is another clip.
  const auto beside = [&](int32_t i, auto level) {
    const auto [from, to] = m_spans[i];
    const int32_t p = items[i].previous, q = items[i].next;
    const int32_t left = p >= 0 ? m_spans[p].second : from;
    const int32_t right = q >= 0 ? m_spans[q].first : to;
    int32_t res = highest(left, right);
    if(p >= 0)
      if(const auto h = highest(from, left); h != level(p))
        res = std::max(res, h);
    if(q >= 0)
      if(const auto h = highest(right, to); h != level(q))
        res = std::max(res, h);
    return res;
  };

  // From the bottom: on what is below
  clear(-1);
  for(int32_t i = 0; i < int32_t(n); i++)
  {
    const auto level = [&](int32_t j) { return j < i ? m_levels[j] : none; };
    int32_t l = std::max(0, beside(i, level) + 1);
    for(const int32_t j : {items[i].previous, items[i].next})
      if(j >= 0 && j < i)
        l = std::max(l, m_levels[j]);
    m_levels[i] = l;
    raise(m_spans[i].first, m_spans[i].second, l);
  }

  // From the top: next to what it crossfades with, if there is room
  if(!m_byFade.empty())
  {
    clear(none);
    for(int32_t i = int32_t(n) - 1; i >= 0; i--)
    {
      const auto level = [&](int32_t j) { return j > i ? -m_levels[j] : none; };
      int32_t wanted = -1;
      for(const int32_t j : {items[i].previous, items[i].next})
        if(j > i)
          wanted = wanted < 0 ? m_levels[j] : std::min(wanted, m_levels[j]);
      if(wanted > m_levels[i])
        if(const auto h = beside(i, level); h == none || wanted < -h)
          m_levels[i] = wanted;
      raise(m_spans[i].first, m_spans[i].second, -m_levels[i]);
    }
  }

  for(std::size_t i = 0; i < n; i++)
    if(const auto j = items[i].next; j >= 0 && m_levels[i] != m_levels[j])
      items[i].next = items[j].previous = -1;
  findClusters(items);
}

bool restack(std::vector<RowItem>& items, std::span<const Restacked> moved, int up)
{
  struct Placed
  {
    RowItem item;
    int32_t level;
    bool moved;
  };
  const auto movedFrom = [&](const RowItem& item) {
    return ossia::find_if(moved, [&](const auto& m) { return m.id == item.id; });
  };

  std::vector<RowItem> rest, goes;
  rest.reserve(items.size() + moved.size());
  for(const auto& item : items)
    (movedFrom(item) == moved.end() ? rest : goes).push_back(item);
  RowLayout{}(rest);
  std::ranges::sort(rest, isBelow);
  std::ranges::sort(goes, isBelow);

  std::vector<Placed> placed;
  placed.reserve(items.size());
  for(const auto& item : rest)
    placed.push_back({item, item.rows - 1 - item.row, false});

  bool passes = false;
  std::vector<std::size_t> under;
  for(auto& item : goes)
  {
    const auto from = movedFrom(item);
    under.clear();
    for(std::size_t i = 0; i < placed.size(); i++)
      if(overlap(placed[i].item, item))
        under.push_back(i);
    const int count = int(under.size());

    int least = 0;
    for(int k = 0; k < count; k++)
      if(placed[under[k]].moved)
        least = k + 1;
    int place = count;
    for(int k = least; k < count; k++)
    {
      const auto& other = placed[under[k]].item;
      if(isBelow(item, other) && other.start < from->end && from->start < other.end)
      {
        place = k;
        break;
      }
    }
    const auto levelAt = [&](int k) {
      int32_t res = 0;
      for(int i = 0; i < k; i++)
        res = std::max(res, placed[under[i]].level + 1);
      return res;
    };
    const int before = place;
    if(up > 0)
    {
      const int wanted = levelAt(place) + up;
      while(place < count && levelAt(place) < wanted)
        place++;
    }
    else if(up < 0)
    {
      const int wanted = std::max(0, levelAt(place) + up);
      while(place > least && levelAt(place) > wanted)
        place--;
    }
    passes |= place != before;

    const auto level = levelAt(place);
    const RowItem* below = place > 0 ? &placed[under[place - 1]].item : nullptr;
    const RowItem* above = place < count ? &placed[under[place]].item : nullptr;
    if((below && below->layer >= item.layer) || (above && above->layer <= item.layer))
    {
      if(!above)
        item.layer = below->layer + 1;
      else if(!below)
        item.layer = above->layer - 1;
      else
      {
        item.layer = below->layer + 1;
        if(const int32_t by = item.layer + 1 - above->layer; by > 0)
        {
          const auto touches = [&](const Placed& p) {
            return p.moved || ossia::any_of(under, [&](std::size_t i) {
              return !placed[i].moved && placed[i].item.cluster == p.item.cluster;
            });
          };
          for(std::size_t i = under[place]; i < placed.size(); i++)
            if(touches(placed[i]))
              placed[i].item.layer += by;
          std::ranges::sort(placed, isBelow, &Placed::item);
        }
      }
    }
    placed.insert(
        std::ranges::upper_bound(placed, item, isBelow, &Placed::item),
        Placed{item, level, true});
  }

  items.clear();
  for(const auto& p : placed)
    items.push_back(p.item);
  return passes;
}
}
