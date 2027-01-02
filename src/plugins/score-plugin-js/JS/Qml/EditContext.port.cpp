#include <State/Domain.hpp>

#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/LoadPresetCommandFactory.hpp>
#include <Process/Commands/ReorderCables.hpp>
#include <Process/Commands/SetControlValue.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/UserPorts.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/Scene/SceneFollow.hpp>
#include <Process/ExecutionSetup.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Dataflow/Outputs.hpp>
#include <JS/Qml/EditContext.hpp>

#include <Execution/DocumentPlugin.hpp>

#include <core/document/Document.hpp>

#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/port.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/network/domain/domain.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QDebug>

#include <vector>

namespace JS
{
namespace
{
// A control that changes the ports of its process keeps the removed ports for undo
void submitControlValue(
    Scenario::Command::Macro& m, Process::ControlInlet& port, ossia::value v,
    const score::DocumentContext& ctx)
{
  if(auto cmd = Process::makeChangePortsCommand(port, v, ctx))
    m.submit(cmd);
  else
    m.setProperty<Process::ControlInlet::p_value>(port, std::move(v));
}
}

QObject* EditJsContext::automate(QObject* interval, QObject* port)
{
  interval = unwrap(interval);
  port = unwrap(port);
  auto doc = ctx();
  if(!doc)
    return nullptr;
  auto itv = expect<Scenario::IntervalModel>(interval, "automate", "an interval");
  if(!itv)
    return nullptr;
  auto ctl = expect<Process::Inlet>(port, "automate", "an inlet");
  if(!ctl)
    return nullptr;
  if(ctl->type() != Process::PortType::Message)
  {
    fail(QStringLiteral("Editor.automate: %1 does not take values")
             .arg(describeObject(ctl)));
    return nullptr;
  }

  auto [m, _] = macro(*doc);
  return ret(m->automate(*itv, *ctl));
}

QObject* EditJsContext::port(QObject* obj, QString name)
{
  obj = unwrap(obj);
  auto doc = readCtx();
  if(!doc)
    return ret(nullptr);
  auto proc = expect<Process::ProcessModel>(obj, "port", "a process");
  if(!proc)
    return ret(nullptr);

  for(auto p : proc->inlets())
  {
    if(p->name() == name)
      return ret(p);
  }
  for(auto p : proc->outlets())
  {
    if(p->name() == name)
      return ret(p);
  }
  return ret(nullptr);
}

QObject* EditJsContext::inlet(QObject* obj, int index)
{
  obj = unwrap(obj);
  auto doc = readCtx();
  if(!doc)
    return ret(nullptr);
  auto proc = expect<Process::ProcessModel>(obj, "inlet", "a process");
  if(!proc)
    return ret(nullptr);
  if(index < 0 || index >= std::ssize(proc->inlets()))
    return ret(nullptr);

  return ret(proc->inlets()[index]);
}

QObject* EditJsContext::inlet(QObject* obj, QString name)
{
  obj = unwrap(obj);
  auto doc = readCtx();
  if(!doc)
    return ret(nullptr);
  auto proc = expect<Process::ProcessModel>(obj, "inlet", "a process");
  if(!proc)
    return ret(nullptr);

  for(auto p : proc->inlets())
    if(p->name() == name)
      return ret(p);
  return ret(nullptr);
}

int EditJsContext::inlets(QObject* obj)
{
  obj = unwrap(obj);
  auto doc = readCtx();
  if(!doc)
    return 0;
  auto proc = expect<Process::ProcessModel>(obj, "inlets", "a process");
  if(!proc)
    return 0;
  return std::ssize(proc->inlets());
}

QObject* EditJsContext::outlet(QObject* obj, int index)
{
  obj = unwrap(obj);
  auto doc = readCtx();
  if(!doc)
    return ret(nullptr);
  auto proc = expect<Process::ProcessModel>(obj, "outlet", "a process");
  if(!proc)
    return ret(nullptr);
  if(index < 0 || index >= std::ssize(proc->outlets()))
    return ret(nullptr);

  return ret(proc->outlets()[index]);
}

QObject* EditJsContext::outlet(QObject* obj, QString name)
{
  obj = unwrap(obj);
  auto doc = readCtx();
  if(!doc)
    return ret(nullptr);
  auto proc = expect<Process::ProcessModel>(obj, "outlet", "a process");
  if(!proc)
    return ret(nullptr);

  for(auto p : proc->outlets())
    if(p->name() == name)
      return ret(p);
  return ret(nullptr);
}

int EditJsContext::outlets(QObject* obj)
{
  obj = unwrap(obj);
  auto doc = readCtx();
  if(!doc)
    return 0;
  auto proc = expect<Process::ProcessModel>(obj, "outlets", "a process");
  if(!proc)
    return 0;
  return std::ssize(proc->outlets());
}

QObject* EditJsContext::createCable(QObject* outlet, QObject* inlet)
{
  outlet = unwrap(outlet);
  inlet = unwrap(inlet);
  return ret(createCable(outlet, inlet, Process::CableType::ImmediateGlutton));
}

QObject*
EditJsContext::createCable(QObject* outlet, QObject* inlet, Process::CableType tp)
{
  outlet = unwrap(outlet);
  inlet = unwrap(inlet);
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);
  auto src = expect<Process::Outlet>(outlet, "createCable", "an outlet");
  if(!src)
    return ret(nullptr);
  auto sink = expect<Process::Inlet>(inlet, "createCable", "an inlet");
  if(!sink)
    return ret(nullptr);
  if(src->type() != sink->type())
  {
    fail(QStringLiteral("Editor.createCable: %1 and %2 carry different kinds of data")
             .arg(describeObject(src), describeObject(sink)));
    return ret(nullptr);
  }

  auto& root = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc->document);
  auto [m, _] = macro(*doc);
  if(Dataflow::replacesOutput(*src, *sink))
    Dataflow::removeFromOutputs(*m, *src);
  auto& c = m->createCable(root, *src, *sink, tp);
  return ret(&c);
}

// A port stores its cables as paths, which may not resolve while a document is
// being torn down or if the other end was just removed. Both accessors below
// skip what does not resolve, so a script never sees a dangling cable and the
// indices of cable(port, i) stay in step with the count from cables(port).
static void
resolvedCables(const Process::Port& port, const score::DocumentContext& ctx,
               std::vector<Process::Cable*>& out)
{
  for(const auto& path : port.cables())
    if(auto c = path.try_find(ctx))
      out.push_back(c);
}

int EditJsContext::cables(QObject* port)
{
  port = unwrap(port);
  auto doc = readCtx();
  if(!doc)
    return 0;
  auto p = expect<Process::Port>(port, "cables", "a port");
  if(!p)
    return 0;

  std::vector<Process::Cable*> found;
  resolvedCables(*p, *doc, found);
  return std::ssize(found);
}

QObject* EditJsContext::cable(QObject* port, int index)
{
  port = unwrap(port);
  auto doc = readCtx();
  if(!doc)
    return ret(nullptr);
  auto p = expect<Process::Port>(port, "cable", "a port");
  if(!p)
    return ret(nullptr);

  std::vector<Process::Cable*> found;
  resolvedCables(*p, *doc, found);
  if(index < 0 || index >= std::ssize(found))
    return ret(nullptr);
  return ret(found[index]);
}

QObject* EditJsContext::source(QObject* cable)
{
  cable = unwrap(cable);
  auto doc = readCtx();
  if(!doc)
    return ret(nullptr);
  auto c = expect<Process::Cable>(cable, "source", "a cable");
  if(!c)
    return ret(nullptr);
  return ret(c->source().try_find(*doc));
}

QObject* EditJsContext::sink(QObject* cable)
{
  cable = unwrap(cable);
  auto doc = readCtx();
  if(!doc)
    return ret(nullptr);
  auto c = expect<Process::Cable>(cable, "sink", "a cable");
  if(!c)
    return ret(nullptr);
  return ret(c->sink().try_find(*doc));
}

// Find the cable currently connecting a given outlet to a given inlet, or null.
// Derives connection state from the live graph (cables are unnamed and their
// ids are reused, so they cannot be tracked reliably by name or path).
QObject* EditJsContext::cable(QObject* outlet, QObject* inlet)
{
  outlet = unwrap(outlet);
  inlet = unwrap(inlet);
  auto doc = readCtx();
  if(!doc)
    return ret(nullptr);
  auto src = qobject_cast<Process::Outlet*>(outlet);
  auto sink = qobject_cast<Process::Inlet*>(inlet);
  if(!src || !sink)
    return ret(nullptr);

  auto& root = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc->document);
  auto& ctx = doc->document.context();
  for(auto& c : root.cables)
  {
    if(c.source().try_find(ctx) == src && c.sink().try_find(ctx) == sink)
      return ret(&c);
  }
  return ret(nullptr);
}

void EditJsContext::setAddress(QObject* obj, QString addr)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return;
  auto proc = expect<Process::Port>(obj, "setAddress", "a port");
  if(!proc)
    return;
  auto a = State::parseAddressAccessor(addr);
  if(!a)
  {
    fail(QStringLiteral("Editor.setAddress: \"%1\" is not an address").arg(addr));
    return;
  }

  auto [m, _] = macro(*doc);
  m->setProperty<Process::Port::p_address>(*proc, std::move(*a));
}

void EditJsContext::setPropagate(QObject* obj, bool propagate)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return;
  auto port = expect<Process::Outlet>(obj, "setPropagate", "an outlet");
  if(!port)
    return;
  if(port->type() == Process::PortType::Message)
  {
    fail(QStringLiteral("Editor.setPropagate: values do not propagate"));
    return;
  }
  if(Process::isMarkedPropagated(*port) == propagate)
    return;

  auto [m, _] = macro(*doc);
  Dataflow::setPropagates(*m, *port, propagate);
}

void EditJsContext::orderCables(QObject* obj, QList<QObject*> bottomToTop)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return;
  auto inlet = require<Process::Inlet>(obj, "orderCables", "an inlet");
  if(!inlet)
    return;

  std::vector<Process::Cable*> cables;
  for(auto o : bottomToTop)
  {
    auto cable = require<Process::Cable>(unwrap(o), "orderCables", "a list of cables");
    if(!cable)
      return;
    cables.push_back(cable);
  }

  auto [m, _] = macro(*doc);
  m->submit(new Process::ReorderCables{*inlet, cables, *doc});
}

void EditJsContext::setCableEnabled(QObject* obj, bool enabled)
{
  auto doc = ctx();
  if(!doc)
    return;
  auto cable = require<Process::Cable>(unwrap(obj), "setCableEnabled", "a cable");
  if(!cable || cable->enabled() == enabled)
    return;
  auto [m, _] = macro(*doc);
  m->submit(new Process::SetCableEnabled{*cable, enabled});
}

bool EditJsContext::cableEnabled(QObject* obj)
{
  auto cable = require<Process::Cable>(unwrap(obj), "cableEnabled", "a cable");
  return cable && cable->enabled();
}

void EditJsContext::setAddressEnabled(QObject* obj, bool enabled)
{
  auto doc = ctx();
  if(!doc)
    return;
  auto inlet = require<Process::Inlet>(unwrap(obj), "setAddressEnabled", "an inlet");
  if(!inlet)
    return;
  if(!inlet->address().isSet())
  {
    if(!enabled)
      return;
    raise(QStringLiteral("Editor.setAddressEnabled: %1 has no address")
              .arg(describeObject(inlet)));
    return;
  }
  if((inlet->addressUse() != Process::AddressUse::Off) == enabled)
    return;
  auto [m, _] = macro(*doc);
  m->submit(new Process::SetAddressEnabled{*inlet, enabled});
}

bool EditJsContext::addressEnabled(QObject* obj)
{
  auto inlet = require<Process::Inlet>(unwrap(obj), "addressEnabled", "an inlet");
  return inlet && inlet->address().isSet()
         && inlet->addressUse() != Process::AddressUse::Off;
}

void EditJsContext::setScenesEnabled(QObject* obj, bool enabled)
{
  auto doc = ctx();
  if(!doc)
    return;
  auto inlet = require<Process::Inlet>(unwrap(obj), "setScenesEnabled", "an inlet");
  if(!inlet)
    return;
  const auto follow = inlet->savedSceneFollow();
  if(!follow)
  {
    if(!enabled)
      return;
    raise(QStringLiteral("Editor.setScenesEnabled: %1 has no values for the scenes")
              .arg(describeObject(inlet)));
    return;
  }
  if(follow->enabled == enabled)
    return;
  std::optional next{*follow};
  next->enabled = enabled;
  auto [m, _] = macro(*doc);
  m->submit(new Process::SetSceneFollow{*inlet, std::move(next)});
}

bool EditJsContext::scenesEnabled(QObject* obj)
{
  auto inlet = require<Process::Inlet>(unwrap(obj), "scenesEnabled", "an inlet");
  return inlet && inlet->sceneFollow();
}

QObject* EditJsContext::addPort(QObject* obj, bool input, QString type, QString name)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);
  auto proc = require<Process::ProcessModel>(obj, "addPort", "a process");
  if(!proc)
    return ret(nullptr);

  static constexpr Process::PortType types[]{
      Process::PortType::Audio, Process::PortType::Midi, Process::PortType::Message,
      Process::PortType::Texture, Process::PortType::Geometry};
  const auto t = ossia::find_if(types, [&](Process::PortType t) {
    return Process::portTypeKey(t).compare(type, Qt::CaseInsensitive) == 0;
  });
  if(t == std::end(types))
  {
    raise(QStringLiteral("Editor.addPort: unknown type of port: %1").arg(type));
    return ret(nullptr);
  }
  auto ports = proc->userPorts();
  auto cmd = ports ? ports->makeAdd(input, *t, name) : nullptr;
  if(!cmd)
  {
    raise(QStringLiteral("Editor.addPort: %1 cannot have this port")
              .arg(describeObject(proc)));
    return ret(nullptr);
  }

  // Not always the last one: a launcher has them by lane.
  std::vector<const Process::Port*> before(proc->inlets().begin(), proc->inlets().end());
  before.insert(before.end(), proc->outlets().begin(), proc->outlets().end());

  auto [m, _] = macro(*doc);
  m->submit(cmd);
  auto added = [&](const auto& all) -> QObject* {
    const auto it = ossia::find_if(
        all, [&](const Process::Port* p) { return !ossia::contains(before, p); });
    return it != all.end() ? *it : nullptr;
  };
  return ret(input ? added(proc->inlets()) : added(proc->outlets()));
}

static Process::UserPorts* userPortsOf(const Process::Port& port)
{
  auto proc = qobject_cast<Process::ProcessModel*>(port.parent());
  auto ports = proc ? proc->userPorts() : nullptr;
  return ports && ports->contains(port) ? ports : nullptr;
}

bool EditJsContext::removePort(QObject* obj)
{
  const auto port = qobject_cast<Process::Port*>(obj);
  const auto ports = port ? userPortsOf(*port) : nullptr;
  auto doc = ports ? ctx() : nullptr;
  if(!doc)
    return false;
  const auto cmd = ports->makeRemove(*port);
  if(!cmd)
  {
    const auto why = ports->whyKept(*port);
    raise(QStringLiteral("Editor.remove: %1")
              .arg(
                  why.isEmpty() ? QStringLiteral("%1 cannot be removed")
                                      .arg(describeObject(port))
                                : why));
    return true;
  }
  auto [m, _] = macro(*doc);
  m->submit(cmd);
  return true;
}

bool EditJsContext::renamePort(QObject* obj, const QString& name)
{
  const auto port = qobject_cast<Process::Port*>(obj);
  const auto ports = port ? userPortsOf(*port) : nullptr;
  auto doc = ports ? ctx() : nullptr;
  if(!doc)
    return false;
  auto [m, _] = macro(*doc);
  m->submit(ports->makeRename(*port, name));
  return true;
}

static bool isNumeric(ossia::val_type t) noexcept
{
  return t == ossia::val_type::INT || t == ossia::val_type::FLOAT
         || t == ossia::val_type::BOOL;
}

static std::size_t vectorSize(ossia::val_type t) noexcept
{
  switch(t)
  {
    case ossia::val_type::VEC2F:
      return 2;
    case ossia::val_type::VEC3F:
      return 3;
    case ossia::val_type::VEC4F:
      return 4;
    default:
      return 0;
  }
}

static ossia::value matchControlType(const ossia::value& current, ossia::value v)
{
  if(!current.valid() || !v.valid())
    return v;

  const auto target = current.get_type();
  const auto source = v.get_type();
  if(target == source)
    return v;

  if(isNumeric(target) && isNumeric(source))
    return ossia::convert(v, target);

  if(const auto n = vectorSize(target))
  {
    if(auto list = v.target<std::vector<ossia::value>>())
    {
      if(list->size() == n
         && ossia::all_of(*list, [](const ossia::value& e) {
              return isNumeric(e.get_type());
            }))
        return ossia::convert(v, target);
    }
  }
  return v;
}

void EditJsContext::setControlValue(QObject* obj, ossia::value value)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return;
  auto port = qobject_cast<Process::ControlInlet*>(obj);
  if(!port)
  {
    if(auto p = qobject_cast<Process::Port*>(obj))
      fail(QStringLiteral("Editor.setValue: port \"%1\" is not a control and holds no "
                          "value; connect a cable to it, or send it one value with "
                          "Editor.pushExecutionValue")
               .arg(p->name()));
    else
      fail(QStringLiteral("Editor.setValue: expected a control inlet, got %1")
               .arg(describeObject(obj)));
    return;
  }
  auto [m, _] = macro(*doc);
  submitControlValue(
      *m, *port, matchControlType(port->value(), std::move(value)), *doc);
}

void EditJsContext::setValue(QObject* obj, double value)
{
  obj = unwrap(obj);
  setControlValue(obj, float(value));
}

void EditJsContext::setValue(QObject* obj, QVector2D value)
{
  obj = unwrap(obj);
  setControlValue(obj, ossia::vec2f{value.x(), value.y()});
}

void EditJsContext::setValue(QObject* obj, QVector3D value)
{
  obj = unwrap(obj);
  setControlValue(obj, ossia::vec3f{value.x(), value.y(), value.z()});
}

void EditJsContext::setValue(QObject* obj, QVector4D value)
{
  obj = unwrap(obj);
  setControlValue(obj, ossia::vec4f{value.x(), value.y(), value.z(), value.w()});
}

void EditJsContext::setValue(QObject* obj, QString value)
{
  obj = unwrap(obj);
  setControlValue(obj, value.toStdString());
}

void EditJsContext::setValue(QObject* obj, bool value)
{
  obj = unwrap(obj);
  setControlValue(obj, value);
}

void EditJsContext::setValue(QObject* obj, int value)
{
  obj = unwrap(obj);
  setControlValue(obj, value);
}

void EditJsContext::setValue(QObject* obj, QList<QString> value)
{
  obj = unwrap(obj);
  std::vector<ossia::value> vals;
  for(auto& v : value)
  {
    vals.push_back(v.toStdString());
  }
  setControlValue(obj, std::move(vals));
}

// Score.setValue(Score.inlet(Score.find("Javascript"), 0), [ 0, 0.1, 2.0 ])
void EditJsContext::setValue(QObject* obj, QList<qreal> value)
{
  obj = unwrap(obj);
  std::vector<ossia::value> vals(value.begin(), value.end());
  setControlValue(obj, std::move(vals));
}

void EditJsContext::setValue(QObject* obj, QList<QVariant> value)
{
  obj = unwrap(obj);
  setControlValue(obj, ossia::qt::qt_to_ossia{}(value));
}

void EditJsContext::editValue(QObject* obj, QVariant value)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return;
  auto port = expect<Process::ControlInlet>(obj, "editValue", "a control inlet");
  if(!port)
    return;

  // In a macro the edit is part of the macro's step.
  if(inMacro(*doc))
  {
    editInMacro(*doc, *port, ossia::qt::qt_to_ossia{}(value));
    return;
  }

  doc->dispatcher.submit<Process::SetControlValue>(
      *port, ossia::qt::qt_to_ossia{}(value));
}

void EditJsContext::commitEdit()
{
  auto doc = ctx();
  // What editValue() did in a macro is committed with the macro.
  if(!doc || inMacro(*doc))
    return;
  doc->dispatcher.commit();
}

bool EditJsContext::pushExecutionValue(QObject* obj)
{
  return pushExecutionValue(obj, QVariant{});
}

bool EditJsContext::pushExecutionValue(QObject* obj, QVariant value)
{
  obj = unwrap(obj);
  auto doc = readCtx();
  if(!doc)
    return false;
  auto inlet = qobject_cast<Process::Inlet*>(obj);
  // The result says whether the value went anywhere: none of these throw.
  if(!inlet || inlet->type() != Process::PortType::Message)
  {
    qWarning().noquote() << "Editor.pushExecutionValue: expected a value inlet, got"
                         << describeObject(obj);
    return false;
  }

  auto plug = doc->findPlugin<Execution::DocumentPlugin>();
  if(!plug || !plug->isPlaying())
  {
    qWarning() << "Editor.pushExecutionValue: port" << inlet->name()
               << ": the score is not executing";
    return false;
  }

  auto& exec_ctx = plug->context();
  auto it = exec_ctx.setup.inlets.find(inlet);
  if(it == exec_ctx.setup.inlets.end() || !it->second.first || !it->second.second
     || !it->second.second->target<ossia::value_port>())
  {
    qWarning() << "Editor.pushExecutionValue: port" << inlet->name()
               << "is not part of the executing graph";
    return false;
  }

  // Nothing, or null, is a bang.
  ossia::value v = (!value.isValid() || value.isNull()) ? ossia::value{ossia::impulse{}}
                                                         : ossia::qt::qt_to_ossia{}(value);
  std::weak_ptr<ossia::graph_node> node = it->second.first;
  exec_ctx.executionQueue.enqueue(
      [node = std::move(node), port = it->second.second, v = std::move(v)]() mutable {
    if(auto n = node.lock())
      port->target<ossia::value_port>()->write_value(std::move(v), 0);
  });
  return true;
}

double EditJsContext::min(QObject* obj)
{
  obj = unwrap(obj);
  auto doc = readCtx();
  if(!doc)
    return {};
  auto port = expect<Process::ControlInlet>(obj, "min", "a control inlet");
  if(!port)
    return {};

  auto min = port->domain().get().get_min();
  if(!min.valid())
    return {};

  return ossia::convert<double>(min);
}

double EditJsContext::max(QObject* obj)
{
  obj = unwrap(obj);
  auto doc = readCtx();
  if(!doc)
    return {};
  auto port = expect<Process::ControlInlet>(obj, "max", "a control inlet");
  if(!port)
    return {};
  
  auto max = port->domain().get().get_max();
  if(!max.valid())
    return {};

  return ossia::convert<double>(max);
}

QVector<QVariant> EditJsContext::enumValues(QObject* obj)
{
  obj = unwrap(obj);
  auto doc = readCtx();
  if(!doc)
    return {};
  auto port = expect<Process::ControlInlet>(obj, "enumValues", "a control inlet");
  if(!port)
    return {};

  QVector<QVariant> ret;
  auto vals = ossia::get_values(port->domain().get());
  if(vals.empty())
    return {};

  for(auto& v : vals)
  {
    if(auto str = v.target<std::string>())
    {
      ret.push_back(QString::fromStdString(*str));
    }
    else
    {
      ret.push_back(ossia::convert<double>(v));
	}
    // FIXME handle other kinds of enums
  }
  return ret;
}

}
