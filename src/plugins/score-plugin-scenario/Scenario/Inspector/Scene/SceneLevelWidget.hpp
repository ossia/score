#pragma once
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <QPointer>
#include <QWidget>

#include <score_plugin_scenario_export.h>

#include <vector>

class QComboBox;
class QMenu;
class QVBoxLayout;
namespace score
{
struct DocumentContext;
}
namespace Scenario
{
//! One undo step for those that change
SCORE_PLUGIN_SCENARIO_EXPORT
void setSceneLevel(
    const std::vector<QPointer<const IntervalModel>>& intervals, SceneLevel level,
    const score::DocumentContext& ctx);

//! Parent, Own, None: in the order of SceneLevel
SCORE_PLUGIN_SCENARIO_EXPORT
void fillSceneLevels(QComboBox& box);

//! The same choice, for these intervals
SCORE_PLUGIN_SCENARIO_EXPORT
void addSceneLevels(
    QMenu& menu, std::vector<QPointer<const IntervalModel>> intervals,
    const score::DocumentContext& ctx);

//! Which scenes an interval plays, then its own, or those of its parent without what
//! changes them.
class SCORE_PLUGIN_SCENARIO_EXPORT SceneLevelWidget final : public QWidget
{
public:
  SceneLevelWidget(
      const IntervalModel& interval, const score::DocumentContext& ctx, QWidget* parent);
  ~SceneLevelWidget();

private:
  void refresh();
  QWidget* makeShown(const IntervalModel* source);

  const IntervalModel& m_interval;
  const score::DocumentContext& m_ctx;
  QComboBox* m_level{};
  QVBoxLayout* m_layout{};
  QWidget* m_shown{};
  //! Whose scenes are shown, if they are those of a parent
  const IntervalModel* m_source{};
};
}
