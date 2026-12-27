// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com

#include "IntervalModel.hpp"

#include <Process/Dataflow/NodeItemGeometry.hpp>
#include <Process/Dataflow/UserPorts.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>
#include <Process/Scene/Scene.hpp>
#include <Process/Style/ScenarioStyle.hpp>
#include <Process/TimeValue.hpp>

#include <Curve/CurveModel.hpp>
#include <Curve/Segment/Linear/LinearSegment.hpp>

#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Document/Interval/SceneModel.hpp>
#include <Scenario/Document/BaseScenario/BaseScenario.hpp>
#include <Scenario/Document/Interval/IntervalDurations.hpp>
#include <Scenario/Document/Interval/SceneRow.hpp>
#include <Scenario/Document/Interval/Slot.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/Tempo/TempoProcess.hpp>
#include <Scenario/Settings/ScenarioSettingsModel.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/model/ModelMetadata.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentPresenter.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>
#include <ossia/detail/ssize.hpp>

#include <wobjectimpl.h>

#include <algorithm>
#include <compare>
#include <optional>
#include <utility>
#include <vector>
W_OBJECT_IMPL(Scenario::IntervalModel)

namespace Scenario
{
class StateModel;
class TimeSyncModel;
IntervalModel::IntervalModel(
    const Id<IntervalModel>& id, double yPos, const score::DocumentContext& ctx,
    QObject* parent)
    : Entity{id, Metadata<ObjectKey_k, IntervalModel>::get(), parent}
    , inlet{std::make_unique<Process::AudioInlet>(
          "Audio In", Id<Process::Port>(0), this)}
    , outlet{std::make_unique<Process::AudioOutlet>(
          "Audio Out", Id<Process::Port>(0), this)}
    , m_context{ctx}
    , m_executionState{}
    , m_viewMode{ViewMode::Temporal}
    , m_smallViewShown{}
    , m_muted{}
    , m_liveMuted{}
    , m_soloed{}
    , m_soloMuted{}
    , m_executing{}
    , m_hasSignature{}
    , m_graphal{}
    , m_viewModeSettled{}
{
  initConnections();
  metadata().setInstanceName(*this);
  const score::Brush& defaultBrush
      = Process::Style::instance().IntervalDefaultBackground();
  metadata().setColor(&defaultBrush);
  setHeightPercentage(yPos);

  outlet->setPropagate(true);
  makeOtherPorts();
}

IntervalModel::~IntervalModel()
{
  static_assert(
      identified_entity<IntervalModel> && !abstract_base<IntervalModel>
          && !is_custom_serialized<IntervalModel>::value,
      "");
  processes.clear();
  m_sceneModels.clear();
  identified_object_destroying(this);
}
void IntervalModel::initConnections()
{
  con(this->duration, &IntervalDurations::speedChanged, this,
      &IntervalModel::ancestorTempoChanged);
  processes.mutable_added.connect<&IntervalModel::on_addProcess>(this);
  processes.removing.connect<&IntervalModel::on_removingProcess>(this);
}

IntervalModel::IntervalModel(
    DataStream::Deserializer& vis, const score::DocumentContext& ctx, QObject* parent)
    : Entity{vis, parent}
    , m_context{ctx}
    , m_executionState{}
    , m_viewMode{ViewMode::Temporal}
    , m_smallViewShown{}
    , m_muted{}
    , m_liveMuted{}
    , m_soloed{}
    , m_soloMuted{}
    , m_executing{}
    , m_hasSignature{}
    , m_graphal{}
    , m_viewModeSettled{}
{
  initConnections();
  vis.writeTo(*this);
}

IntervalModel::IntervalModel(
    JSONObject::Deserializer& vis, const score::DocumentContext& ctx, QObject* parent)
    : Entity{vis, parent}
    , m_context{ctx}
    , m_executionState{}
    , m_viewMode{ViewMode::Temporal}
    , m_smallViewShown{}
    , m_muted{}
    , m_liveMuted{}
    , m_soloed{}
    , m_soloMuted{}
    , m_executing{}
    , m_hasSignature{}
    , m_graphal{}
    , m_viewModeSettled{}
{
  initConnections();
  vis.writeTo(*this);
}

IntervalModel::IntervalModel(
    DataStream::Deserializer&& vis, const score::DocumentContext& ctx, QObject* parent)
    : Entity{vis, parent}
    , m_context{ctx}
    , m_executionState{}
    , m_viewMode{ViewMode::Temporal}
    , m_smallViewShown{}
    , m_muted{}
    , m_liveMuted{}
    , m_soloed{}
    , m_soloMuted{}
    , m_executing{}
    , m_hasSignature{}
    , m_graphal{}
    , m_viewModeSettled{}
{
  initConnections();
  vis.writeTo(*this);
}

IntervalModel::IntervalModel(
    JSONObject::Deserializer&& vis, const score::DocumentContext& ctx, QObject* parent)
    : Entity{vis, parent}
    , m_context{ctx}
    , m_executionState{}
    , m_viewMode{ViewMode::Temporal}
    , m_smallViewShown{}
    , m_muted{}
    , m_liveMuted{}
    , m_soloed{}
    , m_soloMuted{}
    , m_executing{}
    , m_hasSignature{}
    , m_graphal{}
    , m_viewModeSettled{}
{
  initConnections();
  vis.writeTo(*this);
}

void IntervalModel::setHasTimeSignature(bool b)
{
  if(b != m_hasSignature)
  {
    m_hasSignature = b;
    if(b && m_signatures.empty())
    {
      m_signatures[TimeVal::zero()] = {4, 4};
    }
    hasTimeSignatureChanged(b);
  }
}

TimeVal IntervalModel::contentDuration() const noexcept
{
  TimeVal min_time
      = (duration.isMaxInfinite() ? duration.defaultDuration() : duration.maxDuration());
  if(!sceneMarkers().empty())
    min_time = std::max(min_time, sceneMarkers().back().date);

  for(Process::ProcessModel& proc : processes)
  {
    if(!(proc.flags() & Process::TimeIndependent))
    {
      if(auto d = proc.contentDuration(); d > min_time)
        min_time = d;
    }
  }

  return min_time * 1.1;
}

TempoProcess* IntervalModel::tempoCurve() const noexcept
{
  for(auto& proc : processes)
  {
    if(auto tempo = qobject_cast<TempoProcess*>(&proc))
    {
      return tempo;
    }
  }
  return nullptr;
}

void IntervalModel::ancestorStartDateChanged()
{
  for(auto& proc : processes)
    proc.ancestorStartDateChanged();
}

void IntervalModel::ancestorTempoChanged()
{
  if(!tempoCurve())
  {
    for(auto& proc : processes)
      proc.ancestorTempoChanged();
  }
}

void IntervalModel::addSignature(TimeVal t, ossia::time_signature sig)
{
  m_signatures[t] = sig;
  timeSignaturesChanged(m_signatures);
}

void IntervalModel::removeSignature(TimeVal t)
{
  m_signatures.erase(t);
  timeSignaturesChanged(m_signatures);
}
const TimeSignatureMap& IntervalModel::timeSignatureMap() const noexcept
{
  return m_signatures;
}

void IntervalModel::setTimeSignatureMap(const TimeSignatureMap& map)
{
  // qDebug() << "New map";
  // for(auto& [a,b]: map)
  //   qDebug() << a.msec() << b.upper << "/" << b.lower;
  if(map != m_signatures)
  {
    m_signatures = map;
    timeSignaturesChanged(map);
  }
}

double launchQuantization(const IntervalModel& itv)
{
  double quantRate = itv.quantizationRate();
  if(quantRate < 0)
  {
    auto parent_metrics = closestParentWithMusicalMetrics(&itv);
    if(parent_metrics.parent)
      quantRate = parent_metrics.parent->quantizationRate();
    else if(parent_metrics.lastFound)
      quantRate = parent_metrics.lastFound->quantizationRate();
  }
  return quantRate < 0 ? 0. : quantRate;
}

void IntervalModel::setExclusiveGroup(int g)
{
  g = std::clamp(g, -1, maxExclusiveGroup);
  if(g != m_exclusiveGroup)
  {
    m_exclusiveGroup = g;
    exclusiveGroupChanged(g);
  }
}

const Process::SceneSettings* IntervalModel::scenes() const noexcept
{
  return m_ownScenes && m_scenes && !m_scenes->scenes.empty() ? m_scenes.get() : nullptr;
}

SceneLevel IntervalModel::sceneLevel() const noexcept
{
  return !m_ownScenes ? SceneLevel::Parent
         : scenes()   ? SceneLevel::Own
                      : SceneLevel::None;
}

void IntervalModel::onHeldScenesChanged(
    const QObject& receiver, std::function<void()> f) const
{
  connect(this, &IntervalModel::scenesChanged, &receiver, std::move(f));
}

TimeVal IntervalModel::latestEnd() const noexcept
{
  return std::max(duration.defaultDuration(), duration.maxDuration());
}

void IntervalModel::setWaitingMarker(std::optional<TimeVal> date)
{
  if(date == m_waitingMarker)
    return;
  m_waitingMarker = date;
  waitingMarkerChanged();
}

void IntervalModel::setFollowsMarkers(bool follows)
{
  if(follows == m_followsMarkers)
    return;
  m_followsMarkers = follows;
  followsMarkersChanged();
}

bool IntervalModel::reaches(const TimeVal& date) const noexcept
{
  const auto end = latestEnd();
  return end.infinite() || date < end;
}

void IntervalModel::showSceneMarkers()
{
  if(const auto& m = sceneMarkers();
     !m.empty() && m.back().date > duration.guiDuration())
    duration.setGuiDuration(m.back().date * 1.1);
}

void IntervalModel::onLatestEndChanged(
    const QObject& receiver, std::function<void()> f) const
{
  connect(&duration, &IntervalDurations::maxDurationChanged, &receiver, std::move(f));
}

void IntervalModel::setScenes(const std::optional<Process::SceneSettings>& s, bool own)
{
  if(own == m_ownScenes && (s ? (m_scenes && *m_scenes == *s) : !m_scenes))
    return;
  m_scenes = s ? std::make_unique<Process::SceneSettings>(*s) : nullptr;
  m_ownScenes = own;
  updateSceneModels();
  showSceneMarkers();
  scenesChanged();
}

void IntervalModel::makeOtherPorts()
{
  if(m_graphal)
    return;
  static constexpr int firstId = 100;
  using enum Process::PortType;
  for(int i = 0; const auto type : {Midi, Texture, Geometry})
  {
    const auto name = Process::portTypeKey(type);
    const Id<Process::Port> id{firstId + i};
    if(auto& in = otherInlets[i]; !in)
      in.reset(static_cast<Process::Inlet*>(
          Process::makePort(true, type, name + QStringLiteral(" In"), id, this)));
    if(auto& out = otherOutlets[i]; !out)
    {
      out.reset(static_cast<Process::Outlet*>(
          Process::makePort(false, type, name + QStringLiteral(" Out"), id, this)));
      if(out)
        out->setPropagate(true);
    }
    i++;
  }
}

SceneModel* IntervalModel::sceneModel(const Id<Process::Scene>& scene) const noexcept
{
  const auto it = ossia::find_if(
      m_sceneModels, [&](const auto& m) { return m->id().val() == scene.val(); });
  return it != m_sceneModels.end() ? it->get() : nullptr;
}

void IntervalModel::updateSceneModels()
{
  const auto has = [this](const SceneModel& m) {
    return m_scenes && m_scenes->find(Id<Process::Scene>{m.id().val()});
  };
  ossia::remove_erase_if(m_sceneModels, [&](const auto& m) { return !has(*m); });
  if(!m_scenes)
    return;
  for(const auto& scene : m_scenes->scenes)
  {
    if(sceneModel(scene.id))
      continue;
    // By id: an undo gives the same order back
    const auto at = ossia::find_if(
        m_sceneModels, [&](const auto& m) { return m->id().val() > scene.id.val(); });
    auto& m = **m_sceneModels.insert(
        at, std::make_unique<SceneModel>(Id<SceneModel>{scene.id.val()}, *this));
    m.processes.added.connect<&IntervalModel::on_sceneProcess>(this);
    m.processes.removed.connect<&IntervalModel::on_sceneProcess>(this);
  }
}

void IntervalModel::on_sceneProcess(const Process::ProcessModel&)
{
  sceneProcessesChanged();
}

const std::vector<Process::SceneMarker>& IntervalModel::sceneMarkers() const noexcept
{
  static const std::vector<Process::SceneMarker> none;
  const auto s = scenes();
  return s ? s->markers : none;
}

void IntervalModel::setSceneMarkers(const std::vector<Process::SceneMarker>& markers)
{
  if(!m_scenes || m_scenes->markers == markers)
    return;
  m_scenes->markers = markers;
  showSceneMarkers();
  scenesChanged();
}

const Process::SceneStatus& IntervalModel::sceneStatus() const noexcept
{
  static const Process::SceneStatus none;
  return m_sceneStatus ? *m_sceneStatus : none;
}

void IntervalModel::setSceneStatus(const Process::SceneStatus& s)
{
  if(sceneStatus() == s)
    return;
  auto before = sceneStatus();
  before.wait = s.wait;
  const bool same = before == s;
  if(s == Process::SceneStatus{})
    m_sceneStatus.reset();
  else if(m_sceneStatus)
    *m_sceneStatus = s;
  else
    m_sceneStatus = std::make_unique<Process::SceneStatus>(s);
  if(same)
    sceneWaitChanged();
  else
    sceneStatusChanged();
}

void IntervalModel::forgetWaitingScene()
{
  if(!sceneStatus().running)
    setSceneStatus({});
}

const Process::TriggerStates& IntervalModel::triggerStates() const noexcept
{
  static const Process::TriggerStates none;
  return m_triggerStates ? *m_triggerStates : none;
}

void IntervalModel::setTriggerStates(Process::TriggerStates s)
{
  if(triggerStates() == s)
    return;
  if(s.empty())
    m_triggerStates.reset();
  else if(m_triggerStates)
    *m_triggerStates = std::move(s);
  else
    m_triggerStates = std::make_unique<Process::TriggerStates>(std::move(s));
  triggerStatesChanged();
}

void IntervalModel::forEachAddress(
    const std::function<void(const State::AddressAccessor&)>& f) const
{
  if(!m_scenes)
    return;
  for(const auto& s : m_scenes->scenes)
  {
    for(const auto& m : s.messages)
      f(m.address);
    LocalTree::forEachAddress(s.trigger, f);
  }
}

static std::optional<Process::SceneSettings>
mappedScenes(const Process::SceneSettings* scenes, const LocalTree::AddressMapping& map)
{
  if(!scenes || ossia::none_of(scenes->scenes, [](const Process::Scene& s) {
       return !s.messages.empty() || s.trigger.hasChildren();
     }))
    return std::nullopt;
  auto res = *scenes;
  bool changed = false;
  for(auto& s : res.scenes)
  {
    for(auto& m : s.messages)
    {
      if(auto next = map(m.address))
      {
        m.address = *std::move(next);
        changed = true;
      }
    }
    LocalTree::mapAddresses(s.trigger, map, changed);
  }
  if(!changed || res == *scenes)
    return std::nullopt;
  return res;
}

void IntervalModel::mapAddresses(const LocalTree::AddressMapping& map)
{
  if(auto next = mappedScenes(m_scenes.get(), map))
    setScenes(next, m_ownScenes);
}

score::Command*
IntervalModel::changeAddresses(const LocalTree::AddressMapping& map) const
{
  if(auto next = mappedScenes(m_scenes.get(), map))
    return new Command::ChangeSceneAddresses{*this, *std::move(next)};
  return nullptr;
}

void IntervalModel::onAddressesChanged(QObject& receiver, std::function<void()> f)
{
  con(*this, &IntervalModel::scenesChanged, &receiver, std::move(f));
}

QString IntervalModel::holderName() const
{
  return tr("Scenes of %1").arg(metadata().getName());
}

void IntervalModel::setScriptable(bool b)
{
  if(b != m_scriptable)
  {
    m_scriptable = b;
    scriptableChanged(b);
  }
}

void IntervalModel::setRunCount(int c)
{
  if(c != m_runCount)
  {
    m_runCount = c;
    runCountChanged(c);
  }
}

ossia::musical_sync IntervalModel::quantizationRate() const noexcept
{
  return m_quantRate;
}

void IntervalModel::setQuantizationRate(ossia::musical_sync b)
{
  if(b != m_quantRate)
  {
    m_quantRate = b;
    quantizationRateChanged(b);
  }
}

const Id<StateModel>& IntervalModel::startState() const noexcept
{
  return m_startState;
}

void IntervalModel::setStartState(const Id<StateModel>& e)
{
  m_startState = e;
}

const Id<StateModel>& IntervalModel::endState() const noexcept
{
  return m_endState;
}

void IntervalModel::setEndState(const Id<StateModel>& endState)
{
  m_endState = endState;
}

const TimeVal& IntervalModel::date() const noexcept
{
  return m_date;
}

void IntervalModel::setStartDate(const TimeVal& start)
{
  m_date = start;

  for(auto& proc : processes)
    proc.ancestorStartDateChanged();

  dateChanged(start);
}

void IntervalModel::translate(const TimeVal& deltaTime)
{
  setStartDate(m_date + deltaTime);
}

// Simple getters and setters

double IntervalModel::heightPercentage() const noexcept
{
  return m_heightPercentage;
}

// Should go in an "execution" object.
void IntervalModel::startExecution()
{
  for(Process::ProcessModel& proc : processes)
  {
    proc.setExecuting(true);
    proc.startExecution(); // prevents editing
  }
}
void IntervalModel::stopExecution()
{
  duration.setPlayPercentage(0);
  if(!m_hasSignature)
    duration.setSpeed(1.0);
  setLiveMuted(m_muted);

  for(Process::ProcessModel& proc : processes)
  {
    proc.setExecuting(false);
    proc.stopExecution();
  }
  setExecuting(false);
}

void IntervalModel::reset()
{
  duration.setPlayPercentage(0);

  if(!m_hasSignature)
    duration.setSpeed(1.0);
  setLiveMuted(m_muted);

  for(Process::ProcessModel& proc : processes)
  {
    proc.setExecuting(false);
    proc.resetExecution();
    proc.stopExecution();
  }

  setExecutionState(IntervalExecutionState::Enabled);
  setExecuting(false);
}

void IntervalModel::setHeightPercentage(double arg)
{
  if(m_heightPercentage != arg)
  {
    m_heightPercentage = arg;
    heightPercentageChanged(arg);
  }
}

void IntervalModel::setExecutionState(IntervalExecutionState s)
{
  if(s != m_executionState)
  {
    m_executionState = s;
    executionStateChanged(executionState());
  }
}

IntervalExecutionState IntervalModel::executionState() const
{
  switch(m_executionState)
  {
    case IntervalExecutionState::Enabled:
      return effectivelyMuted() ? IntervalExecutionState::Muted
                                : IntervalExecutionState::Enabled;
    default:
      return m_executionState;
  }
}

IntervalModel::ViewMode IntervalModel::viewMode() const noexcept
{
  return m_viewMode;
}

void IntervalModel::setViewMode(IntervalModel::ViewMode v)
{
  if(v != m_viewMode)
  {
    m_viewMode = v;
    viewModeChanged(v);
  }
}

bool IntervalModel::hasNodalSlot() const noexcept
{
  constexpr auto nodal = [](const auto& slt) { return slt.nodal; };
  return ossia::any_of(m_smallView, nodal) || ossia::any_of(m_fullView, nodal);
}

std::optional<QPointF> IntervalModel::nodalCenter() const noexcept
{
  return m_nodalCenter;
}

void IntervalModel::setNodalCenter(std::optional<QPointF> center)
{
  if(m_nodalCenter != center)
  {
    m_nodalCenter = center;
    if(center)
      nodalCenterChanged(*center);
  }
}

QPointF IntervalModel::legacyNodalOffset() const noexcept
{
  return m_nodalOffset;
}

double IntervalModel::nodalScale() const noexcept
{
  return m_nodalScale;
}

void IntervalModel::setNodalScale(double zoom)
{
  if(m_nodalScale != zoom)
  {
    m_nodalScale = zoom;
    nodalScaleChanged(m_nodalScale);
  }
}

ZoomRatio IntervalModel::zoom() const noexcept
{
  return m_zoom;
}

void IntervalModel::setZoom(const ZoomRatio& zoom)
{
  m_zoom = zoom;
}

TimeVal IntervalModel::midTime() const noexcept
{
  return m_center;
}

void IntervalModel::setMidTime(const TimeVal& value)
{
  m_center = value;
}

void IntervalModel::setSmallViewVisible(bool v)
{
  if(v != m_smallViewShown)
  {
    m_smallViewShown = v;
    smallViewVisibleChanged(v);
  }
}

bool IntervalModel::smallViewVisible() const noexcept
{
  return m_smallViewShown;
}

void IntervalModel::clearSmallView()
{
  m_smallView.clear();
  rackChanged(Slot::SmallView);
}

void IntervalModel::clearFullView()
{
  m_fullView.clear();
  rackChanged(Slot::FullView);
}

void IntervalModel::replaceSmallView(const Rack& other)
{
  m_smallView = other;
  rackChanged(Slot::SmallView);
}

void IntervalModel::restoreSmallView(const Rack& other)
{
  if(m_smallView == other)
    return;

  const auto n = m_smallView.size();
  if(other.size() == n + 1)
  {
    // One slot to put back: the first index where the racks differ.
    std::size_t k = 0;
    while(k < n && m_smallView[k] == other[k])
      k++;
    if(std::equal(m_smallView.begin() + k, m_smallView.end(), other.begin() + k + 1))
      addSlot(other[k], int(k));
  }
  else if(other.size() == n && n > 0)
  {
    // One layer to put back into one slot.
    std::size_t k = 0;
    while(k < n && m_smallView[k] == other[k])
      k++;
    if(k < n
       && std::equal(m_smallView.begin() + k + 1, m_smallView.end(), other.begin() + k + 1))
    {
      auto& cur = m_smallView[k];
      const auto& tgt = other[k];
      if(tgt.processes.size() == cur.processes.size() + 1 && tgt.nodal == cur.nodal)
      {
        std::size_t i = 0;
        while(i < cur.processes.size() && cur.processes[i] == tgt.processes[i])
          i++;
        if(std::equal(
               cur.processes.begin() + i, cur.processes.end(),
               tgt.processes.begin() + i + 1))
        {
          const auto id = tgt.processes[i];
          cur.processes.insert(cur.processes.begin() + i, id);
          const bool resized = cur.height != tgt.height;
          cur.height = tgt.height;
          cur.focus = tgt.focus;
          layerAdded({int(k), Slot::SmallView}, id);
          if(tgt.frontProcess)
            putLayerToFront(int(k), *tgt.frontProcess);
          else
            putLayerToFront(int(k), std::nullopt);
          if(resized)
            slotResized({int(k), Slot::SmallView});
        }
      }
    }
  }

  // Anything else, or an incremental step that did not reach `other`.
  if(m_smallView != other)
    replaceSmallView(other);
}

void IntervalModel::replaceFullView(const FullRack& other)
{
  m_fullView = other;
  rackChanged(Slot::FullView);
}

void IntervalModel::restoreFullView(const FullRack& other)
{
  if(m_fullView == other)
    return;
  if(m_fullView.empty() || m_fullView.size() != other.size())
    return replaceFullView(other);

  const int last = std::ssize(m_fullView) - 1;
  const int pos = std::distance(other.begin(), ossia::find(other, m_fullView.back()));
  auto moved = m_fullView;
  if(pos < last)
    std::rotate(moved.begin() + pos, moved.end() - 1, moved.end());
  if(moved != other)
    return replaceFullView(other);

  m_fullView.pop_back();
  slotRemoved({last, Slot::FullView});
  m_fullView.insert(m_fullView.begin() + pos, other[pos]);
  slotAdded({pos, Slot::FullView});
}

void IntervalModel::addLayer(int slot, Id<Process::ProcessModel> id)
{
  auto& procs = m_smallView.at(slot).processes;
  SCORE_ASSERT(ossia::find(procs, id) == procs.end());
  procs.push_back(id);

  layerAdded({slot, Slot::SmallView}, id);

  putLayerToFront(slot, id);
}

void IntervalModel::removeLayer(int slot, Id<Process::ProcessModel> id)
{
  auto& procs = m_smallView.at(slot).processes;
  const auto N = procs.size();
  ossia::remove_erase(procs, id);

  if(procs.size() < N)
  {
    layerRemoved({slot, Slot::SmallView}, id);

    if(!procs.empty())
      putLayerToFront(slot, procs.front());
    else
      putLayerToFront(slot, std::nullopt);
  }
}

void IntervalModel::putLayerToFront(int slot, Id<Process::ProcessModel> id)
{
  m_smallView.at(slot).frontProcess = id;
  frontLayerChanged(slot, id);
}

void IntervalModel::putLayerToFront(int slot, std::nullopt_t)
{
  m_smallView.at(slot).frontProcess = std::nullopt;
  frontLayerChanged(slot, std::nullopt);
}

void IntervalModel::addSlot(Slot s, int pos)
{
  SCORE_ASSERT(std::ssize(m_smallView) >= pos);
  m_smallView.insert(m_smallView.begin() + pos, std::move(s));
  slotAdded({pos, Slot::SmallView});

  if(m_smallView.size() == 1)
    setSmallViewVisible(true);
}

void IntervalModel::addSlot(Slot s)
{
  addSlot(std::move(s), m_smallView.size());
}

void IntervalModel::removeSlot(int pos)
{
  if(std::ssize(m_smallView) > pos)
  {
    m_smallView.erase(m_smallView.begin() + pos);
    slotRemoved({pos, Slot::SmallView});

    if(m_smallView.empty())
      setSmallViewVisible(false);
  }
}

const Slot* IntervalModel::findSmallViewSlot(int slot) const
{
  if(ossia::valid_index(slot, m_smallView))
    return &m_smallView[slot];

  return nullptr;
}

const Slot& IntervalModel::getSmallViewSlot(int slot) const
{
  return m_smallView.at(slot);
}

Slot& IntervalModel::getSmallViewSlot(int slot)
{
  return m_smallView.at(slot);
}

const FullSlot* IntervalModel::findFullViewSlot(int slot) const
{
  if(ossia::valid_index(slot, m_fullView))
    return &m_fullView[slot];

  return nullptr;
}

const FullSlot& IntervalModel::getFullViewSlot(int slot) const
{
  return m_fullView.at(slot);
}

FullSlot& IntervalModel::getFullViewSlot(int slot)
{
  return m_fullView.at(slot);
}

void IntervalModel::setMuted(bool m)
{
  if(m != m_muted)
  {
    m_muted = m;
    mutedChanged(m);
  }
  setLiveMuted(m);
}

void IntervalModel::setLiveMuted(bool m)
{
  if(m != m_liveMuted)
  {
    m_liveMuted = m;
    liveMutedChanged(m);
    executionStateChanged(executionState());
  }
}

void IntervalModel::setSoloed(bool m)
{
  if(m != m_soloed)
  {
    m_soloed = m;
    soloedChanged(m);
  }
}

void IntervalModel::setSoloMuted(bool m)
{
  if(m != m_soloMuted)
  {
    m_soloMuted = m;
    soloMutedChanged(m);
    executionStateChanged(executionState());
  }
}

void IntervalModel::setGraphal(bool m)
{
  if(m != m_graphal)
  {
    SCORE_ASSERT(!m_graphal); // once an interval is set graphal it cannot go back
    // TODO this should be a ctor thing instead...
    m_graphal = m;
    inlet.reset();
    outlet.reset();
    graphalChanged(m);
  }
}

void IntervalModel::setExecuting(bool m)
{
  if(m != m_executing)
  {
    m_executing = m;
    executingChanged(m);
    if(m_executing)
      startExecution();
    else
      stopExecution();
  }
}

void IntervalModel::setWaiting(bool start, bool stop)
{
  if(start == m_startWaits && stop == m_stopWaits)
    return;
  m_startWaits = start;
  m_stopWaits = stop;
  waitingChanged();
}

void IntervalModel::setStartMarker(TimeVal t)
{
  if(t != m_startMarker)
  {
    m_startMarker = t;
    startMarkerChanged(t);
  }
}

TimeVal IntervalModel::startMarker() const noexcept
{
  return m_startMarker;
}

double IntervalModel::getSlotHeight(const SlotId& slot) const
{
  if(slot.fullView())
  {
    auto& slt = m_fullView.at(slot.index);
    if(slt.nodal)
    {
      if(m_nodalFullViewSlotHeight > 0.)
        return m_nodalFullViewSlotHeight;
      constexpr double least = 100.;
      for(const auto& small : m_smallView)
        if(small.nodal)
          return std::max(small.height, least);
      return least;
    }
    else
    {
      auto it = processes.find(slt.process);
      return it != processes.end() ? shownSlotHeight(*it) : 0.;
    }
  }
  else
  {
    return m_smallView.at(slot.index).height;
  }
}

double IntervalModel::getSlotHeightForProcess(const Id<Process::ProcessModel>& p) const
{
  for(auto& slt : m_smallView)
  {
    for(auto& proc : slt.processes)
    {
      if(proc == p)
        return slt.height;
    }
  }

  return 0.;
}

double IntervalModel::storedSlotHeight(const SlotId& slot) const
{
  if(!slot.fullView())
    return getSlotHeight(slot);
  const auto& slt = m_fullView.at(slot.index);
  if(slt.nodal)
    return m_nodalFullViewSlotHeight;
  const auto it = processes.find(slt.process);
  return it != processes.end() ? it->getSlotHeight() : 0.;
}

bool IntervalModel::sharesHeight(const SlotId& slot) const
{
  if(!slot.fullView())
    return false;
  const auto& slt = m_fullView.at(slot.index);
  if(slt.nodal)
    return false;
  const auto it = processes.find(slt.process);
  return it != processes.end()
         && it->getSlotHeight() == Process::ProcessModel::DefaultSlotHeight;
}

double IntervalModel::shownSlotHeight(const Process::ProcessModel& proc) const noexcept
{
  const double own = proc.getSlotHeight();
  return m_sharedSlotHeight > 0. && own == Process::ProcessModel::DefaultSlotHeight
             ? m_sharedSlotHeight
             : own;
}

void IntervalModel::setSlotHeight(const SlotId& slot, double height)
{
  if(slot.fullView() && m_fullView.at(slot.index).nodal && height <= 0.)
  {
    m_nodalFullViewSlotHeight = 0.;
    slotResized(slot);
    return;
  }
  height = std::max(height, 20.);
  if(slot.fullView())
  {
    auto& slt = m_fullView.at(slot.index);
    if(slt.nodal)
    {
      m_nodalFullViewSlotHeight = height;
    }
    else
    {
      auto it = processes.find(slt.process);
      if(it != processes.end())
        it->setSlotHeight(height);
    }
  }
  else
  {
    getSmallViewSlot(slot.index).height = height;
  }
  slotResized(slot);
}

double IntervalModel::getHeight() const noexcept
{
  double h = SceneRow::shownInBox(*this) ? SceneRow::Height + 2. : 0.;
  const bool shown = smallViewVisible();
  for(const auto& slot : m_smallView)
  {
    h += (shown ? slot.height : -1.) + SlotHeader::headerHeight()
         + SlotFooter::footerHeight();
  }
  return h;
}

void swap(Scenario::Slot& lhs, Scenario::Slot& rhs)
{
  Scenario::Slot tmp = std::move(lhs);
  lhs = std::move(rhs);
  rhs = std::move(tmp);
}

void IntervalModel::swapSlots(int pos1, int pos2, Slot::RackView v)
{
  SCORE_ASSERT(pos1 >= 0);
  SCORE_ASSERT(pos2 >= 0);
  if(v == Slot::FullView)
  {
    auto& v = m_fullView;
    int N = std::ssize(v);
    if(pos1 < N && pos2 < N)
    {
      if(pos1 < pos2)
      {
        auto val = *(v.begin() + pos1);

        v.insert(v.begin() + pos2, val);
        v.erase(v.begin() + pos1);
      }
      else if(pos1 > pos2)
      {
        auto val = *(v.begin() + pos1);

        v.insert(v.begin() + pos2, val);
        v.erase(v.begin() + pos1 + 1);
      }
      // std::swap(*(v.begin() + pos1), *(v.begin() + pos2));
    }
    else if(pos1 < N && pos2 >= N)
    {
      auto it = v.begin() + pos1;
      std::rotate(it, it + 1, v.end());
    }
    else if(pos2 < N && pos1 >= N)
    {
      auto it = v.begin() + pos2;
      std::rotate(it, it + 1, v.end());
    }
  }
  else
  {
    auto& v = m_smallView;
    int N = std::ssize(v);
    if(pos1 < N && pos2 < N)
    {
      if(pos1 < pos2)
      {
        auto val = *(v.begin() + pos1);

        v.insert(v.begin() + pos2, val);
        v.erase(v.begin() + pos1);
      }
      else if(pos1 > pos2)
      {
        auto val = *(v.begin() + pos1);

        v.insert(v.begin() + pos2, val);
        v.erase(v.begin() + pos1 + 1);
      }
      // std::swap(*(v.begin() + pos1), *(v.begin() + pos2));
    }
    else if(pos1 < N && pos2 >= N)
    {
      auto it = v.begin() + pos1;
      std::rotate(it, it + 1, v.end());
    }
    else if(pos2 < N && pos1 >= N)
    {
      auto it = v.begin() + pos2;
      std::rotate(it, it + 1, v.end());
    }
  }
  slotsSwapped(pos1, pos2, v);
}

//! Shown in the nodal slots, which are there for it. The outputs of a clip are not
//! what they are for: they come with any sound.
static bool needsNodalSlot(const Process::ProcessModel& p) noexcept
{
  return (p.flags() & Process::ProcessFlags::TimeIndependent)
         && !(p.madeByParent() && p.outlets().empty());
}

void IntervalModel::on_addProcess(Process::ProcessModel& p)
{
  const auto isNodal = [](const auto& slt) { return slt.nodal; };
  if(!(p.flags() & Process::ProcessFlags::TimeIndependent))
  {
    m_fullView.push_back(FullSlot{p.id()});
    slotAdded({m_fullView.size() - 1, Slot::FullView});
  }
  else if(needsNodalSlot(p) || ossia::any_of(m_smallView, isNodal))
  {
    const auto smallNodalSlot
        = ossia::find_if(m_smallView, [](const auto& slt) { return slt.nodal; });
    if(!hasNodalSlot())
    {
      // The first nodal canvas of this interval: a viewport kept from an
      // earlier one (whose slots were removed since) would show the new node
      // off-center, or not at all. The canvas centers on its nodes instead.
      m_nodalCenter.reset();
      m_nodalScale = 1.;
    }
    if(smallNodalSlot == m_smallView.end())
    {
      Slot slt;
      slt.nodal = true;
      slt.height = context().app.settings<Scenario::Settings::Model>().getSlotHeight();
      slt.processes.push_back(p.id());
      m_smallView.push_back(std::move(slt));
      slotAdded({m_smallView.size() - 1, Slot::SmallView});
    }
    else
    {
      smallNodalSlot->processes.push_back(p.id());
    }

    const bool fullNodalSlot
        = ossia::any_of(m_fullView, [](const auto& slt) { return slt.nodal; });
    if(!fullNodalSlot)
    {
      FullSlot slt;
      slt.nodal = true;
      m_fullView.push_back(std::move(slt));
      slotAdded({m_fullView.size() - 1, Slot::FullView});
    }
    else
    {
      // todo ! ?
    }
  }

  con(metadata(), &score::ModelMetadata::ColorChanged, &p.metadata(),
      &score::ModelMetadata::setColor);
  if(!(p.flags() & Process::ProcessFlags::KeepsColor))
    p.metadata().setColor(metadata().getColor());
}

void IntervalModel::on_removingProcess(const Process::ProcessModel& p)
{
  QObject::disconnect(&metadata(), nullptr, &p.metadata(), nullptr);

  const auto& pid = p.id();
  // Whatever its flags: a time-independent process can be shown in a temporal
  // slot too, and that slot must not outlive it.
  for(int i = 0; i < std::ssize(m_smallView); i++)
  {
    if(!m_smallView[i].nodal)
      removeLayer(i, pid);
  }

  auto it = ossia::find_if(m_fullView, [&](const FullSlot& slot) {
    return !slot.nodal && slot.process == pid;
  });
  if(it != m_fullView.end())
  {
    int N = std::distance(m_fullView.begin(), it);
    m_fullView.erase(it);
    slotRemoved(SlotId{N, Slot::FullView});
  }

  // The nodal slots go away with the last time-independent process. The slot's
  // own list can be stale: a process's flags can change after it was added.
  const bool nodesRemain = ossia::any_of(processes, [&](const auto& proc) {
    return &proc != &p && needsNodalSlot(proc);
  });

  if(const auto smallNodalSlot
     = ossia::find_if(m_smallView, [](const auto& slt) { return slt.nodal; });
     smallNodalSlot != m_smallView.end())
  {
    if(nodesRemain)
    {
      ossia::remove_erase(smallNodalSlot->processes, pid);
    }
    else
    {
      removeSlot(std::distance(m_smallView.begin(), smallNodalSlot));
    }
  }

  if(const auto fullNodalSlot
     = ossia::find_if(m_fullView, [](const auto& slt) { return slt.nodal; });
     fullNodalSlot != m_fullView.end() && !nodesRemain)
  {
    int N = std::distance(m_fullView.begin(), fullNodalSlot);
    m_fullView.erase(fullNodalSlot);
    slotRemoved(SlotId{N, Slot::FullView});
  }
}

bool isInFullView(const IntervalModel& cstr) noexcept
{
  if(qobject_cast<BaseScenario*>(cstr.parent()))
    return true;

  auto& doc = score::IDocument::documentContext(cstr);
  if(auto pres = doc.document.presenter())
  {
    auto sub
        = qobject_cast<Scenario::ScenarioDocumentPresenter*>(pres->presenterDelegate());
    if(sub)
      return &sub->displayedElements.interval() == &cstr;
    return false;
  }
  return false;
}

bool isInFullView(const Process::ProcessModel& cstr) noexcept
{
  if(auto itv = qobject_cast<IntervalModel*>(cstr.parent()))
    return isInFullView(*itv);
  return false;
}

const Scenario::Slot& SlotPath::find(const score::DocumentContext& ctx) const
{
  return interval.find(ctx).getSmallViewSlot(index);
}

const Scenario::Slot* SlotPath::try_find(const score::DocumentContext& ctx) const
{
  if(auto cst = interval.try_find(ctx))
    return cst->findSmallViewSlot(index);
  else
    return nullptr;
}

bool isBus(const IntervalModel& model, const score::DocumentContext& ctx) noexcept
{
  auto& buses = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document)
                    .busIntervals;
  return ossia::contains(buses, &model);
}

// The intervals above an interval are not every other QObject: a process can
// hold a scenario (Nodal, a script), so walk one level at a time.
template <typename Pred>
static ParentTimeInfo closestParentWhere(const IntervalModel* self, Pred pred)
{
  TimeVal delta = TimeVal::zero();
  if(pred(*self))
    return {self, self, delta};

  delta += self->date();
  const IntervalModel* lastFound = self;
  for(auto p = self->parent(); p; p = p->parent())
  {
    if(auto pi = qobject_cast<const IntervalModel*>(p))
    {
      lastFound = pi;
      if(pred(*pi))
        return {pi, pi, delta};
      delta += pi->date();
    }
    else if(auto scenario = dynamic_cast<const ScenarioInterface*>(p))
    {
      delta += scenario->contentShift();
    }
  }
  return {nullptr, lastFound, {}};
}

ParentTimeInfo closestParentWithMusicalMetrics(const IntervalModel* self)
{
  return closestParentWhere(
      self, [](const IntervalModel& itv) { return itv.hasTimeSignature(); });
}

ParentTimeInfo closestParentWithQuantification(const IntervalModel* self)
{
  return closestParentWhere(
      self, [](const IntervalModel& itv) { return itv.quantizationRate() >= 0.; });
}

ParentTimeInfo closestParentWithTempo(const IntervalModel* self)
{
  return closestParentWhere(
      self, [](const IntervalModel& itv) { return itv.tempoCurve() != nullptr; });
}

QSizeF nodeFootprint(const Process::ProcessModel& process) noexcept
{
  // A folded node is drawn much smaller than the unfolded size it keeps.
  const auto sz = process.folded() ? process.foldedSize() : process.size();
  return {
      std::max(sz.width(), minimumNodeFootprint.width()),
      std::max(sz.height(), minimumNodeFootprint.height())};
}

//! The room that is left to a process that is there. One that was not drawn yet will
//! be larger than the smallest: as most are.
static QSizeF occupiedBy(const Process::ProcessModel& process) noexcept
{
  constexpr QSizeF usual{200., 100.};
  return !process.folded() && process.size().isEmpty() ? usual : nodeFootprint(process);
}

static const Process::ProcessModel* firstOverlappingProcess(
    const IntervalModel& model, QRectF rect,
    std::span<const Process::ProcessModel* const> ignore) noexcept
{
  for(const Process::ProcessModel& proc : model.processes)
  {
    if(ossia::contains(ignore, &proc))
      continue;
    if(rect.intersects(QRectF{proc.position(), occupiedBy(proc)}))
      return &proc;
  }
  return nullptr;
}

QPointF freeProcessPosition(
    const IntervalModel& model, QPointF desired, QSizeF size, bool towardsRight,
    const Process::ProcessModel* ignore) noexcept
{
  QRectF rect{desired, size};

  // Each step moves the candidate strictly past the process it overlaps, so at
  // most one step per process is needed.
  for(std::size_t i = 0, n = model.processes.size(); i <= n; i++)
  {
    const auto* hit = firstOverlappingProcess(model, rect, {&ignore, 1});
    if(!hit)
      break;

    const auto hitSize = occupiedBy(*hit);
    if(towardsRight)
      rect.moveLeft(hit->position().x() + hitSize.width() + nodeHorizontalMargin);
    else
      rect.moveLeft(hit->position().x() - nodeHorizontalMargin - size.width());
  }

  return rect.topLeft();
}

QPointF freeProcessPositionBelow(
    const IntervalModel& model, QPointF desired, QSizeF size,
    const Process::ProcessModel* ignore) noexcept
{
  QRectF rect{desired, size};

  // Each step moves the candidate strictly below the process it overlaps, so
  // at most one step per process is needed.
  for(std::size_t i = 0, n = model.processes.size(); i <= n; i++)
  {
    const auto* hit = firstOverlappingProcess(model, rect, {&ignore, 1});
    if(!hit)
      break;

    rect.moveTop(
        hit->position().y() + occupiedBy(*hit).height() + nodeVerticalMargin);
  }

  return rect.topLeft();
}

QPointF newProcessPositionInColumn(const IntervalModel& model, QSizeF size) noexcept
{
  QPointF anchor{};
  bool first = true;
  for(const Process::ProcessModel& p : model.processes)
  {
    const auto pos = p.position();
    anchor = std::exchange(first, false)
                 ? pos
                 : QPointF{std::min(anchor.x(), pos.x()), std::min(anchor.y(), pos.y())};
  }
  return freeProcessPositionBelow(model, anchor, size, nullptr);
}

QPointF freeProcessPositionNear(
    const IntervalModel& model, QPointF desired, QSizeF size,
    const Process::ProcessModel* ignore) noexcept
{
  return freeProcessPositionNear(model, desired, size, std::span{&ignore, 1});
}

QPointF freeProcessPositionNear(
    const IntervalModel& model, QPointF desired, QSizeF size,
    std::span<const Process::ProcessModel* const> ignore, double title) noexcept
{
  if(!firstOverlappingProcess(
         model, QRectF{desired, size}.adjusted(0., -title, 0., title), ignore))
    return desired;

  // The closest free position has each coordinate either the desired one or
  // one that puts the node against a side of a process, margin included: it
  // is on the edge of the free area, and on one of its corners when the
  // projection of `desired` on that edge is itself covered.
  std::vector<QRectF> nodes;
  nodes.reserve(model.processes.size());
  std::vector<double> xs{desired.x()}, ys{desired.y()};
  xs.reserve(1 + 2 * model.processes.size());
  ys.reserve(1 + 2 * model.processes.size());
  for(const Process::ProcessModel& proc : model.processes)
  {
    if(ossia::contains(ignore, &proc))
      continue;
    const QRectF r{proc.position(), occupiedBy(proc)};
    nodes.push_back(r);
    // Right and below first: at equal distance, where nodes went so far
    xs.push_back(r.right() + nodeHorizontalMargin);
    xs.push_back(r.left() - nodeHorizontalMargin - size.width());
    ys.push_back(r.bottom() + nodeVerticalMargin);
    ys.push_back(r.top() - nodeVerticalMargin - size.height());
  }

  // Closest first; at equal distance, in the order above
  struct Coordinate
  {
    double distance;
    double value;
    int index;
  };
  const auto byDistance = [](const std::vector<double>& values, double from) {
    std::vector<Coordinate> res;
    res.reserve(values.size());
    for(const double v : values)
      res.push_back({(v - from) * (v - from), v, int(res.size())});
    std::ranges::stable_sort(res, {}, &Coordinate::distance);
    return res;
  };
  const auto cols = byDistance(xs, desired.x());
  const auto rows = byDistance(ys, desired.y());

  struct Best
  {
    double distance;
    int col, row;
    auto operator<=>(const Best&) const noexcept = default;
  };
  std::optional<Best> best;
  QPointF pos;
  // What the nodes of a column cover, as ranges of the node's top
  std::vector<std::pair<double, double>> covered;
  covered.reserve(nodes.size());
  for(const auto& col : cols)
  {
    if(best && col.distance > best->distance)
      break;

    covered.clear();
    for(const QRectF& r : nodes)
      if(col.value < r.right() && col.value + size.width() > r.left())
        covered.emplace_back(r.top() - title - size.height(), r.bottom() + title);
    std::ranges::sort(covered);
    // Without overlaps: a top is in one range at most
    std::size_t last = 0;
    for(std::size_t i = 1; i < covered.size(); i++)
    {
      if(covered[i].first < covered[last].second)
        covered[last].second = std::max(covered[last].second, covered[i].second);
      else
        covered[++last] = covered[i];
    }
    if(!covered.empty())
      covered.resize(last + 1);

    for(const auto& row : rows)
    {
      const Best here{col.distance + row.distance, col.index, row.index};
      if(best && here.distance > best->distance)
        break;
      const auto after = std::ranges::lower_bound(
          covered, row.value, {}, &std::pair<double, double>::first);
      if(after != covered.begin() && row.value < std::prev(after)->second)
        continue;
      if(!best || here < *best)
      {
        best = here;
        pos = {col.value, row.value};
      }
    }
  }
  if(best)
    return pos;
  // Right of every node is always free: not reached
  return desired;
}

//! For a node whose size is not known yet, as close to `center` as there is room
static QPointF
newProcessPositionNear(const IntervalModel& model, QPointF center) noexcept
{
  // As large as most nodes will be once they are laid out
  constexpr QSizeF size{200., 100.};
  // The title is drawn above the node: neither its own nor that of a node below
  // may be covered
  constexpr double title = Process::NodeItemGeometry::TitleHeight;
  const QPointF desired{
      center.x() - size.width() / 2., center.y() - size.height() / 2. - title};
  return freeProcessPositionNear(
             model, desired, {size.width(), size.height() + 2. * title}, nullptr)
         + QPointF{0., title};
}

QPointF newProcessPosition(const IntervalModel& cst) noexcept
{
  // In the middle of the nodes there are, or as close as there is room: a new
  // one is never away from the others, which the view would leave out.
  QRectF nodes;
  for(const Process::ProcessModel& proc : cst.processes)
    nodes |= QRectF{proc.position(), nodeFootprint(proc)};
  if(nodes.isEmpty())
    return {40., 40.};
  return newProcessPositionNear(cst, nodes.center());
}

QPointF newProcessPositionAround(const IntervalModel& model, QPointF center) noexcept
{
  return newProcessPositionNear(model, center);
}

namespace
{
QPointF positionAfter(
    const IntervalModel& model, const Process::ProcessModel& previous, QSizeF size,
    const Process::ProcessModel* created) noexcept
{
  // Anchored to the node it is chained after, and never pushed further right
  // by what is drawn beyond it: sliding horizontally past every process in the
  // way sent a node added at the head of a long chain out past the tail of it.
  const auto prevSize = nodeFootprint(previous);
  const QPointF desired{
      previous.position().x() + prevSize.width() + nodeHorizontalMargin,
      previous.position().y()};
  return freeProcessPositionBelow(model, desired, size, created);
}
}

QPointF newProcessPositionAfter(
    const IntervalModel& model, const Process::ProcessModel& previous,
    const Process::ProcessModel* created) noexcept
{
  return positionAfter(
      model, previous, created ? nodeFootprint(*created) : minimumNodeFootprint, created);
}

QPointF newProcessPositionAfter(
    const IntervalModel& model, const Process::ProcessModel& previous,
    QSizeF size) noexcept
{
  return positionAfter(model, previous, size, nullptr);
}

namespace
{
QPointF positionBefore(
    const IntervalModel& model, const Process::ProcessModel& next, QSizeF size,
    const Process::ProcessModel* created) noexcept
{
  // See positionAfter: the X belongs to the node it is chained to.
  const QPointF desired{
      next.position().x() - size.width() - nodeHorizontalMargin, next.position().y()};
  return freeProcessPositionBelow(model, desired, size, created);
}
}

QPointF newProcessPositionBefore(
    const IntervalModel& model, const Process::ProcessModel& next,
    const Process::ProcessModel* created) noexcept
{
  return positionBefore(
      model, next, created ? nodeFootprint(*created) : minimumNodeFootprint, created);
}

QPointF newProcessPositionBefore(
    const IntervalModel& model, const Process::ProcessModel& next, QSizeF size) noexcept
{
  return positionBefore(model, next, size, nullptr);
}

// TODO refactor by grepping for _cast.*IntervalModel
IntervalModel* closestParentInterval(const QObject* parentObj) noexcept
{
  while(parentObj && !qobject_cast<const Scenario::IntervalModel*>(parentObj))
  {
    parentObj = parentObj->parent();
  }
  return static_cast<IntervalModel*>(const_cast<QObject*>(parentObj));
}

TimeVal timeDelta(const IntervalModel* self, const IntervalModel* parent)
{
  if(self == parent)
    return TimeVal::zero();

  auto info = closestParentWhere(
      self, [parent](const IntervalModel& itv) { return &itv == parent; });
  return info.parent ? info.delta : TimeVal{};
}

std::optional<TimeVal> dateInParent(
    const IntervalModel& itv, TimeVal date, const IntervalModel& parent) noexcept
{
  for(const IntervalModel* cur = &itv; cur != &parent;)
  {
    const auto in = dynamic_cast<const ScenarioInterface*>(cur->parent());
    if(!in || Process::asHost(cur->parent()->parent()))
      return std::nullopt;
    const auto around = in->dateAround(cur->date() + date);
    cur = closestParentInterval(cur->parent());
    if(!around || !cur)
      return std::nullopt;
    date = *around;
  }
  return date;
}

std::optional<int64_t> IntervalModel::pictureRank(const QObject& object) const noexcept
{
  const auto it
      = ossia::find_if(processes, [&](const auto& p) { return &p == &object; });
  if(it == processes.end())
    return std::nullopt;
  return std::distance(processes.begin(), it);
}
}
