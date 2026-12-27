#pragma once
#include <Process/Scene/Scene.hpp>

#include <QWidget>

#include <score_plugin_scenario_export.h>

namespace Inspector
{
class Layout;
}
class QMenu;
class QSpinBox;
namespace score
{
struct DocumentContext;
class LastEdit;
class QuantificationWidget;
}
namespace Scenario
{
//! When the scenes that an object plays in start: those of the closest interval
//! which has some. Hidden when none has. After setScene: when one of them starts.
class SCORE_PLUGIN_SCENARIO_EXPORT SceneSettingsWidget final : public QWidget
{
public:
  SceneSettingsWidget(
      const QObject& object, const score::DocumentContext& ctx, QWidget* parent);
  //! The rows are in this form, and this widget, which is not shown, is theirs
  SceneSettingsWidget(
      const QObject& object, const score::DocumentContext& ctx, QWidget* parent,
      Inspector::Layout& form);
  ~SceneSettingsWidget();

  //! Hidden for nothing
  void setScene(std::optional<Id<Process::Scene>> scene);

private:
  void addRows(Inspector::Layout& form);
  void showRows(bool shown);
  void refresh();

  const QObject& m_object;
  const score::DocumentContext& m_ctx;
  std::optional<Id<Process::Scene>> m_scene;
  score::QuantificationWidget* m_quantization{};
  QSpinBox* m_late{};
  score::LastEdit* m_lastLate{};
  //! Nothing for a widget of its own
  Inspector::Layout* m_form{};
  bool m_refreshing{};
  bool m_forScene{};
};

//! What a launched scene waits for: "1 bar"... Empty when there are no scenes. For
//! this one, else for those which do not have their own setting.
SCORE_PLUGIN_SCENARIO_EXPORT
QString sceneQuantizationName(
    const QObject& object, const std::optional<Id<Process::Scene>>& scene = {});

//! The same setting, as the choices of a menu. Nothing when there are no scenes.
SCORE_PLUGIN_SCENARIO_EXPORT
void fillSceneQuantizationMenu(
    QMenu& menu, const QObject& object, const score::DocumentContext& ctx,
    const std::optional<Id<Process::Scene>>& scene = {});
//! Same, as a menu in this one
SCORE_PLUGIN_SCENARIO_EXPORT
void addSceneQuantizationMenu(
    QMenu& menu, const QObject& object, const score::DocumentContext& ctx);
}
