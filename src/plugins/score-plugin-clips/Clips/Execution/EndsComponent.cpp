#include "EndsComponent.hpp"

#include <Process/ExecutionContext.hpp>

#include <Scenario/Document/Event/EventExecution.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Event/ExecutionStatus.hpp>
#include <Scenario/Document/Interval/IntervalDurations.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncExecution.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>

#include <score/tools/Bind.hpp>

#include <Clips/ClipModel.hpp>

#include <ossia/editor/scenario/time_sync.hpp>

#include <algorithm>

namespace Clips
{
EndsComponent::EndsComponent(
    const ClipModel& clip, const Execution::Context& ctx, std::function<void()> changed)
    : m_ctx{ctx}
    , m_clip{&clip}
{
  update();
  m_changed = std::move(changed);
  for(auto event : {&clip.startEvent(), &clip.endEvent()})
    con(*event, &Scenario::EventModel::conditionChanged, this, [this] { update(); });
  for(auto sync : {&clip.startTimeSync(), &clip.endTimeSync()})
    con(*sync, &Scenario::TimeSyncModel::activeChanged, this, [this] {
      if(m_ends)
        this->changed();
      else
        update();
    });
  const auto bounds = [this] {
    if(m_clip && m_clip->endTimeSync().active())
      this->changed();
  };
  auto& duration = clip.content().duration;
  con(duration, &Scenario::IntervalDurations::minDurationChanged, this, bounds);
  con(duration, &Scenario::IntervalDurations::maxDurationChanged, this, bounds);
  con(duration, &Scenario::IntervalDurations::minNullChanged, this, bounds);
  con(duration, &Scenario::IntervalDurations::maxInfiniteChanged, this, bounds);
}

void EndsComponent::changed() const
{
  if(m_changed)
    m_changed();
}

void EndsComponent::limit(ossia::clip_settings& s) const
{
  if(!m_clip || !m_clip->endTimeSync().active())
    return;
  const auto& d = m_clip->content().duration;
  const auto window = m_clip->settings().length - d.defaultDuration();
  const auto bound
      = [&](TimeVal t) { return m_ctx.time(std::max(TimeVal::zero(), t + window)); };
  s.min_length = d.isMinNull() ? ossia::time_value{} : bound(d.minDuration());
  s.max_length
      = d.isMaxInfinite() ? ossia::time_value{ossia::Infinite} : bound(d.maxDuration());
}

EndsComponent::~EndsComponent()
{
  if(!m_ends)
    return;
  for(auto c : {&m_start, &m_end})
  {
    if(const auto event = const_cast<Scenario::EventModel*>((*c)->scoreEvent());
       event && m_clip)
    {
      event->components().erase(c->get());
      event->setStatus(Scenario::ExecutionStatus::Editing, *m_clip);
    }
    (*c)->cleanup(*c);
  }
  for(auto c : {&m_startSync, &m_endSync})
  {
    if(m_clip)
    {
      auto& sync = const_cast<Scenario::TimeSyncModel&>((*c)->scoreTimeSync());
      sync.components().erase(c->get());
      sync.setWaiting(false);
    }
    (*c)->cleanup(*c);
  }
}

void EndsComponent::update()
{
  const auto decides = [](const Scenario::EventModel& e) {
    return e.active() || e.offsetBehavior() != Scenario::OffsetBehavior::True;
  };
  if(m_ends || !m_clip
     || !(decides(m_clip->startEvent()) || decides(m_clip->endEvent())
          || m_clip->startTimeSync().active() || m_clip->endTimeSync().active()))
    return;

  m_ends = std::make_shared<ossia::clip_ends>();
  const auto setup = [this](Scenario::EventModel& model,
                            const std::shared_ptr<ossia::time_event>& event) {
    auto c = std::make_shared<Execution::EventComponent>(model, m_ctx, nullptr);
    c->onSetup(
        event, c->makeExpression(),
        static_cast<ossia::time_event::offset_behavior>(model.offsetBehavior()));
    event->set_callback([edit = m_ctx.weakEditionQueue(), self = QPointer{this},
                         model = QPointer{&model}](ossia::time_event::status st) {
      if(auto queue = edit.lock())
        queue->enqueue([self, model, st] {
          OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
          if(self && self->m_clip && model)
            model->setStatus(static_cast<Scenario::ExecutionStatus>(st), *self->m_clip);
        });
    });
    model.components().add(c.get());
    return c;
  };
  m_start = setup(m_clip->startEvent(), m_ends->start);
  m_end = setup(m_clip->endEvent(), m_ends->end);
  const auto wait = [this](Scenario::TimeSyncModel& model,
                           const std::shared_ptr<ossia::time_sync>& sync) {
    auto c = std::make_shared<Execution::TimeSyncComponent>(model, m_ctx, nullptr);
    c->onSetup(sync, c->makeTrigger());
    model.components().add(c.get());
    return c;
  };
  m_startSync = wait(m_clip->startTimeSync(), m_ends->start_sync);
  m_endSync = wait(m_clip->endTimeSync(), m_ends->end_sync);
  changed();
}
}
