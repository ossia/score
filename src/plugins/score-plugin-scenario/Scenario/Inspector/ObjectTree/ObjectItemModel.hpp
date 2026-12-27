#pragma once
#include <score/document/DocumentContext.hpp>
#include <score_plugin_scenario_export.h>
#include <score/plugins/panel/PanelDelegate.hpp>
#include <score/plugins/panel/PanelDelegateFactory.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/widgets/MarginLess.hpp>
#include <score/widgets/SearchLineEdit.hpp>
#include <Scenario/Inspector/ObjectTree/SearchWidget.hpp>

#include <ossia/detail/hash_map.hpp>

#include <QAbstractItemModel>
#include <QContextMenuEvent>
#include <QLabel>
#include <QTreeView>
#include <QVBoxLayout>

#include <nano_observer.hpp>

#include <verdigris>
class QToolButton;
class QGraphicsSceneMouseEvent;
namespace Process
{
class ProcessModel;
}
namespace Scenario
{
// TimeSync / event / state / state processes
// or
// Interval / processes
class SCORE_PLUGIN_SCENARIO_EXPORT ObjectItemModel final
    : public QAbstractItemModel
    , public Nano::Observer
{
  W_OBJECT(ObjectItemModel)
public:
  ObjectItemModel(const score::DocumentContext& ctx, QObject* parent);
  void setSelected(QList<const IdentifiedObjectAbstract*> sel);

  QModelIndex index(int row, int column, const QModelIndex& parent) const override;
  QModelIndex parent(const QModelIndex& child) const override;
  QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

  int rowCount(const QModelIndex& parent) const override;
  int columnCount(const QModelIndex& parent) const override;

  QVariant data(const QModelIndex& index, int role) const override;
  Qt::ItemFlags flags(const QModelIndex& index) const override;

  bool setData(const QModelIndex& index, const QVariant& value, int role) override;

  QMimeData* mimeData(const QModelIndexList& indexes) const override;
  bool canDropMimeData(
      const QMimeData* data, Qt::DropAction action, int row, int column,
      const QModelIndex& parent) const override;
  bool dropMimeData(
      const QMimeData* data, Qt::DropAction action, int row, int column,
      const QModelIndex& parent) override;
  Qt::DropActions supportedDropActions() const override;
  Qt::DropActions supportedDragActions() const override;

public:
  void changed() W_SIGNAL(changed);

private:
  //! Keeps the object as a row, and its name up to date
  template <typename T>
  void follow(const T& object);
  void nameChanged(const QObject* object);
  QModelIndex indexOf(const QObject* object) const;
  template <typename Processes>
  void followProcesses(const Processes& processes);
  //! What is under another root, as a merged event: only shown there meanwhile
  ossia::hash_set<const QObject*> nestedRoots() const;
  void setupConnections();
  void setupRows();
  void addRow(const QObject& object, int parent);
  void cleanConnections();
  void watchProcess(const Process::ProcessModel& proc);

  bool isAlive(QObject* obj) const;

  template <typename... Args>
  void recompute(Args&&...)
  {
    beginResetModel();
    cleanConnections();

    setupConnections();
    setupRows();
    endResetModel();

    changed();
  }

  //! What the views are told until the next reset. In the middle of a command an
  //! object can be in two others, or in none: here it is always once.
  struct Row
  {
    const QObject* object{};
    int parent{-1};
    int row{};
    std::vector<int> children;
  };
  const Row* rowOf(const QModelIndex& index) const;

  std::vector<Row> m_rows;
  ossia::hash_map<const QObject*, int> m_rowOf;
  QList<const QObject*> m_root;
  QMetaObject::Connection m_con;
  mutable QMap<const QObject*, QPointer<const QObject>> m_aliveMap;

  const score::DocumentContext& m_ctx;
  std::vector<QMetaObject::Connection> m_itemCon;
};

class ObjectWidget final : public QTreeView
{
public:
  ObjectWidget(const score::DocumentContext& ctx, QWidget* par);
  ObjectItemModel model;

  bool updatingSelection{false};

  void unfoldAll();
  //! Selects the rows of what is selected in the document
  void showSelection();

private:
  void restoreState();
  void selectionChanged(
      const QItemSelection& selected, const QItemSelection& deselected) override;

  void contextMenuEvent(QContextMenuEvent* ev) override;
  const score::DocumentContext& m_ctx;
  // Only compared with the rows, never followed
  ossia::hash_set<const void*> m_folded;
  const void* m_current{};
};

class SizePolicyWidget final : public QWidget
{
public:
  using QWidget::QWidget;

  QSize sizeHint() const override { return m_sizePolicy; }
  void setSizeHint(QSize s) { m_sizePolicy = s; }

private:
  QSize m_sizePolicy;
};

class NeighbourSelector
{
public:
  NeighbourSelector(score::SelectionStack& s, ObjectWidget* objects);
  // does the current selection have a neighbor in that direction ?
  bool hasRight() const;
  bool hasLeft() const;
  bool hasUp() const;
  bool hasDown() const;

  // Select neighbor
  void selectRight();
  void selectLeft();
  void selectUp();
  void selectDown();

private:
  score::SelectionStack& m_stack;
  ObjectWidget* m_objects{};
  score::SelectionDispatcher m_selectionDispatcher;
};

class SelectionStackWidget final : public QWidget
{
public:
  SelectionStackWidget(score::SelectionStack& s, QWidget* parent, ObjectWidget* objects);

private:
  QToolButton* m_prev{};
  QToolButton* m_next{};
  QLabel* m_label{};
  QToolButton* m_left{};
  QToolButton* m_right{};
  QToolButton* m_up{};
  QToolButton* m_down{};
  score::SelectionStack& m_stack;
  NeighbourSelector m_selector;
};

class ObjectPanelDelegate final : public score::PanelDelegate
{
public:
  ObjectPanelDelegate(const score::GUIApplicationContext& ctx);

private:
  QWidget* widget() override;
  const score::PanelStatus& defaultPanelStatus() const override;

  void on_modelChanged(score::MaybeDocument oldm, score::MaybeDocument newm) override;
  void setNewSelection(const Selection& sel) override;

  SizePolicyWidget* m_widget{};
  QVBoxLayout* m_lay{};
  SelectionStackWidget* m_stack{};
  ObjectWidget* m_objects{};
  SearchWidget* m_searchWidget{};
};

class ObjectPanelDelegateFactory final : public score::PanelDelegateFactory
{
  SCORE_CONCRETE("aea973e2-84aa-4b8a-b0f0-b6ce39b6f15a")

  std::unique_ptr<score::PanelDelegate>
  make(const score::GUIApplicationContext& ctx) override
  {
    return std::make_unique<ObjectPanelDelegate>(ctx);
  }
};
}
