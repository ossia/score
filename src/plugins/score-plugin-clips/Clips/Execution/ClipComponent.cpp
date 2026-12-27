#include "ClipComponent.hpp"

#include <Dataflow/UserPorts.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/ExecutionTransaction.hpp>

#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/Interval/IntervalExecutionHelpers.hpp>
#include <Scenario/Document/Interval/IntervalDurations.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/StateExecution.hpp>
#include <Scenario/Document/State/StateModel.hpp>

#include <score/tools/Bind.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/editor/scenario/time_event.hpp>
#include <ossia/editor/scenario/time_interval.hpp>

#include <Clips/Execution/ClipFade.hpp>

#include <algorithm>
#include <cmath>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Clips::ClipComponent)

namespace Clips
{
ossia::clip_settings
ClipComponent::convert(const ClipSettings& s, const Execution::Context& ctx)
{
  static_assert((int)EndMode::Stop == (int)ossia::clip_end_mode::stop);
  static_assert((int)EndMode::Loop == (int)ossia::clip_end_mode::loop);
  static_assert((int)EndMode::Hold == (int)ossia::clip_end_mode::hold);
  return {
      .content_start = ctx.time(s.contentStart),
      .length = ctx.time(s.length),
      .loop_start = ctx.time(s.loopStart),
      .loop_length = ctx.time(s.loopLength),
      .fade_in = ctx.time(s.fadeIn + s.fadeInAfter),
      .fade_out = ctx.time(s.fadeOut + s.fadeOutBefore),
      .fade_in_done = ctx.time(s.fadeInBefore),
      .fade_out_left = ctx.time(s.fadeOutAfter),
      .fade_in_power = ClipSettings::fadePower(s.fadeInBend),
      .fade_out_power = ClipSettings::fadePower(s.fadeOutBend),
      .end = static_cast<ossia::clip_end_mode>(s.end)};
}

ClipComponent::ClipComponent(
    ClipModel& model, const Execution::Context& ctx, QObject* parent)
    : QObject{parent}
    , m_ctx{ctx}
    , m_model{&model}
    , m_clip{std::make_shared<ossia::clip>(ctx.time(model.contentDuration()))}
{
  m_clip->set_settings(convert(model.settings(), ctx));

  m_fade = std::make_unique<FadeComponent>(model, m_clip, ctx);
  m_startState = std::make_shared<Execution::StateComponent>(
      model.startState(), m_clip->start_event(), ctx, this);
  m_endState = std::make_shared<Execution::StateComponent>(
      model.endState(), m_clip->end_event(), ctx, this);

  m_interval = std::make_shared<Execution::IntervalComponent>(
      model.content(), std::shared_ptr<ossia::scenario>{}, ctx, this);
  // Found there when the scenes of an interval around the clip change
  model.content().components().add(m_interval.get());
  m_interval->setRestartable(ctx.time(model.settings().contentStart));
  m_requestsAround = Execution::requestsRoom(model);
  reservePasses();
  m_interval->onSetup(m_interval, m_clip->content(), m_interval->makeDurations());

  const auto& outlet = *model.content().outlet;
  con(outlet, &Process::AudioOutlet::propagateChanged, this,
      &ClipComponent::connectOutput);
  con(*outlet.gainInlet, &Process::Port::cablesChanged, this,
      &ClipComponent::updateOpacity);
  con(*outlet.gainInlet, &Process::Port::addressChanged, this,
      &ClipComponent::updateOpacity);
  con(model, &ClipModel::settingsChanged, this, &ClipComponent::reservePasses);
  con(model.content().duration, &Scenario::IntervalDurations::defaultDurationChanged,
      this, &ClipComponent::reservePasses);

  con(model, &ClipModel::settingsChanged, this, &ClipComponent::updateOpacity);
  con(model, &ClipModel::contentChanged, this, &ClipComponent::updateOpacity);
  updateOpacity();
  connectCables(true);
}

void ClipComponent::connectCables(bool connected)
{
  if(!m_ctx.created || !m_model)
    return;
  auto& setup = m_ctx.setup;
  for(const auto port : m_model->content().findChildren<Process::Port*>())
    for(const auto& path : port->cables())
    {
      const auto cable = path.try_find(m_ctx.doc);
      if(!cable || setup.m_cables.contains(cable->id()) == connected)
        continue;
      if(connected)
        setup.connectCable(*cable);
      else
        setup.removeCable(*cable);
    }
}

ClipComponent::~ClipComponent()
{
  SCORE_ASSERT(!m_clip);
}

double ClipComponent::playedSpeed(
    const Scenario::IntervalModel* itv, const Execution::Context& ctx)
{
  double speed = 1.;
  for(; itv; itv = Scenario::closestParentInterval(itv->parent()))
  {
    speed *= itv->duration.speed();
    if(itv->tempoCurve())
      if(const auto curve = Execution::tempoCurve(*itv, ctx).first)
        return speed * curve->value_at(0) / ossia::root_tempo;
  }
  return speed;
}

ossia::time_value ClipComponent::contentDate(
    const ClipModel& clip, ossia::time_value date, const Execution::Context& ctx)
{
  // As ossia::clip::content_date, for a content that did not play yet
  const auto& itv = clip.content();
  double factor = itv.duration.speed();
  if(itv.tempoCurve())
    if(const double around = playedSpeed(Scenario::closestParentInterval(clip.parent()), ctx);
       around != 0.)
      factor = playedSpeed(&itv, ctx) / around;

  const auto& s = clip.settings();
  const auto loop
      = ossia::clip_loop::of(convert(s, ctx), ctx.time(clip.contentDuration()).impl);
  auto start = ctx.time(s.contentStart).impl;
  if(s.end == EndMode::Loop)
    start = loop.fold(start);
  const int64_t res = start + int64_t(std::floor(date.impl * factor));
  return ossia::time_value{s.end == EndMode::Loop ? loop.fold(res) : res};
}

void ClipComponent::setMuted(bool muted)
{
  if(std::exchange(m_muted, muted) == muted)
    return;
  m_ctx.executionQueue.enqueue([clip = m_clip, muted] {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    clip->mute(muted);
  });
}

void ClipComponent::aboutToEnter(ossia::time_value date)
{
  if(m_model && m_interval)
    m_interval->aboutToSeek(contentDate(*m_model, date, m_ctx));
}

bool ClipComponent::isLoaded(ossia::time_value date) const
{
  return !m_model || !m_interval
         || m_interval->isLoaded(contentDate(*m_model, date, m_ctx));
}

void ClipComponent::reserveRequests(std::size_t count)
{
  if(count <= m_requestsAround)
    return;
  m_requestsAround = count;
  reservePasses();
}

void ClipComponent::reservePasses()
{
  if(!m_interval || !m_model || !m_clip)
    return;
  const auto& s = m_model->settings();
  const auto length = m_ctx.time(s.length);
  auto period = length;
  if(const double speed = m_model->content().duration.speed();
     s.end == EndMode::Loop && speed > 0.)
  {
    const auto loop = m_ctx.time(s.loop(m_model->contentDuration()).length());
    period.impl = std::min(
        s.hasLoop() ? loop.impl : length.impl, int64_t(double(loop.impl) / speed));
  }
  const auto& st = *m_ctx.execState;
  const auto count
      = m_requestsAround
        + ossia::clip::passes_in(period, st.setupBufferSize(), st.sampleRate);
  if(count <= std::max(m_interval->requestsRoom(), ossia::graph_node::split_requests))
    return;

  std::vector<ossia::nodes::interval::envelope_span> spans;
  spans.reserve(count);
  m_ctx.executionQueue.enqueue(
      [node = m_clip->content()->node, spans = std::move(spans),
       gcq_ptr = m_ctx.weakGCQueue()]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    static_cast<ossia::nodes::interval&>(*node).swap_envelope_room(spans);
    if(auto gcq = gcq_ptr.lock())
      gcq->enqueue(Execution::gc(std::move(spans)));
  });
  m_interval->reserveRequests(count);
}

void ClipComponent::setOutput(const ossia::node_ptr& node, int32_t order)
{
  if(const auto old = m_output.lock(); old && old != node && m_clip)
    m_ctx.executionQueue.enqueue(
        [g = std::weak_ptr{m_ctx.execGraph}, content = m_clip->content()->node,
         old = std::weak_ptr{old}] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      const auto graph = g.lock();
      const auto from = std::dynamic_pointer_cast<ossia::nodes::forward_node>(old.lock());
      // What is not audio leaves with the next connection.
      if(graph && from)
        ossia::nodes::disconnect_forward(*graph, *content->root_outputs()[0], *from);
    });
  m_output = node;
  m_order = order;
  if(m_model)
    connectOutput(m_model->content().outlet->propagate());
}

void ClipComponent::connectOutput(bool propagate)
{
  if(!m_clip || !m_model)
    return;
  m_ctx.executionQueue.enqueue(
      [g = std::weak_ptr{m_ctx.execGraph}, node = m_clip->content()->node,
       output = m_output, order = m_order, propagate,
       stock = Execution::ForwardStock::make(m_model->content(), m_ctx)]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    const auto graph = g.lock();
    const auto out = output.lock();
    if(graph && out)
    {
      // Its place, and what is not audio; then the audio, which can stay inside.
      Execution::connectPropagated(node, out, *graph, {}, order, stock.get());
      Execution::updatePropagated(node, out, *graph, 0, propagate, order, stock.get());
    }
    Execution::ForwardStock::release(std::move(stock));
  });
}

void ClipComponent::setOuterGain(double gain)
{
  if(std::exchange(m_outerGain, gain) != gain)
    updateOpacity();
}

void ClipComponent::updateOpacity()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(!m_clip || !m_model)
    return;
  const auto& s = m_model->settings();
  const auto& gain = *m_model->content().outlet->gainInlet;
  const bool fades = !gain.cables().empty() || gain.address().isSet()
                     || s.fadeIn + s.fadeInAfter > TimeVal::zero()
                     || s.fadeOut + s.fadeOutBefore > TimeVal::zero()
                     || s.gain * m_outerGain < 1.;
  const bool needed
      = fades
        && !Dataflow::outletsLeaving(m_model->content(), Process::PortType::Texture)
                .empty();
  if(needed == bool(m_opacity))
    return;
  if(!needed)
    setOpacity({});
  else if(const auto graphics = m_ctx.setup.graphicsForward())
    setOpacity(graphics->make_opacity(m_mixes));
}

void ClipComponent::setMixing(bool mixes)
{
  if(std::exchange(m_mixes, mixes) == mixes || !m_opacity)
    return;
  if(const auto graphics = m_ctx.setup.graphicsForward())
    setOpacity(graphics->make_opacity(m_mixes));
}

void ClipComponent::setAbove(const Opacity::above_t& above)
{
  if(!m_opacity || above == m_above)
    return;
  m_above = above;
  m_ctx.executionQueue.enqueue(
      [opacity = m_opacity, above = Opacity::above_t{above}, gcq_ptr = m_ctx.weakGCQueue()]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    opacity->swap_above(above);
    if(auto gcq = gcq_ptr.lock())
      gcq->enqueue(Execution::gc(std::move(opacity), std::move(above)));
  });
}

void ClipComponent::setOpacity(std::shared_ptr<Opacity> opacity)
{
  if(opacity == m_opacity)
    return;
  m_ctx.executionQueue.enqueue(
      [node = m_clip->content()->node, opacity, gcq_ptr = m_ctx.weakGCQueue()]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    static_cast<ossia::nodes::interval&>(*node).swap_opacity(opacity);
    if(auto gcq = gcq_ptr.lock())
      gcq->enqueue(Execution::gc(std::move(opacity)));
  });
  m_opacity = std::move(opacity);
  m_above = {};
  if(opacityChanged)
    opacityChanged();
}

void ClipComponent::pushSettings()
{
  if(m_clip && m_model)
    m_ctx.executionQueue.enqueue(
        [clip = m_clip, s = convert(m_model->settings(), m_ctx)] {
      clip->set_settings(s);
    });
}

void ClipComponent::stop()
{
  if(m_interval)
    m_interval->stop();
}

void ClipComponent::cleanup()
{
  if(!m_clip)
    return;

  if(m_model)
  {
    const auto& outlet = *m_model->content().outlet;
    QObject::disconnect(&outlet, nullptr, this, nullptr);
    QObject::disconnect(outlet.gainInlet.get(), nullptr, this, nullptr);
    m_model->content().components().erase(m_interval.get());
  }

  opacityChanged = {};
  connectCables(false);
  setOpacity({});
  m_interval->cleanup(m_interval);
  m_fade->cleanup();
  m_fade.reset();
  m_startState->cleanup(m_startState);
  m_endState->cleanup(m_endState);
  m_interval.reset();
  m_startState.reset();
  m_endState.reset();

  m_ctx.executionQueue.enqueue(
      [clip = std::move(m_clip), gcq_ptr = m_ctx.weakGCQueue()]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    clip->cleanup();
    if(auto gcq = gcq_ptr.lock())
      gcq->enqueue(Execution::gc(std::move(clip)));
  });
  m_clip.reset();
}
}
