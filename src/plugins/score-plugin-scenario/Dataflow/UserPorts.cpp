#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Process.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Dataflow/Commands/UserPorts.hpp>
#include <Dataflow/Outputs.hpp>
#include <Dataflow/UserPorts.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>

namespace Dataflow
{
UserPortList::UserPortList(
    Process::ProcessModel& proc, Process::Inlets& in, Process::Outlets& out)
    : m_process{proc}
    , m_allInlets{in}
    , m_allOutlets{out}
{
}

UserPortList::~UserPortList() = default;

bool UserPortList::canAdd(bool, Process::PortType) const noexcept
{
  return true;
}

ForwardedOutlets::~ForwardedOutlets() = default;

bool ForwardedOutlets::canAdd(bool input, Process::PortType type) const noexcept
{
  if(input || type == Process::PortType::Audio || type == Process::PortType::Message)
    return false;
  return ossia::none_of(outlets(), [type](auto* p) { return p->type() == type; });
}

std::vector<const Process::Outlet*>
outletsLeaving(const QObject& content, Process::PortType type)
{
  //! A process that has an outlet of its own does not pass on those inside.
  const auto passes = [type](const Process::ProcessModel& proc, const QObject& inside) {
    if(const auto ports = dynamic_cast<const UserPortList*>(proc.userPorts()))
      return ports->passes(inside, type);
    return ossia::none_of(
        proc.outlets(), [&](const Process::Outlet* o) { return o->type() == type; });
  };

  const auto leaves = [&](const QObject* from, const QObject& inside) {
    for(; from && from != &content; from = from->parent())
      if(auto itv = qobject_cast<const Scenario::IntervalModel*>(from);
         itv && ossia::any_of(itv->otherOutlets, [type](const auto& o) {
           return o && o->type() == type && !o->propagate();
         }))
        return false;
      else if(auto proc = qobject_cast<const Process::ProcessModel*>(from);
         proc && !passes(*proc, inside))
        return false;
    return from == &content;
  };

  std::vector<const Process::Outlet*> res;
  for(const auto outlet : content.findChildren<const Process::Outlet*>())
  {
    if(outlet->type() != type || !outlet->propagate() || outlet->parent() == &content)
      continue;
    // It only passes on what is inside
    if(type != Process::PortType::Audio
       && qobject_cast<const Scenario::IntervalModel*>(outlet->parent()))
      continue;
    // One that its process does not show
    if(auto owner = qobject_cast<const Process::ProcessModel*>(outlet->parent());
       owner && !ossia::contains(owner->outlets(), outlet))
      continue;
    if(leaves(outlet->parent()->parent(), *outlet))
      res.push_back(outlet);
  }

  // What is cabled to the outputs of a clip, at any depth too
  const auto doc = score::IDocument::try_documentFromObject(content);
  if(!doc)
    return res;
  for(const auto block : content.findChildren<const Process::ProcessModel*>())
  {
    if(!block->madeByParent()
       || qobject_cast<const Process::ProcessModel*>(block->parent())
       || !leaves(block->parent(), *block))
      continue;
    for(const Process::Inlet* in : block->inlets())
      if(in->type() == type)
        for(const auto& path : in->cables())
          if(const auto cable = path.try_find(doc->context()))
            if(const auto source = qobject_cast<const Process::Outlet*>(
                   cable->source().try_find(doc->context()));
               source && !ossia::contains(res, source))
              res.push_back(source);
  }
  return res;
}

bool UserPortList::passes(const QObject&, Process::PortType type) const noexcept
{
  return ossia::all_of(m_allOutlets, [&](const Process::Outlet* o) {
    return o->type() != type || (o->propagate() && contains(*o));
  });
}

std::vector<const Process::Outlet*>
UserPortList::leavingBy(const Process::Outlet&) const
{
  return {};
}

std::vector<const Process::Outlet*>
ForwardedOutlets::leavingBy(const Process::Outlet& outlet) const
{
  if(!contains(outlet))
    return {};
  return outletsLeaving(m_process, outlet.type());
}

bool UserPortList::contains(const Process::Port& port) const noexcept
{
  return position(port) >= 0;
}

int UserPortList::position(const Process::Port& port) const noexcept
{
  auto index = [&](const auto& ports) {
    const auto it = ossia::find(ports, &port);
    return it != ports.end() ? int(std::distance(ports.begin(), it)) : -1;
  };
  return qobject_cast<const Process::Inlet*>(&port) ? index(m_inlets)
                                                    : index(m_outlets);
}

Process::Port*
UserPortList::find(bool input, const Id<Process::Port>& id) const noexcept
{
  auto search = [&](const auto& ports) -> Process::Port* {
    for(auto p : ports)
      if(p->id() == id)
        return p;
    return nullptr;
  };
  return input ? search(m_inlets) : search(m_outlets);
}

Id<Process::Port> UserPortList::newId() const noexcept
{
  int32_t max = 0;
  const auto take = [&max](const auto& ports) {
    for(auto p : ports)
      if(p->id().val() < firstReservedId)
        max = std::max(max, p->id().val());
  };
  take(m_allInlets);
  take(m_allOutlets);
  return Id<Process::Port>{max + 1};
}

Process::Port* UserPortList::counterpart(const Process::Port&) const noexcept
{
  return nullptr;
}

std::vector<Process::Port*>
UserPortList::counterparts(const Process::Port& port) const
{
  if(const auto inner = counterpart(port))
    return {inner};
  return {};
}

Process::Inlets UserPortList::inletsFor(const QObject&) const
{
  return m_inlets;
}

std::vector<Process::UserPorts::NewPort>
UserPortList::newInletsFor(const QObject&) const
{
  return newPorts(true);
}

score::Command* UserPortList::makeInletFor(
    const QObject&, Process::PortType type, QString name) const
{
  return makeAdd(true, type, std::move(name));
}

QByteArray UserPortList::saveCounterpart(const Process::Port&) const
{
  return {};
}

void UserPortList::loadCounterpart(bool, int, const QByteArray&) { }

std::vector<Process::UserPorts::NewPort>
UserPortList::newOutletsFor(const QObject&) const
{
  return newPorts(false);
}

score::Command* UserPortList::makeOutletFor(
    const QObject&, Process::PortType type, QString name) const
{
  return makeAdd(false, type, std::move(name));
}

const Process::Inlet*
UserPortList::output(const QObject&, Process::PortType) const noexcept
{
  return nullptr;
}

score::Command*
UserPortList::makeOutput(const QObject& inside, Process::PortType type) const
{
  return output(inside, type) ? nullptr : makeOutletFor(inside, type, {});
}

bool UserPortList::setPropagates(
    const Process::Outlet& inside, bool propagates,
    const score::DocumentContext& ctx) const
{
  if(!hasOutputs() || inside.type() == Process::PortType::Message)
    return false;
  Scenario::Command::Macro m{new PropagateOutlet, ctx};
  Dataflow::setPropagates(m, inside, propagates);
  m.commit();
  return true;
}

bool UserPortList::canAddFor(
    const QObject&, bool input, Process::PortType type) const noexcept
{
  return canAdd(input, type);
}

score::Command*
UserPortList::makeAdd(bool input, Process::PortType type, QString name) const
{
  if(!canAdd(input, type))
    return nullptr;
  if(name.isEmpty())
    name = Process::portTypeKey(type) + (input ? QStringLiteral(" In") : QStringLiteral(" Out"));
  return new AddUserPort{m_process, input, type, std::move(name), newId()};
}

score::Command* UserPortList::makeRemove(const Process::Port& port) const
{
  if(!contains(port))
    return nullptr;
  return new RemoveUserPort{
      m_process, port, score::IDocument::documentContext(m_process)};
}

score::Command*
UserPortList::makeRename(const Process::Port& port, const QString& name) const
{
  if(!contains(port))
    return nullptr;
  return new Process::RenamePort{port, name};
}

void UserPortList::insert(Process::Port& port, int position)
{
  auto add = [position]<typename T>(T* port, auto& own, auto& all) {
    const auto fixed = all.size() - own.size();
    const auto pos
        = position < 0 ? own.size() : std::min(std::size_t(position), own.size());
    own.insert(own.begin() + pos, port);
    all.insert(all.begin() + fixed + pos, port);
  };
  if(auto inlet = qobject_cast<Process::Inlet*>(&port))
  {
    add(inlet, m_inlets, m_allInlets);
    inserted(port);
    m_process.inletsChanged();
  }
  else if(auto outlet = qobject_cast<Process::Outlet*>(&port))
  {
    add(outlet, m_outlets, m_allOutlets);
    inserted(port);
    m_process.outletsChanged();
  }
}

void UserPortList::remove(Process::Port& port)
{
  const auto inlet = qobject_cast<Process::Inlet*>(&port);
  const auto outlet = qobject_cast<Process::Outlet*>(&port);
  take(port);
  delete inlet;
  delete outlet;
}

void UserPortList::take(Process::Port& port)
{
  if(auto inlet = qobject_cast<Process::Inlet*>(&port))
  {
    ossia::remove_erase(m_inlets, inlet);
    ossia::remove_erase(m_allInlets, inlet);
    removed(port);
    m_process.inletsChanged();
  }
  else if(auto outlet = qobject_cast<Process::Outlet*>(&port))
  {
    ossia::remove_erase(m_outlets, outlet);
    ossia::remove_erase(m_allOutlets, outlet);
    removed(port);
    m_process.outletsChanged();
  }
}

void UserPortList::arrange(Process::Inlets inlets)
{
  SCORE_ASSERT(inlets.size() == m_inlets.size());
  if(std::equal(inlets.begin(), inlets.end(), m_inlets.begin()))
    return;
  std::copy(inlets.begin(), inlets.end(), m_allInlets.end() - std::ssize(inlets));
  m_inlets = std::move(inlets);
  m_process.inletsChanged();
}

void UserPortList::arrange(Process::Outlets outlets)
{
  SCORE_ASSERT(outlets.size() == m_outlets.size());
  if(std::equal(outlets.begin(), outlets.end(), m_outlets.begin()))
    return;
  std::copy(
      outlets.begin(), outlets.end(), m_allOutlets.end() - std::ssize(outlets));
  m_outlets = std::move(outlets);
  m_process.outletsChanged();
}

void UserPortList::inserted(Process::Port&) { }
void UserPortList::removed(Process::Port&) { }

void UserPortList::write(DataStreamReader& s) const
{
  Process::readPorts(s, m_inlets, m_outlets);
}

void UserPortList::write(JSONReader& s) const
{
  if(!empty())
    Process::readPorts(s, m_inlets, m_outlets);
}

void UserPortList::load(DataStreamWriter& s)
{
  Process::writePorts(
      s, score::AppComponents().interfaces<Process::PortFactoryList>(), m_inlets,
      m_outlets, &m_process);
}

void UserPortList::load(JSONWriter& s)
{
  Process::writePorts(
      s, score::AppComponents().interfaces<Process::PortFactoryList>(), m_inlets,
      m_outlets, &m_process);
}

void UserPortList::attach()
{
  m_allInlets.insert(m_allInlets.end(), m_inlets.begin(), m_inlets.end());
  m_allOutlets.insert(m_allOutlets.end(), m_outlets.begin(), m_outlets.end());
  for(auto p : m_inlets)
    inserted(*p);
  for(auto p : m_outlets)
    inserted(*p);
}

static std::pair<Process::Inlets, Process::Outlets>
portsOfPreset(const rapidjson::Value& preset, Process::ProcessModel& proc)
{
  std::pair<Process::Inlets, Process::Outlets> ret;
  if(!preset.IsObject())
    return ret;
  const auto ports = preset.FindMember("Ports");
  if(ports == preset.MemberEnd() || !ports->value.IsObject())
    return ret;
  const JSONWriter s{ports->value};
  Process::writePorts(
      s, score::AppComponents().interfaces<Process::PortFactoryList>(), ret.first,
      ret.second, &proc);
  return ret;
}

static bool samePorts(const auto& a, const auto& b)
{
  return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](auto* x, auto* y) {
    return x->id() == y->id() && x->type() == y->type();
  });
}

bool UserPortList::sameAsPreset(const rapidjson::Value& preset) const
{
  const auto [ins, outs] = portsOfPreset(preset, m_process);
  const bool same = samePorts(m_inlets, ins) && samePorts(m_outlets, outs);
  qDeleteAll(ins);
  qDeleteAll(outs);
  return same;
}

void UserPortList::replaceFromPreset(const rapidjson::Value& preset)
{
  auto [newInlets, newOutlets] = portsOfPreset(preset, m_process);
  if(samePorts(m_inlets, newInlets) && samePorts(m_outlets, newOutlets))
  {
    for(std::size_t i = 0; i < newInlets.size(); i++)
      m_inlets[i]->setName(newInlets[i]->name());
    for(std::size_t i = 0; i < newOutlets.size(); i++)
    {
      m_outlets[i]->setName(newOutlets[i]->name());
      m_outlets[i]->setPropagate(newOutlets[i]->propagate());
      const auto from = qobject_cast<const Process::AudioOutlet*>(newOutlets[i]);
      const auto to = qobject_cast<Process::AudioOutlet*>(m_outlets[i]);
      if(from && to)
      {
        to->setGain(from->gain());
        to->setPan(from->pan());
        to->setUpmix(from->upmixMode(), from->upmixChannels());
      }
    }
    qDeleteAll(newInlets);
    qDeleteAll(newOutlets);
    return;
  }

  std::swap(m_inlets, newInlets);
  std::swap(m_outlets, newOutlets);
  for(auto p : newInlets)
  {
    ossia::remove_erase(m_allInlets, p);
    removed(*p);
  }
  for(auto p : newOutlets)
  {
    ossia::remove_erase(m_allOutlets, p);
    removed(*p);
  }
  attach();
  m_process.inletsChanged();
  m_process.outletsChanged();
  qDeleteAll(newInlets);
  qDeleteAll(newOutlets);
}
}
