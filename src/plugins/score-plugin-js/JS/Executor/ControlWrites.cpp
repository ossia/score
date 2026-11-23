#include "ControlWrites.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/ExecutionContext.hpp>

#include <JS/Executor/ExecTree.hpp>

#include <ossia/detail/thread.hpp>

#include <QDebug>

#include <algorithm>
#include <utility>

namespace JS
{
ControlWrites::ControlWrites(std::size_t controls)
    : m_controls{controls}
{
  for(auto& b : m_batches)
    b.reserve(controls);
}

ControlWrites::~ControlWrites() = default;

void ControlWrites::Batch::reserve(std::size_t n)
{
  controls = n;
  writes.reserve(n + extraWrites);
  latest.reserve(n + extraWrites);
}

void ControlWrites::Batch::clear()
{
  writes.clear();
  latest.clear();
  open = 0;
  lost = 0;
}

bool ControlWrites::add(Batch& b, Write&& w)
{
  const auto capacity = b.controls + extraWrites;
  const int* const key = w.pending.get();
  const auto it = b.latest.find(key);
  if(it == b.latest.end())
  {
    if(b.writes.size() >= capacity)
    {
      b.lost++;
      return false;
    }
    b.latest.emplace(key, b.writes.size());
  }
  else
  {
    const auto unseen = b.controls - std::min(b.controls, b.latest.size());
    const bool room = b.writes.size() + unseen < capacity;
    auto& last = b.writes[it->second];
    if(!room || (!w.event && it->second >= b.open))
    {
      if(w.event)
        b.lost++;
      last.value = std::move(w.value);
      last.count += w.count;
      return true;
    }
    it->second = b.writes.size();
  }

  const bool event = w.event;
  b.writes.push_back(std::move(w));
  if(event)
    b.open = b.writes.size();
  return true;
}

ControlWrites::Batch& ControlWrites::hold() noexcept
{
  for(;;)
    if(auto* b = m_ready.exchange(nullptr))
      return *b;
}

void ControlWrites::write(const ExecTreePort& port, const ossia::value& v)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
  auto& b = hold();
  if(add(b, {port.model, v, port.pendingSets, 1,
             port.event || v.get_type() == ossia::val_type::IMPULSE}))
  {
    ++*port.pendingSets;
    *port.value = v;
  }
  m_ready.store(&b);
  m_unannounced = true;
}

ossia::value ControlWrites::read(const ExecTreePort& port)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
  auto& b = hold();
  auto v = *port.value;
  m_ready.store(&b);
  return v;
}

void ControlWrites::announce(
    const std::weak_ptr<Execution::EditionCommandQueue>& edition,
    const std::weak_ptr<Execution::ExecutionCommandQueue>& execution)
{
  if(!m_unannounced.exchange(false))
    return;
  if(!m_announced.exchange(true))
  {
    const auto q = edition.lock();
    if(!q
       || !q->try_enqueue(
           [self = shared_from_this(), execution] { self->apply(execution); }))
    {
      m_announced = false;
      m_unannounced = true;
    }
  }
}

void ControlWrites::apply(
    const std::weak_ptr<Execution::ExecutionCommandQueue>& execution)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(std::exchange(m_applying, true))
  {
    m_again = true;
    return;
  }
  do
  {
    m_again = false;
    if(m_spare->controls < m_controls)
      m_spare->reserve(m_controls);
    // Before looking: a script that writes meanwhile announces it again.
    m_announced = false;
    auto* b = m_ready.load();
    if(!b || !m_ready.compare_exchange_strong(b, m_spare))
      break;
    m_spare = b;
    applyBatch(*b, execution);
    b->clear();
  } while(m_again);
  m_applying = false;
}

void ControlWrites::grow(
    std::size_t controls,
    const std::weak_ptr<Execution::ExecutionCommandQueue>& execution)
{
  if(controls <= m_controls)
    return;
  m_controls = std::max(controls, 2 * m_controls);
  apply(execution);
}

void ControlWrites::applyBatch(
    Batch& b, const std::weak_ptr<Execution::ExecutionCommandQueue>& execution)
{
  if(b.writes.empty())
    return;
  if(b.lost > 0)
    qWarning() << "Self.set:" << b.lost
               << "events came faster than the interface follows; it has the last ones";

  std::vector<std::pair<std::shared_ptr<int>, int>> applied;
  applied.reserve(b.writes.size());
  for(auto& w : b.writes)
  {
    applied.emplace_back(std::move(w.pending), w.count);
    try
    {
      if(auto ctl = qobject_cast<Process::ControlInlet*>(w.port.data()))
        ctl->setValue(w.value);
    }
    catch(const std::exception& e)
    {
      qCritical() << "Self.set: a control failed:" << e.what();
    }
    catch(...)
    {
      qCritical() << "Self.set: a control failed";
    }
  }

  // After the changes that the controls just reported to the script, which are
  // its own.
  if(auto q = execution.lock())
    q->enqueue([applied = std::move(applied)] {
      for(auto& [pending, count] : applied)
        *pending -= count;
    });
}
}
