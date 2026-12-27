// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com

#include "ScenarioDocumentModel.hpp"

#include <Dataflow/Commands/CableHelpers.hpp>

#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Document/BaseScenario/BaseScenario.hpp>
#include <Scenario/Document/Tempo/TempoProcess.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Settings/ScenarioSettingsModel.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/model/IdentifierDebug.hpp>
#include <score/model/tree/TreeNode.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>
#include <ossia/detail/small_vector.hpp>

#include <core/document/Document.hpp>

#include <QDebug>
#include <QFileInfo>

#include <wobjectimpl.h>

#include <utility>

W_OBJECT_IMPL(Scenario::ScenarioDocumentModel)

namespace Scenario
{
ScenarioDocumentModel::ScenarioDocumentModel(
    const score::DocumentContext& ctx,
    QObject* parent)
    : score::DocumentDelegateModel{Id<score::DocumentDelegateModel>(
                                       score::id_generator::getFirstId()),
                                   "Scenario::ScenarioDocumentModel",
                                   parent}
    , m_context{ctx}
    , m_baseScenario{new BaseScenario{Id<BaseScenario>{0}, ctx, this}}
{
  auto& tn = m_baseScenario->startTimeSync();
  tn.setStartPoint(true);
  auto& itv = m_baseScenario->interval();
  // Set default durations
  auto dur = ctx.app.settings<Scenario::Settings::Model>().getDefaultDuration();

  itv.duration.setRigid(false);

  IntervalDurations::Algorithms::changeAllDurations(itv, dur);
  itv.duration.setMaxInfinite(true);
  m_baseScenario->endEvent().setDate(itv.duration.defaultDuration());
  m_baseScenario->endTimeSync().setDate(itv.duration.defaultDuration());

  auto& doc_metadata = ctx.document.metadata();
  itv.metadata().setName(doc_metadata.fileName());

  itv.addSignature(TimeVal::zero(), {4, 4});
  itv.setHasTimeSignature(true);
  // What a new document starts and stops on: the bar. Loaded documents keep
  // what they saved.
  itv.setQuantizationRate(1.);

  using namespace Scenario::Command;

  // Create the root scenario
  AddOnlyProcessToInterval cmd1{
      itv, Metadata<ConcreteKey_k, Scenario::ProcessModel>::get(), QString{}, QPointF{}};
  cmd1.redo(ctx);
  itv.processes.begin()->setSlotHeight(1500);

  // Select the first state
  score::SelectionDispatcher d{ctx.selectionStack};
  auto scenar = qobject_cast<Scenario::ProcessModel*>(&*itv.processes.begin());
  if(scenar)
    d.select(scenar->startEvent());

  init();
}

void ScenarioDocumentModel::init()
{
  auto& itv = m_baseScenario->interval();
  auto& doc_metadata = m_context.document.metadata();

  connect(
      &doc_metadata, &score::DocumentMetadata::fileNameChanged, this,
      [&](const QString& newName) {
    QFileInfo info(newName);
    itv.metadata().setName(info.completeBaseName());
      });
}

void ScenarioDocumentModel::finishLoading()
{
  // FIXME this is called on on_documentChanged.
  // Should be called only once after load and restore instead

  // Load cables
  for(const auto& bytearray : std::as_const(m_savedCables))
  {
    auto cbl = new Process::Cable{DataStream::Deserializer{bytearray}, this};
    auto src = cbl->source().try_find(m_context);
    auto snk = cbl->sink().try_find(m_context);
    // Cables between ports of mismatched types are dropped, not loaded.
    if(src && snk && !Dataflow::isValidCable(
                                 Process::CableData{cbl->type(), cbl->source(), cbl->sink()},
                                 m_context))
    {
      qWarning() << "Dropping cable" << cbl->id() << "between ports of different types";
      delete cbl;
    }
    else if(src && snk)
    {
      if(auto it = cables.find(cbl->id()); it != cables.end())
      {
        // Process::Cable& ccbl = *it;
        // qDebug() << "warning : cable already exists";
        // qDebug() << "Existing: " << ccbl.source().unsafePath().toString()
        //          << ccbl.sink().unsafePath().toString();
        // qDebug() << "New: " << cbl->source().unsafePath().toString()
        //          << cbl->sink().unsafePath().toString();
        // qDebug() << "?? " << ossia::contains(src->cables(), make_path(ccbl))
        //          << ossia::contains(snk->cables(), make_path(ccbl));
        delete cbl;
      }
      else
      {
        src->addCable(*cbl);
        snk->addCable(*cbl);

        cables.add(cbl);
        if(!cbl->enabled())
          cbl->notifySwitched();
      }
    }
    else
    {
      qWarning() << "Could not find either source or sink for cable " << cbl->id() << src
                 << snk;
      delete cbl;
    }
  }
  m_savedCables.clear();

  if(m_savedCablesJson.IsArray())
  {
    for(const auto& json : m_savedCablesJson.GetArray())
    {
      auto cbl = new Process::Cable{JSONObject::Deserializer{json}, this};
      auto src = cbl->source().try_find(m_context);
      auto snk = cbl->sink().try_find(m_context);
      if(src && snk && !Dataflow::isValidCable(
                                 Process::CableData{cbl->type(), cbl->source(), cbl->sink()},
                                 m_context))
      {
        qWarning() << "Dropping cable" << cbl->id() << "between ports of different types";
        delete cbl;
      }
      else if(src && snk && (cables.find(cbl->id()) == cables.end()))
      {
        src->addCable(*cbl);
        snk->addCable(*cbl);

        cables.add(cbl);
        if(!cbl->enabled())
          cbl->notifySwitched();
      }
      else
      {
        qWarning() << "Could not find either source or sink for cable " << cbl->id()
                   << src << snk;
        delete cbl;
      }
    }
    m_savedCablesJson.Clear();
  }

  // Load buses
  for(auto itv : this->busIntervals)
  {
    const_cast<IntervalModel*>(itv)->busChanged(true);
    connect(
        itv, &Scenario::IntervalModel::identified_object_destroying, this,
        &ScenarioDocumentModel::busDeleted, Qt::UniqueConnection);
    connect(
        itv, &Scenario::IntervalModel::soloedChanged, this,
        &ScenarioDocumentModel::updateSoloMutes, Qt::UniqueConnection);
  }
  updateSoloMutes();
}

ScenarioDocumentModel::~ScenarioDocumentModel() { }

IntervalModel& ScenarioDocumentModel::baseInterval() const
{
  return m_baseScenario->interval();
}

void ScenarioDocumentModel::addBus(const Scenario::IntervalModel* itv, int index)
{
  if(!ossia::contains(busIntervals, itv))
  {
    if(ossia::valid_index(index, busIntervals))
      busIntervals.insert(busIntervals.begin() + index, itv);
    else
      busIntervals.push_back(itv);
    const_cast<IntervalModel*>(itv)->busChanged(true);
    connect(
        itv, &Scenario::IntervalModel::identified_object_destroying, this,
        [this, itv] { removeBus(itv); });
    connect(
        itv, &Scenario::IntervalModel::soloedChanged, this,
        &ScenarioDocumentModel::updateSoloMutes, Qt::UniqueConnection);
    updateSoloMutes();
    busesChanged();
  }
}

void ScenarioDocumentModel::removeBus(const Scenario::IntervalModel* itv)
{
  if(ossia::contains(busIntervals, itv))
  {
    ossia::remove_erase(busIntervals, itv);
    disconnect(
        itv, &Scenario::IntervalModel::soloedChanged, this,
        &ScenarioDocumentModel::updateSoloMutes);
    const_cast<IntervalModel*>(itv)->setSoloMuted(false);
    const_cast<IntervalModel*>(itv)->busChanged(false);
    updateSoloMutes();
    busesChanged();
  }
}

void ScenarioDocumentModel::busDeleted(const IdentifiedObjectAbstract* itv)
{
  if(ossia::contains(busIntervals, itv))
  {
    ossia::remove_erase(busIntervals, itv);
    updateSoloMutes();
    busesChanged();
  }
}

bool ScenarioDocumentModel::closing() const noexcept
{
  return !m_baseScenario || m_context.document.closing();
}

void ScenarioDocumentModel::updateSoloMutes()
{
  if(m_soloMuteScopes > 0)
  {
    m_soloMutesChanged = true;
    return;
  }

  ossia::small_vector<const IntervalModel*, 8> soloed;
  for(auto bus : busIntervals)
    if(bus->soloed())
      soloed.push_back(bus);

  for(auto bus : busIntervals)
  {
    bool heard = soloed.empty() || bus->soloed();
    for(auto s : soloed)
    {
      if(heard)
        break;
      heard = isAncestor<QObject>(*s, bus) || isAncestor<QObject>(*bus, s);
    }
    const_cast<IntervalModel*>(bus)->setSoloMuted(!heard);
  }
}

void ScenarioDocumentModel::silenceRestored(IntervalModel& itv) const
{
  if(!m_restoredBuses)
    return;

  for(const auto& bus : *m_restoredBuses)
  {
    if(bus.removed && bus.silenced && bus.path.try_find(m_context) == &itv)
    {
      itv.setSoloMuted(true);
      return;
    }
  }
}

SoloMuteScope::SoloMuteScope(
    const score::DocumentContext& ctx, const SavedBuses* restored)
    : m_doc{ctx.model<ScenarioDocumentModel>()}
    , m_outer{m_doc.m_restoredBuses}
{
  m_doc.m_soloMuteScopes++;
  if(restored)
    m_doc.m_restoredBuses = restored;
}

SoloMuteScope::~SoloMuteScope()
{
  m_doc.m_restoredBuses = m_outer;
  if(--m_doc.m_soloMuteScopes == 0 && std::exchange(m_doc.m_soloMutesChanged, false))
    m_doc.updateSoloMutes();
}

SavedBuses saveBuses(const QObjectList& objs, const score::DocumentContext& ctx)
{
  const auto& buses = ctx.model<ScenarioDocumentModel>().busIntervals;
  const auto inside = [&objs](const IntervalModel* bus) {
    for(const QObject* o = bus; o; o = o->parent())
      if(objs.contains(o))
        return true;
    return false;
  };
  if(objs.empty() || ossia::none_of(buses, inside))
    return {};

  SavedBuses saved;
  saved.reserve(buses.size());
  for(auto bus : buses)
    saved.push_back(
        {.path = *bus, .removed = inside(bus), .silenced = bus->soloMuted()});
  return saved;
}

void restoreBuses(const SavedBuses& buses, const score::DocumentContext& ctx)
{
  auto& doc = ctx.model<ScenarioDocumentModel>();
  // After the bus that came before it: another command of the same macro may
  // not have put its own back yet.
  int index = 0;
  for(const auto& [path, removed, silenced] : buses)
  {
    auto itv = path.try_find(ctx);
    if(!itv)
      continue;
    if(removed)
      doc.addBus(itv, index);
    if(auto it = ossia::find(doc.busIntervals, itv); it != doc.busIntervals.end())
      index = int(it - doc.busIntervals.begin()) + 1;
  }
}

void ScenarioDocumentModel::close()
{
  cables.clear();
  delete m_baseScenario;
  m_baseScenario = nullptr;
}

}
