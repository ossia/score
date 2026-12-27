// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "FullViewIntervalPresenter.hpp"

#include "FullViewIntervalHeader.hpp"

#include <Process/ApplicationPlugin.hpp>
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/HeaderDelegate.hpp>
#include <Process/LayerView.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/ProcessList.hpp>
#include <Process/Style/Pixmaps.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <Scenario/Application/Menus/ScenarioContextMenuManager.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/CreateProcessInNewSlot.hpp>
#include <Scenario/Commands/Interval/Rack/SwapSlots.hpp>
#include <Scenario/DialogWidget/PickProcess.hpp>
#include <Scenario/Document/BaseScenario/BaseScenario.hpp>
#include <Scenario/Document/Interval/DefaultHeaderDelegate.hpp>
#include <Scenario/Document/Interval/AddLayerZone.hpp>
#include <Scenario/Document/Interval/EmptyPlace.hpp>
#include <Scenario/Document/Interval/FullView/FullViewIntervalView.hpp>
#include <Scenario/Document/Interval/FullView/SnapLine.hpp>
#include <Scenario/Document/Interval/FullView/IntervalRow.hpp>
#include <Scenario/Document/Interval/FullView/NodalIntervalView.hpp>
#include <Scenario/Document/Interval/FullView/TimeSignatureItem.hpp>
#include <Scenario/Document/Interval/FullView/Timebar.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/IntervalPorts.hpp>
#include <Scenario/Document/Interval/SceneRow.hpp>
#include <Scenario/Document/Interval/IntervalPresenter.hpp>
#include <Scenario/Document/Interval/LayerData.hpp>
#include <Scenario/Document/Interval/SlotHeader.hpp>
#include <Scenario/Document/ScenarioDocument/MusicalGrid.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Settings/ScenarioSettingsModel.hpp>

#include <Automation/AutomationColors.hpp>

#include <score/document/DocumentInterface.hpp>
#include <score/graphics/GraphicWidgets.hpp>
#include <score/graphics/GraphicsItem.hpp>
#include <score/tools/Bind.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/closest_element.hpp>
#include <ossia/detail/flicks.hpp>
#include <ossia/detail/ssize.hpp>

#include <QGraphicsScene>
#include <QGraphicsView>
#include <QMenu>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Scenario::FullViewIntervalPresenter)

namespace Scenario
{
static SlotDragOverlay* full_slot_drag_overlay{};

//! Above the slots of a content of which only a part is played
class UnplayedParts final : public QGraphicsItem
{
public:
  using QGraphicsItem::QGraphicsItem;

  //! With `edges`, a line where each one starts and ends
  void setParts(std::vector<QRectF> parts, double width, bool edges)
  {
    if(parts.empty() && m_parts.empty())
      return;
    prepareGeometryChange();
    m_width = width;
    m_edges = edges;
    m_parts = std::move(parts);
    m_rect = {};
    for(const auto& part : m_parts)
      m_rect |= part;
    update();
  }

  QRectF boundingRect() const override { return m_rect; }
  void paint(QPainter* p, const QStyleOptionGraphicsItem* option, QWidget*) override
  {
    const auto& skin = score::Skin::instance();
    auto shade = skin.Background1.color();
    shade.setAlpha(170);
    for(const auto& part : m_parts)
    {
      p->fillRect(part & option->exposedRect, shade);
      if(!m_edges)
        continue;
      p->setPen(skin.Base1.main.pen1);
      if(part.left() > 0.)
        p->drawLine(part.topLeft(), part.bottomLeft());
      if(part.right() < m_width)
        p->drawLine(part.topRight(), part.bottomRight());
    }
  }

private:
  std::vector<QRectF> m_parts;
  QRectF m_rect;
  double m_width{};
  bool m_edges{};
};

Timebars::Timebars(FullViewIntervalPresenter& self)
    : timebar{new TimeSignatureItem{self, self.view()}}
    , lightBars{new LightBars{}}
    , lighterBars{new LighterBars{}}
{
  timebar->setPos(0, -(FullViewTopMargin - 1.));
}

void FullViewIntervalPresenter::startSlotDrag(int curslot, QPointF pos) const
{
  // Create an overlay object
  full_slot_drag_overlay = new SlotDragOverlay{*this, Slot::FullView};
  connect(
      full_slot_drag_overlay, &SlotDragOverlay::dropBefore, this,
      [this, curslot](int slot) {
    CommandDispatcher<>{this->m_context.commandStack}
        .submit<Command::ChangeSlotPosition>(
            this->m_model, Slot::RackView::FullView, curslot, slot);
      },
      Qt::QueuedConnection); // needed because else SlotHeader is removed and
                             // stopSlotDrag can't be called

  full_slot_drag_overlay->setParentItem(view());
  full_slot_drag_overlay->onDrag(pos);
}

void FullViewIntervalPresenter::stopSlotDrag() const
{
  delete full_slot_drag_overlay;
  full_slot_drag_overlay = nullptr;
}

FullViewIntervalPresenter::FullViewIntervalPresenter(
    ZoomRatio zoom, const IntervalModel& interval, const Process::Context& ctx,
    QGraphicsItem* parentobject, QObject* parent)
    : IntervalPresenter{zoom, interval, new FullViewIntervalView{*this, parentobject}, new FullViewIntervalHeader{ctx, parentobject}, ctx, parent}
    , m_timebars{new Timebars{*this}}
    , m_grid{new MusicalGrid{*m_timebars}}
    , m_settings{ctx.app.settings<Scenario::Settings::Model>()}
{
  m_view->setPos(0, 0);
  m_header->setPos(0, -IntervalHeader::headerHeight());

  m_timebars->lightBars->setParentItem(m_view);
  m_timebars->lighterBars->setParentItem(m_view);

  con(interval.selection, &Selectable::changed, (FullViewIntervalView*)m_view,
      &FullViewIntervalView::setSelected);
  ((FullViewIntervalView*)m_view)->setSelected(interval.selection.get());

  // Time
  con(interval.duration, &IntervalDurations::defaultDurationChanged, this,
      [&](const TimeVal& val) { on_defaultDurationChanged(val); });
  con(interval.duration, &IntervalDurations::guiDurationChanged, this,
      [&](const TimeVal& val) {
    on_guiDurationChanged(val);
    updateChildren();
  });

  auto& settings = m_context.app.settings<Scenario::Settings::Model>();
  con(m_model, &IntervalModel::timeSignaturesChanged, this,
      [this] { updateTimeBars(); });
  con(m_model, &IntervalModel::hasTimeSignatureChanged, this,
      [this] { updateTimeBars(); });
  ::bind(settings, Settings::Model::p_MeasureBars{}, this, [this](bool show) {
    this->m_timebars->lightBars->setVisible(show);
    this->m_timebars->lighterBars->setVisible(show);
  });

  // Slots
  con(m_model, &IntervalModel::rackChanged, this, [this](Slot::RackView t) {
    if(t == Slot::FullView)
      on_rackChanged();
  });

  // One slot at a time: the others keep their presenters, which rebuilding
  // the whole rack would destroy and make again for every process added.
  // A process shown alone has none of them: its slot is not in the model.
  con(m_model, &IntervalModel::slotAdded, this, [this](const SlotId& s) {
    if(!s.fullView() || m_solo)
      return;
    if(s.index < 0 || s.index > std::ssize(m_slots)
       || s.index >= std::ssize(m_model.fullView()))
    {
      on_rackChanged();
      return;
    }
    updateSharedHeight();
    createSlot(s.index, m_model.fullView()[s.index]);
    m_playedRow ? updatePositions() : updateSlotPositions();
    fitNewNodalSlot(s);
  });

  con(m_model, &IntervalModel::slotRemoved, this, [this](const SlotId& s) {
    if(!s.fullView() || m_solo)
      return;
    if(s.index < 0 || s.index >= std::ssize(m_slots))
    {
      on_rackChanged();
      return;
    }
    on_slotRemoved(s.index);
    updateSharedHeight();
    m_playedRow ? updatePositions() : updateSlotPositions();
  });

  con(m_model, &IntervalModel::slotsSwapped, this,
      [this](int i, int j, Slot::RackView v) {
    if(v == Slot::FullView)
      on_rackChanged();
  });

  con(m_model, &IntervalModel::slotResized, this, [this](const SlotId& s) {
    if(s.fullView())
      this->updatePositions();
  });

  // Execution
  con(
      interval, &IntervalModel::executionEvent, this,
      [this](Scenario::IntervalExecutionEvent ev) {
    switch(ev)
    {
      case IntervalExecutionEvent::Playing:
        m_view->setExecuting(true);
        m_view->updatePaths();
        m_view->update();
        break;
      case IntervalExecutionEvent::Stopped:
        m_view->setExecuting(false);
        break;
      case IntervalExecutionEvent::Finished:
        m_view->setExecuting(false);
        m_view->setPlayWidth(0.);
        m_view->updatePaths();
        m_view->update();
        break;
      default:
        break;
    }
      },
      Qt::QueuedConnection);

  // Drops
  con(*this->view(), &IntervalView::dropReceived, this,
      &FullViewIntervalPresenter::on_drop);

  m_unplayed = new UnplayedParts{m_view};
  m_unplayed->setFlag(QGraphicsItem::ItemUsesExtendedStyleOption);
  m_unplayed->setAcceptedMouseButtons(Qt::NoButton);
  m_unplayed->setZValue(ZPos::Header - 0.5);
  con(m_model, &IntervalModel::unplayedChanged, this,
      &FullViewIntervalPresenter::updateUnplayed);

  con(m_model, &IntervalModel::scenesChanged, this,
      &FullViewIntervalPresenter::updateSceneRow);
  m_playedRow = m_context.app.interfaces<IntervalRowFactoryList>().make(m_model, m_view);
  if(m_playedRow)
  {
    m_playedRow->setZoomRatio(m_zoomRatio);
    m_playedRow->setWidth(m_model.duration.guiDuration().toPixels(m_zoomRatio));
    placeRows();
  }
  updateSceneRow();

  // Initial state
  on_rackChanged();
}

double FullViewIntervalPresenter::topMargin() const noexcept
{
  return FullViewTopMargin;
}

double FullViewIntervalPresenter::slotsTop() const noexcept
{
  return m_sceneRow ? SceneRow::Height + 2. : 0.;
}

void FullViewIntervalPresenter::placeRows()
{
  if(m_sceneRow)
    m_sceneRow->setPos(0., 2.);
  placePlayedRow();
}

void FullViewIntervalPresenter::placePlayedRow()
{
  if(!m_playedRow)
    return;
  constexpr double inRuler = -2. - IntervalRow::Height;
  const double top
      = m_sceneRect.isEmpty() ? inRuler : m_view->mapFromScene(m_sceneRect.topLeft()).y();
  m_playedRow->setPos(0., std::max(inRuler, std::round(top)));
  m_playedRow->setFloating(top > inRuler);
}

void FullViewIntervalPresenter::shareHeight(double h)
{
  if(!m_playedRow || qFuzzyCompare(h, m_heightToShare))
    return;
  m_heightToShare = h;
  updateSharedHeight();
  if(!m_solo)
    updatePositions();
}

void FullViewIntervalPresenter::updateSharedHeight()
{
  if(m_heightToShare <= 0.)
    return;
  double left = m_heightToShare - slotsTop();
  int count = 0;
  const auto& slts = m_model.fullView();
  for(int i = 0; i < std::ssize(slts); i++)
  {
    const SlotId slot{std::size_t(i), Slot::FullView};
    left -= SlotHeader::headerHeight() + SlotFooter::footerHeight();
    if(m_model.sharesHeight(slot))
      count++;
    else
      left -= m_model.getSlotHeight(slot);
  }
  constexpr double least = 80.;
  if(count > 0)
    const_cast<IntervalModel&>(m_model).setSharedSlotHeight(
        std::max(least, std::floor(left / count)));
}

void FullViewIntervalPresenter::updateSceneRowWidth()
{
  const auto& duration = m_model.duration;
  if(m_sceneRow)
    m_sceneRow->setWidth(
        duration.defaultDuration().toPixels(m_zoomRatio),
        duration.guiDuration().toPixels(m_zoomRatio));
}

void FullViewIntervalPresenter::updateSceneRow()
{
  const bool shown = m_model.scenes();
  if(shown == bool(m_sceneRow))
    return;

  if(shown)
  {
    m_sceneRow = new SceneRow{m_model, m_view};
    m_sceneRow->setZoomRatio(m_zoomRatio);
    updateSceneRowWidth();
  }
  else
  {
    m_sceneRow->setVisible(false);
    std::exchange(m_sceneRow, nullptr)->deleteLater();
  }
  placeRows();
  updateSlotPositions();
}

bool FullViewIntervalPresenter::dropOnRuler(QPointF scenePos, const QMimeData& mime)
{
  const auto pos = m_view->mapFromScene(scenePos);
  return pos.y() < slotsTop() && pos.y() >= -topMargin()
         && dropSceneMarker(m_model, TimeVal::fromPixels(pos.x(), m_zoomRatio), mime);
}

QRectF FullViewIntervalPresenter::slotRect(const Process::ProcessModel& proc) const
{
  const auto slot = const_cast<FullViewIntervalPresenter&>(*this).layerSlotOf(proc);
  if(!slot || !slot->header || !slot->footer)
    return {};
  return slot->header->mapRectToScene(slot->header->boundingRect())
         | slot->footer->mapRectToScene(slot->footer->boundingRect());
}

void FullViewIntervalPresenter::updateEmptyPlace()
{
  const bool shown = m_slots.empty() && !m_solo;
  if(shown && !m_emptyPlace)
    if(auto v = ::getView(*m_view))
    {
      m_emptyPlace = new EmptyPlace{
          *v,
          [this](const QMimeData& mime) {
        return m_context.app.interfaces<Scenario::IntervalDropHandlerList>().canDrop(
            m_context, m_model, mime);
          },
          [this](QPointF) { pickProcessToAdd(); }, m_view};
      m_emptyPlace->onPlaceChanged = [this](Process::Place place) {
        m_view->setContentDropTarget(place == Process::Place::Lands);
      };
    }
  if(m_emptyPlace)
  {
    m_emptyPlace->setVisible(shown);
    auto r = shownPart();
    r.setTop(std::max(r.top(), slotsTop()) + 4.);
    m_emptyPlace->setRect(r.isValid() ? r : QRectF{});
  }

  const bool more = !m_slots.empty() && !m_solo;
  if(more && !m_addLayer)
    m_addLayer = new AddLayerZone{
        {.takes = [this](const QMimeData& mime) {
      return m_context.app.interfaces<Scenario::IntervalDropHandlerList>().canDrop(
          m_context, m_model, mime);
    },
         .clicked = [this] { pickProcessToAdd(); },
         .dropped = [this](QPointF pos, const QMimeData& mime) { on_drop(pos, mime); }},
        m_view};
  if(m_addLayer)
  {
    m_addLayer->setVisible(more);
    // After the last line of the last layer
    const auto r = shownPart();
    m_addLayer->setRect(
        {r.x(), 2. + rackHeight(), std::max(0., r.width()),
         IntervalHeader::headerHeight() - 2.});
  }
}

QRectF FullViewIntervalPresenter::shownPart() const
{
  auto r = m_view->mapRectFromScene(m_sceneRect);
  r.setLeft(std::max(r.left(), 0.));
  r.setRight(std::min(r.right(), m_view->boundingRect().right()));
  return r;
}

void FullViewIntervalPresenter::on_drop(QPointF pos, const QMimeData& mime)
{
  // A process shown alone: the rest of the interval is out of sight.
  if(m_solo)
    return;
  m_context.app.interfaces<Scenario::IntervalDropHandlerList>().drop(
      m_context, m_model, {}, mime,
      dateOfDrop(m_context, m_model, pos.x(), m_zoomRatio));
}

void FullViewIntervalPresenter::pickProcessToAdd()
{
  // The document may be closed before a process is picked.
  const QPointer self{this};
  pickProcess(
      m_context.app, Process::ProcessFlags::SupportsTemporal,
      [self](const Library::PickedProcess& p) {
    if(self)
      addPickedProcessAndSelect(
          self->context(), new Command::AddProcessInNewSlot, self->model(), p);
  });
}

std::vector<IntervalRow::SlotArea> FullViewIntervalPresenter::layerAreas() const
{
  const double width = m_model.duration.guiDuration().toPixels(m_zoomRatio);
  std::vector<IntervalRow::SlotArea> areas;
  areas.reserve(m_slots.size());
  for(const auto& slot : m_slots)
  {
    const auto layers = slot.getLayerSlot();
    if(!layers || layers->layers.empty() || !layers->header || !layers->footer)
      continue;
    const QPointF top{0., layers->header->y() + layers->header->boundingRect().bottom()};
    const QPointF bottom{width, layers->footer->y()};
    areas.push_back({QRectF{top, bottom}, layers->layers.front().mainPresenter()});
  }
  return areas;
}

void FullViewIntervalPresenter::updateUnplayed()
{
  std::vector<QRectF> parts;
  if(m_playedRow)
  {
    // Nothing is over the nodes: they have no time.
    auto areas = layerAreas();
    if(const auto scenario = dynamic_cast<const ScenarioInterface*>(m_model.parent());
       scenario && !m_solo)
      for(const auto& [from, to] : scenario->unplayed())
        for(const auto& area : areas)
          parts.emplace_back(
              QPointF{from.toPixelsRaw(m_zoomRatio), area.rect.top()},
              QPointF{to.toPixelsRaw(m_zoomRatio), area.rect.bottom()});
    m_playedRow->setSlots(m_solo ? decltype(areas){} : std::move(areas));
  }
  else if(const auto scenario
          = dynamic_cast<const ScenarioInterface*>(m_model.parent());
          scenario && !m_solo)
  {
    for(const auto& [from, to] : scenario->unplayed())
      parts.emplace_back(
          QPointF{from.toPixelsRaw(m_zoomRatio), slotsTop()},
          QPointF{to.toPixelsRaw(m_zoomRatio), rackHeight()});
  }
  m_unplayed->setParts(
      std::move(parts), m_model.duration.defaultDuration().toPixelsRaw(m_zoomRatio),
      !m_playedRow);
}

FullViewIntervalPresenter::~FullViewIntervalPresenter()
{
  delete m_grid;
  auto view = Scenario::view(this);
  QGraphicsScene* sc = view->scene();

  for(auto& slt : m_slots)
    slt.cleanup(sc);

  if(sc)
    sc->removeItem(view);

  delete m_timebars;
  delete view;
}

void FullViewIntervalPresenter::createSlot(int slot_i, const FullSlot& s)
{
  if(!s.nodal)
  {
    // Create the slot
    LayerSlotPresenter p;
    p.header = new SlotHeader{*this, slot_i, m_view};
    p.footer = new AmovibleSlotFooter{*this, slot_i, m_view};
    auto it = m_slots.emplace(
        m_slots.begin() + slot_i, Scenario::SlotPresenter{std::move(p)});
    Scenario::LayerSlotPresenter& slt = *it->getLayerSlot();
    if(auto p = m_model.processes.find(s.process); p != m_model.processes.end())
      setupSlot(slt, *p, slot_i);
  }
  else
  {
    NodalSlotPresenter p;
    p.header = new SlotHeader{*this, slot_i, m_view};
    auto nodal = new NodalIntervalView{
        NodalIntervalView::OnlyEffects, this->model(), this->context(), this->view()};
    nodal->setFlag(QGraphicsItem::ItemClipsChildrenToShape, true);
    p.view = nodal;
    IntervalPorts::inHeader(m_model, m_context, p.header);
    p.footer = new AmovibleSlotFooter{*this, slot_i, m_view};
    IntervalPorts::inFooter(m_model, m_context, p.footer, 30.);
    auto it = m_slots.emplace(m_slots.begin() + slot_i, std::move(p));

    setupSlot(*it->getNodalSlot(), slot_i);
  }
}

LayerSlotPresenter*
FullViewIntervalPresenter::layerSlotOf(const Process::ProcessModel& proc) noexcept
{
  for(auto& slot : m_slots)
    if(auto* s = slot.getLayerSlot(); s && !s->layers.empty()
                                      && &s->layers.front().model() == &proc)
      return s;
  return nullptr;
}

void FullViewIntervalPresenter::setupSlot(NodalSlotPresenter& slot, int slot_i)
{
  updateProcessShape(slot_i);
}

void FullViewIntervalPresenter::setupSlot(
    LayerSlotPresenter& slot, const Process::ProcessModel& proc, int slot_i)
{
  // Create a layer container
  auto& ld = slot.layers.emplace_back(&proc);
  ld.setProcessFullView(&proc == m_solo);
  ld.setContentFirst(bool(m_playedRow));

  // Create layers
  const auto factory = m_context.processList.findDefaultFactory(proc.concreteKey());

  const auto gui_width = m_model.duration.guiDuration().toPixels(m_zoomRatio);
  const auto def_width = m_model.duration.defaultDuration().toPixels(m_zoomRatio);
  const auto slot_height = slotHeight(ld);
  ld.updateLoops(
      m_context, m_zoomRatio, gui_width, def_width, slot_height, m_view, this);

  {
    slot.headerDelegate = factory->makeHeaderDelegate(proc, m_context, slot.header);
    if(&proc == m_solo)
      slot.headerDelegate->setFullView();
    slot.headerDelegate->updateText();
    slot.headerDelegate->setParentItem(slot.header);
    // slot.headerDelegate->setFlag(QGraphicsItem::GraphicsItemFlag::ItemClipsToShape);
    // slot.headerDelegate->setFlag(QGraphicsItem::GraphicsItemFlag::ItemClipsChildrenToShape);
    slot.headerDelegate->setPos(SlotHeader::handleWidth(), 0);
  }
  {
    slot.footerDelegate = factory->makeFooterDelegate(proc, m_context);
    slot.footerDelegate->setParentItem(slot.footer);
    // slot.footerDelegate->setFlag(QGraphicsItem::GraphicsItemFlag::ItemClipsToShape);
    // slot.footerDelegate->setFlag(QGraphicsItem::GraphicsItemFlag::ItemClipsChildrenToShape);
    slot.footerDelegate->setPos(30, 0);
  }

  // Connect loop things
  LayerData::disconnect(proc, *this);

  con(proc, &Process::ProcessModel::loopsChanged, this, [this, p = &proc](bool b) {
    auto slt = layerSlotOf(*p);
    if(!slt || slt->layers.empty())
      return;
    LayerData& ld = slt->layers.front();
    const auto gui_width = m_model.duration.guiDuration().toPixels(m_zoomRatio);
    const auto def_width = m_model.duration.defaultDuration().toPixels(m_zoomRatio);
    const auto slot_height = slotHeight(ld);

    if(!(ld.model().flags() & Process::ProcessFlags::HandlesLooping))
    {
      ld.updateLoops(
          m_context, m_zoomRatio, gui_width, def_width, slot_height, this->m_view, this);
    }
    else
    {
      ld.parentGeometryChanged();
    }
  });

  con(proc, &Process::ProcessModel::startOffsetChanged, this, [this, p = &proc] {
    auto slt = layerSlotOf(*p);
    if(!slt || slt->layers.empty())
      return;
    auto& ld = slt->layers.front();

    if(!(ld.model().flags() & Process::ProcessFlags::HandlesLooping))
    {
      ld.updateStartOffset(-ld.model().startOffset().toPixels(m_zoomRatio));
    }
    else
    {
      ld.parentGeometryChanged();
    }
  });
  con(proc, &Process::ProcessModel::loopDurationChanged, this, [this, p = &proc] {
    auto slt = layerSlotOf(*p);
    if(!slt || slt->layers.empty())
      return;
    LayerData& ld = slt->layers.front();
    if(!(ld.model().flags() & Process::ProcessFlags::HandlesLooping))
    {
      const auto gui_width = m_model.duration.guiDuration().toPixels(m_zoomRatio);
      const auto def_width = m_model.duration.defaultDuration().toPixels(m_zoomRatio);
      const auto slot_height = slotHeight(ld);
      ld.updateLoops(
          m_context, m_zoomRatio, gui_width, def_width, slot_height, this->m_view, this);
    }
    else
    {
      ld.parentGeometryChanged();
    }
  });

  updateProcessShape(slot_i);
}

void FullViewIntervalPresenter::requestSlotMenu(int slot, QPoint pos, QPointF sp) const
{
  auto slt = m_slots[slot].getLayerSlot();
  if(!slt)
    return;

  auto menu = new QMenu;
  auto& reg = score::GUIAppContext()
                  .applicationPlugin<Process::ApplicationPlugin>()
                  .layerContextMenuRegistrar();

  slt->layers.front().fillContextMenu(*menu, pos, sp, reg);
  menu->exec(pos);
  menu->close();
  menu->deleteLater();
}

namespace
{
void setSlotWidth(const LayerSlotPresenter& slot, double width)
{
  slot.header->setWidth(width);
  slot.footer->setWidth(width);

  if(slot.headerDelegate)
  {
    slot.headerDelegate->setSize(QSizeF{
        std::max(0., width - SlotHeader::handleWidth() - SlotHeader::menuWidth()),
        SlotHeader::headerHeight()});
    slot.headerDelegate->setX(SlotHeader::handleWidth());
  }
  if(slot.footerDelegate)
  {
    slot.footerDelegate->setSize(QSizeF{width, SlotFooter::footerHeight()});
    slot.footerDelegate->setX(30);
  }
}
}

void FullViewIntervalPresenter::updateProcessShape(
    LayerData& ld, const LayerSlotPresenter& slot)
{
  const auto h = slotHeight(ld);
  ld.setHeight(h);
  ld.updateContainerHeights(h); // TODO merge with setHeight

  auto width = m_model.duration.guiDuration().toPixels(m_zoomRatio);
  auto dwidth = m_model.duration.defaultDuration().toPixels(m_zoomRatio);
  ld.setWidth(width, dwidth);

  setSlotWidth(slot, width);

  ld.parentGeometryChanged();
}

void FullViewIntervalPresenter::updateProcessShape(LayerSlotPresenter& slot, int idx)
{
  if(!slot.layers.empty())
    updateProcessShape(slot.layers.front(), slot);
}

void FullViewIntervalPresenter::updateProcessShape(NodalSlotPresenter& slot, int idx)
{
  const auto h = this->model().getSlotHeight({idx, Slot::FullView});
  auto width = m_model.duration.guiDuration().toPixels(m_zoomRatio);
  //auto dwidth = m_model.duration.defaultDuration().toPixels(m_zoomRatio);
  slot.header->setWidth(width);
  slot.view->setRect({0, 0, width, h});
  slot.height = h;
  slot.footer->setWidth(width);
}

void FullViewIntervalPresenter::updateProcessShape(int idx)
{
  auto& slt = m_slots.at(idx);
  slt.visit([this, idx](auto& slot) { updateProcessShape(slot, idx); });
}

void FullViewIntervalPresenter::on_slotRemoved(int pos)
{
  SlotPresenter& slot = m_slots.at(pos);
  auto lay_slt = slot.getLayerSlot();
  if(lay_slt)
  {
    for(const LayerData& proc : lay_slt->layers)
    {
      proc.disconnect(proc.model(), *this);
    }
  }
  slot.cleanup(this->view()->scene());

  m_slots.erase(m_slots.begin() + pos);
}

void FullViewIntervalPresenter::updateProcessesShape()
{
  for(int i = 0; i < std::ssize(m_slots); i++)
  {
    updateProcessShape(i);
  }
}

void FullViewIntervalPresenter::updatePositions()
{
  updateVerticalPositions();

  // Horizontal shape
  on_defaultDurationChanged(m_model.duration.defaultDuration());
  on_guiDurationChanged(m_model.duration.guiDuration());

  updateProcessesShape();
  updateHeight();
}

void FullViewIntervalPresenter::updateSlotPositions()
{
  // The slots made or kept have their width: only where they are changes
  updateVerticalPositions();
  updateHeight();
}

void FullViewIntervalPresenter::updateVerticalPositions()
{
  using namespace std;
  // Vertical shape
  m_view->setHeight(rackHeight() + IntervalHeader::headerHeight());

  // Set the slots position graphically in order.
  qreal currentSlotY = 2. + slotsTop();

  for(int i = 0; i < std::ssize(m_slots); i++)
  {
    m_slots[i].visit(
        [&](LayerSlotPresenter& slot) {
      if(!slot.layers.empty())
      {
        LayerData& ld = slot.layers.front();

        assert(slot.header);
        slot.header->setPos(QPointF{0, currentSlotY});
        slot.header->setSlotIndex(i);
        currentSlotY += slot.headerHeight();

        ld.updateYPositions(currentSlotY);
        ld.update();

        currentSlotY += slotHeight(ld);
        assert(slot.footer);
        slot.footer->setPos(QPointF{0, currentSlotY});
        slot.footer->setSlotIndex(i);
        currentSlotY += slot.footerHeight();
      }
      else
      {
        currentSlotY += SlotHeader::headerHeight();
        currentSlotY += SlotFooter::footerHeight();
      }
        },
        [&](NodalSlotPresenter& slot) {
      assert(slot.header);
      slot.header->setPos(QPointF{0, currentSlotY});
      slot.header->setSlotIndex(i);
      currentSlotY += SlotHeader::headerHeight();

      slot.view->setPos(QPointF{0, currentSlotY});
      updateProcessShape(slot, i);
      currentSlotY += slot.height;

      assert(slot.footer);
      slot.footer->setPos(QPointF{0, currentSlotY});
      slot.footer->setSlotIndex(i);
      currentSlotY += SlotFooter::footerHeight();
    });
  }
}

double FullViewIntervalPresenter::rackHeight() const
{
  qreal height = slotsTop();
  for(const SlotPresenter& slt : m_slots)
  {
    if(auto slot = slt.getLayerSlot())
    {
      if(!slot->layers.empty())
        height += slotHeight(slot->layers.front());

      height += slot->headerHeight() + slot->footerHeight();
    }
    else if(auto slot = slt.getNodalSlot())
    {
      height += SlotHeader::headerHeight();
      height += slot->height;
      height += SlotFooter::footerHeight();
    }
  }
  return height;
}

void FullViewIntervalPresenter::on_rackChanged()
{
  // Remove existing
  if(!m_slots.empty())
  {
    for(int i = std::ssize(m_slots); i-- > 0;)
    {
      on_slotRemoved(i);
    }
  }

  if(m_solo)
  {
    createSoloSlot();
    updatePositions();
    return;
  }

  // Recreate
  m_slots.reserve(m_model.fullView().size());

  int i = 0;
  for(const auto& slt : m_model.fullView())
  {
    createSlot(i, slt);
    i++;
  }

  // Update view
  updatePositions();
}

void FullViewIntervalPresenter::updateScaling()
{
  on_defaultDurationChanged(model().duration.defaultDuration());
  on_guiDurationChanged(model().duration.guiDuration());
  IntervalPresenter::updateScaling();
  updateHeight();
}

void FullViewIntervalPresenter::selectedSlot(int i) const
{
  score::SelectionDispatcher disp{m_context.selectionStack};
  SCORE_ASSERT(size_t(i) < m_slots.size());
  auto slot = m_slots[i].getLayerSlot();
  if(slot)
  {
    if(!slot->layers.empty())
    {
      if(auto pres = slot->layers.front().mainPresenter())
      {
        m_context.focusDispatcher.focus(pres);
        disp.select(slot->layers.front().model());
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

void FullViewIntervalPresenter::on_defaultDurationChanged(const TimeVal& val)
{
  const auto w = val.toPixelsRaw(m_zoomRatio);
  m_view->setDefaultWidth(w);
  updateSceneRowWidth();
  m_view->updateCounterPos();
  ((FullViewIntervalView*)m_view)->updateOverlayPos();
  updateEmptyPlace();

  m_header->update();
  m_view->update();
}

void FullViewIntervalPresenter::on_zoomRatioChanged(ZoomRatio ratio)
{
  IntervalPresenter::on_zoomRatioChanged(ratio);

  updateTimeBars();

  auto gui_width = m_model.duration.guiDuration().toPixels(ratio);
  auto def_width = m_model.duration.defaultDuration().toPixels(ratio);

  m_timebars->timebar->setWidth(gui_width);
  if(m_sceneRow)
  {
    m_sceneRow->setZoomRatio(ratio);
    updateSceneRowWidth();
  }
  if(m_playedRow)
  {
    m_playedRow->setZoomRatio(ratio);
    m_playedRow->setWidth(gui_width);
  }

  for(auto& slot : m_slots)
  {
    if(auto lay_slot = slot.getLayerSlot())
    {
      if(lay_slot->headerDelegate)
        lay_slot->headerDelegate->on_zoomRatioChanged(ratio);
      for(auto& ld : lay_slot->layers)
      {
        const auto slot_height = slotHeight(ld);
        ld.on_zoomRatioChanged(
            m_context, ratio, gui_width, def_width, slot_height, m_view, this);
      }
    }
  }

  updateProcessesShape();
  updateUnplayed();
}

Process::MagneticInfo FullViewIntervalPresenter::magneticPosition(
    const QObject* o, const TimeVal t) const noexcept
{
  // TODO instead call a virtual function on the process that return the date
  // of the closest thing If it's less close than the grid... return
  TimeVal scenarioT = t;
  TimeVal closestTimeSyncT = TimeVal::fromMsecs(std::numeric_limits<int32_t>::max());
  bool snapToScenario{};
  bool foundMagnetism = false;
  // The last one that was the closest
  std::optional<TimeVal> closestSceneT;

  // Priority order:
  // 1. In the object's parent process
  if(auto given_ts = qobject_cast<const Scenario::TimeSyncModel*>(o))
  {
    if(auto scenario = qobject_cast<Scenario::ProcessModel*>(given_ts->parent()))
    {
      for(auto& ts : scenario->timeSyncs)
      {
        if(given_ts == &ts)
          continue;

        if(std::abs(ts.date().impl - t.impl) < std::abs(closestTimeSyncT.impl - t.impl))
        {
          closestTimeSyncT = ts.date();
        }
      }
      if(const auto scene = scenario->closestScene(o, t);
         scene && std::abs(scene->impl - t.impl) < std::abs(closestTimeSyncT.impl - t.impl))
        closestSceneT = closestTimeSyncT = *scene;
      double delta = std::abs((closestTimeSyncT - t).toPixels(m_zoomRatio));
      if(delta < 10)
      {
        scenarioT = closestTimeSyncT;
        snapToScenario = true;
        foundMagnetism = true;
      }
    }
  }

  auto is_parent = [](QObject* const parent, const QObject* child) {
    while((child = child->parent()))
    {
      if(child == parent)
        return true;
    }
    return false;
  };

  // t is relative to the start of the moved object's closest parent interval,
  // i.e. the one holding its scenario or automation.
  const IntervalModel* ownItv = o ? Scenario::closestParentInterval(o) : nullptr;

  // 2. In the processes of the interval shown, when the moved object's interval
  // is that one or a box of a scenario directly in it.
  if(!foundMagnetism)
  {
    std::optional<TimeVal> shift;
    if(!ownItv || ownItv == &this->model())
      shift = TimeVal::zero();
    else if(auto scenar = qobject_cast<Scenario::ProcessModel*>(ownItv->parent());
            scenar && scenar->parent() == &this->model())
      shift = ownItv->date();

    // Where the scenes of an interval start, `shift` before t
    const auto towardsScenes = [&](const IntervalModel& itv, const TimeVal& shift) {
      if(SceneRow::placesMarkerIn(itv))
        return;
      for(const auto& marker : itv.sceneMarkers())
        if(const auto date = marker.date - shift;
           std::abs(date.impl - t.impl) < std::abs(closestTimeSyncT.impl - t.impl))
          closestSceneT = closestTimeSyncT = date;
    };
    if(ownItv && ownItv != &this->model())
      towardsScenes(*ownItv, TimeVal::zero());

    // A marker of a box goes to all that is around the box in its scenario
    if(auto around = ownItv ? qobject_cast<Scenario::ProcessModel*>(ownItv->parent())
                            : nullptr;
       around && o == ownItv && SceneRow::placesMarkerIn(*ownItv))
    {
      const auto towards = [&](const TimeVal& date) {
        if(std::abs(date.impl - t.impl) < std::abs(closestTimeSyncT.impl - t.impl))
          closestTimeSyncT = date;
      };
      for(const auto& ts : around->timeSyncs)
        towards(ts.date() - ownItv->date());
      for(const auto& itv : around->intervals)
      {
        if(&itv == ownItv)
          continue;
        const TimeVal from = ownItv->date() - itv.date();
        towardsScenes(itv, from);
        for(const auto& proc : itv.processes)
          if(const auto pos = proc.magneticPosition(o, t + from))
            towards(pos->time - from);
      }
    }

    // The scenes of the boxes of the scenario it is in, or that it is a part of
    if(auto scenario = m_solo ? nullptr : Scenario::closestParentScenario(o);
       scenario && !(ownItv && o == ownItv))
    {
      const auto origin
          = ownItv && ownItv->parent() == scenario ? ownItv->date() : TimeVal::zero();
      if(const auto scene = scenario->closestScene(o, t + origin))
        if(const auto date = *scene - origin;
           std::abs(date.impl - t.impl) < std::abs(closestTimeSyncT.impl - t.impl))
          closestSceneT = closestTimeSyncT = date;
    }

    if(shift)
    {
      towardsScenes(this->model(), *shift);
      for(auto& proc : this->model().processes)
      {
        if(&proc == o || is_parent(&proc, o))
          continue;
        // With a process shown alone the others are not there to snap to.
        if(m_solo && &proc != m_solo)
          continue;
        if(auto pos = proc.magneticPosition(o, t + *shift))
        {
          const auto scenario = qobject_cast<const Scenario::ProcessModel*>(&proc);
          const bool scene
              = scenario && scenario->closestScene(o, t + *shift) == pos->time;
          pos->time -= *shift;
          if(std::abs(pos->time.impl - t.impl)
             < std::abs(closestTimeSyncT.impl - t.impl))
          {
            closestTimeSyncT = pos->time;
            if(scene)
              closestSceneT = closestTimeSyncT;
          }
        }
      }
    }

    double delta = std::abs((closestTimeSyncT - t).toPixels(m_zoomRatio));
    if(delta < 10)
    {
      scenarioT = closestTimeSyncT;
      snapToScenario = true;
      foundMagnetism = true;
    }
  }

  // 3. In the child processes around the closest scenario to the moved object

  if(!foundMagnetism)
  {
    auto parentScenar = Scenario::closestParentScenario(o);
    if(parentScenar)
    {
      // Origin of t in the scenario's time base.
      const TimeVal origin = (ownItv && ownItv->parent() == parentScenar)
                                 ? ownItv->date()
                                 : TimeVal::zero();
      for(auto& itv : parentScenar->intervals)
      {
        // t + shift counts from the start of itv.
        const TimeVal shift = origin - itv.date();
        for(auto& proc : itv.processes)
        {
          if(&proc == o || is_parent(&proc, o))
            continue;
          if(auto pos = proc.magneticPosition(o, t + shift))
          {
            pos->time -= shift;

            if(std::abs(pos->time.impl - t.impl)
               < std::abs(closestTimeSyncT.impl - t.impl))
              closestTimeSyncT = pos->time;
          }
        }
      }
    }

    double delta = std::abs((closestTimeSyncT - t).toPixels(m_zoomRatio));
    if(delta < 10)
    {
      scenarioT = closestTimeSyncT;
      snapToScenario = true;
      foundMagnetism = true;
    }
  }

  // 4. That's all, don't search deeper

  if(!m_settings.getMagneticMeasures() || !m_settings.getMeasureBars())
    return {scenarioT, snapToScenario};

  // t is the time in the context of obj
  // we have to find its closest parent interval with a time signature
  // definition and compute its time delta
  const IntervalModel* cur_model = nullptr;
  do
  {
    cur_model = qobject_cast<const IntervalModel*>(o);
    if(cur_model)
      break;
    else
      o = o->parent();
  } while(!cur_model && o);
  // The grid is in the time base of the interval holding the signatures; t is
  // relative to the object's own interval, which may be nested in the shown one.
  const auto shown = closestParentWithMusicalMetrics(&m_model);
  auto own = cur_model ? closestParentWithMusicalMetrics(cur_model) : shown;
  if(own.parent != shown.parent)
    own = shown;
  auto [model, lastFound, timeDelta] = own;

  if(!o || !model)
    return {scenarioT, snapToScenario};

  // Find leftmost signature
  const TimeVal event_time_in_parent_ref = t + timeDelta;
  const auto& sig = model->timeSignatureMap();
  if(sig.empty())
    return {scenarioT, snapToScenario};

  // Snap to grid
  if(m_timebars->magneticTimings.empty())
    return {scenarioT, snapToScenario};

  const TimeVal& closestBar
      = closest_element(m_timebars->magneticTimings, event_time_in_parent_ref);

  if(!snapToScenario)
  {
    return {closestBar - timeDelta, snapToScenario};
  }
  // A scene beside a bar, with no room to choose between them
  else if(
      closestSceneT == scenarioT
      && std::abs((closestBar - timeDelta - scenarioT).toPixels(m_zoomRatio)) < 4.)
  {
    return {scenarioT, snapToScenario};
  }
  else if(
      std::abs((closestBar - timeDelta).impl - t.impl)
      < std::abs(scenarioT.impl - t.impl))
  {
    return {closestBar - timeDelta, false};
  }
  else
  {
    return {scenarioT, snapToScenario};
  }
}

void FullViewIntervalPresenter::showMagnetism(
    const QObject* o, const Process::MagneticInfo& at)
{
  const auto date = [&]() -> std::optional<TimeVal> {
    if(!at.snapLine)
      return {};
    auto t = at.time;
    auto itv = Scenario::closestParentInterval(o);
    while(itv && itv != &m_model)
    {
      const auto scenario = qobject_cast<const Scenario::ProcessModel*>(itv->parent());
      if(!scenario)
        return {};
      t = t + itv->date();
      itv = Scenario::closestParentInterval(scenario);
    }
    return itv ? std::optional{t} : std::nullopt;
  }();
  // What asks without the mouse holding it is a menu, a drop or a pointer that passes
  const auto held = view()->scene() && view()->scene()->mouseGrabberItem();
  if(date && held)
  {
    if(!m_snapLine)
      m_snapLine = new SnapLine{*view()};
    m_snapLine->show(date->toPixels(m_zoomRatio));
  }
  else if(m_snapLine)
  {
    m_snapLine->hide();
  }
}

double FullViewIntervalPresenter::on_playPercentageChanged(double t)
{
  if(auto p = soloPlayPercentage())
    t = *p;
  return IntervalPresenter::on_playPercentageChanged(t);
}

std::optional<double> FullViewIntervalPresenter::soloPlayPercentage() const noexcept
{
  if(!m_solo)
    return std::nullopt;
  auto host = Process::asHost(m_solo->parent());
  if(!host)
    return std::nullopt;
  // A hosted process plays in its own time: where it is, not its host.
  const auto date = host->childDate(*m_solo);
  if(!date)
    return 0.;
  const auto& dur = m_model.duration;
  const auto whole = dur.isMaxInfinite() ? dur.defaultDuration() : dur.maxDuration();
  return whole > TimeVal::zero() ? *date / whole : 0.;
}

MusicalGrid& FullViewIntervalPresenter::grid() const noexcept
{
  return *m_grid;
}

void FullViewIntervalPresenter::on_visibleRectChanged(QRectF r)
{
  if(r != m_sceneRect)
  {
    m_sceneRect = r;
    updateTimeBars();
    updateEmptyPlace();
    placePlayedRow();

    updateAllSlots();
  }
}

void FullViewIntervalPresenter::setSnapLine(TimeVal t, bool enabled) { }

void FullViewIntervalPresenter::updateTimeBars()
{
  if(m_zoomRatio <= 0.)
    return;

  auto [model, lastFound, timeDelta] = closestParentWithMusicalMetrics(&m_model);

  if(model != m_metricsModel)
  {
    QObject::disconnect(m_metricsConnection);
    m_metricsModel = model;
    if(model && model != &m_model)
      m_metricsConnection = connect(
          model, &IntervalModel::timeSignaturesChanged, this,
          [this] { updateTimeBars(); }, Qt::QueuedConnection);
  }

  this->m_timebars->timebar->setModel(model, timeDelta);
  this->m_timebars->timebar->setZoomRatio(m_zoomRatio);

  // The lines follow whether there are bars to draw right now: an interval
  // given a time signature while shown must get them.
  const bool showBars = model && this->m_settings.getMeasureBars();
  this->m_timebars->lightBars->setVisible(showBars);
  this->m_timebars->lighterBars->setVisible(showBars);
  this->m_timebars->timebar->setEnabled(true);
  this->m_timebars->timebar->setVisible(true);
  if(!showBars)
    return;

  auto scene_x0 = m_view->mapToScene(QPointF{}).x();

  QRectF sceneRect = m_sceneRect;
  const double bars_y = -(topMargin() - 3.);
  sceneRect.adjust(-100, bars_y, 100, bars_y);

  // x0_time: time of the currently visible leftmost pixel
  TimeVal x0_time
      = TimeVal::fromPixels(sceneRect.x() - scene_x0, m_zoomRatio) + timeDelta;

  m_grid->setMeasures(model->timeSignatureMap());
  m_grid->compute(timeDelta, m_zoomRatio, sceneRect, x0_time);
}

void FullViewIntervalPresenter::on_modeChanged(IntervalModel::ViewMode m)
{
  // on_rackChanged();
  // updateTimeBars();
}

void FullViewIntervalPresenter::on_guiDurationChanged(const TimeVal& val)
{
  const auto gui_width = val.toPixels(m_zoomRatio);
  const auto def_width = m_model.duration.defaultDuration().toPixels(m_zoomRatio);
  m_header->setWidth(gui_width);
  m_timebars->timebar->setWidth(gui_width);
  updateSceneRowWidth();
  if(m_playedRow)
    m_playedRow->setWidth(gui_width);

  static_cast<FullViewIntervalView*>(m_view)->setGuiWidth(gui_width);

  for(SlotPresenter& slot : m_slots)
  {
    slot.visit([&](auto& slot) { on_guiDurationChanged(slot, gui_width, def_width); });
  }
  updateEmptyPlace();
}

void FullViewIntervalPresenter::on_guiDurationChanged(
    LayerSlotPresenter& slot, double gui_width, double def_width)
{
  if(!slot.layers.empty())
  {
    auto& ld = slot.layers.front();
    const auto slot_height = slotHeight(ld);

    ld.updateLoops(
        m_context, m_zoomRatio, gui_width, def_width, slot_height, m_view, this);
  }
  setSlotWidth(slot, gui_width);
}

void FullViewIntervalPresenter::on_guiDurationChanged(
    NodalSlotPresenter& slot, double gui_width, double def_width)
{
  slot.header->setWidth(gui_width);
  slot.footer->setWidth(gui_width);
}

double FullViewIntervalPresenter::rackBottom() const
{
  return m_view->height() - IntervalHeader::headerHeight();
}

void FullViewIntervalPresenter::updateHeight()
{
  m_view->setHeight(rackHeight() + IntervalHeader::headerHeight());
  updateUnplayed();
  updateEmptyPlace();

  updateChildren();
  heightChanged();
}

double FullViewIntervalPresenter::slotHeight(const LayerData& ld) const noexcept
{
  if(!m_solo)
    return m_playedRow ? m_model.shownSlotHeight(ld.model()) : ld.model().getSlotHeight();
  // What a scenario has is placed in proportion to its height
  if(qobject_cast<const Scenario::ProcessModel*>(m_solo.data()))
    return std::max({m_soloHeight, m_solo->getSlotHeight(),
                     m_model.getSlotHeightForProcess(m_solo->id())});
  return m_soloHeight;
}

void FullViewIntervalPresenter::createSoloSlot()
{
  LayerSlotPresenter p;
  p.header = new SlotHeader{*this, 0, m_view};
  p.header->setDraggable(false);
  // Its height is the view's: nothing to resize.
  p.footer = new FixedSlotFooter{*this, 0, m_view};
  auto& slt = *m_slots.emplace_back(Scenario::SlotPresenter{std::move(p)}).getLayerSlot();
  setupSlot(slt, *m_solo, 0);
  slt.footerDelegate->unsetCursor();
}

void FullViewIntervalPresenter::setSolo(const Process::ProcessModel* proc)
{
  if(proc == m_solo)
    return;
  m_solo = proc;
  on_rackChanged();
}

void FullViewIntervalPresenter::setSoloHeight(double h)
{
  h = std::max(h, 40.);
  if(qFuzzyCompare(h, m_soloHeight))
    return;
  m_soloHeight = h;
  if(m_solo)
    updatePositions();
}
}
