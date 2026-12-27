#include "LanePorts.hpp"

#include <Process/Dataflow/PortFactory.hpp>

#include <Clips/ClipPorts.hpp>
#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Commands/Edit.hpp>
#include <Clips/Commands/Forwarding.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/Operations.hpp>

#include <score/model/EntitySerialization.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <ossia/detail/algorithms.hpp>

#include <algorithm>

namespace Clips::Launcher
{
QString outletName(const QString& lane, Process::PortType type, bool first)
{
  return first ? lane : lane + ' ' + Process::portTypeKey(type);
}

QString outerName(const QString& lane, const QString& inside)
{
  return lane + ' ' + inside;
}

QString nameInside(const QString& lane, const QString& inlet)
{
  const auto prefix = lane + ' ';
  return inlet.size() > prefix.size() && inlet.startsWith(prefix)
             ? inlet.mid(prefix.size())
             : inlet;
}

LanePorts::LanePorts(Model& launcher, Process::Inlets& in, Process::Outlets& out)
    : UserPortList{launcher, in, out}
    , m_launcher{launcher}
{
}

LanePorts::~LanePorts() = default;

Process::Outlet*
LanePorts::find(const Id<Lane>& lane, Process::PortType type) const noexcept
{
  for(auto o : outlets())
    if(o->type() == type && laneOf(*o) == lane)
      return o;
  return nullptr;
}

Process::Outlets LanePorts::of(const Id<Lane>& lane) const
{
  Process::Outlets res;
  for(auto o : outlets())
    if(laneOf(*o) == lane)
      res.push_back(o);
  return res;
}

Process::Outlets LanePorts::forwardedBy(const Id<Lane>& lane) const
{
  Process::Outlets res;
  for(const auto o : outlets())
    if(!isInClips(*o) && laneOf(*o) == lane)
      res.push_back(o);
  return res;
}

std::vector<Process::Port*>
LanePorts::inClipsOf(const Id<Lane>& lane, bool input) const
{
  auto res = portsInClips(*this, input);
  std::erase_if(res, [&](const auto* p) { return laneOf(*p) != lane; });
  return res;
}

Process::Inlets LanePorts::inletsOf(const Id<Lane>& lane) const
{
  Process::Inlets res;
  for(auto in : inlets())
    if(laneOf(*in) == lane)
      res.push_back(in);
  return res;
}

Process::Signals LanePorts::signalsOf(const Id<Lane>& lane) const noexcept
{
  Process::Signals res;
  for(const auto& [port, l] : m_lanes)
  {
    if(l != lane)
      continue;
    if(qobject_cast<const Process::Inlet*>(port))
      res.addIn(port->type());
    else
      res.addOut(port->type());
  }
  return res;
}

std::optional<Id<Lane>> LanePorts::laneOf(const Process::Port& port) const noexcept
{
  const auto it
      = ossia::find_if(m_lanes, [&](const auto& p) { return p.first == &port; });
  return it != m_lanes.end() ? std::optional{it->second} : std::nullopt;
}

bool LanePorts::canAdd(bool input, Process::PortType type) const noexcept
{
  if(input || type == Process::PortType::Message)
    return !m_launcher.lanes().empty();
  return ossia::contains(types, type)
         && ossia::any_of(
             m_launcher.lanes(), [&](const Lane& l) { return !find(l.id, type); });
}

score::Command*
LanePorts::makeAdd(bool input, Process::PortType type, QString name) const
{
  if(!canAdd(input, type))
    return nullptr;
  if(input || type == Process::PortType::Message)
    return makeAdd(m_launcher.lanes().front().id, input, type, std::move(name));
  const auto lacks = [&](const Lane& l) { return !find(l.id, type); };
  const auto plays = [&](const Lane& l) {
    return ossia::any_of(m_launcher.clips, [&](const LauncherClip& c) {
      return c.lane() == l.id && leaves(c.content(), type);
    });
  };
  const auto& lanes = m_launcher.lanes();
  auto it = ossia::find_if(lanes, [&](const Lane& l) { return lacks(l) && plays(l); });
  if(it == lanes.end())
    it = ossia::find_if(lanes, lacks);

  return makeAdd(it->id, false, type, std::move(name));
}

score::Command* LanePorts::makeAdd(
    const Id<Lane>& lane, bool input, Process::PortType type, QString name) const
{
  EditBuilder edit{m_launcher.context()};
  if(input)
    edit.addInlet(m_launcher, lane, type, std::move(name));
  else
    edit.addOutlet(m_launcher, lane, type, std::move(name));
  return new Command::EditLanes{edit.finish()};
}

std::vector<Process::UserPorts::NewPort> LanePorts::newInlets(const Id<Lane>& lane) const
{
  std::vector<NewPort> res;
  for(const auto type :
      {Process::PortType::Audio, Process::PortType::Midi, Process::PortType::Message,
       Process::PortType::Texture, Process::PortType::Geometry})
    res.push_back({Process::portTypeKey(type), [this, lane, type] {
      return makeAdd(lane, true, type, {});
    }});
  return res;
}

std::optional<Id<Lane>> LanePorts::laneAround(const QObject& inside) const noexcept
{
  for(auto p = &inside; p && p != &m_launcher; p = p->parent())
    if(const auto clip = qobject_cast<const LauncherClip*>(p);
       clip && clip->parent() == &m_launcher)
      return clip->lane();
  return std::nullopt;
}

const Process::Inlet*
LanePorts::output(const QObject& inside, Process::PortType type) const noexcept
{
  const auto clip = clipAround(inside);
  return clip ? Clips::output(*clip, type) : nullptr;
}

Process::Inlets LanePorts::inletsFor(const QObject& inside) const
{
  const auto lane = laneAround(inside);
  return lane ? inletsOf(*lane) : Process::Inlets{};
}

std::vector<Process::UserPorts::NewPort>
LanePorts::newInletsFor(const QObject& inside) const
{
  const auto lane = laneAround(inside);
  if(!lane)
    return {};
  auto res = newInlets(*lane);
  offerFade(res, inside);
  return res;
}

score::Command* LanePorts::makeInletFor(
    const QObject& inside, Process::PortType type, QString name) const
{
  const auto lane = laneAround(inside);
  return lane ? makeAdd(*lane, true, type, std::move(name)) : nullptr;
}

std::vector<Process::UserPorts::NewPort>
LanePorts::newOutletsFor(const QObject& inside) const
{
  const auto lane = laneAround(inside);
  if(!lane)
    return {};
  std::vector<NewPort> res;
  const auto offer = [&](Process::PortType type) {
    res.push_back({Process::portTypeKey(type), [this, lane = *lane, type] {
      return makeAdd(lane, false, type, {});
    }});
  };
  for(const auto type : types)
    if(!find(*lane, type))
      offer(type);
  offer(Process::PortType::Message);
  return res;
}

score::Command* LanePorts::makeOutletFor(
    const QObject& inside, Process::PortType type, QString name) const
{
  const auto lane = laneAround(inside);
  return lane ? makeAdd(*lane, false, type, std::move(name)) : nullptr;
}

bool LanePorts::canAddFor(
    const QObject& inside, bool input, Process::PortType type) const noexcept
{
  const auto lane = laneAround(inside);
  return lane && (input || type == Process::PortType::Message || !find(*lane, type));
}

std::vector<Process::Port*> LanePorts::counterparts(const Process::Port& port) const
{
  std::vector<Process::Port*> res;
  const auto lane = laneOf(port);
  for(auto& clip : m_launcher.clips)
    if(lane == clip.lane())
      if(const auto inner = findPort(clip.clip(), port, m_launcher.context()))
        res.push_back(inner);
  return res;
}

QByteArray LanePorts::saveCounterpart(const Process::Port& port) const
{
  const auto lane = laneOf(port);
  if(!lane)
    return {};
  QByteArray res;
  DataStream::Serializer s{&res};
  s.stream() << *lane
             << saveInClips(
                    m_launcher.clips, port, m_launcher.context(),
                    [&](const LauncherClip& c) { return c.lane() == *lane; });
  return res;
}

void LanePorts::loadCounterpart(bool input, int, const QByteArray& data)
{
  if(data.isEmpty())
    return;
  Id<Lane> lane;
  QByteArray saved;
  DataStream::Deserializer s{data};
  s.stream() >> lane >> saved;
  m_laneBack = lane;
  loadInClips(m_launcher.clips, input, saved, m_launcher.context());
}

void LanePorts::addPort(
    const LauncherClip& clip, const Process::Port& port, int position) const
{
  const auto& lanes = m_launcher.lanes();
  const auto lane = m_launcher.lane(clip.lane());
  if(lane)
    Clips::addPort(
        clip.clip(), port, insideName(port, *lane), position, m_launcher.context());
}

QString LanePorts::insideName(const Process::Port& port, const Lane& lane) const
{
  const auto of = laneName(m_launcher.lanes(), lane);
  if(isInClips(port) || port.name() != of)
    return nameInside(of, port.name());
  return Process::portTypeKey(port.type());
}

void LanePorts::addPortsTo(const LauncherClip& clip) const
{
  for(const bool input : {true, false})
  {
    const auto all = inClipsOf(clip.lane(), input);
    for(int i = 0; i < std::ssize(all); i++)
      addPort(clip, *all[i], i);
  }
  for(const auto o : forwardedBy(clip.lane()))
    addPort(clip, *o, 0);
}

void LanePorts::changedLane(const LauncherClip& clip) const
{
  for(const auto o : forwardedBy(clip.lane()))
    addPort(clip, *o, 0);
  QObject parent;
  for(const auto type : types)
    if(!find(clip.lane(), type) && output(clip.clip(), type)
       && !isCabledOut(clip.clip(), type))
      if(const auto like
         = Process::makePort(false, type, {}, Id<Process::Port>{}, &parent))
        removePort(clip.clip(), *like, m_launcher.context());
}

std::vector<Process::UserPorts::NewPort> LanePorts::newPorts(bool input) const
{
  std::vector<NewPort> res;
  const auto& lanes = m_launcher.lanes();
  if(input)
  {
    for(const auto& l : lanes)
      for(auto& port : newInlets(l.id))
      {
        port.text = QStringLiteral("%1 \u2192 %2")
                        .arg(laneName(lanes, l), port.text);
        res.push_back(std::move(port));
      }
    return res;
  }
  res.reserve(lanes.size() * (std::size(types) + 1));
  for(const auto& l : lanes)
  {
    const auto offer = [&](Process::PortType type) {
      res.push_back(
          {QStringLiteral("%1 \u2192 %2").arg(l.name, Process::portTypeKey(type)),
           [this, id = l.id, type] { return makeAdd(id, false, type, {}); }});
    };
    for(const auto type : types)
      if(!find(l.id, type))
        offer(type);
    offer(Process::PortType::Message);
  }
  return res;
}

score::Command* LanePorts::makeRemove(const Process::Port& port) const
{
  if(!contains(port))
    return nullptr;
  return UserPortList::makeRemove(port);
}

bool LanePorts::passes(const QObject& inside, Process::PortType type) const noexcept
{
  for(auto p = &inside; p && p != &m_launcher; p = p->parent())
    if(const auto clip = qobject_cast<const LauncherClip*>(p);
       clip && clip->parent() == &m_launcher)
    {
      const auto outlet = find(clip->lane(), type);
      return !outlet || outlet->propagate();
    }
  return false;
}

std::vector<const Process::Outlet*>
LanePorts::leavingBy(const Process::Outlet& outlet) const
{
  std::vector<const Process::Outlet*> res;
  const auto lane = laneOf(outlet);
  if(!lane)
    return res;
  for(const auto& clip : m_launcher.clips)
    if(clip.lane() == *lane)
    {
      const auto inside = Dataflow::outletsLeaving(clip.content(), outlet.type());
      res.insert(res.end(), inside.begin(), inside.end());
    }
  return res;
}

std::pair<std::ptrdiff_t, std::ptrdiff_t>
LanePorts::rank(const Process::Port& port) const noexcept
{
  const auto lane = laneOf(port);
  const auto& lanes = m_launcher.lanes();
  const auto l = ossia::find_if(lanes, [&](const Lane& l) { return l.id == lane; });
  return {
      l - lanes.begin(), qobject_cast<const Process::Inlet*>(&port)
                             ? 0
                             : std::ranges::find(types, port.type()) - std::begin(types)};
}

void LanePorts::insert(Process::Port& port, const Id<Lane>& lane)
{
  const bool input = qobject_cast<const Process::Inlet*>(&port);
  m_lanes.emplace_back(&port, lane);
  port.setDescription(
      input ? QObject::tr("What the clips of this lane can take.")
            : QObject::tr("What the clips of this lane output."));
  const auto add = [&, at = rank(port)](const auto& all) {
    const auto it
        = ossia::find_if(all, [&](const Process::Port* p) { return at < rank(*p); });
    UserPortList::insert(port, int(it - all.begin()));
  };
  if(input)
    add(inlets());
  else
    add(outlets());
}

void LanePorts::sort()
{
  const auto sorted = [this](auto ports) {
    std::ranges::stable_sort(
        ports, {}, [this](const Process::Port* p) { return rank(*p); });
    return ports;
  };
  arrange(sorted(inlets()));
  arrange(sorted(outlets()));
}

void LanePorts::inserted(Process::Port& port)
{
  if(const auto back = std::exchange(m_laneBack, std::nullopt); back && !laneOf(port))
    m_lanes.emplace_back(&port, *back);
  const auto id = laneOf(port);
  if(!id)
    return;
  QObject::connect(&port, &Process::Port::nameChanged, &m_launcher, [this, &port] {
    const auto id = laneOf(port);
    const auto lane = id ? m_launcher.lane(*id) : nullptr;
    if(!lane)
      return;
    const auto name = insideName(port, *lane);
    for(const auto inner : counterparts(port))
      inner->setName(name);
  });
  const auto all = inClipsOf(*id, qobject_cast<Process::Inlet*>(&port) != nullptr);
  const int position = int(ossia::find(all, &port) - all.begin());
  for(const auto& clip : m_launcher.clips)
    if(clip.lane() == *id)
      addPort(clip, port, position);
}

void LanePorts::removed(Process::Port& port)
{
  const auto lane = laneOf(port);
  std::erase_if(m_lanes, [&](const auto& p) { return p.first == &port; });
  QObject::disconnect(&port, nullptr, &m_launcher, nullptr);
  for(const auto& clip : m_launcher.clips)
    if(clip.lane() == lane)
      removePort(clip.clip(), port, m_launcher.context());
}

std::vector<Id<Lane>> LanePorts::lanes(const auto& ports) const
{
  std::vector<Id<Lane>> res;
  res.reserve(ports.size());
  for(auto p : ports)
    res.push_back(*laneOf(*p));
  return res;
}

void LanePorts::setLanes(const auto& ports, const std::vector<Id<Lane>>& lanes)
{
  const auto all = ports;
  for(std::size_t i = 0; i < all.size(); i++)
  {
    if(i < lanes.size() && m_launcher.lane(lanes[i]))
      m_lanes.emplace_back(all[i], lanes[i]);
    else
      remove(*all[i]);
  }
}

void LanePorts::write(DataStreamReader& s) const
{
  UserPortList::write(s);
  s.stream() << lanes(outlets()) << lanes(inlets());
}

void LanePorts::write(JSONReader& s) const
{
  UserPortList::write(s);
  if(!outlets().empty())
    s.obj["OutletLanes"] = lanes(outlets());
  if(!inlets().empty())
    s.obj["InletLanes"] = lanes(inlets());
}

void LanePorts::load(DataStreamWriter& s)
{
  UserPortList::load(s);
  std::vector<Id<Lane>> ofOutlets, ofInlets;
  s.stream() >> ofOutlets >> ofInlets;
  setLanes(outlets(), ofOutlets);
  setLanes(inlets(), ofInlets);
}

void LanePorts::load(JSONWriter& s)
{
  UserPortList::load(s);
  std::vector<Id<Lane>> ofOutlets, ofInlets;
  if(const auto v = s.obj.tryGet("OutletLanes"))
    ofOutlets <<= *v;
  if(const auto v = s.obj.tryGet("InletLanes"))
    ofInlets <<= *v;
  setLanes(outlets(), ofOutlets);
  setLanes(inlets(), ofInlets);
}
}
