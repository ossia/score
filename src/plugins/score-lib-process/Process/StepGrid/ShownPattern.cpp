#include "ShownPattern.hpp"

#include <QMenu>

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

  void set(int n)
  {
    later = -1;
    before = -1;
    if(std::exchange(index, n) != n)
      changed(n);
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
}

void ShownPattern::show(int n)
{
  m_state->set(n);
}

void ShownPattern::showAdded(int n)
{
  const int before = index(n);
  m_state->set(n);
  m_state->before = before;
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
