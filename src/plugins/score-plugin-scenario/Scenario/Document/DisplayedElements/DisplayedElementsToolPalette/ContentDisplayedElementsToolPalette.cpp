#include "ContentDisplayedElementsToolPalette.hpp"

#include <Scenario/Commands/Interval/Rack/Slot/ResizeSlotVertically.hpp>
#include <Scenario/Document/BaseScenario/BaseScenario.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioScene.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentViewConstants.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Palette/Tools/ObjectMapper.hpp>

#include <score/command/Dispatchers/SingleOngoingCommandDispatcher.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/tools/Bind.hpp>

#include <QGraphicsItem>
#include <QGraphicsScene>
#include <QGuiApplication>

namespace Scenario
{
namespace
{
class ContentDisplayedElementsToolPalette final : public GraphicsSceneToolPalette
{
public:
  ContentDisplayedElementsToolPalette(
      ScenarioDocumentPresenter& pres, const BaseScenarioContainer& content)
      : GraphicsSceneToolPalette{pres.view().scene()}
      , m_context{pres.context()}
      , m_content{content}
      , m_resize{m_context.commandStack}
  {
    con(pres, &ScenarioDocumentPresenter::pressed, this,
        &ContentDisplayedElementsToolPalette::on_pressed);
    con(pres, &ScenarioDocumentPresenter::moved, this,
        &ContentDisplayedElementsToolPalette::on_moved);
    con(pres, &ScenarioDocumentPresenter::released, this,
        &ContentDisplayedElementsToolPalette::on_released);
    con(pres, &ScenarioDocumentPresenter::escPressed, this, [this] {
      m_resize.rollback();
      m_slot.reset();
    });
  }

private:
  template <typename T>
  void select(const T& element)
  {
    Selection current;
    for(const auto& obj : m_context.selectionStack.currentSelection())
      if(obj && obj->parent() == &m_content.parentObject())
        current.append(obj);
    score::SelectionDispatcher{m_context.selectionStack}.select(filterSelections(
        &element, current,
        QGuiApplication::keyboardModifiers().testFlag(Qt::ControlModifier)));
  }

  //! The signs of the conditions and triggers are under the interval and the
  //! time bars, which cover the whole view.
  const QGraphicsItem* itemAt(QPointF point) const
  {
    const auto items = scene().items(point);
    for(const auto item : items)
      switch(item->type())
      {
        case ItemType::State:
        case ItemType::StateOverlay:
        case ItemType::Condition:
        case ItemType::Trigger:
          return item;
        default:
          break;
      }
    return items.empty() ? nullptr : items.front();
  }

  void on_pressed(QPointF point)
  {
    const auto parent = &m_content.parentObject();
    const auto item = itemAt(point);
    switch(item ? item->type() : 0)
    {
      case ItemType::StateOverlay:
        if(const auto id = ObjectMapper::itemToStateId(item->parentItem(), parent))
          select(m_content.state(*id));
        break;
      case ItemType::State:
        if(const auto id = ObjectMapper::itemToStateId(item, parent))
          select(m_content.state(*id));
        break;
      case ItemType::Condition:
        if(const auto id = ObjectMapper::itemToConditionId(item, parent))
          select(m_content.event(*id));
        break;
      case ItemType::Trigger:
        if(const auto id = ObjectMapper::itemToTriggerId(item, parent))
          select(m_content.timeSync(*id));
        break;
      case ItemType::FullViewInterval:
        if(ObjectMapper::itemToIntervalId(item, parent))
          select(m_content.interval());
        break;
      case ItemType::IntervalHeader:
        if(ObjectMapper::itemToIntervalId(item->parentItem(), parent))
          select(m_content.interval());
        break;
      case ItemType::SlotFooter:
        startResize(ObjectMapper::itemToIntervalFromFooter(item, parent), point);
        break;
      case ItemType::SlotFooterDelegate:
        startResize(
            ObjectMapper::itemToIntervalFromFooter(item->parentItem(), parent), point);
        break;
      default:
        break;
    }
  }

  void startResize(const std::optional<SlotPath>& slot, QPointF point)
  {
    m_slot = slot;
    m_from = point.y();
    if(slot)
      m_height = m_content.interval().getSlotHeight(*slot);
  }

  void on_moved(QPointF point)
  {
    if(m_slot)
      m_resize.submit(
          m_content.interval(), *m_slot, std::max(20., m_height + point.y() - m_from));
  }

  void on_released(QPointF)
  {
    if(!m_slot)
      return;
    m_resize.commit();
    m_slot.reset();
    m_content.interval().heightFinishedChanging();
  }

  const Process::Context& m_context;
  const BaseScenarioContainer& m_content;
  SingleOngoingCommandDispatcher<Command::ResizeSlotVertically> m_resize;
  std::optional<SlotPath> m_slot;
  double m_from{};
  double m_height{};
};
}

bool ContentDisplayedElementsToolPaletteFactory::matches(
    const IntervalModel& interval) const
{
  return dynamic_cast<const BaseScenarioContainer*>(interval.parent())
         && !qobject_cast<const BaseScenario*>(interval.parent());
}

std::unique_ptr<GraphicsSceneToolPalette>
ContentDisplayedElementsToolPaletteFactory::make(
    ScenarioDocumentPresenter& pres, DisplayedElementsPresenter&,
    const IntervalModel& interval, QGraphicsItem*)
{
  return std::make_unique<ContentDisplayedElementsToolPalette>(
      pres, dynamic_cast<const BaseScenarioContainer&>(*interval.parent()));
}
}
