#pragma once
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>

#include <Scenario/Instantiations.hpp>

#include <score/model/path/Path.hpp>
#include <score/plugins/documentdelegate/DocumentDelegateModel.hpp>
#include <score/selection/Selection.hpp>
#include <score/serialization/VisitorInterface.hpp>

#include <score_plugin_scenario_export.h>

#include <verdigris>

namespace Process
{
class LayerPresenter;
}
class QObject;

namespace Scenario
{
class BaseScenario;
class IntervalModel;
class FullViewConstraintViewModel;
class SCORE_PLUGIN_SCENARIO_EXPORT ScenarioDocumentModel final
    : public score::DocumentDelegateModel
    , public Nano::Observer
{
  W_OBJECT(ScenarioDocumentModel)
  SCORE_SERIALIZE_FRIENDS
public:
  ScenarioDocumentModel(const score::DocumentContext& ctx, QObject* parent);

  template <typename Impl>
  ScenarioDocumentModel(Impl& vis, const score::DocumentContext& ctx, QObject* parent)
      : score::DocumentDelegateModel{vis, parent}
      , m_context{ctx}
  {
    vis.writeTo(*this);
    init();
  }

  void finishLoading();
  bool closing() const noexcept;
  ~ScenarioDocumentModel() override;

  BaseScenario& baseScenario() const { return *m_baseScenario; }

  IntervalModel& baseInterval() const;

  void serialize(const VisitorVariant&) const override;
  void close() override;

  score::EntityMap<Process::Cable> cables;

  //! At the end, or at the given place.
  void addBus(const IntervalModel*, int index = -1);
  void removeBus(const IntervalModel*);
  void busDeleted(const IdentifiedObjectAbstract* itv);

  //! Silences every bus that neither is soloed nor contains or is contained in
  //! a soloed bus, as soon as one bus is soloed.
  void updateSoloMutes();

  std::vector<const IntervalModel*> busIntervals;

  void busesChanged() E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, busesChanged)

  const score::DocumentContext& context() const noexcept { return m_context; }

private:
  void init();
  const score::DocumentContext& m_context;
  BaseScenario* m_baseScenario{};
  std::vector<QByteArray> m_savedCables;
  rapidjson::Document m_savedCablesJson;
};

//! Buses and their places in busIntervals.
using SavedBuses = std::vector<std::pair<int32_t, Path<IntervalModel>>>;

//! The buses in these objects, for a command that removes them.
SCORE_PLUGIN_SCENARIO_EXPORT SavedBuses
saveBuses(const QObjectList& objs, const score::DocumentContext& ctx);
//! Once the objects are back.
SCORE_PLUGIN_SCENARIO_EXPORT void
restoreBuses(const SavedBuses& buses, const score::DocumentContext& ctx);
}
