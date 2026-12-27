#include "Outlets.hpp"

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/PortFactory.hpp>

#include <Dataflow/Commands/UserPorts.hpp>

#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <ossia/detail/algorithms.hpp>

#include <NoteRack/Commands/NoteRackCommands.hpp>
#include <NoteRack/Process.hpp>

#include <QCoreApplication>

#include <algorithm>
#include <iterator>
#include <memory>

namespace NoteRack
{
namespace
{
constexpr int32_t firstOwnId = 16;

QByteArray saved(const Process::Outlet& outlet)
{
  QByteArray res;
  DataStream::Serializer s{&res};
  s.readFrom(outlet);
  return res;
}

bool isUsed(const Process::Outlet& outlet) noexcept
{
  return !outlet.cables().empty() || outlet.address().isSet();
}
}

QString mainOutletName(Process::PortType type)
{
  return Process::portTypeKey(type) + QStringLiteral(" Out");
}

QString ownOutletName(const QString& pad, Process::PortType type)
{
  return pad + ' ' + Process::portTypeKey(type);
}

Outlets::Outlets(Model& rack, Process::Inlets& in, Process::Outlets& out)
    : UserPortList{rack, in, out}
    , m_rack{rack}
{
  QObject::connect(
      &rack, &Model::outletsChanged, &rack, [this] { makeSpares(); });
}

Outlets::~Outlets() = default;

Id<Process::Port> Outlets::mainId(Process::PortType type) noexcept
{
  return Id<Process::Port>{int32_t(1 + outputIndex(type))};
}

Process::Outlet* Outlets::main(Process::PortType type) const noexcept
{
  for(auto o : outlets())
    if(o->type() == type && padOf(*o) == 0)
      return o;
  return nullptr;
}

const Process::Outlet* Outlets::onDemand(Process::PortType type) const noexcept
{
  if(const auto outlet = main(type))
    return outlet;
  return type != Process::PortType::Midi && ossia::contains(outputTypes, type)
             ? m_spares[outputIndex(type)].get()
             : nullptr;
}

void Outlets::makeSpares()
{
  for(const auto type : outputTypes)
  {
    auto& spare = m_spares[outputIndex(type)];
    if(type == Process::PortType::Midi || spare || main(type))
      continue;
    spare = makeMain(type);
    if(!spare)
      continue;
    const auto update = [&rack = static_cast<Model&>(m_process)] { rack.updateDemand(); };
    QObject::connect(spare.get(), &Process::Port::cablesChanged, &m_process, update);
    QObject::connect(spare.get(), &Process::Port::addressChanged, &m_process, update);
    if(const auto audio = qobject_cast<Process::AudioOutlet*>(spare.get()))
      QObject::connect(
          audio, &Process::AudioOutlet::propagateChanged, &m_process, update);
  }
}

void Outlets::updateDemand()
{
  for(const auto type : outputTypes)
  {
    const auto k = outputIndex(type);
    const uint8_t bit = 1 << k;
    if(auto& spare = m_spares[k]; spare && isUsed(*spare))
    {
      m_asked |= bit;
      insert(*spare.release(), 0);
      continue;
    }
    const auto outlet = main(type);
    if(!outlet || !(m_asked & bit) || m_rack.makes(type) || isUsed(*outlet))
      continue;
    // What is set on it would not be seen, nor saved
    if(const auto like = makeMain(type); !like || saved(*like) != saved(*outlet))
      continue;
    m_spares[k].reset(outlet);
    take(*outlet);
  }
}

Process::Outlet* Outlets::own(int32_t pad, Process::PortType type) const noexcept
{
  for(auto o : outlets())
    if(o->type() == type && pad != 0 && padOf(*o) == pad)
      return o;
  return nullptr;
}

Process::Outlet* Outlets::of(int32_t pad, Process::PortType type) const noexcept
{
  const auto o = own(pad, type);
  return o ? o : main(type);
}

Process::Outlets Outlets::own(int32_t pad) const
{
  Process::Outlets res;
  for(auto o : outlets())
    if(pad != 0 && padOf(*o) == pad)
      res.push_back(o);
  return res;
}

int32_t Outlets::padOf(const Process::Port& port) const noexcept
{
  const auto it = ossia::find_if(m_own, [&](const Own& o) { return o.outlet == &port; });
  return it != m_own.end() ? it->pad : 0;
}

bool Outlets::isNamedAfterPad(const Process::Port& port) const noexcept
{
  return ossia::any_of(
      m_own, [&](const Own& o) { return o.outlet == &port && o.named; });
}

QString Outlets::nameOf(const Own& own) const
{
  const auto pad = m_rack.pad(own.pad);
  return pad ? ownOutletName(m_rack.padName(*pad), own.outlet->type()) : QString{};
}

void Outlets::updateNames()
{
  for(auto& own : m_own)
  {
    const auto pad = m_rack.pad(own.pad);
    if(!pad)
      continue;
    own.outlet->setDescription(QCoreApplication::translate(
                                   "NoteRack", "What the pad %1 makes, played by %2 (%3)")
                                   .arg(m_rack.padName(*pad), noteName(pad->note))
                                   .arg(pad->note));
    if(own.named)
      own.outlet->setName(nameOf(own));
  }
}

void Outlets::readNames()
{
  for(auto& own : m_own)
    own.named = own.outlet->name() == nameOf(own);
  updateNames();
}

bool Outlets::canAdd(bool input, Process::PortType type) const noexcept
{
  return !input && ossia::any_of(m_rack.pads(), [&](const Pad& p) {
    return m_rack.makes(p, type) && !own(p.id, type);
  });
}

score::Command* Outlets::makeAdd(bool input, Process::PortType type, QString name) const
{
  if(input)
    return nullptr;
  for(const auto& p : m_rack.pads())
    if(m_rack.makes(p, type) && !own(p.id, type))
      return makeAdd(p.id, type, std::move(name));
  return nullptr;
}

score::Command*
Outlets::makeAdd(int32_t pad, Process::PortType type, QString name) const
{
  if(!m_rack.pad(pad) || own(pad, type))
    return nullptr;
  auto cmd = std::make_unique<EditPads>(m_rack, m_rack.pads());
  cmd->addOutlet(m_rack, pad, type, std::move(name));
  return cmd.release();
}

std::vector<Process::UserPorts::NewPort> Outlets::newPorts(bool input) const
{
  std::vector<NewPort> res;
  if(input)
    return res;
  std::vector<const Pad*> pads;
  pads.reserve(m_rack.pads().size());
  for(const auto& p : m_rack.pads())
    pads.push_back(&p);
  std::ranges::stable_sort(pads, {}, [](const Pad* p) { return p->note; });
  for(const auto p : pads)
    for(const auto type : outputTypes)
      if(m_rack.makes(*p, type) && !own(p->id, type))
        res.push_back(
            {QStringLiteral("%1 (%2) \u2192 %3")
                 .arg(m_rack.padName(*p), noteName(p->note), Process::portTypeKey(type)),
             [this, id = p->id, type] { return makeAdd(id, type, {}); }});
  return res;
}

QString Outlets::whyKept(const Process::Port& port) const
{
  if(!contains(port) || padOf(port) != 0 || !m_rack.makes(port.type()))
    return {};
  return QCoreApplication::translate(
             "NoteRack", "Pads make %1: it is where those without an outlet of their own "
                         "send it, so it cannot be removed")
      .arg(Process::portTypeKey(port.type()));
}

score::Command* Outlets::makeRemove(const Process::Port& port) const
{
  if(!contains(port))
    return nullptr;
  if(padOf(port) == 0)
    return whyKept(port).isEmpty() ? UserPortList::makeRemove(port) : nullptr;
  auto cmd = std::make_unique<EditPads>(m_rack, m_rack.pads());
  cmd->removeOutlet(m_rack, static_cast<const Process::Outlet&>(port));
  return cmd.release();
}

bool Outlets::passes(const QObject&, Process::PortType) const noexcept
{
  return false;
}

std::vector<const Process::Outlet*>
Outlets::leavingBy(const Process::Outlet& outlet) const
{
  std::vector<const Process::Outlet*> res;
  for(const auto& pad : m_rack.pads())
    if(const auto graph = m_rack.graph(pad); graph && of(pad.id, outlet.type()) == &outlet)
      for(const auto out : padPorts(*graph).of(outlet.type()))
      {
        const auto ports = dynamic_cast<const UserPortList*>(graph->userPorts());
        if(!ports || !ports->contains(*out))
          res.push_back(out);
        else
          std::ranges::copy(ports->leavingBy(*out), std::back_inserter(res));
      }
  return res;
}

Id<Process::Port> Outlets::newOwnId() const noexcept
{
  return Id<Process::Port>{std::max(firstOwnId, newId().val())};
}

std::pair<std::ptrdiff_t, std::size_t>
Outlets::rank(const Process::Outlet& outlet) const noexcept
{
  const int32_t pad = padOf(outlet);
  const auto& pads = m_rack.pads();
  std::ptrdiff_t at = 0;
  if(pad != 0)
    at = 1 + (ossia::find_if(pads, [&](const Pad& p) {
      return p.id == pad;
    }) - pads.begin());
  return {at, outputIndex(outlet.type())};
}

void Outlets::insert(Process::Outlet& outlet, int32_t pad, bool named)
{
  if(pad != 0)
    m_own.push_back({&outlet, pad, named});
  const auto at = rank(outlet);
  const auto& all = outlets();
  const auto it
      = ossia::find_if(all, [&](const Process::Outlet* o) { return at < rank(*o); });
  UserPortList::insert(outlet, int(it - all.begin()));
  updateNames();
}

void Outlets::sort()
{
  auto sorted = outlets();
  std::ranges::stable_sort(
      sorted, {}, [this](const Process::Outlet* o) { return rank(*o); });
  arrange(std::move(sorted));
}

std::unique_ptr<Process::Outlet> Outlets::makeMain(Process::PortType type) const
{
  const auto port = Process::makePort(
      false, type, mainOutletName(type), mainId(type), &m_process);
  const auto outlet = qobject_cast<Process::Outlet*>(port);
  if(outlet)
    outlet->setPropagate(type != Process::PortType::Message);
  return std::unique_ptr<Process::Outlet>{outlet};
}

void Outlets::updateMain(bool loaded)
{
  bool changed = false;
  for(const auto type : outputTypes)
  {
    const uint8_t bit = 1 << outputIndex(type);
    const bool wasMade = m_made & bit;
    const bool made = m_rack.makes(type);
    m_made = made ? m_made | bit : m_made & ~bit;

    const auto outlet = main(type);
    if(!outlet)
    {
      if(made)
        if(auto o = m_spares[outputIndex(type)] ? std::move(m_spares[outputIndex(type)])
                                                : makeMain(type))
          insert(*o.release(), 0);
      continue;
    }
    changed |= made != wasMade;
    if(made == wasMade || loaded || outlet->id() != mainId(type)
       || !outlet->cables().empty())
      continue;

    // What is set on it would not come back with it
    if(const auto like = makeMain(type); !like || saved(*like) != saved(*outlet))
      continue;
    if(made)
      m_kept |= bit;
    else if(!(m_kept & bit))
      remove(*outlet);
  }
  // Whether they can be removed did
  if(changed && !loaded)
    m_process.outletsChanged();
}

void Outlets::inserted(Process::Port& port)
{
  // The same one, made again by a command or loaded
  for(auto& spare : m_spares)
    if(spare && spare->id() == port.id())
      spare.reset();
  QObject::connect(
      &port, &Process::Port::nameChanged, &m_process, [this, &port](const QString& name) {
    for(auto& own : m_own)
      if(own.outlet == &port)
        own.named = name == nameOf(own);
  });
}

void Outlets::removed(Process::Port& port)
{
  QObject::disconnect(&port, &Process::Port::nameChanged, &m_process, nullptr);
  if(padOf(port) == 0)
    m_asked &= ~(1 << outputIndex(port.type()));
  std::erase_if(m_own, [&](const Own& o) { return o.outlet == &port; });
}

std::vector<int32_t> Outlets::pads() const
{
  std::vector<int32_t> res;
  res.reserve(outlets().size());
  for(auto o : outlets())
    res.push_back(padOf(*o));
  return res;
}

void Outlets::setPads(const std::vector<int32_t>& pads)
{
  m_own.clear();
  const auto& all = outlets();
  for(std::size_t i = 0; i < std::min(all.size(), pads.size()); i++)
    if(pads[i] != 0)
      m_own.push_back({all[i], pads[i], false});
}

void Outlets::write(DataStreamReader& s) const
{
  UserPortList::write(s);
  s.stream() << pads();
}

void Outlets::write(JSONReader& s) const
{
  UserPortList::write(s);
  if(!empty())
    s.obj["Pads"] = pads();
}

void Outlets::load(DataStreamWriter& s)
{
  UserPortList::load(s);
  std::vector<int32_t> pads;
  s.stream() >> pads;
  setPads(pads);
}

void Outlets::load(JSONWriter& s)
{
  UserPortList::load(s);
  std::vector<int32_t> pads;
  if(const auto v = s.obj.tryGet("Pads"))
    pads <<= *v;
  setPads(pads);
}

void Outlets::loadPreset(const rapidjson::Value& preset)
{
  replaceFromPreset(preset);
  std::vector<int32_t> pads;
  if(const auto ports = preset.FindMember("Ports");
     ports != preset.MemberEnd() && ports->value.IsObject())
  {
    const JSONWriter w{ports->value};
    if(const auto v = w.obj.tryGet("Pads"))
      pads <<= *v;
  }
  setPads(pads);
}
}
