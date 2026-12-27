// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "TemporalIntervalPresenter.hpp"

#include <Process/Dataflow/NodeItemGeometry.hpp>

#include "TemporalIntervalHeader.hpp"
#include "TemporalIntervalView.hpp"

#include <Process/ApplicationPlugin.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/ProcessList.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <Scenario/Application/Menus/ScenarioContextMenuManager.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/CreateProcessInNewSlot.hpp>
#include <Scenario/Commands/Interval/Rack/SwapSlots.hpp>
#include <Scenario/DialogWidget/PickProcess.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/AddLayerZone.hpp>
#include <Scenario/Document/Interval/DefaultHeaderDelegate.hpp>
#include <Scenario/Document/Interval/FullView/NodalIntervalView.hpp>
#include <Scenario/Settings/ScenarioSettingsModel.hpp>
#include <Scenario/Document/Interval/IntervalHeader.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/IntervalPorts.hpp>
#include <Scenario/Document/Interval/IntervalPresenter.hpp>
#include <Scenario/Document/Interval/LayerData.hpp>
#include <Scenario/Document/Interval/Temporal/TemporalIntervalView.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/graphics/FirstUserInput.hpp>
#include <score/graphics/GraphicsItem.hpp>
#include <score/model/ModelMetadata.hpp>
#include <score/selection/Selectable.hpp>
#include <score/tools/Bind.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>
#include <ossia/detail/small_vector.hpp>
#include <ossia/detail/ssize.hpp>

#include <QApplication>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QMenu>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Scenario::TemporalIntervalPresenter)

namespace Scenario
{
TemporalIntervalPresenter::TemporalIntervalPresenter(
    ZoomRatio zoom, const IntervalModel& interval, const Process::Context& ctx,
    bool handles, QGraphicsItem* parentitem, QObject* parent)
    : IntervalPresenter{zoom, interval, new TemporalIntervalView{*this, parentitem}, new TemporalIntervalHeader{*this}, ctx, parent}
    , m_handles{handles}
{
  m_header->setPos(15, -IntervalHeader::headerHeight());
  TemporalIntervalView& v = *view();
  auto head = header();
  con(v, &TemporalIntervalView::intervalHoverEnter, this,
      &TemporalIntervalPresenter::intervalHoverEnter);

  con(v, &TemporalIntervalView::intervalHoverLeave, this,
      &TemporalIntervalPresenter::intervalHoverLeave);

  con(v, &IntervalView::requestOverlayMenu, this,
      &TemporalIntervalPresenter::on_requestOverlayMenu);

  // Execution
  con(interval, &IntervalModel::executionStateChanged, &v,
      &TemporalIntervalView::setExecutionState);

  con(
      interval, &IntervalModel::executionEvent, this,
      [this, head](Scenario::IntervalExecutionEvent ev) {
    switch(ev)
    {
      case IntervalExecutionEvent::Playing:
        m_view->setExecuting(true);
        head->setExecuting(true);
        m_view->updatePaths();
        m_view->update();
        break;
      case IntervalExecutionEvent::Stopped:
      case IntervalExecutionEvent::Finished:
        m_view->setExecuting(false);
        head->setExecuting(false);
        m_view->setPlayWidth(0.);
        m_view->updatePaths();
        m_view->update();
        break;
      default:
        break;
    }
      },
      Qt::QueuedConnection);

  // Metadata
  const auto& metadata = m_model.metadata();
  con(metadata, &score::ModelMetadata::NameChanged, m_header,
      &IntervalHeader::on_textChanged);
  con(metadata, &score::ModelMetadata::LabelChanged, m_header,
      &IntervalHeader::on_textChanged);

  con(metadata, &score::ModelMetadata::ColorChanged, m_header, [this] {
    m_view->update();
    m_header->on_textChanged();
    for(auto& slot : m_slots)
    {
      if(auto l = slot.getLayerSlot(); l && l->headerDelegate)
        l->headerDelegate->updateText();
    }
  });

  m_header->on_textChanged();
  v.setExecutionState(m_model.executionState());

  // Selection
  con(m_model.selection, &Selectable::changed, this, [&, head](bool b) {
    if(b)
      v.setZValue(ZPos::SelectedInterval);
    else if(m_header->state() == IntervalHeader::State::RackShown)
      v.setZValue(ZPos::IntervalWithRack);
    else
      v.setZValue(ZPos::Interval);

    v.setSelected(b);

    head->setSelected(b);
    updateAddLayer();
  });
  // con(m_model, &IntervalModel::focusChanged, this, [&](bool b) {
  //  qDebug() << "focus changed: " << m_model.metadata().getName() << b;
  //});

  // Drop
  con(v, &TemporalIntervalView::dropReceived, this,
      &TemporalIntervalPresenter::on_drop);

  // Time
  con(interval.duration, &IntervalDurations::defaultDurationChanged, this,
      [&](const TimeVal& val) {
    on_defaultDurationChanged(val);
    updateChildren();
  });

  // Header set-up
  con(interval, &IntervalModel::waitingChanged, head,
      &TemporalIntervalHeader::updateOverlay);
  connect(
      head, &TemporalIntervalHeader::intervalHoverEnter, this,
      &TemporalIntervalPresenter::intervalHoverEnter);
  connect(
      head, &TemporalIntervalHeader::intervalHoverLeave, this,
      &TemporalIntervalPresenter::intervalHoverLeave);

  connect(
      head, &TemporalIntervalHeader::dropReceived, this,
      [this](const QPointF& pos, const QMimeData& mime) {
    m_context.app.interfaces<Scenario::IntervalDropHandlerList>().drop(
        m_context, m_model, pos, mime);
      });

  // Go to full-view on double click
  connect(
      head, &TemporalIntervalHeader::doubleClicked, this,
      &TemporalIntervalPresenter::on_doubleClick);

  // Slots & racks
  con(m_model, &IntervalModel::smallViewVisibleChanged, this,
      &TemporalIntervalPresenter::on_rackVisibleChanged);

  con(m_model, &IntervalModel::rackChanged, this, [this](Slot::RackView t) {
    if(t == Slot::SmallView)
    {
      on_rackChanged();
    }
  });
  con(m_model, &IntervalModel::slotAdded, this, [this](SlotId s) {
    if(s.smallView())
    {
      createSlot(s.index, m_model.smallView()[s.index]);
      if(const auto& slt = m_model.smallView()[s.index]; slt.nodal)
      {
        // Slots of a loaded document keep their height: only those added
        // while the interval is shown are fitted
        m_fitNewSlot = true;
        m_toFit.insert(m_toFit.end(), slt.processes.begin(), slt.processes.end());
        scheduleNodalFit();
      }
    }
  });

  con(m_model, &IntervalModel::slotsSwapped, this,
      [this](int i, int j, Slot::RackView v) {
    if(v == Slot::SmallView)
      on_rackChanged();
  });

  con(m_model, &IntervalModel::slotRemoved, this, [this](SlotId s) {
    if(s.smallView())
      on_slotRemoved(s.index);
  });

  con(m_model, &IntervalModel::slotResized, this, [this](SlotId s) {
    if(s.smallView())
      this->updatePositions();
  });

  con(m_model, &IntervalModel::layerAdded, this,
      [this](SlotId s, const Id<Process::ProcessModel>& proc) {
    if(s.smallView())
      createLayer(s.index, m_model.processes.at(proc));
  });
  con(m_model, &IntervalModel::layerRemoved, this,
      [this](SlotId s, const Id<Process::ProcessModel>& proc) {
    if(s.smallView())
      removeLayer(s.index, m_model.processes.at(proc));
  });
  con(m_model, &IntervalModel::frontLayerChanged, this,
      [this](int pos, OptionalId<Process::ProcessModel> proc) {
    if(pos >= std::ssize(m_slots))
      return;

    if(proc)
    {
      auto slt = m_slots[pos].getLayerSlot();
      if(slt)
        slt->putToFront(*proc);

      on_layerModelPutToFront(pos, m_model.processes.at(*proc));
    }
    else
    {
      auto slt = m_slots[pos].getLayerSlot();
      if(slt)
        slt->cleanupHeaderFooter();
    }
  });

  m_model.processes.added.connect<&TemporalIntervalPresenter::on_processesChanged>(this);
  m_model.processes.removing.connect<&TemporalIntervalPresenter::on_processRemoving>(
      this);
  m_model.processes.removed.connect<&TemporalIntervalPresenter::on_processesChanged>(
      this);

  on_defaultDurationChanged(m_model.duration.defaultDuration());
  on_rackVisibleChanged(m_model.smallViewVisible());
}

TemporalIntervalPresenter::~TemporalIntervalPresenter()
{
  auto view = Scenario::view(this);
  auto sc = view->scene();
  for(auto& slt : m_slots)
  {
    slt.cleanup(sc);
  }

  if(sc)
  {
    sc->removeItem(view);
  }

  delete view;
}

void Scenario::TemporalIntervalPresenter::on_doubleClick()
{
  auto& document = *score::IDocument::documentFromObject(this->m_model);
  auto base = score::IDocument::get<ScenarioDocumentPresenter>(document);

  if(base)
    base->setDisplayedInterval(const_cast<IntervalModel*>(&this->m_model));
}

void TemporalIntervalPresenter::on_requestOverlayMenu(QPointF)
{
  // The document may be closed before a process is picked.
  QPointer<TemporalIntervalPresenter> self = this;
  pickProcess(
      m_context.app, Process::ProcessFlags::SupportsTemporal,
      [self](const Library::PickedProcess& p) {
    if(!self)
      return;
    addPickedProcessAndSelect(
        self->context(), new Command::AddProcessInNewSlot, self->model(), p);
  });
}

void TemporalIntervalPresenter::on_drop(QPointF, const QMimeData& mime)
{
  m_context.app.interfaces<Scenario::IntervalDropHandlerList>().drop(
      m_context, m_model, {}, mime);
}

void TemporalIntervalPresenter::updateAddLayer()
{
  const bool shown
      = m_model.selection.get() && m_model.smallViewVisible() && !m_slots.empty();
  if(!shown)
  {
    if(m_addLayer)
      m_addLayer->setVisible(false);
    return;
  }
  if(!m_addLayer)
    m_addLayer = new AddLayerZone{
        {.takes = [this](const QMimeData& mime) {
      return m_context.app.interfaces<Scenario::IntervalDropHandlerList>().canDrop(
          m_context, m_model, mime);
    },
         .clicked = [this] { on_requestOverlayMenu({}); },
         .dropped = [this](QPointF pos, const QMimeData& mime) { on_drop(pos, mime); }},
        m_view};
  m_addLayer->setRect(
      {0., 1. + rackHeight(), m_model.duration.defaultDuration().toPixels(m_zoomRatio),
       IntervalHeader::headerHeight() - 1.});
  m_addLayer->setVisible(true);
}

double TemporalIntervalPresenter::boxWidth() const
{
  const auto start = m_model.date();
  return (start + m_model.duration.defaultDuration()).toPixels(m_zoomRatio)
         - start.toPixels(m_zoomRatio);
}

double TemporalIntervalPresenter::innerWidth() const
{
  return std::max(0., boxWidth() - 1.);
}

void TemporalIntervalPresenter::updateInnerWidth()
{
  const double w = innerWidth();
  int i = 0;
  for(SlotPresenter& slot : m_slots)
  {
    slot.visit([this, w](const auto& s) { setHeaderWidth(s, w); });
    slot.visit(
        [w](LayerSlotPresenter& s) {
      for(LayerData& ld : s.layers)
        ld.setVisibleWidth(w);
        },
        [w, h = m_model.smallView()[i].height](const NodalSlotPresenter& s) {
      s.view->setRect({0., 0., w, h});
    });
    i++;
  }
}

double TemporalIntervalPresenter::rackHeight() const
{
  qreal height = 1.
                 + m_model.smallView().size()
                       * (SlotHeader::headerHeight() + SlotFooter::footerHeight());
  for(const auto& slot : m_model.smallView())
  {
    height += slot.height;
  }
  return height;
}
double TemporalIntervalPresenter::collapsedRackHeight() const
{
  qreal height = 1.
                 + m_model.smallView().size()
                       * (SlotHeader::headerHeight() + SlotFooter::footerHeight());

  return height;
}

void TemporalIntervalPresenter::updateHeight()
{
  if(m_model.smallViewVisible())
  {
    m_view->setHeight(rackHeight());
  }
  else if(!m_model.smallViewVisible() && !m_model.processes.empty())
  {
    m_view->setHeight(collapsedRackHeight());
  }
  else
  {
    m_view->setHeight(8);
  }

  updateAddLayer();
  updateChildren();
  heightChanged();
}

static SlotDragOverlay* temporal_slot_drag_overlay{};
void TemporalIntervalPresenter::startSlotDrag(int curslot, QPointF pos) const
{
  // Create an overlay object
  temporal_slot_drag_overlay = new SlotDragOverlay{*this, Slot::SmallView};
  connect(
      temporal_slot_drag_overlay, &SlotDragOverlay::dropBefore, this,
      [this, curslot](int slot) {
    if(slot == curslot)
      return;

    SCORE_ASSERT(slot >= 0);
    SCORE_ASSERT(curslot >= 0);
    SCORE_ASSERT(curslot < std::ssize(m_model.smallView()));

    auto& modelCurslot = m_model.smallView()[curslot];
    CommandDispatcher<> disp{this->m_context.commandStack};

    // Check if we are moving a layer or an entire slot:
    bool moveSlot = false;
    if(modelCurslot.nodal)
    {
      moveSlot = true;
    }
    else if(slot < std::ssize(m_model.smallView()))
    {
      auto& modelSlot = m_model.smallView()[slot];
      if(qApp->keyboardModifiers() & Qt::ALT || modelCurslot.processes.size() == 1
         || modelSlot.nodal || modelCurslot.nodal)
      {
        moveSlot = true;
      }
    }

    if(moveSlot)
    {
      disp.submit<Command::ChangeSlotPosition>(
          this->m_model, Slot::RackView::SmallView, curslot, slot);
    }
    else
    {
      // Otherwise we create a new slot
      disp.submit<Command::MoveLayerInNewSlot>(this->m_model, curslot, slot);
    }
      },
      Qt::QueuedConnection); // needed because else SlotHeader is removed and
                             // stopSlotDrag can't be called

  connect(
      temporal_slot_drag_overlay, &SlotDragOverlay::dropIn, this,
      [this, curslot](int slot) {
    if(slot == curslot)
      return;

    auto& modelSlot = m_model.smallView()[slot];
    if(modelSlot.nodal)
      return;
    auto& modelCurSlot = m_model.smallView()[curslot];
    if(modelCurSlot.nodal)
      return;

    CommandDispatcher<> disp{this->m_context.commandStack};
    if(qApp->keyboardModifiers() & Qt::ALT || modelCurSlot.processes.size() == 1)
    {
      disp.submit<Command::MergeSlots>(this->m_model, curslot, slot);
    }
    else
    {
      disp.submit<Command::MergeLayerInSlot>(this->m_model, curslot, slot);
    }
      },
      Qt::QueuedConnection);
  temporal_slot_drag_overlay->setParentItem(view());
  temporal_slot_drag_overlay->onDrag(pos);
}

void TemporalIntervalPresenter::stopSlotDrag() const
{
  delete temporal_slot_drag_overlay;
  temporal_slot_drag_overlay = nullptr;
}

void TemporalIntervalPresenter::on_rackVisibleChanged(bool b)
{
  if(b)
  {
    if(!m_model.processes.empty())
    {
      m_header->setState(IntervalHeader::State::RackShown);
      m_view->setZValue(ZPos::IntervalWithRack);
    }
    else
    {
      m_header->setState(IntervalHeader::State::Hidden);
      m_view->setZValue(ZPos::Interval);
    }
  }
  else if(!m_model.processes.empty())
  {
    m_header->setState(IntervalHeader::State::RackHidden);
    m_view->setZValue(ZPos::Interval);
  }
  else
  {
    m_header->setState(IntervalHeader::State::Hidden);
    m_view->setZValue(ZPos::Interval);
  }

  on_rackChanged();
}

void TemporalIntervalPresenter::createSlot(int pos, const Slot& aSlt)
{
  if(m_model.smallViewVisible())
  {
    if(!aSlt.nodal)
    {
      LayerSlotPresenter p;
      p.header = new SlotHeader{*this, pos, m_view};
      if(m_handles)
        p.footer = new AmovibleSlotFooter{*this, pos, m_view};
      else
        p.footer = new FixedSlotFooter{*this, pos, m_view};

      // p.view = new SlotView{};
      m_slots.emplace(m_slots.begin() + pos, std::move(p));

      // FIXME: due to a crash with slots with invalid processes being
      // serialized. fix the model !!
      auto& slt = const_cast<Slot&>(aSlt);
      for(auto it = slt.processes.begin(); it != slt.processes.end();)
      {
        auto pit = m_model.processes.find(*it);
        if(pit != m_model.processes.end())
        {
          createLayer(pos, *pit);
          ++it;
        }
        else
        {
          it = slt.processes.erase(it);
        }
      }
    }
    else
    {
      NodalSlotPresenter p;
      p.header = new SlotHeader{*this, (int)m_model.smallView().size(), this->view()};
      IntervalPorts::inHeader(m_model, m_context, p.header);
      p.footer
          = new AmovibleSlotFooter{*this, (int)m_model.smallView().size(), this->view()};
      IntervalPorts::inFooter(m_model, m_context, p.footer, 15.);
      auto nodal = new NodalIntervalView{
          NodalIntervalView::OnlyEffects, this->model(), this->context(), this->view()};
      nodal->setFlag(QGraphicsItem::ItemClipsChildrenToShape, true);

      p.view = nodal;

      nodal->setRect({0, 0, innerWidth(), p.height});
      setHeaderWidth(p, innerWidth());

      m_slots.emplace(m_slots.begin() + pos, std::move(p));
    }
    updatePositionsSoon();
  }
}

void TemporalIntervalPresenter::scheduleNodalFit()
{
  if(std::exchange(m_fitScheduled, true))
    return;
  // After the command: a drop adds its processes one by one, a snippet many
  QTimer::singleShot(0, this, [this] {
    m_fitScheduled = false;
    auto procs = std::exchange(m_toFit, {});
    const bool newSlot = std::exchange(m_fitNewSlot, false);
    if(!procs.empty())
      fitNodalSlot(procs, newSlot);
  });
}

void TemporalIntervalPresenter::fitNodalSlot(
    const std::vector<Id<Process::ProcessModel>>& ids, bool newSlot)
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
  const auto fit = [this, state, stop, newSlot] {
    if(state->stopped)
      return;
    const auto& sv = m_model.smallView();
    const auto it = ossia::find_if(sv, [](const Slot& s) { return s.nodal; });
    // Not laid out yet: the next pass. Gone, or resized since: done.
    if(it == sv.end() ? state->fitted.has_value()
                      : state->fitted && it->height != *state->fitted)
    {
      stop();
      return;
    }
    if(it == sv.end())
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
          = context().app.settings<Scenario::Settings::Model>().getSlotHeight();
      if(auto v = getView(*m_view))
        tallest = std::max(tallest, 0.6 * v->viewport()->height());
      const double h = std::min(wanted, tallest);
      if(h != it->height)
        const_cast<IntervalModel&>(m_model).setSlotHeight(
            SlotId{std::size_t(it - sv.begin()), Slot::SmallView}, h);
    }
    state->fitted = it->height;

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

void TemporalIntervalPresenter::createCollapsedSlot(int pos, const Slot& slt)
{
  LayerSlotPresenter p;
  p.header = new SlotHeader{*this, pos, m_view};
  p.footer = new FixedSlotFooter{*this, pos, m_view};

  // FIXME: due to a crash with slots with invalid processes being
  // serialized. fix the model !!

  const auto frontLayer = slt.frontProcess;
  if(frontLayer)
  {
    const Id<Process::ProcessModel>& id = *frontLayer;
    auto proc = m_model.processes.find(id);
    SCORE_ASSERT(proc != m_model.processes.end());
    const auto& procKey = proc->concreteKey();
    auto factory = m_context.processList.findDefaultFactory(procKey);

    {
      p.headerDelegate = factory->makeHeaderDelegate(*proc, m_context, nullptr);
      p.headerDelegate->updateText();
      p.headerDelegate->setParentItem(p.header);
      // p.headerDelegate->setFlag(QGraphicsItem::GraphicsItemFlag::ItemClipsToShape);
      // p.headerDelegate->setFlag(QGraphicsItem::GraphicsItemFlag::ItemClipsChildrenToShape);
      p.headerDelegate->setPos(SlotHeader::handleWidth(), 0);
    }

    {
      p.footerDelegate = factory->makeFooterDelegate(*proc, m_context);
      p.footerDelegate->setParentItem(p.footer);
      // p.footerDelegate->setFlag(QGraphicsItem::GraphicsItemFlag::ItemClipsToShape);
      // p.footerDelegate->setFlag(QGraphicsItem::GraphicsItemFlag::ItemClipsChildrenToShape);
      p.footerDelegate->setPos(15, 0);
    }

    setHeaderWidth(p, innerWidth());
  }
  m_slots.emplace(m_slots.begin() + pos, std::move(p));

  updatePositionsSoon();
}

void TemporalIntervalPresenter::createLayer(
    int slot_i, const Process::ProcessModel& proc)
{
  if(m_model.smallViewVisible())
  {
    auto lay_slot = m_slots.at(slot_i).getLayerSlot();
    if(!lay_slot)
      return;

    auto& layers = lay_slot->layers;
    LayerData& ld = layers.emplace_back(&proc);

    const auto def_width = m_model.duration.defaultDuration().toPixelsRaw(m_zoomRatio);
    const auto slot_height = m_model.smallView().at(slot_i).height;

    ld.setVisibleWidth(innerWidth());
    ld.updateLoops(
        m_context, m_zoomRatio, def_width, def_width, slot_height, m_view, this);
    // TODO on_layerModelPutToFront(i, slot.layers.front().model());

    // Once per process: they update all its layers
    LayerData::disconnect(proc, *this);
    const auto updateLoops = [this, &proc] {
      forEachLayer(proc, [&](int slot, LayerData& ld) {
        if(!(proc.flags() & Process::ProcessFlags::HandlesLooping))
        {
          const auto def_width
              = m_model.duration.defaultDuration().toPixelsRaw(m_zoomRatio);
          const auto slot_height = m_model.smallView().at(slot).height;
          ld.updateLoops(
              m_context, m_zoomRatio, def_width, def_width, slot_height, m_view, this);
        }
        else
        {
          ld.parentGeometryChanged();
        }
      });
    };
    con(proc, &Process::ProcessModel::loopsChanged, this, updateLoops);
    con(proc, &Process::ProcessModel::loopDurationChanged, this, updateLoops);

    con(proc, &Process::ProcessModel::startOffsetChanged, this, [this, &proc] {
      forEachLayer(proc, [&](int, LayerData& ld) {
        if(!(proc.flags() & Process::ProcessFlags::HandlesLooping))
          ld.updateStartOffset(-proc.startOffset().toPixelsRaw(m_zoomRatio));
        else
          ld.parentGeometryChanged();
      });
    });
    /*
        auto con_id = con(
            proc,
            &Process::ProcessModel::durationChanged,
            this,
            [&](const TimeVal&) {
              int i = 0;
              for (const SlotPresenter& slot : m_slots)
              {
                auto it
                    = ossia::find_if(slot.layers, [&](const LayerData& ld) {
                        return ld.model().id() == proc.id();
                      });

                if (it != slot.layers.end())
                  updateProcessShape(i, *it);
                i++;
              }
            });

        con(proc,
            &IdentifiedObjectAbstract::identified_object_destroying,
            this,
            [this] { QObject::disconnect(con_id); });
    */
    auto& slot = m_model.smallView().at(slot_i);
    auto frontLayer = slot.frontProcess;
    if(frontLayer && (*frontLayer == proc.id()))
    {
      if(slot_i < std::ssize(m_slots))
      {
        auto slt = m_slots[slot_i].getLayerSlot();
        if(slt)
          slt->putToFront(proc.id());
      }

      on_layerModelPutToFront(slot_i, proc);
    }
    else
    {
      on_layerModelPutToBack(slot_i, proc);
    }

    updatePositionsSoon();
  }
}

void TemporalIntervalPresenter::forEachLayer(const Process::ProcessModel& proc, auto&& f)
{
  if(m_model.smallViewVisible())
    for(int i = 0; i < std::ssize(m_slots); i++)
      if(auto slot = m_slots[i].getLayerSlot())
        for(auto& ld : slot->layers)
          if(&ld.model() == &proc)
            f(i, ld);
}

void TemporalIntervalPresenter::updateProcessShape(int slot, LayerData& ld)
{
  if(m_model.smallViewVisible())
  {
    const auto h = m_model.smallView().at(slot).height;
    ld.setHeight(h);
    ld.updateContainerHeights(h);

    auto width = m_model.duration.defaultDuration().toPixelsRaw(m_zoomRatio);
    ld.setWidth(width, width);
    ld.parentGeometryChanged();
    ld.update();
  }
}

void TemporalIntervalPresenter::on_processRemoving(const Process::ProcessModel& proc)
{
  // The slot header and footer show the front process's delegates (its ports,
  // in the footer). They are normally dropped when the model changes the front
  // layer, but that did not always happen before the process was deleted
  // (collapsed slots in a nested scenario's full view): drop them before the
  // process and its ports go away.
  for(std::size_t i = 0; i < m_slots.size(); i++)
  {
    auto slt = m_slots[i].getLayerSlot();
    if(!slt)
      continue;
    const bool header = slt->headerDelegate && &slt->headerDelegate->model() == &proc;
    const bool footer = slt->footerDelegate && &slt->footerDelegate->model() == &proc;
    if(header || footer)
      slt->cleanupHeaderFooter();
  }
}

void TemporalIntervalPresenter::removeLayer(int slot, const Process::ProcessModel& proc)
{
  if(!m_model.smallViewVisible() || !ossia::valid_index(slot, m_slots))
    return;

  if(auto lay_slt = m_slots[slot].getLayerSlot())
  {
    ossia::remove_erase_if(lay_slt->layers, [&](LayerData& ld) {
      bool to_delete = ld.model().id() == proc.id();

      if(to_delete)
        ld.cleanup();

      return to_delete;
    });
    disconnectIfNotShown(proc);
  }
}

void TemporalIntervalPresenter::disconnectIfNotShown(const Process::ProcessModel& proc)
{
  bool shown = false;
  forEachLayer(proc, [&](int, LayerData&) { shown = true; });
  if(!shown)
    LayerData::disconnect(proc, *this);
}

void TemporalIntervalPresenter::on_slotRemoved(int pos)
{
  if(pos < std::ssize(m_slots))
  {
    SlotPresenter& slot = m_slots[pos];
    ossia::small_vector<const Process::ProcessModel*, 4> removed;
    if(auto lay_slt = slot.getLayerSlot())
    {
      removed.reserve(lay_slt->layers.size());
      for(auto& layer : lay_slt->layers)
        removed.push_back(&layer.model());
    }
    slot.cleanup(this->view()->scene());
    m_slots.erase(m_slots.begin() + pos);

    for(auto* proc : removed)
      disconnectIfNotShown(*proc);

    updatePositionsSoon();
  }
}

void TemporalIntervalPresenter::updateProcessesShape()
{
  if(m_model.smallViewVisible())
  {
    for(int i = 0; i < std::ssize(m_slots); i++)
    {
      if(auto lay_slt = m_slots[i].getLayerSlot())
      {
        for(LayerData& ld : lay_slt->layers)
        {
          updateProcessShape(i, ld);
        }
      }
    }
  }
  updateScaling();
}

void TemporalIntervalPresenter::updatePositionsSoon()
{
  // A command adding a process lays out a few times: that stays immediate.
  // A macro adding thousands would lay out all of them again for each.
  static constexpr int immediate_layouts_per_pass = 16;
  if(m_layoutsThisPass++ == 0)
  {
    QMetaObject::invokeMethod(this, [this] {
      m_layoutsThisPass = 0;
      if(m_layoutPending)
        updatePositions();
    }, Qt::QueuedConnection);
  }

  if(m_layoutsThisPass <= immediate_layouts_per_pass)
    updatePositions();
  else
    m_layoutPending = true;
}

void TemporalIntervalPresenter::updatePositions()
{
  using namespace std;
  m_layoutPending = false;
  // Vertical shape
  m_view->setHeight(rackHeight() + IntervalHeader::headerHeight());

  // Set the slots position graphically in order.
  qreal currentSlotY = 1.;

  const bool sv = m_model.smallViewVisible();
  for(int i = 0; i < std::ssize(m_slots); i++)
  {
    SlotPresenter& slot = m_slots[i];
    const Slot& model = m_model.smallView()[i];
    slot.visit(
        [&](LayerSlotPresenter& slot) {
      if(slot.header)
      {
        slot.header->setPos(QPointF{0., currentSlotY});
        slot.header->setSlotIndex(i);
      }
      currentSlotY += SlotHeader::headerHeight();

      if(sv)
      {
        for(LayerData& ld : slot.layers)
        {
          ld.updateYPositions(currentSlotY);
          ld.update();
        }
        currentSlotY += model.height;
      }
      else
      {
        currentSlotY -= 1.;
      }

      if(slot.footer)
      {
        slot.footer->setPos(QPointF{0., currentSlotY});
        slot.footer->setSlotIndex(i);
        currentSlotY += SlotFooter::footerHeight();
      }
        },
        [&](NodalSlotPresenter& slot) {
      if(slot.header)
      {
        slot.header->setPos(QPointF{0., currentSlotY});
        slot.header->setSlotIndex(i);
      }
      currentSlotY += SlotHeader::headerHeight();

      if(sv)
      {
        slot.view->setPos(QPointF{0, currentSlotY});
        currentSlotY += model.height;
      }
      else
      {
        currentSlotY -= 1.;
      }

      if(slot.footer)
      {
        slot.footer->setPos(QPointF{0., currentSlotY});
        slot.footer->setSlotIndex(i);
        currentSlotY += SlotFooter::footerHeight();
      }
    });
  }

  // Horizontal shape
  on_defaultDurationChanged(m_model.duration.defaultDuration());

  updateProcessesShape();
}
void TemporalIntervalPresenter::on_layerModelPutToFront(
    int slot, const Process::ProcessModel& proc)
{
  if(m_model.smallViewVisible())
  {
    // Put the selected one at z+1 and the others at -z; set "disabled"
    // graphics mode. OPTIMIZEME by saving the previous to front and just
    // switching...
    if(auto slt = m_slots.at(slot).getLayerSlot())
    {
      slt->cleanupHeaderFooter();
      for(const LayerData& ld : slt->layers)
      {
        if(ld.model().id() == proc.id())
        {
          if(auto pres = ld.mainPresenter(); bool(pres))
          {
            auto factory
                = m_context.processList.findDefaultFactory(ld.model().concreteKey());
            ld.putToFront();
            ld.setZValue(2);
            // One of each for the slot, which can have the process twice
            if(slt->headerDelegate)
              continue;
            {
              slt->headerDelegate
                  = factory->makeHeaderDelegate(ld.model(), m_context, slt->header);
              slt->headerDelegate->updateText();
              slt->headerDelegate->setParentItem(slt->header);
              slt->headerDelegate->setFlag(
                  QGraphicsItem::GraphicsItemFlag::ItemClipsToShape);
              slt->headerDelegate->setFlag(
                  QGraphicsItem::GraphicsItemFlag::ItemClipsChildrenToShape);
              slt->headerDelegate->setPos(SlotHeader::handleWidth(), 0);
            }

            {
              slt->footerDelegate = factory->makeFooterDelegate(ld.model(), m_context);
              slt->footerDelegate->setParentItem(slt->footer);
              slt->footerDelegate->setFlag(
                  QGraphicsItem::GraphicsItemFlag::ItemClipsToShape);
              slt->footerDelegate->setFlag(
                  QGraphicsItem::GraphicsItemFlag::ItemClipsChildrenToShape);
              slt->footerDelegate->setPos(15, 0);
            }

            setHeaderWidth(*slt, innerWidth());
          }
        }
        else
        {
          ld.putBehind();
          ld.setZValue(1);
        }
      }
    }
  }
}

void TemporalIntervalPresenter::on_layerModelPutToBack(
    int slot, const Process::ProcessModel& proc)
{
  if(m_model.smallViewVisible())
  {
    if(auto lay_slt = m_slots.at(slot).getLayerSlot())
    {
      for(const LayerData& ld : lay_slt->layers)
      {
        if(ld.model().id() == proc.id())
        {
          ld.putBehind();
          return;
        }
      }
    }
  }
}

void TemporalIntervalPresenter::on_rackChanged()
{
  // Remove existing
  for(auto& slot : m_slots)
  {
    slot.cleanup(m_view->scene());
  }

  m_slots.clear();

  // Recreate
  if(m_model.smallViewVisible())
  {
    m_slots.reserve(m_model.smallView().size());

    int i = 0;
    for(const auto& slt : m_model.smallView())
    {
      createSlot(i, slt);
      i++;
    }
  }
  else if(!m_model.processes.empty())
  {
    m_slots.reserve(m_model.smallView().size());

    int i = 0;
    for(const auto& slt : m_model.smallView())
    {
      createCollapsedSlot(i, slt);
      i++;
    }
  }

  // Update view
  updatePositions();
}

void TemporalIntervalPresenter::updateScaling()
{
  on_defaultDurationChanged(model().duration.defaultDuration());
  IntervalPresenter::updateScaling();
  updateHeight();
}

void TemporalIntervalPresenter::on_zoomRatioChanged(ZoomRatio ratio)
{
  IntervalPresenter::on_zoomRatioChanged(ratio);
  auto def_width = m_model.duration.defaultDuration().toPixelsRaw(ratio);

  int i = 0;
  for(SlotPresenter& slot : m_slots)
  {
    const auto slot_height = m_model.smallView()[i].height;

    if(auto lay_slt = slot.getLayerSlot())
    {
      if(lay_slt->headerDelegate)
        lay_slt->headerDelegate->on_zoomRatioChanged(ratio);
      for(LayerData& ld : lay_slt->layers)
      {
        ld.on_zoomRatioChanged(
            m_context, ratio, def_width, def_width, slot_height, m_view, this);
      }
    }
    i++;
  }

  updateProcessesShape();
}

void TemporalIntervalPresenter::changeRackState()
{
  ((IntervalModel&)m_model)
      .setSmallViewVisible(!m_model.smallViewVisible() && !m_model.smallView().empty());
}

void TemporalIntervalPresenter::selectedSlot(int i) const
{
  score::SelectionDispatcher disp{m_context.selectionStack};
  SCORE_ASSERT(size_t(i) < m_slots.size());
  auto& slot = m_slots[i];
  auto lay_slot = slot.getLayerSlot();
  if(!lay_slot)
    return;

  if(lay_slot->layers.empty())
  {
    disp.select(m_model);
  }
  else
  {
    auto proc = m_model.getSmallViewSlot(i).frontProcess;
    if(proc)
    {
      if(!lay_slot->layers.empty())
      {
        if(auto pres = lay_slot->layers.front().mainPresenter(); bool(pres))
        {
          m_context.focusDispatcher.focus(lay_slot->layers.front().mainPresenter());
          disp.select(m_model.processes.at(*proc));
        }
        else
        {
          SCORE_SOFT_ASSERT(!"No main presenter");
        }
      }
      else
      {
        SCORE_SOFT_ASSERT(!"No layer!");
      }
    }
  }
}

TemporalIntervalView* TemporalIntervalPresenter::view() const
{
  return static_cast<TemporalIntervalView*>(this->m_view);
}

TemporalIntervalHeader* TemporalIntervalPresenter::header() const
{
  {
    return static_cast<TemporalIntervalHeader*>(this->m_header);
  }
}

void TemporalIntervalPresenter::requestSlotMenu(int slot, QPoint pos, QPointF sp) const
{
  if(const auto& proc = m_model.getSmallViewSlot(slot).frontProcess)
  {
    const SlotPresenter& slt = m_slots.at(slot);
    auto lay_slt = slt.getLayerSlot();
    SCORE_ASSERT(lay_slt);
    for(auto& p : lay_slt->layers)
    {
      if(p.model().id() == proc)
      {
        auto menu = new QMenu;
        auto& reg = score::GUIAppContext()
                        .applicationPlugin<Process::ApplicationPlugin>()
                        .layerContextMenuRegistrar();
        p.fillContextMenu(*menu, pos, sp, reg);
        menu->exec(pos);
        menu->close();
        menu->deleteLater();
        break;
      }
    }
  }
}

void TemporalIntervalPresenter::setHeaderWidth(
    const LayerSlotPresenter& slot, double w) const
{
  w -= 1.;

  slot.header->setWidth(w);
  slot.footer->setWidth(w);

  if(slot.headerDelegate)
  {
    slot.headerDelegate->setSize(QSizeF{
        std::max(0., w - SlotHeader::handleWidth() - SlotHeader::menuWidth()),
        SlotHeader::headerHeight()});
    slot.headerDelegate->setX(SlotHeader::handleWidth());
  }

  if(slot.footerDelegate)
  {
    slot.footerDelegate->setSize(QSizeF{w, SlotFooter::footerHeight()});
    slot.footerDelegate->setX(15);
  }
}

void TemporalIntervalPresenter::setHeaderWidth(
    const NodalSlotPresenter& slot, double w) const
{
  slot.header->setWidth(w);
  slot.footer->setWidth(w);
}

void TemporalIntervalPresenter::requestProcessSelectorMenu(
    int slot, QPoint pos, QPointF sp) const
{
  if(const auto& proc = m_model.getSmallViewSlot(slot).frontProcess)
  {
    const SlotPresenter& slt = m_slots.at(slot);
    auto lay_slt = slt.getLayerSlot();
    SCORE_ASSERT(lay_slt);

    for(auto& p : lay_slt->layers)
    {
      if(p.model().id() == proc)
      {
        auto menu = new QMenu;
        ScenarioContextMenuManager::createProcessSelectorContextMenu(
            context(), *menu, *this, slot);
        menu->exec(pos);
        menu->deleteLater();
        break;
      }
    }
  }
}

void TemporalIntervalPresenter::on_defaultDurationChanged(const TimeVal& val)
{
  const auto w = val.toPixelsRaw(m_zoomRatio);
  m_view->setDefaultWidth(boxWidth());
  updateAddLayer();
  m_view->updateCounterPos();
  m_header->setWidth(w - 20.);
  ((TemporalIntervalHeader*)m_header)->updateButtons();
  ((TemporalIntervalHeader*)m_header)->update();
  updateBraces();

  int i = 0;
  for(SlotPresenter& slot : m_slots)
  {
    const auto slot_height = m_model.smallView()[i].height;

    slot.visit(
        [this, w, slot_height, i](LayerSlotPresenter& slot) {
      for(LayerData& ld : slot.layers)
      {
        ld.setWidth(w, w);
        ld.updateLoops(m_context, m_zoomRatio, w, w, slot_height, m_view, this);
      }

      if(!slot.layers.empty() && !slot.headerDelegate)
      {
        on_layerModelPutToFront(i, slot.layers.front().model());
      }
        },
        [](const NodalSlotPresenter&) {});

    i++;
  }
  updateInnerWidth();
}

void TemporalIntervalPresenter::on_processesChanged(const Process::ProcessModel& proc)
{
  // An effect added to the nodal slot: shown with the others added with it
  const bool droppedInCanvas = ossia::any_of(m_slots, [](const SlotPresenter& slot) {
    auto nodal = slot.getNodalSlot();
    return nodal && nodal->view && nodal->view->dropping();
  });
  if(!droppedInCanvas && (proc.flags() & Process::ProcessFlags::TimeIndependent)
     && m_model.processes.find(proc.id()) != m_model.processes.end()
     && !ossia::contains(m_toFit, proc.id()))
  {
    m_toFit.push_back(proc.id());
    scheduleNodalFit();
  }

  if(m_model.smallViewVisible())
  {
    m_header->setState(IntervalHeader::State::RackShown);
  }
  else if(!m_model.processes.empty())
  {
    m_header->setState(IntervalHeader::State::RackHidden);
  }
  else
  {
    m_header->setState(IntervalHeader::State::Hidden);
  }
}

void NodalSlotPresenter::cleanup()
{
  delete header;
  header = nullptr;
  delete footer;
  footer = nullptr;
  delete view;
  view = nullptr;
}

}
