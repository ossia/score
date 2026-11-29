#include "DocumentPlugin.hpp"

#include <Sync/BuiltinEndpoints.hpp>

#include <Device/Protocol/DeviceInterface.hpp>
#include <Device/Protocol/ProtocolList.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Audio/Settings/Model.hpp>
#if __has_include(<Audio/JackInterface.hpp>)
#include <Audio/JackInterface.hpp>
#endif

#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Scenario/Application/Menus/MusicalPosition.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <LocalTree/LocalTreeDocumentPlugin.hpp>
#include <Sync/EndpointFactory.hpp>
#include <Sync/Clock.hpp>
#include <Sync/HubAction.hpp>
#include <Sync/ProjectSettings.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Sync/TimelineSync/Model.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/document/DocumentInterface.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/network/base/node.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QDebug>
#include <QTimerEvent>

#include <chrono>
#include <thread>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Sync::DocumentPlugin)

namespace Sync
{
namespace
{
ossia::net::parameter_base*
makeParameter(ossia::net::node_base& parent, const char* name, ossia::val_type t,
              ossia::access_mode access)
{
  auto& node = ossia::net::find_or_create_node(parent, name);
  auto p = node.create_parameter(t);
  p->set_access(access);
  return p;
}

State::Address addressOf(const QString& device, const ossia::net::node_base& n)
{
  State::Address a{device, {}};
  for(auto cur = &n; cur && cur->get_parent(); cur = cur->get_parent())
    a.path.prepend(QString::fromStdString(cur->get_name()));
  return a;
}

//! Tells the device explorer about nodes added to a device that does not
//! report them itself, parents first
void announce(Device::DeviceInterface& dev, const ossia::net::node_base& n)
{
  dev.pathAdded(addressOf(dev.settings().name, n));
  for(auto& c : n.children())
    announce(dev, *c);
}

//! A timecode's rate option, or the project's
ossia::sync::frame_rate optionRate(
    const EndpointFactory& f, const Device::SyncEndpointSettings& s,
    ossia::sync::frame_rate project)
{
  for(const auto& o : f.options())
    if(o.key == QStringLiteral("fps"))
      return timecodeRate(f.option(s, "fps"));
  return project;
}

}

DocumentPlugin::DocumentPlugin(const score::DocumentContext& ctx, QObject* parent)
    : score::DocumentPlugin{ctx, "Sync::DocumentPlugin", parent}
{
  auto& list = ctx.plugin<Explorer::DeviceDocumentPlugin>().list();
  for(auto dev : list.devices())
    rebuild(*dev);
  if(auto audio = list.audioDevice())
    rebuild(*audio);
  connect(&list, &Device::DeviceList::deviceAdded, this, [this](auto* dev) {
    rebuild(*dev);
  });
  connect(&list, &Device::DeviceList::deviceRemoved, this, [this](auto* dev) {
    if(auto it = m_watched.find(dev); it != m_watched.end())
    {
      for(auto& c : *it)
        disconnect(c);
      m_watched.erase(it);
    }
    remove(dev->settings().name);
  });
  if(auto root = scoreRoot())
  {
    using ossia::val_type;
    constexpr auto get = ossia::access_mode::GET;
    m_transport.position = makeParameter(*root, "position", val_type::FLOAT, get);
    m_transport.smpte = makeParameter(*root, "smpte", val_type::STRING, get);
    m_transport.bar = makeParameter(*root, "bar", val_type::INT, get);
    m_transport.beat = makeParameter(*root, "beat", val_type::INT, get);
    m_transport.subdivision = makeParameter(*root, "subdivision", val_type::INT, get);
    m_transport.tempo = makeParameter(*root, "tempo", val_type::FLOAT, get);
    m_transport.speed = makeParameter(*root, "speed", val_type::FLOAT, get);
  }
  m_timer = startTimer(10);
}

ossia::sync::frame_rate DocumentPlugin::frameRate() const noexcept
{
  if(auto p = context().findPlugin<ProjectSettings::Model>())
    return p->rate();
  return ossia::sync::frame_rate::fps_25;
}

double DocumentPlugin::startOffset() const noexcept
{
  if(auto p = context().findPlugin<ProjectSettings::Model>())
    return p->startOffset();
  return 0.;
}

void DocumentPlugin::setBindingStatus(
    const Id<Process::ProcessModel>& process,
    std::shared_ptr<ossia::sync::binding_status> status)
{
  for(auto it = m_statuses.begin(); it != m_statuses.end(); ++it)
  {
    if(it->first == process)
    {
      if(status)
        it->second = std::move(status);
      else
        m_statuses.erase(it);
      return;
    }
  }
  if(status)
    m_statuses.emplace_back(process, std::move(status));
}

ossia::sync::chase_state DocumentPlugin::clockState() const noexcept
{
  auto exec = context().findPlugin<Execution::DocumentPlugin>();
  if(!exec || !exec->isPlaying())
    return ossia::sync::chase_state::waiting;
  if(auto ts = rootClock(context()))
    for(const auto& [id, st] : m_statuses)
      if(id == ts->id())
        return st->state.load(std::memory_order_relaxed);
  return ossia::sync::chase_state::waiting;
}

void DocumentPlugin::publishTransport()
{
  if(!m_transport.position)
    return;
  auto action = HubAction::instance();
  auto exec = context().findPlugin<Execution::DocumentPlugin>();
  if(!action || !exec)
    return;

  auto set = [](ossia::net::parameter_base* p, ossia::value v) {
    if(p->value() != v)
      p->push_value(std::move(v));
  };
  if(!exec->isPlaying())
  {
    if(m_lastTicks != -1)
    {
      m_lastTicks = -1;
      set(m_transport.position, 0.f);
      set(m_transport.smpte,
          ossia::sync::to_string(ossia::sync::from_seconds(startOffset(), frameRate())));
      set(m_transport.bar, 1);
      set(m_transport.beat, 1);
      set(m_transport.subdivision, 1);
      set(m_transport.speed, 0.f);
    }
    return;
  }

  const auto snap = action->snapshot();
  if(snap.ticks == m_lastTicks)
    return;
  m_lastTicks = snap.ticks;
  const auto& tl = snap.timeline;
  set(m_transport.position, float(tl.seconds));
  set(m_transport.smpte,
      ossia::sync::to_string(
          ossia::sync::from_seconds(tl.seconds + startOffset(), frameRate())));

  const TimeVal date{int64_t(tl.seconds * ossia::flicks_per_second<double>)};
  static const std::array<std::pair<TimeVal, ossia::time_signature>, 0> none;
  auto doc = score::IDocument::try_get<Scenario::ScenarioDocumentModel>(context().document);
  const auto pos = doc && !doc->closing()
                       ? Scenario::musicalPosition(doc->baseInterval().timeSignatureMap(), date)
                       : Scenario::musicalPosition(none, date);
  set(m_transport.bar, int(pos.bar + 1));
  set(m_transport.beat, pos.pulse + 1);
  set(m_transport.subdivision, pos.subdivision + 1);
  set(m_transport.tempo, float(tl.tempo));
  set(m_transport.speed, float(snap.speed));
}

DocumentPlugin::~DocumentPlugin()
{
  if(m_timer)
    killTimer(m_timer);
  for(auto& e : m_endpoints)
    release(*e);
  m_endpoints.clear();
  collect(true);
}

void DocumentPlugin::release(Endpoint& e)
{
  if(e.ep)
    e.ep->detach();
  if(e.slot < 0)
    return;
  auto action = HubAction::instance();
  if(!action)
    return;
  action->removeSlot(e.slot);
  e.slot = -1;
  m_released.push_back({e.ep, action->ticks(), ossia::sync::host_now_ns()});
}

void DocumentPlugin::collect(bool wait)
{
  auto action = HubAction::instance();
  if(!action)
  {
    m_released.clear();
    return;
  }
  const auto deadline = ossia::sync::host_now_ns() + int64_t(200'000'000);
  do
  {
    const auto ticks = action->ticks();
    const auto now = ossia::sync::host_now_ns();
    std::erase_if(m_released, [&](const Released& r) {
      return ticks >= r.ticks + 2 || (ticks == r.ticks && now - r.ns > 200'000'000);
    });
    if(!wait || m_released.empty())
      return;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  } while(ossia::sync::host_now_ns() < deadline);
  m_released.clear();
}

void DocumentPlugin::watchLocks()
{
  using ossia::sync::chase_state;
  const auto now = ossia::sync::host_now_ns();
  for(const auto& [id, status] : m_statuses)
  {
    if(!status)
      continue;
    auto it = ossia::find_if(m_lockWatch, [&](const auto& w) { return w.process == id; });
    if(it == m_lockWatch.end())
    {
      m_lockWatch.push_back({id, status->state.load(), 0});
      continue;
    }
    const auto state = status->state.load();
    if(it->state == chase_state::locked
       && (state == chase_state::freewheel || state == chase_state::waiting)
       && now - it->warned_ns > 2'000'000'000)
    {
      it->warned_ns = now;
      QString clock = tr("a clock");
      for(auto ts : context().document.findChildren<TimelineSync::Model*>())
        if(ts->id() == id)
          clock = ts->endpointAddress().toString();
      qWarning().noquote() << tr("Sync: lost %1").arg(clock);
    }
    it->state = state;
  }
}

void DocumentPlugin::updateIndicators()
{
  QString clock;
  if(auto ts = rootClock(context()))
    if(auto key = parseAddress(ts->endpointAddress()))
      clock = key->first;
  auto update = [&](Device::DeviceInterface& dev) {
    const auto name = dev.settings().name;
    Device::DeviceInterface::SyncIndicators ind;
    ind.clock = !clock.isEmpty() && name == clock;
    ind.sends = ossia::any_of(m_endpoints, [&](const auto& e) {
      return e->device == name && e->ep && e->settings.send;
    });
    dev.setSyncIndicators(ind);
  };
  auto& list = context().plugin<Explorer::DeviceDocumentPlugin>().list();
  for(auto dev : list.devices())
    update(*dev);
  if(auto audio = list.audioDevice())
    update(*audio);
}

void DocumentPlugin::updateLeads()
{
  auto action = HubAction::instance();
  if(!action)
    return;
  auto exec = context().findPlugin<Execution::DocumentPlugin>();
  if(exec && exec->isPlaying())
    action->setPlayingDocument(&context().document);
}

void DocumentPlugin::on_documentClosing()
{
  if(m_timer)
  {
    killTimer(m_timer);
    m_timer = 0;
  }
  for(auto& e : m_endpoints)
    release(*e);
  m_endpoints.clear();
  collect(true);
}

ossia::net::node_base* DocumentPlugin::scoreRoot() const
{
  if(auto lt = context().findPlugin<LocalTree::DocumentPlugin>())
    return &lt->device().get_root_node();
  return nullptr;
}

std::optional<std::pair<QString, QString>>
DocumentPlugin::parseAddress(const State::Address& a) noexcept
{
  if(a.device.isEmpty() || a.path.isEmpty())
    return std::nullopt;
  return std::make_pair(a.device, a.path[0]);
}

const DocumentPlugin::Endpoint*
DocumentPlugin::endpoint(const QString& device, const QString& node) const noexcept
{
  for(auto& e : m_endpoints)
    if(e->device == device && e->factory->nodeName() == node)
      return e.get();
  return nullptr;
}

State::Address DocumentPlugin::address(const Endpoint& e) noexcept
{
  return State::Address{e.device, {e.factory->nodeName()}};
}

void DocumentPlugin::remove(const QString& device)
{
  auto dev = context().plugin<Explorer::DeviceDocumentPlugin>().list().findDevice(device);
  for(auto it = m_endpoints.begin(); it != m_endpoints.end();)
  {
    if((*it)->device == device)
    {
      if(dev && (*it)->nodes && (*it)->nodes->node())
        dev->pathRemoved(addressOf(device, *(*it)->nodes->node()));
      release(**it);
      it = m_endpoints.erase(it);
    }
    else
      ++it;
  }
}

const UuidKey<Device::ProtocolFactory>& DocumentPlugin::audioProtocolKey() noexcept
{
  static const auto k = UuidKey<Device::ProtocolFactory>::fromString(
      QStringLiteral("2835e6da-9b55-4029-9802-e1c817acbdc1"));
  return k;
}

void DocumentPlugin::applyJackTransport(Device::DeviceInterface& dev)
{
  using Audio::Settings::ExternalTransport;
  std::optional<ExternalTransport> mode;
  if(auto f = context().app.interfaces<EndpointFactoryList>().byKind("jack"))
    for(const auto& s : dev.settings().sync)
      if(s.kind == "jack" && (s.receive || s.send))
        mode = f->option(s, "mode") == "lead" ? ExternalTransport::Master
                                              : ExternalTransport::Client;
  context().app.guiApplicationPlugin<Audio::ApplicationPlugin>().setDocumentJackTransport(
      context().document, mode);
}

void DocumentPlugin::rebuild(Device::DeviceInterface& dev)
{
  const QString name = dev.settings().name;
  remove(name);

  if(!m_watched.contains(&dev))
    m_watched.insert(
        &dev,
        {connect(
             &dev, &Device::DeviceInterface::deviceChanged, this,
             [this, d = &dev](ossia::net::device_base* old, auto) {
           if(old)
           {
             remove(d->settings().name);
             collect(true);
           }
           rebuild(*d);
         }),
         connect(&dev, &Device::DeviceInterface::deviceClearing, this, [this, d = &dev](auto) {
           remove(d->settings().name);
           collect(true);
         })});

  if(dev.settings().protocol == audioProtocolKey())
    applyJackTransport(dev);

  auto& factories = context().app.interfaces<EndpointFactoryList>();
  Device::SyncDirections dirs;
  if(auto proto = context().app.interfaces<Device::ProtocolFactoryList>().get(
         dev.settings().protocol))
    dirs = proto->syncDirections(dev.settings());
  for(const auto& s : dev.settings().sync)
  {
    auto f = factories.byKind(s.kind);
    if(!f || !f->supports(dev.settings().protocol))
      continue;
    auto set = s;
    set.receive = set.receive && dirs.receive && f->canReceive(dev.settings().protocol);
    set.send = set.send && dirs.send && f->canSend(dev.settings().protocol);
    if(!set.receive && !set.send)
      continue;
    auto e = std::make_unique<Endpoint>();
    e->device = name;
    e->kind = s.kind;
    e->factory = f;
    e->settings = set;
    e->ep = f->make(dev, set);
    if(e->ep)
      if(auto action = HubAction::instance())
        e->slot = action->addSlot(e->ep.get(), &context().document, false);

    const bool clock_nodes = f->isClock() && set.receive && f->clockNodes();
    const bool command_nodes = !ossia::sync::command_nodes(f->commands()).empty();
    if(e->ep && (clock_nodes || command_nodes))
      if(auto d = dev.getDevice())
        e->nodes = std::make_unique<ossia::sync::endpoint_nodes>(
            d->get_root_node(), e->ep,
            ossia::sync::endpoint_nodes_options{
                .name = f->nodeName().toStdString(),
                .commands = f->commands(),
                .clock = clock_nodes,
                .send = set.send,
                .receive = set.receive,
                .rate = optionRate(*f, set, frameRate()),
                .device = uint8_t(std::clamp(f->option(set, "device").toInt(), 0, 127))});
    if(e->nodes && e->nodes->node())
      announce(dev, *e->nodes->node());
    m_endpoints.push_back(std::move(e));
  }
}

void DocumentPlugin::timerEvent(QTimerEvent*)
{
  poll();
  if(m_timerTicks++ % 10 == 0)
  {
    updateLeads();
    updateIndicators();
    watchLocks();
    collect(false);
  }
  armedStart();
  publishTransport();
}

void DocumentPlugin::poll()
{
  for(auto& e : m_endpoints)
    if(e->nodes)
      e->nodes->poll();
}

void DocumentPlugin::armedStart()
{
  auto root = scoreRoot();
  if(!root)
    return;
  auto running = ossia::net::find_node(*root, "/running");
  if(!running || !running->get_parameter())
    return;

  auto doc = score::IDocument::try_get<Scenario::ScenarioDocumentModel>(context().document);
  if(!doc)
    return;
  bool clock = false;
  bool stopped = false;
  for(auto& proc : doc->baseInterval().processes)
  {
    auto ts = qobject_cast<const TimelineSync::Model*>(&proc);
    if(!ts || ts->role() == TimelineSync::Role::Lead)
      continue;
    auto key = parseAddress(ts->endpointAddress());
    if(!key)
      continue;
    auto e = endpoint(key->first, key->second);
    if(!e || !e->ep)
      continue;
    if(const auto at = e->ep->take_scheduled_start(); at > ossia::sync::host_now_ns())
    {
      if(!ossia::convert<bool>(running->get_parameter()->value()))
        if(auto exec = context().findPlugin<Execution::DocumentPlugin>())
        {
          exec->scheduleStart(at);
          m_clockRunning = true;
          m_heldUntil = at;
          if(auto play = ossia::net::find_node(*root, "/play"))
            if(auto p = play->get_parameter())
              p->push_value(true);
        }
      return;
    }
    if(!e->ep->carries_transport())
      continue;
    const auto s = e->ep->source();
    if(!s.valid || ossia::sync::host_now_ns() - s.host_ns >= int64_t(100'000'000))
      continue;
    if(s.running)
    {
      clock = true;
      break;
    }
    if(e->factory->peer())
      stopped = true;
  }

  const bool started = clock && !m_clockRunning;
  const bool ended
      = stopped && !clock && m_clockRunning && ossia::sync::host_now_ns() > m_heldUntil;
  m_clockRunning = clock;
  const bool playing = ossia::convert<bool>(running->get_parameter()->value());
  if(started && !playing)
  {
    if(auto play = ossia::net::find_node(*root, "/play"))
      if(auto p = play->get_parameter())
        p->push_value(true);
  }
  else if(ended && playing)
  {
    if(auto stop = ossia::net::find_node(*root, "/stop"))
      if(auto p = stop->get_parameter())
        p->push_value(ossia::impulse{});
  }
}
}
