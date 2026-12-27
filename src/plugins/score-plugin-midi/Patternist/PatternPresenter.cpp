#include "PatternPresenter.hpp"

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/TextEditor.hpp>

#include <Scenario/Document/Interval/Scenes.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/tools/Bind.hpp>

#include <ossia/detail/math.hpp>

#include <Patternist/Commands/PatternProperties.hpp>
#include <Patternist/PatternController.hpp>
#include <Patternist/PatternView.hpp>

namespace Patternist
{

Presenter::Presenter(
    const Patternist::ProcessModel& layer, View* view, const Process::Context& ctx,
    QObject* parent)
    : LayerPresenter{layer, view, ctx, parent}
    , m_view{view}
    , m_controller{new Controller{layer, ctx, this}}
{
  putToFront();

  // In a node the grid has the node's box to itself; in an interval it is laid
  // out on time, like every other layer.
  m_view->setMode(
      qobject_cast<Process::NodeItem*>(parent) ? View::Mode::Fit : View::Mode::Timeline);

  m_controller->attach(*m_view);
  m_controller->typeName = [this](int index) {
    auto r = m_view->patternRect(index);
    const auto tabs = m_controller->tabs();
    if(r.isEmpty() || !ossia::valid_index(index, tabs))
      return;
    r.setWidth(std::max(r.width(), 80.));
    Process::editText(
        *m_view, r, tabs[index].name, [this, index](const QString& t) {
      m_controller->renameTab(index, t);
    });
  };
  takeEditActions(*m_view);
  connect(m_view, &View::dropReceived, this, &Presenter::on_drop);
  con(layer, &ProcessModel::patternsChanged, this,
      &Presenter::minimumAloneHeightChanged);
  con(layer, &ProcessModel::currentPatternChanged, this,
      &Presenter::minimumAloneHeightChanged);

  Scenario::onScenesChanged(layer, *this, [this] { minimumAloneHeightChanged(); });

  auto grid = new Scenario::TimeGridWatcher{layer, this};
  con(layer, &ProcessModel::timeGridChanged, grid, &Scenario::TimeGridWatcher::update);
  connect(grid, &Scenario::TimeGridWatcher::changed, m_view, &View::setTimeGrid);
  m_view->setTimeGrid(grid->grid());
}

Presenter::~Presenter() { }

void Presenter::setWidth(qreal val, qreal defaultWidth)
{
  m_view->setWidth(val);
}

void Presenter::setHeight(qreal val)
{
  m_view->setHeight(val);
}

void Presenter::selectLanes()
{
  m_controller->selectLanesIn(*m_view);
}

void Presenter::putToFront()
{
  m_view->setEnabled(true);
}

void Presenter::putBehind()
{
  m_view->setEnabled(false);
}

void Presenter::on_zoomRatioChanged(ZoomRatio zr)
{
  m_view->setZoom(zr);
}

void Presenter::parentGeometryChanged() { }

void Presenter::fillContextMenu(
    QMenu& menu, QPoint pos, QPointF scenepos, const Process::LayerContextMenuManager& m)
{
  LayerPresenter::fillContextMenu(menu, pos, scenepos, m);
  if(const int tab = m_view->patternAt(m_view->mapFromScene(scenepos)); tab >= 0)
  {
    static_cast<const ProcessModel&>(model()).shown().hold(menu);
    m_controller->fillPatternMenu(menu, tab);
    return;
  }

  m_controller->duplicateShortcut
      = m_view->advanced() ? QKeySequence{Qt::CTRL | Qt::Key_D} : QKeySequence{};
  m_controller->fillMenu(menu, m_view->headerLaneAt(m_view->mapFromScene(scenepos)));
}

void Presenter::on_drop(const QPointF& pos, const QMimeData& md)
{
  m_controller->drop(md);
}

double Presenter::minimumAloneHeight() const
{
  return m_view->minimumHeight();
}

bool Presenter::copy()
{
  return m_controller->copySelection(*m_view);
}

bool Presenter::cut()
{
  return (m_controller->copySelection(*m_view) && m_controller->cutSelection(*m_view))
         || m_view->hasKeyboard();
}

bool Presenter::paste()
{
  return m_controller->pasteInto(*m_view);
}

bool Presenter::remove()
{
  return m_controller->removeSelection(*m_view) || m_view->hasKeyboard();
}

bool Presenter::selectAll()
{
  m_controller->pickPattern(false);
  m_view->selectAll();
  return true;
}

bool Presenter::deselectAll()
{
  return m_view->clearSelection();
}
}
