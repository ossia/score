#pragma once
#include <Inspector/InspectorSectionWidget.hpp>
#include <Inspector/InspectorWidgetBase.hpp>

#include <score/plugins/UuidKey.hpp>
#include <score/selection/SelectionDispatcher.hpp>

#include <QPointer>

#include <list>

class QToolButton;

namespace Scenario
{
class ParentLink;
class StateModel;
class StateInspectorWidget final : public Inspector::InspectorWidgetBase
{
public:
  explicit StateInspectorWidget(
      const StateModel& object, const score::DocumentContext& context, QWidget* parent);

private:
  void splitFromEvent();
  void splitFromNode();
  //! Shows the trigger and the condition around the state, and follows them
  void watchParents();
  void setTrigger(bool enabled);
  void setCondition(bool enabled);

  const StateModel& m_model;
  QPointer<const StateModel> m_alive{&m_model};
  const score::DocumentContext& m_context;
  CommandDispatcher<> m_commandDispatcher;
  QToolButton* m_splitEvent{};
  QToolButton* m_trigger{};
  QToolButton* m_condition{};
  ParentLink* m_event{};
  ParentLink* m_sync{};
  //! Receives the changes of the current event and sync of the state
  QObject* m_parents{};
};
}
