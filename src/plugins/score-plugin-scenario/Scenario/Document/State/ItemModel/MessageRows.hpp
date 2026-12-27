#pragma once
#include <Process/State/MessageNode.hpp>

#include <QAbstractProxyModel>

#include <score_plugin_scenario_export.h>

#include <vector>

namespace Scenario
{
class MessageItemModel;

/**
 * @brief The rows that a view of the messages of a state has.
 *
 * The rows are nodes of the MessageItemModel, whose addresses are their identity:
 * nothing is copied. The first column has the names that a row stands for, up to its
 * node: "spot.0/intensity".
 */
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT MessageRows : public QAbstractProxyModel
{
public:
  using Node = Process::MessageNode;

  MessageRows(MessageItemModel& messages, QObject* parent);
  ~MessageRows() override;

  static const Node* nodeOf(const QModelIndex& index) noexcept
  {
    return static_cast<const Node*>(index.internalPointer());
  }
  //! Where a node is shown
  [[nodiscard]] virtual QModelIndex indexOf(const Node& node, int column = 0) const = 0;

  int columnCount(const QModelIndex& parent) const override;
  QModelIndex sibling(int row, int column, const QModelIndex& index) const override;
  QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
  QVariant data(const QModelIndex& index, int role) const override;
  bool setData(const QModelIndex& index, const QVariant& value, int role) override;
  Qt::ItemFlags flags(const QModelIndex& index) const override;
  QModelIndex mapToSource(const QModelIndex& index) const override;
  QModelIndex mapFromSource(const QModelIndex& index) const override;

protected:
  [[nodiscard]] MessageItemModel& messages() const noexcept;
  [[nodiscard]] QModelIndex sourceOf(const QModelIndex& index) const;
  //! As they are read, up to the node
  [[nodiscard]] virtual QString text(const Node& node) const = 0;
  //! How many names can be edited in a row
  [[nodiscard]] virtual int names(const Node& node) const = 0;
  //! The nodes are other ones
  virtual void renew() { }
  struct Changed
  {
    const Node& first;
    int from{};
    const Node& last;
    int to{};
    int column{};
    int lastColumn{};
  };
  //! Of children of one node, both included
  virtual void nodesChanged(const Changed& changed) = 0;
};

/**
 * @brief The messages as a tree: a node which has neither a value nor several children
 * is in the row of its child.
 *
 * So the rows under a node are as many as its children: each is the first node, down
 * from this child, that is not in the row of another one.
 */
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT MessageTreeRows final : public MessageRows
{
public:
  using MessageRows::MessageRows;

  QModelIndex indexOf(const Node& node, int column) const override;
  QModelIndex index(int row, int column, const QModelIndex& parent) const override;
  QModelIndex parent(const QModelIndex& child) const override;
  int rowCount(const QModelIndex& parent) const override;

private:
  QString text(const Node& node) const override;
  int names(const Node& node) const override;
  void nodesChanged(const Changed& changed) override;
};

//! The messages by themselves, with their whole addresses
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT MessageListRows final : public MessageRows
{
public:
  MessageListRows(MessageItemModel& messages, QObject* parent);

  QModelIndex indexOf(const Node& node, int column) const override;
  QModelIndex index(int row, int column, const QModelIndex& parent) const override;
  QModelIndex parent(const QModelIndex& child) const override;
  int rowCount(const QModelIndex& parent) const override;

private:
  QString text(const Node& node) const override;
  int names(const Node& node) const override;
  void renew() override;
  void nodesChanged(const Changed& changed) override;

  std::vector<const Node*> m_messages;
};
}
