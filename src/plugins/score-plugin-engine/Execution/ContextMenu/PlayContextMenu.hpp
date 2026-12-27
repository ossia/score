#pragma once
#include <score/actions/Action.hpp>
#include <score/actions/Menu.hpp>
#include <score/selection/Selection.hpp>

#include <QPointer>

class QAction;
class QMenu;
namespace Process
{
class LayerContextMenuManager;
}

namespace Scenario
{
class ScenarioApplicationPlugin;
class IntervalModel;
class ScenarioPresenter;
}
namespace Messages
{
class ProcessModel;
}
namespace Engine
{
class ApplicationPlugin;
}

namespace Execution
{
class PlayContextMenu final : public QObject
{
public:
  PlayContextMenu(
      Engine::ApplicationPlugin& plug, const score::GUIApplicationContext& ctx);
  void setupContextMenu(Process::LayerContextMenuManager& ctxm);

  void setEnabled(bool);

private:
  const score::GUIApplicationContext& m_ctx;

  QAction* m_playStates{};
  QAction* m_playMessages{};
  QAction* m_playEvents{};
  QAction* m_playIntervals{};

  //! What the menu was opened on
  QPointer<const Messages::ProcessModel> m_playedMessages;
};
}
