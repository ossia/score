#pragma once
#include <Process/Dataflow/PortContextMenu.hpp>
#include <Process/Scene/SceneFollow.hpp>

#include <QAbstractTableModel>
#include <QDialog>
#include <QPointer>

#include <score_plugin_scenario_export.h>

namespace Process
{
class Inlet;
}
namespace score
{
struct DocumentContext;
}
class QTableView;
namespace Scenario
{
class IntervalModel;

//! One line per scene with the value an inlet takes in it, and a last one for
//! the scenes that have none.
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT SceneFollowModel final
    : public QAbstractTableModel
{
public:
  SceneFollowModel(
      const Process::Inlet& inlet, Process::SceneSettings scenes,
      Process::SceneFollow follow, QObject* parent);

  const Process::SceneFollow& follow() const noexcept { return m_follow; }
  void setFollow(Process::SceneFollow follow);
  void clear(int row);

  //! Of the values, when the inlet does not say: they are converted.
  ossia::val_type type() const noexcept { return m_default.get_type(); }
  void setType(ossia::val_type t);

  int rowCount(const QModelIndex& parent = {}) const override;
  int columnCount(const QModelIndex& parent = {}) const override;
  QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
  QVariant headerData(int section, Qt::Orientation o, int role) const override;
  bool setData(const QModelIndex& index, const QVariant& value, int role) override;
  Qt::ItemFlags flags(const QModelIndex& index) const override;

private:
  const ossia::value* value(int row) const;

  Process::SceneSettings m_scenes;
  Process::SceneFollow m_follow;
  //! What the control lets choose
  std::vector<std::pair<QString, ossia::value>> m_named;
  ossia::value m_default;
  bool m_color{};
};

class SCORE_PLUGIN_SCENARIO_TEST_EXPORT SceneFollowDialog final : public QDialog
{
public:
  //! `interval`: the one that has the scenes
  SceneFollowDialog(
      const Process::Inlet& inlet, const IntervalModel& interval,
      const score::DocumentContext& ctx, QWidget* parent);
  ~SceneFollowDialog();

  void accept() override;

private:
  QPointer<const Process::Inlet> m_inlet;
  QPointer<const IntervalModel> m_interval;
  const score::DocumentContext& m_ctx;
  SceneFollowModel* m_model{};
  QTableView* m_table{};
};

//! "Follow scene" in the menu of an inlet
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT SceneFollowMenu final : public Process::PortContextMenuFactory
{
  SCORE_CONCRETE("d0c5d0d6-3e39-4f7e-9d0a-5c1c5a6b7a52")
public:
  void setupMenu(
      QMenu& menu, const Process::Port& port, const Process::Context& ctx) override;
  void setupInspectorMenu(
      QMenu& menu, const Process::Port& port, const score::DocumentContext& ctx) override;
  bool openFollowedValues(
      const Process::Port& port, const score::DocumentContext& ctx) override;
  bool canFollow(const Process::Port& port) const override;
  void onCanFollowChanged(
      const Process::Port& port, const QObject& receiver,
      std::function<void()> f) override;
};
}
