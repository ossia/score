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
class QMenu;
class QWidget;
namespace Scenario
{
class MessageRows;
class StateModel;

//! Addresses and their values: how they are drawn, edited and removed
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT MessageView : public QTreeView
{
public:
  explicit MessageView(QWidget* parent);
  ~MessageView() override;

  //! With the addresses in the first column and the values in the second one
  void setMessages(QAbstractItemModel& model);

  //! What Del does
  virtual void removeSelected() = 0;

protected:
  virtual void fillMenu(QMenu& menu);
  void changeEvent(QEvent* event) override;

private:
  void drawRow(
      QPainter* painter, const QStyleOptionViewItem& option,
      const QModelIndex& index) const override;
  void contextMenuEvent(QContextMenuEvent*) override;
  void showTitles();

  QAction* m_remove{};
};

//! The messages of a state, as a tree or one by one
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT MessageTreeView final : public MessageView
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

  //! In the tree with all that is below them; in the list a row is only its message
  void removeSelected() override;
  //! Only the values of the selected rows
  void removeValues();

private:
  void fillMenu(QMenu& menu) override;
  void drawBranches(
      QPainter* painter, const QRect& rect, const QModelIndex& index) const override;

  [[nodiscard]] std::vector<const Process::MessageNode*> selected() const;
  void saveState();
  void restoreState();

  const StateModel& m_model;
  MessageRows& m_rows;
  QAction* m_removeValuesAction{};
  Look m_look{};

  CommandDispatcher<> m_dispatcher;

  //! By address, as the nodes are other ones after a reset
  ossia::hash_set<QString> m_folded;
  std::vector<::State::AddressAccessor> m_selected;
  std::optional<::State::AddressAccessor> m_current;
  int m_scroll{};
};

//! The first column is as wide as what it has, as long as the value stays in sight,
//! until its width is chosen with the mouse.
void setupMessageColumns(QAbstractItemView& view, QHeaderView& header);
}
