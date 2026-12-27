#include "ShownPattern.hpp"

#include <QMenu>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>

#include <algorithm>
#include <utility>

namespace Process
{
struct ShownPattern::State
{
  std::function<void(int)> changed;
  std::weak_ptr<void> held;
  int index{};
  int later{-1};
  int before{-1};
  std::vector<Id<StepPattern>> ids;
  //! The first of them that is there is shown
  std::vector<Id<StepPattern>> wanted;

  void want()
  {
    if(wanted.empty() && ossia::valid_index(index, ids))
      wanted.push_back(ids[index]);
  }

  void set(int n)
  {
    later = -1;
    before = -1;
    wanted.clear();
    if(std::exchange(index, n) != n)
      changed(n);
  }

  int find(const Id<StepPattern>& id) const noexcept
  {
    const auto it = ossia::find(ids, id);
    return it != ids.end() ? int(it - ids.begin()) : -1;
  }
};

ShownPattern::ShownPattern(std::function<void(int)> changed)
    : m_state{std::make_shared<State>()}
{
  m_state->changed = std::move(changed);
}

ShownPattern::~ShownPattern() = default;

int ShownPattern::index(int count) const noexcept
{
  const auto& s = *m_state;
  return s.index >= count && s.before >= 0 ? std::min(s.before, count - 1)
                                           : std::min(s.index, count - 1);
}

void ShownPattern::reset(int n) noexcept
{
  m_state->index = n;
  m_state->later = -1;
  m_state->before = -1;
  m_state->wanted.clear();
  m_state->ids.clear();
}

void ShownPattern::show(int n)
{
  m_state->set(n);
}

void ShownPattern::showAdded(int n)
{
  static constexpr std::size_t remembered = 8;
  auto& s = *m_state;
  s.want();
  const int place = index(n);
  auto before = std::move(s.wanted);
  s.set(n);
  s.before = place;
  s.want();
  s.wanted.insert(
      s.wanted.end(), before.begin(),
      before.begin() + std::min(before.size(), remembered));
}

void ShownPattern::showOnceGone(int n)
{
  auto& s = *m_state;
  s.want();
  if(!s.wanted.empty() && ossia::valid_index(n, s.ids))
    s.wanted.insert(s.wanted.begin() + 1, s.ids[n]);
}

const std::vector<Id<StepPattern>>& ShownPattern::ids() const noexcept
{
  return m_state->ids;
}

void ShownPattern::setIds(std::vector<Id<StepPattern>> ids, bool followsScenes)
{
  auto& s = *m_state;
  if(!followsScenes)
  {
    s.ids = std::move(ids);
    s.wanted.clear();
    return;
  }
  s.want();
  const auto later
      = ossia::valid_index(s.later, s.ids) ? s.ids[s.later] : Id<StepPattern>{};
  s.ids = std::move(ids);
  s.later = s.find(later);
  for(const auto& id : s.wanted)
    if(const int n = s.find(id); n >= 0)
    {
      s.index = n;
      return;
    }
  s.index = std::max(index(int(s.ids.size())), 0);
}

void ShownPattern::follow(int n)
{
  if(m_state->held.expired())
    m_state->set(n);
  else
    m_state->later = n;
}

ShownPattern::Hold ShownPattern::hold() const
{
  if(auto held = m_state->held.lock())
    return held;
  Hold res{m_state.get(), [w = std::weak_ptr{m_state}](void*) {
    if(const auto s = w.lock(); s && s->later >= 0)
      s->set(s->later);
  }};
  m_state->held = res;
  return res;
}

void ShownPattern::hold(const QMenu& menu) const
{
  QObject::connect(&menu, &QObject::destroyed, [h = hold()] {});
}
}
