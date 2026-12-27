#pragma once
#include <State/Address.hpp>

#include <Process/State/MessageNode.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <ossia/detail/hash_map.hpp>

#include <QTreeView>

#include <score_plugin_scenario_export.h>

#include <optional>
#include <vector>

class QAction;
class QContextMenuEvent;
class QHeaderView;
class QWidget;
namespace Scenario
{
class MessageRows;
class StateModel;
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT MessageTreeView final : public QTreeView
{
public:
  MessageTreeView(const StateModel& model, QWidget* parent);

  MessageItemModel& model() const;

  void removeNodes();

private:
  // void mouseDoubleClickEvent(QMouseEvent* ev) override;
  void contextMenuEvent(QContextMenuEvent*) override;

  QAction* m_removeNodesAction{};
  const StateModel& m_model;

  CommandDispatcher<> m_dispatcher;
};

//! The first column is as wide as what it has, as long as the value stays in sight,
//! until its width is chosen with the mouse.
void setupMessageColumns(QAbstractItemView& view, QHeaderView& header);
}
