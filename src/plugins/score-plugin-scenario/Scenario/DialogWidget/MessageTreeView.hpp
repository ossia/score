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

//! The messages of a state, as a tree or one by one
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT MessageTreeView final : public QTreeView
{
public:
  enum class Look
  {
    Tree,
    List
  };
  MessageTreeView(const StateModel& model, QWidget* parent, Look look = Look::Tree);
  ~MessageTreeView() override;

  [[nodiscard]] const MessageRows& rows() const noexcept { return m_rows; }

  //! With all that is below them
  void removeNodes();
  //! Only the values of the selected rows
  void removeValues();

private:
  void contextMenuEvent(QContextMenuEvent*) override;
  void drawBranches(
      QPainter* painter, const QRect& rect, const QModelIndex& index) const override;
  void changeEvent(QEvent* event) override;

  [[nodiscard]] std::vector<const Process::MessageNode*> selected() const;
  void showTitles();
  void saveState();
  void restoreState();

  const StateModel& m_model;
  MessageRows& m_rows;
  QAction* m_removeNodesAction{};
  QAction* m_removeValuesAction{};

  CommandDispatcher<> m_dispatcher;

  //! By address, as the nodes are other ones after a change
  ossia::hash_set<QString> m_folded;
  std::vector<::State::AddressAccessor> m_selected;
  std::optional<::State::AddressAccessor> m_current;
  int m_scroll{};
  bool m_restoring{};
};

//! The first column is as wide as what it has, as long as the value stays in sight,
//! until its width is chosen with the mouse.
void setupMessageColumns(QAbstractItemView& view, QHeaderView& header);
}
