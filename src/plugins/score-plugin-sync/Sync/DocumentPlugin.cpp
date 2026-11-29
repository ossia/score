#include "DocumentPlugin.hpp"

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
#include <QSettings>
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

std::optional<ossia::sync::smpte_time>
parseTime(const ossia::value& v, ossia::sync::frame_rate rate)
{
  return ossia::sync::parse_smpte(ossia::convert<std::string>(v), rate);
}

//! "17.5" or "17.5/2": a cue and its list
ossia::sync::msg::cue cueFrom(const ossia::value& v, ossia::sync::msg::cue_action a)
{
  ossia::sync::msg::cue c;
  c.action = a;
  const auto s = QString::fromStdString(ossia::convert<std::string>(v));
  const auto parts = s.split('/');
  if(!parts.isEmpty())
    c.number = ossia::sync::cue_id{parts[0].toStdString()};
  if(parts.size() > 1)
    c.list = ossia::sync::cue_id{parts[1].toStdString()};
  return c;
}

QString describe(const ossia::sync::message& m)
{
  using namespace ossia::sync;
  return std::visit(
      [](const auto& v) -> QString {
    using T = std::decay_t<decltype(v)>;
    if constexpr(std::is_same_v<T, msg::play>)
      return "play";
    else if constexpr(std::is_same_v<T, msg::stop>)
      return "stop";
    else if constexpr(std::is_same_v<T, msg::pause>)
      return "pause";
    else if constexpr(std::is_same_v<T, msg::resume>)
      return "resume";
    else if constexpr(std::is_same_v<T, msg::deferred_play>)
      return "deferred play";
    else if constexpr(std::is_same_v<T, msg::locate>)
      return QString::fromStdString("locate " + to_string(v.time));
    else if constexpr(std::is_same_v<T, msg::locate_quarters>)
      return QString("locate %1").arg(v.quarters);
    else if constexpr(std::is_same_v<T, msg::cue>)
    {
      static constexpr const char* names[]
          = {"go", "stop", "resume", "timed go", "load", "release", "go jam clock"};
      QString s = names[int(v.action)];
      if(!v.number.empty())
        s += " " + QString::fromUtf8(v.number.str, v.number.size);
      if(!v.list.empty())
        s += "/" + QString::fromUtf8(v.list.str, v.list.size);
      return s;
    }
    else if constexpr(std::is_same_v<T, msg::macro>)
      return QString("macro %1").arg(v.number);
    else if constexpr(std::is_same_v<T, msg::soft_key>)
      return QString("soft key %1").arg(v.number);
    else if constexpr(std::is_same_v<T, msg::show_load>)
      return QString("show %1").arg(v.number);
    else if constexpr(std::is_same_v<T, msg::set>)
      return QString("set %1 %2").arg(v.control).arg(v.value);
    else
      return "command";
  },
      m);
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
  // Two ticks after the slot was emptied, the audio thread no longer uses it;
  // without a tick for 200 ms, the engine is stopped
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
  std::vector<State::Address> bound;
  for(auto ts : context().document.findChildren<TimelineSync::Model*>())
    if(ts->role() != TimelineSync::Role::Follow)
      bound.push_back(ts->endpointAddress());
  for(auto& e : m_endpoints)
  {
    if(e->slot < 0)
      continue;
    const State::Address address{
        QStringLiteral("score"), {QStringLiteral("sync"), e->device, e->kind}};
    const bool lead
        = e->settings.send && !ossia::contains(bound, address);
    if(lead != e->lead)
    {
      e->lead = lead;
      action->setLead(e->slot, lead);
    }
  }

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
  if(a.device != QStringLiteral("score") || a.path.size() < 3
     || a.path[0] != QStringLiteral("sync"))
    return std::nullopt;
  return std::make_pair(a.path[1], a.path[2]);
}

const DocumentPlugin::Endpoint*
DocumentPlugin::endpoint(const QString& device, const QString& kind) const noexcept
{
  for(auto& e : m_endpoints)
    if(e->device == device && e->kind == kind)
      return e.get();
  return nullptr;
}

void DocumentPlugin::remove(const QString& device)
{
  auto root = scoreRoot();
  for(auto it = m_endpoints.begin(); it != m_endpoints.end();)
  {
    if((*it)->device == device)
    {
      release(**it);
      it = m_endpoints.erase(it);
    }
    else
      ++it;
  }
  if(root)
    if(auto sync = ossia::net::find_node(*root, "/sync"))
      if(auto dev = sync->find_child(device.toStdString()))
        sync->remove_child(*dev);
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
  auto& audio = context().app.settings<Audio::Settings::Model>();
  QSettings set;
  if(!set.value("Sync/JackTransportMigrated", false).toBool())
  {
    set.setValue("Sync/JackTransportMigrated", true);
    const auto old = audio.getJackTransport();
    const bool has_row = ossia::any_of(
        dev.settings().sync, [](const auto& s) { return s.kind == "jack"; });
    if(old != ExternalTransport::None && !has_row)
    {
      auto s = dev.settings();
      s.sync.push_back(
          {"jack", true, true,
           {{"mode", old == ExternalTransport::Master ? "lead" : "follow"}}});
      dev.updateSettings(s);
    }
  }

  auto mode = ExternalTransport::None;
  if(auto f = context().app.interfaces<EndpointFactoryList>().byKind("jack"))
    for(const auto& s : dev.settings().sync)
      if(s.kind == "jack" && (s.receive || s.send))
        mode = f->option(s, "mode") == "lead" ? ExternalTransport::Master
                                              : ExternalTransport::Client;
  if(audio.getJackTransport() != mode)
  {
    audio.setJackTransport(mode);
#if defined(OSSIA_AUDIO_JACK)
    auto& engine = context().app.guiApplicationPlugin<Audio::ApplicationPlugin>();
    if(audio.getDriver() == Audio::JackFactory::static_concreteKey() && engine.audio
       && engine.audio->running())
      audio.changed();
#endif
  }
}

void DocumentPlugin::rebuild(Device::DeviceInterface& dev)
{
  const QString name = dev.settings().name;
  remove(name);

  // The endpoints are made from the device's ossia tree: again whenever it is
  // made again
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

  auto root = scoreRoot();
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

    if(root)
    {
      auto& node = ossia::net::find_or_create_node(
          *root, "/sync/" + name.toStdString() + "/" + s.kind.toStdString());
      e->node = &node;
      if(f->isClock() && set.receive)
      {
        e->position = makeParameter(
            node, "position", ossia::val_type::FLOAT, ossia::access_mode::GET);
        e->running = makeParameter(
            node, "running", ossia::val_type::BOOL, ossia::access_mode::GET);
        if(f->domain() == ossia::sync::time_domain::seconds)
          e->smpte = makeParameter(
              node, "smpte", ossia::val_type::STRING, ossia::access_mode::GET);
        else
          e->tempo = makeParameter(
              node, "tempo", ossia::val_type::FLOAT, ossia::access_mode::GET);
      }
      if(!f->isClock() && set.receive)
        e->received = makeParameter(
            node, "received", ossia::val_type::STRING, ossia::access_mode::GET);
      if(set.send && e->ep)
        createCommandParameters(*e);
    }
    m_endpoints.push_back(std::move(e));
  }
}

void DocumentPlugin::createCommandParameters(Endpoint& e)
{
  using namespace ossia::sync;
  auto ep = e.ep;
  auto& node = *e.node;
  const uint8_t device = uint8_t(
      std::clamp(e.factory->option(e.settings, "device").toInt(), 0, 127));
  const auto rate = ossia::sync::frame_rate::fps_25;

  auto impulse = [&](const char* name, message m) {
    auto p = makeParameter(node, name, ossia::val_type::IMPULSE, ossia::access_mode::SET);
    p->add_callback([ep, device, m](const ossia::value&) { ep->send_command({device, m}); });
  };
  auto cue = [&](const char* name, msg::cue_action a) {
    auto p = makeParameter(node, name, ossia::val_type::STRING, ossia::access_mode::SET);
    p->add_callback([ep, device, a](const ossia::value& v) {
      ep->send_command({device, cueFrom(v, a)});
    });
  };
  auto number = [&](const char* name, auto make) {
    auto p = makeParameter(node, name, ossia::val_type::INT, ossia::access_mode::SET);
    p->add_callback([ep, device, make](const ossia::value& v) {
      ep->send_command({device, make(ossia::convert<int>(v))});
    });
  };

  if(e.kind == "mmc")
  {
    impulse("play", msg::play{});
    impulse("stop", msg::stop{});
    impulse("pause", msg::pause{});
    impulse("record", msg::record_start{});
    auto p = makeParameter(node, "locate", ossia::val_type::STRING, ossia::access_mode::SET);
    p->add_callback([ep, device, rate](const ossia::value& v) {
      if(auto t = parseTime(v, rate))
        ep->send_command({device, msg::locate{*t}});
    });
  }
  else if(e.kind == "msc")
  {
    cue("go", msg::cue_action::go);
    cue("stop", msg::cue_action::stop);
    cue("resume", msg::cue_action::resume);
    cue("load", msg::cue_action::load);
    cue("release", msg::cue_action::release);
    number("fire", [](int n) { return message{msg::macro{n}}; });
    impulse("all_off", msg::show{msg::show_action::all_off, {}});
    impulse("restore", msg::show{msg::show_action::restore, {}});
    impulse("reset", msg::show{msg::show_action::reset, {}});
  }
  else if(e.kind == "osc")
  {
    impulse("play", msg::play{});
    impulse("stop", msg::stop{});
    impulse("pause", msg::pause{});
    impulse("resume", msg::resume{});
    cue("go", msg::cue_action::go);
    cue("load", msg::cue_action::load);
    auto p = makeParameter(node, "locate", ossia::val_type::STRING, ossia::access_mode::SET);
    p->add_callback([ep, device, rate](const ossia::value& v) {
      if(auto t = parseTime(v, rate))
        ep->send_command({device, msg::locate{*t}});
    });
  }
  else if(e.kind == "artnet-trigger")
  {
    number("macro", [](int n) { return message{msg::macro{n}}; });
    number("soft_key", [](int n) { return message{msg::soft_key{n}}; });
    number("show", [](int n) { return message{msg::show_load{n}}; });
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

void DocumentPlugin::publish(Endpoint& e)
{
  if(!e.ep || !(e.position || e.running))
    return;
  const auto s = e.ep->source();
  if(!s.valid)
    return;
  const auto now = ossia::sync::host_now_ns();
  const bool running = s.running && (now - s.host_ns) < int64_t(100'000'000);
  const double pos = s.position_at(running ? now : s.host_ns);
  auto set = [](ossia::net::parameter_base* p, ossia::value v) {
    if(p && p->value() != v)
      p->push_value(std::move(v));
  };
  set(e.position, float(pos));
  set(e.running, running);
  if(e.smpte)
    set(e.smpte, ossia::sync::to_string(ossia::sync::from_seconds(pos, s.rate)));
  if(e.tempo)
    set(e.tempo, float(s.tempo));
}

void DocumentPlugin::poll()
{
  for(auto& e : m_endpoints)
  {
    if(!e->ep)
      continue;
    publish(*e);
    ossia::sync::addressed_message m;
    while(e->ep->pop_command(m))
    {
      if(e->settings.receive)
        route(*e, m);
    }
  }
}

void DocumentPlugin::route(const Endpoint& e, const ossia::sync::addressed_message& am)
{
  using namespace ossia::sync;
  if(e.received)
    e.received->push_value(describe(am.msg).toStdString());

  // A clock's own Start / Stop / locate only move the transport through a
  // Timeline Sync process: its positions are already those of the chase.
  if(e.factory->isClock())
    return;

  auto root = scoreRoot();
  if(!root)
    return;
  auto write = [&](const char* path, ossia::value v) {
    if(auto n = ossia::net::find_node(*root, path))
      if(auto p = n->get_parameter())
        p->push_value(std::move(v));
  };
  auto from_here = [&](transport_event ev) {
    if(e.settings.send && e.ep)
      e.ep->expect_echo(ev, host_now_ns());
  };

  std::visit(
      [&](const auto& v) {
    using T = std::decay_t<decltype(v)>;
    if constexpr(
        std::is_same_v<T, msg::play> || std::is_same_v<T, msg::resume>
        || std::is_same_v<T, msg::deferred_play>)
    {
      from_here(transport_event::started);
      write("/play", true);
    }
    else if constexpr(std::is_same_v<T, msg::pause>)
    {
      from_here(transport_event::stopped);
      write("/play", false);
    }
    else if constexpr(std::is_same_v<T, msg::stop>)
    {
      from_here(transport_event::stopped);
      write("/stop", ossia::impulse{});
    }
    else if constexpr(std::is_same_v<T, msg::locate>)
    {
      from_here(transport_event::located);
      write("/transport", float(to_seconds(v.time) * 1000.));
    }
    else if constexpr(std::is_same_v<T, msg::cue>)
    {
      if(v.action != msg::cue_action::go && v.action != msg::cue_action::timed_go
         && v.action != msg::cue_action::go_jam_clock)
        return;
      if(v.number.empty())
        return;
      const std::string number{v.number.view()};
      if(!v.list.empty())
      {
        const std::string path
            = "/triggers/" + std::string{v.list.view()} + "/" + number;
        if(ossia::net::find_node(*root, path))
        {
          write(path.c_str(), ossia::impulse{});
          return;
        }
      }
      write(("/triggers/" + number).c_str(), ossia::impulse{});
    }
  },
      am.msg);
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
  for(auto& proc : doc->baseInterval().processes)
  {
    auto ts = qobject_cast<const TimelineSync::Model*>(&proc);
    if(!ts || ts->role() != TimelineSync::Role::Follow)
      continue;
    auto key = parseAddress(ts->endpointAddress());
    if(!key)
      continue;
    auto e = endpoint(key->first, key->second);
    if(!e || !e->ep)
      continue;
    // A start announced for later: the execution starts on its sample
    if(const auto at = e->ep->take_scheduled_start(); at > ossia::sync::host_now_ns())
    {
      if(!ossia::convert<bool>(running->get_parameter()->value()))
        if(auto exec = context().findPlugin<Execution::DocumentPlugin>())
        {
          exec->scheduleStart(at);
          m_clockRunning = true;
          if(auto play = ossia::net::find_node(*root, "/play"))
            if(auto p = play->get_parameter())
              p->push_value(true);
        }
      return;
    }
    const auto s = e->ep->source();
    if(s.valid && s.running
       && ossia::sync::host_now_ns() - s.host_ns < int64_t(100'000'000))
    {
      clock = true;
      break;
    }
  }

  // A stop while the clock runs holds until the clock starts again
  const bool started = clock && !m_clockRunning;
  m_clockRunning = clock;
  if(!started || ossia::convert<bool>(running->get_parameter()->value()))
    return;
  if(auto play = ossia::net::find_node(*root, "/play"))
    if(auto p = play->get_parameter())
      p->push_value(true);
}
}
