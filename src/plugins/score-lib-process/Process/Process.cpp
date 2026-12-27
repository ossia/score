// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "Process.hpp"

#include <Process/StepGrid/StepGrid.hpp>
#include <Process/ProcessHost.hpp>

#include <Process/Dataflow/PortVisibility.hpp>

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/InletSources.hpp>
#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/UserPorts.hpp>
#include <Process/ExpandMode.hpp>
#include <Process/PresetHelpers.hpp>
#include <Process/TimeValue.hpp>

#include <LocalTree/ProcessComponent.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/ComponentUtils.hpp>
#include <score/model/path/Path.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/model/IdentifiedObject.hpp>
#include <score/model/Identifier.hpp>
#include <score/model/ModelMetadata.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/SetIcons.hpp>

#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/disable_fpe.hpp>
#include <ossia/detail/hash_map.hpp>
#include <ossia/network/base/device.hpp>
#include <ossia/network/base/node.hpp>

#include <QObject>

#include <wobjectimpl.h>

W_OBJECT_IMPL(Process::ProcessModel)

#if !defined(SCORE_ALL_UNITY)
template class IdentifiedObject<Process::ProcessModel>;
template class score::SerializableInterface<Process::ProcessModelFactory>;
#endif
namespace Process
{

const QIcon& getCategoryIcon(const QString& category) noexcept
{
  static const ossia::flat_map<QString, QIcon> categoryIcon{
      {"AI", makeIcon(QStringLiteral(":/icons/ai.png"))},
      {"Analysis", makeIcon(QStringLiteral(":/icons/analysis.png"))},
      {"Audio", makeIcon(QStringLiteral(":/icons/audio.png"))},
      {"Plugins", makeIcon(QStringLiteral(":/icons/filter.png"))},
      {"Midi", makeIcon(QStringLiteral(":/icons/midi.png"))},
      {"Control", makeIcon(QStringLiteral(":/icons/controls.png"))},
      {"Visuals", makeIcon(QStringLiteral(":/icons/gfx.png"))},
      {"Automations", makeIcon(QStringLiteral(":/icons/automation.png"))},
      {"Impro", makeIcon(QStringLiteral(":/icons/controls.png"))},
      {"Script", makeIcon(QStringLiteral(":/icons/script.png"))},
      {"Structure", makeIcon(QStringLiteral(":/icons/structure.png"))},
      {"Snippets", makeIcon(QStringLiteral(":/icons/snippet.png"))},
      {"Network", makeIcon(QStringLiteral(":/icons/sync.png"))},
      {"Monitoring", makeIcon(QStringLiteral(":/icons/ui.png"))},
      {"Spatial", makeIcon(QStringLiteral(":/icons/spatial.png"))},
      {"Synths", makeIcon(QStringLiteral(":/icons/synths.png"))},
      {"Timing", makeIcon(QStringLiteral(":/icons/timing.png"))},
  };
  static const QIcon invalid;
  if(auto it = categoryIcon.find(category); it != categoryIcon.end())
  {
    return it->second;
  }
  if(auto slash_it = category.indexOf("/"); slash_it != -1)
  {
    if(auto it = categoryIcon.find(category.mid(0, slash_it)); it != categoryIcon.end())
    {
      return it->second;
    }
  }
  return invalid;
}

static void connectOwn(ProcessModel& p)
{
  QObject::connect(
      &p.metadata(), &score::ModelMetadata::NameChanged, &p,
      [&p] { p.prettyNameChanged(); });
  QObject::connect(
      &p.metadata(), &score::ModelMetadata::LabelChanged, &p,
      [&p] { p.prettyNameChanged(); });
  QObject::connect(&p, &ProcessModel::resetExecution, &p, [&p] {
    for(auto port : p.inlets())
      port->executionReset();
    for(auto port : p.outlets())
      port->executionReset();
  });
}

ProcessModel::ProcessModel(
    TimeVal duration, const Id<ProcessModel>& id, const QString& name, QObject* parent)
    : Entity{id, name, parent}
    , m_duration{std::move(duration)}
    , m_slotHeight{DefaultSlotHeight}
    , m_loopDuration{m_duration}
    , m_size{200, 100}
    , m_loops{false}
{
  ossia::disable_fpe();
  connectOwn(*this);
  // metadata().setInstanceName(*this);
}

ProcessModel::~ProcessModel()
{
  identified_object_destroying(this);
}

QString ProcessModel::effect() const noexcept
{
  return {};
}

void ProcessModel::setDurationAndScale(const TimeVal& newDuration) noexcept
{
  setDuration(newDuration);
}

void ProcessModel::setDurationAndGrow(const TimeVal& newDuration) noexcept
{
  setDuration(newDuration);
}

void ProcessModel::setDurationAndShrink(const TimeVal& newDuration) noexcept
{
  setDuration(newDuration);
}

ProcessModel::ProcessModel(DataStream::Deserializer& vis, QObject* parent)
    : Entity(vis, parent)
{
  ossia::disable_fpe();
  vis.writeTo(*this);
  connectOwn(*this);
}

ProcessModel::ProcessModel(JSONObject::Deserializer& vis, QObject* parent)
    : Entity(vis, parent)
{
  ossia::disable_fpe();
  vis.writeTo(*this);
  connectOwn(*this);
}

QString ProcessModel::prettyName() const noexcept
{
  // Default scripting names are address-safe; titles retain the original Unicode.
  // Authored names and serialized scripting identifiers must stay unchanged.
  if(!metadata().touchedName() && !metadata().getName().isEmpty())
    return QStringLiteral("%1.%2")
        .arg(prettyShortName())
        .arg(metadata().instanceNumber().value_or(id().val()));
  return metadata().getName();
}

QString nameInHost(const ProcessModel& process)
{
  if(const auto host = asHost(static_cast<const QObject*>(process.parent())))
    if(auto name = host->childName(process); !name.isEmpty())
      return name;
  return process.metadata().getName();
}

QString titleOf(const ProcessModel& process)
{
  const auto& meta = process.metadata();
  if(meta.touchedName())
    return meta.getName();
  const auto kind = process.prettyShortName();
  const auto name = process.prettyName();
  const bool numbered
      = name
        == QStringLiteral("%1.%2").arg(kind).arg(
            meta.instanceNumber().value_or(process.id().val()));
  return name.isEmpty() || numbered ? kind : name;
}

void ProcessModel::setParentDuration(ExpandMode mode, const TimeVal& t) noexcept
{
  switch(mode)
  {
    case ExpandMode::Scale:
      setDurationAndScale(t);
      break;
    case ExpandMode::GrowShrink: {
      if(duration() < t)
        setDurationAndGrow(t);
      else
        setDurationAndShrink(t);
      break;
    }
    case ExpandMode::ForceGrow: {
      if(duration() < t)
        setDurationAndGrow(t);
      break;
    }
    case ExpandMode::CannotExpand:
    default:
      break;
  }
}

TimeVal ProcessModel::contentDuration() const noexcept
{
  return TimeVal::zero();
}

void ProcessModel::setDuration(const TimeVal& other) noexcept
{
  m_duration = other;
  durationChanged(m_duration);
}

const TimeVal& ProcessModel::duration() const noexcept
{
  return m_duration;
}

ProcessStateDataInterface* ProcessModel::startStateData() const noexcept
{
  return nullptr;
}

ProcessStateDataInterface* ProcessModel::endStateData() const noexcept
{
  return nullptr;
}

Selection ProcessModel::selectableChildren() const noexcept
{
  Selection s;
  if(auto host = asHost())
    for(auto& child : host->childProcesses())
      s.append(child);
  return s;
}

Selection ProcessModel::selectedChildren() const noexcept
{
  Selection s;
  if(auto host = asHost())
    for(auto& child : host->childProcesses())
      if(child.selection.get())
        s.append(child);
  return s;
}

void ProcessModel::setSelection(const Selection& s) const noexcept
{
  ossia::hash_set<const QObject*> selected;
  selected.reserve(s.size());
  for(const auto& obj : s)
    selected.insert(obj.data());

  for(Selectable* child : this->findChildren<Selectable*>())
    child->set(selected.contains(child->parent()));
}

Process::Inlet* ProcessModel::inlet(const Id<Process::Port>& p) const noexcept
{
  for(auto e : m_inlets)
    if(e->id() == p)
      return e;
  return nullptr;
}

Process::Outlet* ProcessModel::outlet(const Id<Process::Port>& p) const noexcept
{
  for(auto e : m_outlets)
    if(e->id() == p)
      return e;
  return nullptr;
}

void ProcessModel::loadPreset(const Preset& preset)
{
  const rapidjson::Document doc = readJson(preset.data);
  loadFixedControls(doc.GetArray(), *this);
}

Preset ProcessModel::savePreset() const noexcept
{
  Preset p;
  p.name = this->metadata().getName();
  p.key.key = this->concreteKey();

  JSONReader r;
  saveFixedControls(r, *this);
  p.data = r.toByteArray();
  return p;
}

std::vector<Preset> ProcessModel::builtinPresets() const noexcept
{
  return {};
}

bool ProcessModel::presetMatches(const Preset& preset) const noexcept
{
  return preset.key.key == concreteKey() && preset.key.effect == effect();
}

bool ProcessModel::presetChangesPorts(const Preset& preset) const noexcept
{
  if(flags() & ProcessFlags::DynamicPorts)
    return true;
  return !preset.key.effect.isEmpty() && preset.key.effect != effect();
}

bool ProcessModel::scriptPresetChangesPorts(const Preset& preset) const noexcept
{
  return !preset.key.effect.isEmpty() && preset.key.effect != effect();
}

void ProcessModel::ancestorStartDateChanged() { }

void ProcessModel::ancestorTempoChanged() { }

QByteArray ProcessModel::scenePlacement() const
{
  return {};
}

void ProcessModel::setScenePlacement(const QByteArray&) { }

void ProcessModel::forEachControl(
    smallfun::function<void(ControlInlet&, const ossia::value&)> f) const
{
  for(const auto& inlet : m_inlets)
  {
    if(auto ctrl = qobject_cast<Process::ControlInlet*>(inlet))
    {
      f(*ctrl, ctrl->value());
    }
  }
}

void ProcessModel::setCreatingControls(bool ok) { }

bool ProcessModel::creatingControls() const noexcept
{
  return this->flags() & ProcessFlags::CreateControls;
}

void ProcessModel::setScriptable(bool b)
{
  if(b != m_scriptable)
  {
    m_scriptable = b;
    scriptableChanged(b);
  }
}

void ProcessModel::setNodeState(NodeState s)
{
  if(s == m_nodeState)
    return;

  // The state that begins is told before the one that ends: whoever follows
  // both does not see the process run between a mute and a bypass.
  const auto old = std::exchange(m_nodeState, s);
  if(s == NodeState::Muted)
    mutedChanged(true);
  else if(s == NodeState::Bypassed)
    bypassedChanged(true);
  if(old == NodeState::Muted)
    mutedChanged(false);
  else if(old == NodeState::Bypassed)
    bypassedChanged(false);
  nodeStateChanged(s);
}

void ProcessModel::setMuted(bool b)
{
  if(b != muted())
    setNodeState(b ? NodeState::Muted : NodeState::On);
}

void ProcessModel::setBypassed(bool b)
{
  if(b != bypassed())
    setNodeState(b ? NodeState::Bypassed : NodeState::On);
}

std::optional<BypassPorts> ProcessModel::bypassPorts() const noexcept
{
  const auto in = ossia::find_if(m_inlets, [](const Process::Inlet* i) {
    return !qobject_cast<const Process::ControlInlet*>(i);
  });
  if(in == m_inlets.end() || m_outlets.empty())
    return std::nullopt;

  const Process::Outlet* out = m_outlets.front();
  if((*in)->type() != out->type())
    return std::nullopt;
  return BypassPorts{*in, out};
}

std::vector<BypassPorts> ProcessModel::otherBypassPorts() const
{
  return {};
}

void ProcessModel::setLoops(bool b)
{
  if(b != m_loops)
  {
    m_loops = b;
    loopsChanged(b);
  }
}

void ProcessModel::setStartOffset(TimeVal b)
{
  if(b != m_startOffset)
  {
    m_startOffset = b;
    startOffsetChanged(b);
  }
}

void ProcessModel::setLoopDuration(TimeVal b)
{
  if(b.msec() < 0.1)
    b = TimeVal::fromMsecs(0.1);

  if(b != m_loopDuration)
  {
    m_loopDuration = b;
    loopDurationChanged(b);
  }
}

QPointF ProcessModel::position() const noexcept
{
  return m_position;
}

QSizeF ProcessModel::size() const noexcept
{
  return m_size;
}

void ProcessModel::setPosition(const QPointF& v)
{
  if(v != m_position)
  {
    m_position = v;
    positionChanged(v);
  }
}

void ProcessModel::setSize(const QSizeF& v)
{
  if(v != m_size)
  {
    m_size = v;
    sizeChanged(v);
  }
}

FoldMode ProcessModel::foldMode() const noexcept
{
  return m_foldMode;
}

void ProcessModel::setFoldMode(FoldMode v)
{
  if(v != m_foldMode)
  {
    m_foldMode = v;
    foldModeChanged(v);
  }
}

bool ProcessModel::folded() const noexcept
{
  switch(m_foldMode)
  {
    case FoldMode::Folded:
      return true;
    case FoldMode::Unfolded:
      return false;
    case FoldMode::Auto:
    default:
      return std::ssize(m_inlets) > MaxUnpaginatedControls;
  }
}

double ProcessModel::getSlotHeight() const noexcept
{
  return m_slotHeight;
}

void ProcessModel::setSlotHeight(double v) noexcept
{
  m_slotHeight = v;
  slotHeightChanged(v);
}

void ProcessModel::setExecuting(bool e)
{
  m_executing = e;
}

void ProcessModel::setMonitor(std::shared_ptr<Monitor> m)
{
  if(m == m_monitor)
    return;
  m_monitor = std::move(m);
  monitorChanged();
}

std::optional<Process::MagneticInfo>
ProcessModel::magneticPosition(const QObject* o, const TimeVal t) const noexcept
{
  return {};
}

std::vector<std::pair<QString, ossia::value>>
ProcessModel::namedValues(const Process::ControlInlet&) const
{
  return {};
}

std::vector<PatternRef> ProcessModel::patternsOf(const Process::ControlInlet&) const
{
  return {};
}

bool ProcessModel::externalSourceOutOfDate() const noexcept
{
  return false;
}

score::Command*
ProcessModel::refreshFromExternalSource(const score::DocumentContext& ctx) const
{
  return nullptr;
}

score::Command* ProcessModel::changePortAddress(
    const Process::Port&, const Device::FullAddressAccessorSettings&) const
{
  return nullptr;
}

ProcessModel* parentProcess(QObject* obj) noexcept
{
  if(obj)
    obj = obj->parent();

  while(obj && !qobject_cast<ProcessModel*>(obj))
  {
    obj = obj->parent();
  }

  if(obj)
    return static_cast<ProcessModel*>(obj);
  return nullptr;
}

const ProcessModel* parentProcess(const QObject* obj) noexcept
{
  if(obj)
    obj = obj->parent();

  while(obj && !qobject_cast<const ProcessModel*>(obj))
  {
    obj = obj->parent();
  }

  if(obj)
    return static_cast<const ProcessModel*>(obj);
  return nullptr;
}

QString processLocalTreeAddress(const ProcessModel& proc)
{
  if(auto lt = findComponent<LocalTree::ProcessComponent>(proc.components()))
  {
    return QString::fromStdString(
        lt->node().get_device().get_name() + ":" + lt->node().osc_address());
  }
  return {};
}
}

#include <Process/ProcessHost.hpp>
namespace Process
{
ProcessHost::~ProcessHost() = default;

ProcessHost::HoldPorts::HoldPorts(ProcessHost& host) noexcept
    : m_host{host}
{
  m_host.m_portHolds++;
}

ProcessHost::HoldPorts::~HoldPorts()
{
  if(--m_host.m_portHolds == 0)
    m_host.updatePorts();
}

ProcessHost* asHost(QObject* obj) noexcept
{
  if(auto p = qobject_cast<ProcessModel*>(obj))
    return p->asHost();
  return nullptr;
}

const ProcessHost* asHost(const QObject* obj) noexcept
{
  return asHost(const_cast<QObject*>(obj));
}

bool ownedByHost(const ProcessModel& proc) noexcept
{
  if(proc.madeByParent())
    return true;
  const auto host = asHost(static_cast<const QObject*>(proc.parent()));
  return host && host->ownsChild(proc);
}

bool isInMixedGraph(const Outlet& outlet) noexcept
{
  if(outlet.type() != PortType::Audio)
    return false;
  const auto process = qobject_cast<const ProcessModel*>(outlet.parent());
  const auto graph = process ? asHost(process->parent()) : nullptr;
  const auto mixer = graph ? asHost(graph->hostProcess().parent()) : nullptr;
  return mixer && mixer->mixesGraphs();
}

bool isCabledToOutputs(const Outlet& outlet) noexcept
{
  if(outlet.type() == PortType::Message || outlet.cables().empty())
    return false;
  const auto doc = score::IDocument::try_documentFromObject(outlet);
  return doc && ossia::any_of(outlet.cables(), [&](const Path<Cable>& path) {
    const auto cable = path.try_find(doc->context());
    const auto sink
        = cable && cable->enabled() ? cable->sink().try_find(doc->context()) : nullptr;
    const auto block
        = sink ? qobject_cast<const ProcessModel*>(sink->parent()) : nullptr;
    return block && block->madeByParent();
  });
}

bool isSentToParent(const Outlet& outlet) noexcept
{
  return outlet.propagate() && !isCabledToOutputs(outlet);
}

bool isPropagated(const Outlet& outlet) noexcept
{
  return isSentToParent(outlet) && !(isInMixedGraph(outlet) && hasCableOn(outlet));
}

bool isMarkedPropagated(const Outlet& outlet) noexcept
{
  return outlet.propagate() || isCabledToOutputs(outlet);
}

static const UserPorts* outputsAround(const Outlet& outlet) noexcept
{
  const auto process = qobject_cast<const ProcessModel*>(outlet.parent());
  const auto container = process ? parentProcess(process) : nullptr;
  const auto ports = container ? container->userPorts() : nullptr;
  return ports && ports->hasOutputs() ? ports : nullptr;
}

bool leavesByOutputs(const Outlet& outlet) noexcept
{
  return outputsAround(outlet);
}

void setPropagates(
    const Outlet& outlet, bool propagates, const score::DocumentContext& ctx)
{
  if(isMarkedPropagated(outlet) == propagates)
    return;
  const auto ports = outputsAround(outlet);
  if(!ports || !ports->setPropagates(outlet, propagates, ctx))
    CommandDispatcher<>{ctx.commandStack}.submit<SetPropagate>(outlet, propagates);
}
}
