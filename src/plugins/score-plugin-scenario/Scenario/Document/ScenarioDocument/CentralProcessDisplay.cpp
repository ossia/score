#include "CentralProcessDisplay.hpp"

#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Document/Interval/FullView/NodeCanvas.hpp>
#include <Scenario/Document/ScenarioDocument/NodalOverview.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>

#include <score/graphics/RectItem.hpp>
#include <score/selection/SelectionDispatcher.hpp>

namespace Scenario
{
CentralProcessDisplay::CentralProcessDisplay(
    ScenarioDocumentPresenter& p, const Process::ProcessModel& proc)
    : parent{p}
    , process{&proc}
{
}

void CentralProcessDisplay::init()
{
  if(!process)
    return;
  auto& ctx = parent.context();
  auto factory = ctx.processList.findDefaultFactory(*process);
  if(!factory)
    return;

  auto& view = parent.view();
  container = new score::EmptyRectItem{&view.baseItem()};
  container->setFlag(QGraphicsItem::ItemClipsChildrenToShape);

  this->view = factory->makeFullView(*process, ctx, container);
  presenter = factory->makeFullViewPresenter(*process, this->view, ctx, nullptr);
  // A factory that says it has a full view and gives none
  if(!presenter)
    return;
  presenter->putToFront();
  presenter->setFullView();
  presenter->setAlone();

  on_visibleRectChanged(view.view().visibleRect());
  QObject::connect(
      presenter, &Process::LayerPresenter::minimumAloneHeightChanged, presenter,
      [this] { on_visibleRectChanged(parent.view().view().visibleRect()); });

  canvas = dynamic_cast<NodeCanvas*>(presenter);
  if(canvas)
  {
    // Its zoom buttons are in the document's tool column
    canvas->setZoomControlsVisible(false);
    auto& gv = view.view();
    // As in the node view of an interval
    gv.autoScrollHandler = [this](QPoint delta) {
      canvas->panBy(-QPointF{delta});
      return true;
    };
    overview = new NodalOverview{*canvas, gv};
  }

  // The process is the one edited here: actions and the inspector follow it.
  ctx.focusDispatcher.focus(presenter);
  score::SelectionDispatcher{ctx.selectionStack}.select(*process);
}

void CentralProcessDisplay::on_visibleRectChanged(const QRectF& rect)
{
  if(!container || !presenter)
    return;
  // What the layer needs at least depends on how it lays out in the room
  // it is given: made taller until that is enough. The view then scrolls.
  presenter->setWidth(rect.width(), rect.width());
  double height = rect.height();
  for(int pass = 0; pass < 4; pass++)
  {
    presenter->setHeight(height);
    const double least = presenter->minimumAloneHeight();
    if(least <= height)
      break;
    height = least;
  }
  const QRectF r{0, 0, rect.width(), height};
  container->setRect(r);
  parent.view().view().setSceneRect(r);
  presenter->setHeight(r.height());
  presenter->parentGeometryChanged();
}

CentralProcessDisplay::~CentralProcessDisplay()
{
  if(canvas)
    parent.view().view().autoScrollHandler = {};
  delete overview.data();
  delete presenter;
  delete container;
}
}
