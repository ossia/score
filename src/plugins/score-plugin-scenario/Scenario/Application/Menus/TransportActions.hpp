#pragma once

#include <score/selection/Selection.hpp>

#include <score_plugin_scenario_export.h>
namespace score
{
struct GUIApplicationContext;
struct GUIElements;
}
class QAction;
class QMenu;
class QToolBar;

namespace Scenario
{
class SCORE_PLUGIN_SCENARIO_EXPORT TransportActions final : public QObject
{
public:
  TransportActions(const score::GUIApplicationContext&);
  ~TransportActions();

  void makeGUIElements(score::GUIElements& ref);

  void onPlayLocal();
  void onPlayGlobal();
  void onPause();
  void onStop();

  //! The play button of the displayed interval, not shown when that interval
  //! is the root one: both buttons would then play it. Its shortcut still
  //! plays and pauses, and the root's button shows that it does.
  void setLocalPlayShown(bool shown);

private:
  void onPlay(bool b);
  //! Pause on the buttons that pause the playback, play on the others
  void updateIcons(bool localPauses, bool globalPauses);
  //! The help of both buttons: what a click does now, with its keys
  void updateHelp(bool localPauses, bool globalPauses);
  void updateEnabled();
  const score::GUIApplicationContext& m_context;

  QAction* m_play{};
  QAction* m_playGlobal{};
  QAction* m_stop{};
  // QAction* m_goToStart{};
  // QAction* m_goToEnd{};
  QAction* m_stopAndInit{};
  // QAction* m_record{};
  QToolBar* m_bar{};
  QMenu* m_menu{};
  bool m_localPlayShown{true};
  //! Which button started the playback: kept while paused, until it stops
  enum class Scope : uint8_t
  {
    Stopped,
    Local,
    Global
  } m_scope{Scope::Stopped};
};
}
