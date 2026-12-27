#pragma once

#include <Process/ExpandMode.hpp>

#include <score/actions/Action.hpp>
#include <score/actions/Menu.hpp>
#include <score/selection/Selection.hpp>

namespace score
{
struct GUIElements;
class Document;
}
class QAction;
class QActionGroup;
class QMenu;
class QToolBar;
namespace Scenario
{
class ScenarioApplicationPlugin;
class ScenarioPresenter;
class ToolMenuActions final : public QObject
{
public:
  ToolMenuActions(ScenarioApplicationPlugin* parent);

  void makeGUIElements(score::GUIElements& ref);

  //! Enables the keep action while the document has played values
  void setDocument(score::Document* doc);

private:
  void keyReleased(int key);

  //! Lock (Shift) and scale (Ctrl) are what the modifiers held say
  void followModifiers(Qt::KeyboardModifiers mods);
  bool eventFilter(QObject* watched, QEvent* event) override;

  void setExpandMode(ExpandMode mode);

  ScenarioApplicationPlugin* m_parent{};

  QActionGroup* m_scenarioToolActionGroup{};

  QAction* m_selecttool{};
  QAction* m_createtool{};
  QAction* m_playtool{};
  QAction* m_splittool{};

  QAction* m_scaleAction{};
  QAction* m_lockAction{};
  QAction* m_recordAction{};
  QAction* m_keepAction{};
  QMetaObject::Connection m_playedConnection;
};
}
