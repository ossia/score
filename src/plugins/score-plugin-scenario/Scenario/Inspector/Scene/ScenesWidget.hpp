#pragma once
#include <Process/Scene/Scene.hpp>

#include <score/command/Dispatchers/NamedEdit.hpp>

#include <QWidget>

#include <score_plugin_scenario_export.h>

class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QMenu;
class QAbstractItemView;
class QCheckBox;
class QToolButton;
namespace score
{
struct DocumentContext;
}
namespace Scenario
{
class CommentEdit;
class ElidedLabel;
class IntervalModel;
class SceneList;
class SceneMessagesModel;
class SceneSettingsWidget;
class TriggerExpressionWidget;

//! The scenes of an interval: names, colors, order, what each one sends when it
//! starts, and what plays.
class SCORE_PLUGIN_SCENARIO_EXPORT ScenesWidget final : public QWidget
{
public:
  ScenesWidget(
      const IntervalModel& interval, const score::DocumentContext& ctx, QWidget* parent);
  //! Only what is about this one
  ScenesWidget(
      const IntervalModel& interval, const Id<Process::Scene>& only,
      const score::DocumentContext& ctx, QWidget* parent);
  ~ScenesWidget();

private:
  ScenesWidget(
      const IntervalModel& interval, std::optional<Id<Process::Scene>> only,
      const score::DocumentContext& ctx, QWidget* parent);
  template <typename Cmd, typename... Args>
  void submit(Args&&... args);

  void refresh();
  void refreshStatus();
  void showSelected();
  void setTrigger(int row, State::Expression e);
  void enableTrigger(int row, bool enabled);
  void submitComment();
  void renamed(QListWidgetItem& item);
  void remove(int row);
  void move(int row, int to);
  void duplicate(int row);
  void updateValues(int row);
  void showProcesses();
  void showMenu(int row, QPoint global);
  void addColors(QMenu& menu, int row);
  const Process::Scene* scene(int row) const;

  const IntervalModel& m_interval;
  const score::DocumentContext& m_ctx;

  const std::optional<Id<Process::Scene>> m_only;
  score::NamedEdit m_named;
  std::optional<Id<Process::Scene>> m_added;
  SceneList* m_list{};
  SceneSettingsWidget* m_launch{};
  TriggerExpressionWidget* m_trigger{};
  QAbstractItemView* m_messages{};
  SceneMessagesModel* m_model{};
  QListWidget* m_processes{};
  ElidedLabel* m_status{};
  //! The name of the scene that what is below is about
  ElidedLabel* m_selected{};
  //! The same, when it is the only one
  QLineEdit* m_name{};
  ElidedLabel* m_sent{};
  CommentEdit* m_comment{};
  //! The scene that the comment is of
  std::optional<Id<Process::Scene>> m_commented;
  QToolButton* m_remove{};
  QToolButton* m_update{};
  QToolButton* m_forget{};
  QWidget* m_details{};
  bool m_refreshing{};
};
}
