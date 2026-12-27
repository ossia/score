// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "IntervalPresenter.hpp"

#include "IntervalHeader.hpp"
#include "IntervalView.hpp"

#include <Process/Dataflow/NodeItemGeometry.hpp>
#include <Process/LiveTake.hpp>
#include <Process/TimeValue.hpp>
#include <Process/ZoomHelper.hpp>

#include <Scenario/Document/Interval/IntervalDurations.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/LayerData.hpp>
#include <Scenario/Document/Interval/SlotPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Scenario/Document/Interval/FullView/NodalIntervalView.hpp>
#include <Scenario/Document/Interval/Temporal/Braces/LeftBrace.hpp>
#include <Scenario/Document/ModelConsistency.hpp>
#include <Scenario/Document/ScenarioDocument/ZoomPolicy.hpp>
#include <Scenario/Settings/ScenarioSettingsModel.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/graphics/FirstUserInput.hpp>
#include <score/graphics/GraphicsItem.hpp>
#include <score/model/EntityMap.hpp>
#include <score/model/Identifier.hpp>
#include <score/selection/Selectable.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/std/Optional.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QDebug>
#include <QGraphicsView>
#include <QTimer>
#include <qnamespace.h>

#include <cmath>
#include <wobjectimpl.h>
W_OBJECT_IMPL(Scenario::IntervalPresenter)
namespace Scenario
{
IntervalPresenter::IntervalPresenter(
    ZoomRatio zoom, const IntervalModel& model, IntervalView* view,
    IntervalHeader* header, const Process::Context& ctx, QObject* parent)
    : QObject{parent}
    , m_model{model}
    , m_zoomRatio{zoom}
    , m_view{view}
    , m_header{header}
    , m_context{ctx}
{
  auto& interval = m_model;
  // Takes being recorded into the box
  {
    auto& live = Process::LiveTakes::instance();
    const auto add = [this](Process::LiveTake* t) {
      if(t->interval != &m_model)
        return false;
      auto span = new Process::LiveTakeSpan{*t, m_view};
      m_liveTakes.push_back(span);
      // Its row among what is there depends on how far it goes
      if(t->host)
        connect(t, &Process::LiveTake::changed, this, [this] { layoutLiveTakes(); });
      return true;
    };
    for(auto* t : live.takes())
      add(t);
    layoutLiveTakes();
    connect(&live, &Process::LiveTakes::added, this, [this, add](Process::LiveTake* t) {
      if(add(t))
        layoutLiveTakesLater();
    });
    connect(&live, &Process::LiveTakes::removed, this, [this](Process::LiveTake* t) {
      for(auto it = m_liveTakes.begin(); it != m_liveTakes.end();)
      {
        if(!*it || (*it)->take() == t)
        {
          delete it->data();
          it = m_liveTakes.erase(it);
        }
        else
          ++it;
      }
      layoutLiveTakesLater();
    });
    connect(this, &IntervalPresenter::heightChanged, this, [this] { layoutLiveTakes(); });
  }
  m_header->setParentItem(m_view);
  m_header->setIntervalView(m_view);
  // m_header->hide();
  // m_header->setPos(0, -m_header->headerHeight());

  con(interval.duration, &IntervalDurations::minNullChanged, this,
      [&](bool b) { updateBraces(); });
  con(interval.duration, &IntervalDurations::minDurationChanged, this,
      [&](const TimeVal& val) {
    on_minDurationChanged(val);
    updateChildren();
  });
  con(interval.duration, &IntervalDurations::maxDurationChanged, this,
      [&](const TimeVal& val) {
    on_maxDurationChanged(val);
    updateChildren();
  });

  con(interval, &IntervalModel::heightPercentageChanged, this,
      &IntervalPresenter::heightPercentageChanged);

  con(interval.consistency, &ModelConsistency::validChanged, m_view,
      &IntervalView::setValid);
  con(interval.consistency, &ModelConsistency::warningChanged, m_view,
      &IntervalView::setWarning);
}

IntervalPresenter::~IntervalPresenter() { }

void IntervalPresenter::updateScaling()
{
  const auto& cm = m_model;

  on_minDurationChanged(cm.duration.minDuration());
  on_maxDurationChanged(cm.duration.maxDuration());
  on_playPercentageChanged(cm.duration.playPercentage());

  updateChildren();
}

void IntervalPresenter::on_zoomRatioChanged(ZoomRatio val)
{
  m_zoomRatio = val;
  updateScaling();
  layoutLiveTakes();
}

double IntervalPresenter::rackBottom() const
{
  return m_view->height();
}

std::optional<QRectF> IntervalPresenter::layerRect(const QObject& process) const
{
  for(const auto& slot : m_slots)
    if(auto* s = ossia::get_if<LayerSlotPresenter>(&slot))
      for(const auto& layer : s->layers)
        if(&layer.model() == &process)
          if(auto* view = layer.mainView(); view && view->isVisible())
            return m_view->mapRectFromItem(view, view->boundingRect());
  return std::nullopt;
}

std::optional<QRectF> IntervalPresenter::hostRect(const Process::LiveTake& take) const
{
  for(const auto& slot : m_slots)
    if(auto* s = ossia::get_if<LayerSlotPresenter>(&slot))
      for(const auto& layer : s->layers)
        if(&layer.model() == take.host)
          if(auto* view = layer.mainView(); view && view->isVisible())
          {
            const auto row = layer.mainPresenter()->takeRow(
                TimeVal{take.start}, TimeVal{take.end});
            const auto [top, height] = row.value_or(std::pair{0., view->height()});
            return m_view->mapRectFromItem(view, QRectF{0., top, view->width(), height});
          }
  return std::nullopt;
}

void IntervalPresenter::layoutLiveTakes()
{
  constexpr double band = 56.;
  const double bottom = rackBottom();
  int k = 0;
  for(auto& span : m_liveTakes)
  {
    if(!span)
      continue;
    auto* t = span->take();
    span->setOverlay(false);
    if(t && t->process)
    {
      // Over the process it records into, where it shows in this box
      if(auto r = layerRect(*t->process))
      {
        span->setOverlay(true);
        span->setGeometry(m_zoomRatio, r->top(), r->height());
        continue;
      }
    }
    if(t && t->host)
    {
      // In the process it goes in; over the end of the box if it goes on after it
      if(const auto r = hostRect(*t))
      {
        span->setGeometry(m_zoomRatio, r->top(), r->height());
        continue;
      }
    }
    if(t && t->scenarioY)
    {
      // In a new box of the scenario the box shows
      const auto r = t->scenario ? layerRect(*t->scenario) : std::nullopt;
      const double top = r ? r->top() : 2.;
      const double rack = r ? r->height() : std::max(band, bottom - 2.);
      span->setGeometry(m_zoomRatio, top + std::round(*t->scenarioY * rack), band);
    }
    else
    {
      span->setGeometry(m_zoomRatio, bottom + 2. + k * (band + 2.), band);
      k++;
    }
  }
}

void IntervalPresenter::layoutLiveTakesLater()
{
  if(std::exchange(m_liveTakesLayoutPending, true))
    return;
  QMetaObject::invokeMethod(this, [this] {
    m_liveTakesLayoutPending = false;
    layoutLiveTakes();
  }, Qt::QueuedConnection);
}

const Id<IntervalModel>& IntervalPresenter::id() const
{
  return model().id();
}

void IntervalPresenter::on_minDurationChanged(const TimeVal& min)
{
  auto x = min.toPixelsRaw(m_zoomRatio);
  m_view->setMinWidth(x);
  m_view->leftBrace().setX(x);
  updateBraces();
}

void IntervalPresenter::on_maxDurationChanged(const TimeVal& max)
{
  // The view keeps the dates of a scenario within ZoomPolicy::maxSceneWidth,
  // not what a box may stretch to after its end.
  auto x = std::min(max.toPixelsRaw(m_zoomRatio), ZoomPolicy::maxSceneWidth);
  m_view->setMaxWidth(
      m_model.duration.isMaxInfinite(), m_model.duration.isMaxInfinite() ? -1 : x);
  m_view->rightBrace().setX(x + 2);
  updateBraces();
}

double IntervalPresenter::on_playPercentageChanged(double t)
{
  // t is of the max duration, whose width may be past the max brace drawn
  // at the scene's width; an infinite box keeps playing past its end
  const double width = m_view->infinite()
                           ? m_view->defaultWidth()
                           : m_model.duration.maxDuration().toPixelsRaw(m_zoomRatio);
  return m_view->setPlayWidth(std::min(width * t, ZoomPolicy::maxSceneWidth));
}

void IntervalPresenter::updateAllSlots() const
{
  for(auto& proc : this->m_slots)
  {
    if(auto p = proc.getLayerSlot())
    {
      for(auto& lay : p->layers)
      {
        lay.parentGeometryChanged();
      }
    }
  }
}

void IntervalPresenter::updateChildren()
{
  askUpdate();

  m_view->update();
  m_header->update();
}

bool IntervalPresenter::isSelected() const
{
  return m_model.selection.get();
}

const IntervalModel& IntervalPresenter::model() const
{
  return m_model;
}

IntervalView* IntervalPresenter::view() const
{
  return m_view;
}

void IntervalPresenter::updateBraces()
{
  const auto& dur = m_model.duration;
  auto& lb = m_view->leftBrace();
  auto& rb = m_view->rightBrace();
  const bool rigid = dur.isRigid();

  lb.setVisible(!dur.isMinNull() && !rigid);
  rb.setVisible(!dur.isMaxInfinite() && !rigid);
}

std::optional<SlotId> IntervalPresenter::nodalSlot(Slot::RackView view) const
{
  const auto find = [view](const auto& rack) -> std::optional<SlotId> {
    const auto it = ossia::find_if(rack, [](const auto& s) { return s.nodal; });
    if(it == rack.end())
      return {};
    return SlotId{std::size_t(it - rack.begin()), view};
  };
  return view == Slot::FullView ? find(m_model.fullView()) : find(m_model.smallView());
}

void IntervalPresenter::fitNewNodalSlot(const SlotId& slot)
{
  // Slots of a loaded document keep their height: only those added while the
  // interval is shown are fitted
  if(const auto added = nodalSlot(slot.view); !added || added->index != slot.index)
    return;
  // The full view keeps the height of its slot while there is none
  m_fitNewSlot = slot.view == Slot::SmallView
                 || !m_context.document.commandStack().isReplaying();
  if(slot.view == Slot::SmallView)
  {
    const auto& shown = m_model.smallView()[slot.index].processes;
    m_toFit.insert(m_toFit.end(), shown.begin(), shown.end());
  }
  else
  {
    for(const auto& p : m_model.processes)
      if(p.flags() & Process::ProcessFlags::TimeIndependent)
        m_toFit.push_back(p.id());
  }
  scheduleNodalFit(slot.view);
}

void IntervalPresenter::scheduleNodalFit(Slot::RackView view)
{
  if(std::exchange(m_fitScheduled, true))
    return;
  // After the command: a drop adds its processes one by one, a snippet many
  QTimer::singleShot(0, this, [this, view] {
    m_fitScheduled = false;
    auto procs = std::exchange(m_toFit, {});
    const bool newSlot = std::exchange(m_fitNewSlot, false);
    if(!procs.empty())
      fitNodalSlot(procs, view, newSlot);
  });
}

void IntervalPresenter::fitNodalSlot(
    const std::vector<Id<Process::ProcessModel>>& ids, Slot::RackView view, bool newSlot)
{
  // By their ids, looked up on each pass: one of them may be removed while
  // the others are still being laid out.
  struct Fit
  {
    std::vector<Id<Process::ProcessModel>> ids;
    std::vector<QMetaObject::Connection> conns;
    std::optional<double> fitted;
    bool revealPending{};
    bool stopped{};
  };
  auto state = std::make_shared<Fit>();
  state->ids = ids;
  const auto stop = [state] {
    state->stopped = true;
    for(auto& c : state->conns)
      QObject::disconnect(c);
    state->conns.clear();
  };

  // The size the processes have now (right for pasted ones), then each size
  // their nodes compute (a new process only has a placeholder size, and the
  // node goes through a few). It stops following once the slot is resized by
  // something else, or at the user's first press in the view: a node the user
  // resizes must not drag the slot, and the canvas in it, under the cursor.
  // Only a slot the drop made is resized, which undoing the drop removes; in
  // an existing slot the canvas zooms out to show the nodes instead.
  const auto fit = [this, state, stop, view, newSlot] {
    if(state->stopped)
      return;
    const auto slot = nodalSlot(view);
    // Not laid out yet: the next pass. Gone, or resized since: done.
    if(!slot ? state->fitted.has_value()
             : state->fitted && m_model.getSlotHeight(*slot) != *state->fitted)
    {
      stop();
      return;
    }
    if(!slot)
      return;
    QRectF nodes;
    for(const auto& id : state->ids)
      if(auto p = m_model.processes.find(id);
         p != m_model.processes.end() && !p->size().isEmpty())
        nodes = nodes.isNull() ? QRectF{p->position(), p->size()}
                               : nodes.united(QRectF{p->position(), p->size()});
    if(nodes.isEmpty())
      return;

    // At once, before the canvas is laid out for the node's new size
    if(newSlot)
    {
      constexpr double titleHeight = Process::NodeItemGeometry::TitleHeight;
      static constexpr double margin = 12.;
      const double wanted = nodes.height() + titleHeight + 2. * margin;
      // Not taller than most of the view: past that, the canvas zooms out
      double tallest
          = m_context.app.settings<Scenario::Settings::Model>().getSlotHeight();
      if(auto v = getView(*m_view))
        tallest = std::max(tallest, 0.6 * v->viewport()->height());
      const double h = std::min(wanted, tallest);
      if(h != m_model.getSlotHeight(*slot))
        const_cast<IntervalModel&>(m_model).setSlotHeight(*slot, h);
    }
    state->fitted = m_model.getSlotHeight(*slot);

    // The nodes in view, the canvas zoomed out if they do not fit. After the
    // slot is laid out at its new height, and after each node asked to be
    // shown on its own; once for the changes that come together, as a node
    // signals its size and position several times as it is laid out.
    if(std::exchange(state->revealPending, true))
      return;
    QTimer::singleShot(0, this, [this, state] {
      state->revealPending = false;
      if(state->stopped)
        return;
      for(const SlotPresenter& slot : m_slots)
        if(auto nodal = slot.getNodalSlot(); nodal && nodal->view)
          nodal->view->showProcesses(state->ids);
    });
  };
  fit();
  state->conns.reserve(2 * ids.size());
  for(const auto& id : ids)
    if(auto p = m_model.processes.find(id); p != m_model.processes.end())
    {
      state->conns.push_back(connect(&*p, &Process::ProcessModel::sizeChanged, this, fit));
      state->conns.push_back(
          connect(&*p, &Process::ProcessModel::positionChanged, this, fit));
    }
  if(auto v = getView(*m_view))
    new score::FirstUserInput{v->viewport(), this, stop};
}
}
