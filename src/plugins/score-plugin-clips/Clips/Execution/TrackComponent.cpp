#include "TrackComponent.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/ExecutionTransaction.hpp>

#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/ItemModel/MessageItemModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Execution/ForwardedPorts.hpp>
#include <Scenario/Execution/score2OSSIA.hpp>

#include <Clips/ClipPorts.hpp>
#include <Clips/Execution/ClipComponent.hpp>
#include <Clips/Execution/ClipInputs.hpp>
#include <Clips/Execution/EndsComponent.hpp>
#include <Clips/Track/Rows.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/tools/Bind.hpp>

#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/dataflow/nodes/state.hpp>
#include <ossia/editor/scenario/time_event.hpp>
#include <ossia/editor/scenario/time_interval.hpp>
#include <ossia/editor/state/state.hpp>

#include <ossia/detail/flat_map.hpp>
#include <ossia/detail/small_vector.hpp>

#include <QCoreApplication>
#include <QTimer>

#include <algorithm>

namespace Clips::Track
{
namespace
{
//! Below this, all the clips of a track always have their nodes.
constexpr std::size_t few_clips = 16;
//! The nodes are made that long before the clip plays, and released that long
//! after.
constexpr int64_t made_before = 5 * ossia::flicks_per_second<int64_t>;
constexpr int64_t released_after = 2 * ossia::flicks_per_second<int64_t>;
//! What plays that soon does not wait.
constexpr int64_t urgent = 2 * ossia::flicks_per_second<int64_t>;

//! Every node that comes in or out is work for one tick of the audio thread:
//! all the tracks together have this many clips made or released in a pass of
//! the event loop.
constexpr int clips_by_pass = 8;
bool takeTurn()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  static int taken = 0;
  if(taken >= clips_by_pass)
    return false;
  if(taken++ == 0)
    QMetaObject::invokeMethod(qApp, [] { taken = 0; }, Qt::QueuedConnection);
  return true;
}
}

namespace
{
using Dates = std::vector<ossia::time_value>;
Dates returnsOf(const Process::ProcessModel& proc, const Execution::Context& ctx);

//! The dates an interval can be sent to by what it is in: besides its start,
//! those of the loops around it.
Dates returnsOf(const Scenario::IntervalModel& itv, const Execution::Context& ctx)
{
  Dates res;
  const auto parent = itv.parent();
  if(const auto clip = qobject_cast<const ClipModel*>(parent))
  {
    const auto& s = clip->settings();
    res.push_back(ctx.time(s.contentStart));
    if(s.end == EndMode::Loop && s.hasLoop())
      res.push_back(ctx.time(s.loop(clip->contentDuration()).start));
    if(const auto placed = qobject_cast<const TrackClip*>(clip->parent()))
      if(const auto track = qobject_cast<const Track::Model*>(placed->parent()))
        for(const auto date : returnsOf(*track, ctx))
          if(date >= ctx.time(placed->start()) && date < ctx.time(placed->end()))
            res.push_back(
                ClipComponent::contentDate(*clip, date - ctx.time(placed->start()), ctx));
  }
  else if(const auto scenario = qobject_cast<const Scenario::ProcessModel*>(parent))
  {
    const auto start = ctx.time(itv.date());
    const auto end = start + ctx.time(itv.duration.defaultDuration());
    for(const auto date : returnsOf(*scenario, ctx))
      if(date > start && date <= end)
        res.push_back(date - start);
  }
  return res;
}

//! The same, in what the process plays.
Dates returnsOf(const Process::ProcessModel& proc, const Execution::Context& ctx)
{
  Dates res;
  if(const auto itv = qobject_cast<const Scenario::IntervalModel*>(proc.parent()))
    res = returnsOf(*itv, ctx);
  else if(const auto host = qobject_cast<const Process::ProcessModel*>(proc.parent()))
    res = returnsOf(*host, ctx);

  const auto offset = ctx.time(proc.startOffset());
  const auto loop = ctx.time(proc.loopDuration()).impl;
  for(auto& date : res)
  {
    if(proc.loops() && loop > 0)
      date.impl = ((date.impl % loop) + loop) % loop;
    date += offset;
  }
  res.push_back(offset);
  return res;
}
}

//! What one state of a clip sends, converted when needed: sent again after a
//! seek past it.
class Component::StateValues final : private Execution::DirectUser
{
public:
  StateValues(const Scenario::StateModel& state, Component& track)
      : m_track{track}
      , m_state{state}
      , m_updated{QObject::connect(
            &state, &Scenario::StateModel::sig_statesUpdated, &track,
            [this] { targetChanged(); })}
  {
  }
  ~StateValues() override
  {
    QObject::disconnect(m_updated);
    m_track.system().setup.unwatch(*this);
  }

  void addTo(
      ossia::track_content& content, ShownValues& shown, ossia::time_value date,
      bool start, const std::shared_ptr<ossia::clip_ends>& ends)
  {
    if(m_state.empty())
      return;
    if(!std::exchange(m_converted, true))
      convert();
    content.add_state(date, start, m_devices, ends);
    for(const auto& [target, value] : m_controls)
      content.add_state(date, start, target, value, ends);
    using enum ossia::time_event::offset_behavior;
    if(ends
       && (ends->start->get_offset_behavior() != EXPRESSION_TRUE
           || (!start && ends->end->get_offset_behavior() != EXPRESSION_TRUE)))
      return;
    for(auto v : *m_shown)
    {
      v.date = date;
      v.start = start;
      shown.push_back(std::move(v));
    }
  }

  void addTo(ossia::clip_states::side& states)
  {
    if(m_state.empty())
      return;
    if(!std::exchange(m_converted, true))
      convert();
    states.add(m_devices);
    for(const auto& [target, value] : m_controls)
      states.add(target, value);
    if(!m_controls.empty())
      states.written = [&ctx = m_track.system(), edit = m_track.system().weakEditionQueue(),
                        shown = m_shown] {
        if(auto queue = edit.lock())
          queue->try_enqueue([&ctx, shown] {
            OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
            for(const auto& v : *shown)
              if(v.inlet)
                Execution::showExecuted(ctx, *v.inlet, v.value, v.event);
          });
      };
  }

private:
  void convert()
  {
    namespace conv = Engine::score_to_ossia;
    auto& ctx = m_track.system();
    ctx.setup.unwatch(*this);
    m_devices = {};
    m_controls.clear();
    auto shown = std::make_shared<ShownValues>();
    for(const auto& m : conv::messages(m_state, conv::StatePlay::Execution))
    {
      if(!m.value.valid())
        continue;
      const auto route = ctx.setup.directRoute(m.address, *this);
      if(route.inlet)
      {
        const auto& sent
            = m_controls.emplace_back(route.target, route.convert(m.value));
        shown->push_back(
            {.inlet = route.inlet,
             .value = sent.value,
             .event = sent.target.inlet->data.is_event});
      }
      else if(!route)
        conv::addMessage(m_devices, m, *ctx.execState, &ctx.doc);
    }
    m_shown = std::move(shown);
  }

  void targetChanged() override
  {
    m_converted = false;
    m_track.publishLater();
  }
  void applyChanges() override
  {
    if(m_track.m_publishing)
      m_track.publish();
  }

  Component& m_track;
  const Scenario::StateModel& m_state;
  QMetaObject::Connection m_updated;
  ossia::state m_devices;
  std::vector<ossia::nodes::inlet_message> m_controls;
  std::shared_ptr<const ShownValues> m_shown;
  bool m_converted{};
};

Component::Component(
    Track::Model& element, const Execution::Context& ctx, QObject* parent)
    : ProcessComponent_T{element, ctx, "Executor::Track", parent}
{
  auto p = std::make_shared<ossia::track>();
  p->execution = ctx.execState;
  this->node = p->node;
  m_ossia_process = std::move(p);
}

Component::~Component() = default;

void Component::lazy_init()
{
  auto& track = process();
  static_cast<ossia::nodes::forward_node&>(*node).audio_in.sources.reserve(
      2 * track.clips.size() + 128);
  m_players.reserve(track.clips.size());
  new Execution::ForwardedPorts{
      track,
      [&track] {
    Process::Outlets res;
    for(const auto o : track.forwardedPorts().outlets())
      if(!isInClips(*o))
        res.push_back(o);
    return res;
  },
      node, system(), this};
  {
    const auto p = std::static_pointer_cast<ossia::track>(m_ossia_process);
    m_shared = std::make_unique<SharedPortsComponent>(
        track, track.forwardedPorts(),
        std::shared_ptr<ossia::node_ptr>{p, &p->clip_inputs},
        std::shared_ptr<ossia::node_ptr>{p, &p->clip_outputs}, system());
  }

  track.clips.removing.connect<&Component::on_clipRemoving>(this);
  con(track, &Track::Model::clipsChanged, this, [this] { publish(); });
  con(system().doc.execTimer, &QTimer::timeout, this, [this] { on_timer(); });

  publish();
}

std::size_t Component::clipsWithNodes() const noexcept
{
  std::size_t n = 0;
  for(const auto& [id, p] : m_players)
    n += bool(p.component);
  return n;
}

bool Component::hasNodesAt(ossia::time_value date) const
{
  const auto& ctx = system();
  return ossia::none_of(process().clips, [&](const TrackClip& clip) {
    if(clip.muted() || date < ctx.time(clip.start()) || date >= ctx.time(clip.end()))
      return false;
    const auto it = m_players.find(clip.id().val());
    return it == m_players.end() || !it->second.component;
  });
}

Component::Player& Component::player(const TrackClip& clip)
{
  auto [it, added] = m_players.try_emplace(clip.id().val());
  if(added)
  {
    it->second.startState = std::make_unique<StateValues>(clip.clip().startState(), *this);
    it->second.endState = std::make_unique<StateValues>(clip.clip().endState(), *this);
    it->second.ends = std::make_unique<EndsComponent>(
        clip.clip(), system(), [this] { publish(); });
  }
  return it->second;
}

//! The other clips keep their dates: what waits, or goes on, is cut by the first
//! which starts after it in the same part of the height.
void Component::findNext()
{
  const auto waits = [](const TrackClip& clip) {
    return clip.clip().startTimeSync().active() || clip.clip().endTimeSync().active();
  };
  for(auto& [id, p] : m_players)
    p.until.reset();
  if(ossia::none_of(process().clips, waits))
    return;

  std::vector<RowItem> items;
  items.reserve(process().clips.size());
  for(const auto& clip : process().clips)
    items.push_back(rowItem(clip.placement(), clip.id().val(), &clip));
  RowLayout{}(items);
  const auto aligned = [](const RowItem& a, const RowItem& b) {
    return a.row * b.rows < (b.row + 1) * a.rows && b.row * a.rows < (a.row + 1) * b.rows;
  };
  for(const auto& item : items)
  {
    if(item.clip->muted() || !waits(*item.clip))
      continue;
    auto until = TimeVal{TimeVal::infinity};
    for(const auto& next : items)
      if(next.start > item.start && next.start < until && !next.clip->muted()
         && aligned(item, next))
        until = std::max(next.start, item.end);
    player(*item.clip).until = until;
  }
}

bool Component::aboutToPlay(const TrackClip& clip, int64_t lookahead) const
{
  if(clip.muted())
    return false;
  if(process().clips.size() <= few_clips)
    return true;

  const auto& ctx = system();
  const int64_t start = ctx.time(clip.start()).impl;
  int64_t end = ctx.time(clip.end()).impl;
  if(const auto it = m_players.find(clip.id().val());
     it != m_players.end() && it->second.until)
    end = std::max(end, ctx.time(*it->second.until).impl);
  const auto within = [&](int64_t date) {
    return start <= date + lookahead && end >= date - released_after;
  };
  // Where it is, and where it goes back to when it loops or starts again
  return within(OSSIAProcess().last_date().impl) || within(0) || within(m_sought.impl)
         || ossia::any_of(m_returns, [&](auto date) { return within(date.impl); });
}

void Component::updateReturns()
{
  m_returns = returnsOf(process(), system());
}

bool Component::makeNodes()
{
  bool changed = false;
  bool stacked = true;
  if(process().clips.size() > few_clips)
    updateReturns();
  const bool all
      = !std::exchange(m_started, true) || process().clips.size() <= few_clips;
  for(auto& clip : process().clips)
  {
    auto& p = player(clip);
    const bool wanted = aboutToPlay(clip, made_before);
    if(wanted == bool(p.component))
    {
      if(wanted && std::exchange(p.layer, clip.layer()) != clip.layer())
        stacked = false;
      continue;
    }
    const bool now = all || clip.muted() || (wanted && aboutToPlay(clip, urgent));
    if(!now && !takeTurn())
      continue;
    changed = true;
    if(wanted)
    {
      p.component = std::make_unique<ClipComponent>(clip.clip(), system(), nullptr);
      p.component->opacityChanged = [this] {
        if(!m_mixing)
          publishLater();
      };
      p.layer = clip.layer();
      stacked = false;
    }
    else
    {
      removeNodes(p);
    }
  }
  if(!stacked)
    stackClips();
  return changed;
}

//! As the interface does: by layer, then the most recent above. Only what is out
//! of order moves.
void Component::stackClips()
{
  struct Placed
  {
    int32_t layer{};
    int32_t id{};
    Player* player{};
  };
  std::vector<Placed> all;
  all.reserve(m_players.size());
  for(auto& [id, p] : m_players)
    if(p.component)
      all.push_back({p.layer, id, &p});
  std::ranges::sort(all, {}, [](const Placed& c) { return std::pair{c.layer, c.id}; });

  int32_t next = 0;
  for(const auto& c : all)
  {
    auto& p = *c.player;
    if(!p.order || *p.order < next)
    {
      p.order = next;
      p.component->setOutput(node, next);
    }
    next = *p.order + 1;
  }
}

void Component::mixClips()
{
  // What a change of tempo or of length rounds
  constexpr int64_t rounded = ossia::flicks_per_millisecond<int64_t>;
  //! The whole of a fade, of which a clip that was cut has a part.
  struct Fade
  {
    TimeVal start, length;
    bool operator==(const Fade& other) const noexcept
    {
      return std::abs(start.impl - other.start.impl) <= rounded
             && std::abs(length.impl - other.length.impl) <= rounded;
    }
  };
  const auto fadeIn = [](const TrackClip& clip) -> Fade {
    const auto& s = clip.clip().settings();
    return {
        clip.start() - s.fadeInBefore, s.fadeInBefore + s.fadeIn + s.fadeInAfter};
  };
  const auto fadeOut = [](const TrackClip& clip) -> Fade {
    const auto& s = clip.clip().settings();
    const auto length = s.fadeOutBefore + s.fadeOut + s.fadeOutAfter;
    return {clip.end() + s.fadeOutAfter - length, length};
  };
  const auto playing = [&](const TrackClip& clip) -> Player* {
    const auto it = m_players.find(clip.id().val());
    return it != m_players.end() && it->second.component && it->second.order
                   && it->second.component->opacity()
               ? &it->second
               : nullptr;
  };

  ossia::flat_map<Player*, ossia::small_vector<std::pair<TimeVal, Player*>, 2>> mixed;
  for(const auto& in : process().clips)
  {
    const auto b
        = in.clip().settings().crossfade && !in.muted() ? playing(in) : nullptr;
    if(!b)
      continue;
    const auto fade = fadeIn(in);
    for(const auto& out : process().clips)
    {
      if(&out == &in || out.muted() || out.start() >= in.end()
         || out.end() <= in.start() || fadeOut(out) != fade)
        continue;
      const auto a = playing(out);
      if(!a)
        continue;
      if(*a->order < *b->order)
        mixed[a].emplace_back(in.start(), b);
      else
        mixed[b].emplace_back(out.start(), a);
    }
  }
  for(auto& [below, above] : mixed)
    std::ranges::sort(above, {}, [](const auto& c) { return c.first; });

  m_mixing = true;
  for(auto& [id, p] : m_players)
    if(p.component)
      p.component->setMixing(mixed.contains(&p));
  for(auto& [id, p] : m_players)
  {
    if(!p.component)
      continue;
    ClipComponent::Opacity::above_t above;
    if(const auto it = mixed.find(&p); it != mixed.end())
      for(std::size_t i = 0; i < std::min(above.size(), it->second.size()); i++)
        above[i] = it->second[i].second->component->opacity();
    p.component->setAbove(above);
  }
  m_mixing = false;
}

void Component::removeNodes(Player& p)
{
  if(!p.component)
    return;
  in_exec([track = std::static_pointer_cast<ossia::track>(m_ossia_process),
           clip = p.component->ossiaClip(), gcq_ptr = weak_gc]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    auto held = track->release(*clip);
    if(auto gcq = gcq_ptr.lock())
      gcq->enqueue(Execution::gc(std::move(held), std::move(clip)));
  });
  p.component->cleanup();
  p.component.reset();
  p.order.reset();
}

void Component::on_clipRemoving(const TrackClip& clip)
{
  auto it = m_players.find(clip.id().val());
  if(it == m_players.end())
    return;
  removeNodes(it->second);
  m_players.erase(it);
}

void Component::publishLater()
{
  if(std::exchange(m_publishing, true))
    return;
  QMetaObject::invokeMethod(this, [this] {
    if(m_publishing)
      publish();
  }, Qt::QueuedConnection);
}

void Component::publish()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  m_publishing = false;
  if(m_stopped)
    return;

  findNext();
  makeNodes();
  publishContent();
  system().setup.stackingChanged();
}

void Component::showBefore(
    const Execution::Context& ctx, const ShownValues& shown, ossia::time_value date)
{
  ossia::flat_map<const Process::ControlInlet*, const Shown*> last;
  for(const auto& v : shown)
  {
    if(v.date > date || (v.date == date && v.start))
      break;
    if(v.inlet)
      last[v.inlet.data()] = &v;
  }
  for(const auto& [inlet, v] : last)
    Execution::showExecuted(ctx, *v->inlet, v->value, v->event);
}

void Component::publishContent()
{
  mixClips();
  const auto& ctx = system();
  auto content = std::make_unique<ossia::track_content>();
  content->reserve(process().clips.size());
  auto shown = std::make_shared<ShownValues>();
  for(auto& clip : process().clips)
  {
    auto& p = player(clip);
    ossia::track_clip c{
        .player = p.component ? p.component->ossiaClip() : nullptr,
        .settings = ClipComponent::convert(clip.clip().settings(), ctx),
        .start = ctx.time(clip.start()),
        .muted = clip.muted(),
        .ends = p.ends->get()};
    if(p.until)
    {
      p.ends->limit(c.settings);
      c.until = p.until->infinite() ? ossia::time_value{ossia::Infinite}
                                    : ctx.time(*p.until);
    }
    if(!clip.muted())
    {
      p.startState->addTo(*content, *shown, c.start, true, c.ends);
      p.endState->addTo(*content, *shown, c.end(), false, c.ends);
      if(!c.player && !(clip.clip().startState().empty() && clip.clip().endState().empty()))
      {
        c.states = std::make_shared<ossia::clip_states>();
        p.startState->addTo(c.states->start);
        p.endState->addTo(c.states->end);
      }
    }
    content->add(std::move(c));
  }
  content->finish();
  if(!shown->empty())
  {
    std::ranges::stable_sort(*shown, {}, [](const Shown& v) {
      return std::pair{v.date, v.start};
    });
    content->restored = [&ctx, edit = ctx.weakEditionQueue(),
                         shown = std::shared_ptr<const ShownValues>{std::move(shown)}](
                            ossia::time_value at) {
      if(auto queue = edit.lock())
        queue->try_enqueue([&ctx, shown, at] {
          OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
          showBefore(ctx, *shown, at);
        });
    };
  }

  in_exec([track = std::static_pointer_cast<ossia::track>(m_ossia_process),
           content = std::move(content), gcq_ptr = weak_gc]() mutable {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
    track->swap_content(content);
    if(auto gcq = gcq_ptr.lock())
      gcq->enqueue(Execution::gc(std::move(content)));
  });
}

void Component::aboutToSeek(ossia::time_value date)
{
  if(m_stopped)
    return;
  const auto& ctx = system();
  const auto& track = process();
  m_sought = contentDate(date);

  if(track.clips.size() > few_clips && makeNodes())
    publishContent();

  for(auto& clip : track.clips)
  {
    const auto start = ctx.time(clip.start());
    if(m_sought < start || m_sought >= ctx.time(clip.end()))
      continue;
    const auto it = m_players.find(clip.id().val());
    if(it == m_players.end() || !it->second.component)
      continue;
    it->second.component->aboutToEnter(m_sought - start);
  }
}

void Component::reserveRequests(std::size_t count)
{
  ProcessComponent::reserveRequests(count);
  for(auto& [id, p] : m_players)
    if(p.component)
      p.component->reserveRequests(count);
}

void Component::on_timer()
{
  if(m_stopped || process().clips.size() <= few_clips)
    return;
  if(makeNodes())
    publishContent();
}

void Component::stop()
{
  for(auto& [id, p] : m_players)
    if(p.component)
      p.component->stop();
  ProcessComponent::stop();
}

void Component::cleanup()
{
  m_stopped = true;
  process().clips.removing.disconnect<&Component::on_clipRemoving>(this);
  for(auto& [id, p] : m_players)
    removeNodes(p);
  m_players.clear();
  if(m_shared)
    m_shared->cleanup();
  ProcessComponent::cleanup();
}
}
