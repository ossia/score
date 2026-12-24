#pragma once
#include <QPointer>
#include <QRectF>

namespace Process
{
class LayerPresenter;
class LayerView;
class ProcessModel;
}
namespace score
{
class EmptyRectItem;
}
namespace Scenario
{
class NodalOverview;
class NodeCanvas;
class ScenarioDocumentPresenter;

/**
 * @brief A process alone in the main view, when its full view has no time
 * axis (LayerFactory::fullViewIsTemporal): its full view fills the view,
 * without rulers. Temporal full views are shown by CentralIntervalDisplay,
 * with the interval's time.
 */
class CentralProcessDisplay
{
public:
  CentralProcessDisplay(ScenarioDocumentPresenter& p, const Process::ProcessModel& proc);
  CentralProcessDisplay(const CentralProcessDisplay&) = delete;
  CentralProcessDisplay& operator=(const CentralProcessDisplay&) = delete;
  ~CentralProcessDisplay();

  void init();
  void on_visibleRectChanged(const QRectF&);

  ScenarioDocumentPresenter& parent;
  QPointer<const Process::ProcessModel> process;
  score::EmptyRectItem* container{};
  Process::LayerView* view{};
  Process::LayerPresenter* presenter{};
  //! The nodes of a process that hosts others, if that is what it shows
  NodeCanvas* canvas{};
  //! In a corner of the view, over the canvas
  QPointer<NodalOverview> overview;
};
}
