// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "TransportActions.hpp"

#include <Scenario/Application/Menus/TransportDisplay.hpp>
#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Inspector/Interval/SpeedSlider.hpp>

#include <score/actions/ActionManager.hpp>
#include <score/actions/Menu.hpp>
#include <score/actions/MenuManager.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/model/Skin.hpp>
#include <score/widgets/SetIcons.hpp>

#include <core/application/ApplicationSettings.hpp>

#include <QAction>
#include <QDebug>
#include <QKeySequence>
#include <QLabel>
#include <QMainWindow>
#include <QMenu>
#include <QSignalBlocker>
#include <QString>
#include <QToolBar>
#include <qnamespace.h>

#include <utility>
class QMenu;

namespace Scenario
{
class ScenarioPresenter;

TransportActions::TransportActions(const score::GUIApplicationContext& context)
    : m_context{context}
{
  if(!context.applicationSettings.gui)
    return;
  m_play = new QAction{tr("Play"), nullptr};
  m_play->setCheckable(true);
  m_play->setObjectName("Play");
  m_play->setShortcut(Qt::Key_Space);
  m_play->setShortcutContext(Qt::WidgetWithChildrenShortcut);
  m_play->setData(false);
  setIcons(
      m_play, QStringLiteral(":/icons/play_on.png"),
      QStringLiteral(":/icons/play_hover.png"), QStringLiteral(":/icons/play_off.png"),
      QStringLiteral(":/icons/play_disabled.png"));

  m_playWithoutTrigger = new QAction{tr("Play Without the Trigger"), nullptr};
  m_playWithoutTrigger->setObjectName("Play Without Trigger");
  m_playWithoutTrigger->setEnabled(false);
  score::setHelp(
      m_playWithoutTrigger, tr("Play Without the Trigger"),
      tr("Play Without the Trigger\nPlay the displayed interval without waiting for its "
         "start trigger. Triggers inside it and at its end still apply."));
  setIcons(
      m_playWithoutTrigger, QStringLiteral(":/icons/play_trigger_on.png"),
      QStringLiteral(":/icons/play_trigger_hover.png"),
      QStringLiteral(":/icons/play_trigger_off.png"),
      QStringLiteral(":/icons/play_trigger_disabled.png"));

  m_playGlobal = new QAction{tr("Play Root"), nullptr};
  m_playGlobal->setCheckable(true);
  m_playGlobal->setObjectName("Play Root");
  m_playGlobal->setShortcut(QKeySequence("Shift+Space"));
  m_playGlobal->setShortcutContext(Qt::WidgetWithChildrenShortcut);
  m_playGlobal->setData(false);
  updateHelp(false, false);
  setIcons(
      m_playGlobal, QStringLiteral(":/icons/play_glob_on.png"),
      QStringLiteral(":/icons/play_glob_hover.png"),
      QStringLiteral(":/icons/play_glob_off.png"),
      QStringLiteral(":/icons/play_glob_disabled.png"));

  m_stop = new QAction{tr("Stop"), nullptr};
  m_stop->setObjectName("Stop");
  m_stop->setShortcut(Qt::Key_Return);
  m_stop->setShortcutContext(Qt::WidgetWithChildrenShortcut);
  score::setHelp(m_stop, "Stop execution of the score");
  setIcons(
      m_stop, QStringLiteral(":/icons/stop_on.png"),
      QStringLiteral(":/icons/stop_hover.png"), QStringLiteral(":/icons/stop_off.png"),
      QStringLiteral(":/icons/stop_disabled.png"));
  /*
      m_goToStart = new QAction{tr("⏮ Start"), nullptr};
      m_goToStart->setObjectName("Start");
      setIcons(m_goToStart, QString(":/icons/start_on.png"),
     QString(":/icons/start_off.png"));

      m_goToEnd = new QAction{tr("⏭ End"), nullptr};
      m_goToEnd->setObjectName("End");
      setIcons(m_goToEnd, QString(":/icons/end_on.png"),
     QString(":/icons/end_off.png"));
  */
  m_stopAndInit = new QAction{tr("Reinitialize"), nullptr};
  m_stopAndInit->setObjectName("StopAndInit");
  m_stopAndInit->setShortcut(QKeySequence(QObject::tr("Ctrl+Return")));
  m_stopAndInit->setShortcutContext(Qt::WidgetWithChildrenShortcut);
  score::setHelp(m_stopAndInit, "Stop execution of the score and send the initial state");

  setIcons(
      m_stopAndInit, QStringLiteral(":/icons/reinitialize_on.png"),
      QStringLiteral(":/icons/reinitialize_hover.png"),
      QStringLiteral(":/icons/reinitialize_off.png"),
      QStringLiteral(":/icons/reinitialize_disabled.png"));
  /*
      m_record = new QAction{tr("Record"), nullptr};
      m_record->setObjectName("Record");
      setIcons(m_record, QString(":/icons/record_on.png"),
     QString(":/icons/record_off.png"));
  */
  //    m_record->setCheckable(true);

  /*
  connect(m_goToStart, &QAction::triggered, this, [&] {
      m_play->blockSignals(true);
      m_record->blockSignals(true);

      m_play->setChecked(false);
      m_record->setChecked(false);

      m_play->blockSignals(false);
      m_record->blockSignals(false);
  });
  connect(m_goToEnd, &QAction::triggered, this, [&] {
      m_play->blockSignals(true);
      m_record->blockSignals(true);

      m_play->setChecked(false);
      m_record->setChecked(false);

      m_play->blockSignals(false);
      m_record->blockSignals(false);
  });
  */
  //    connect(m_record, &QAction::toggled, this, [&] (bool b) {
  //    });

  if(context.documentTabWidget)
  {
    auto obj = context.documentTabWidget;
    obj->addAction(m_play);
    obj->addAction(m_playGlobal);
    obj->addAction(m_stop);
    obj->addAction(m_stopAndInit);
  }
}

TransportActions::~TransportActions() { }

void TransportActions::makeGUIElements(score::GUIElements& ref)
{
  auto& cond
      = m_context.actions
            .condition<score::EnableWhenDocumentIs<Scenario::ScenarioDocumentModel>>();

  // Put m_play m_stop and m_stopAndInit only for now in their own toolbar,
  // plus everything in the play menu
  {
    auto bar = m_bar = new QToolBar{tr("Transport")};
    bar->addWidget(new TransportDisplay{bar});

    bar->addAction(m_play);
    bar->addAction(m_playGlobal);
    bar->addAction(m_stop);
    bar->addAction(m_stopAndInit);

    bar->addWidget(new Scenario::SpeedWidget{false, true, bar});

    ref.toolbars.emplace_back(
        bar, StringKey<score::Toolbar>("Transport"), Qt::BottomToolBarArea, 200);
  }

  {
    auto& play = m_context.menus.get().at(score::Menus::Play());
    m_menu = play.menu();
    play.menu()->addAction(m_play);
    play.menu()->addAction(m_playGlobal);
    play.menu()->addAction(m_stop);
    play.menu()->addAction(m_stopAndInit);
  }

  ref.actions.add<Actions::Play>(m_play);

  m_play->setShortcuts(QList<QKeySequence>{Qt::Key_Space, tr("Ctrl+Space")});
  ref.actions.add<Actions::PlayWithoutTrigger>(m_playWithoutTrigger);
  ref.actions.add<Actions::PlayGlobal>(m_playGlobal);
  ref.actions.add<Actions::Stop>(m_stop);
  // ref.actions.add<Actions::GoToStart>(m_goToStart);
  // ref.actions.add<Actions::GoToEnd>(m_goToEnd);
  ref.actions.add<Actions::Reinitialize>(m_stopAndInit);
  // ref.actions.add<Actions::Record>(m_record);

  cond.add<Actions::Play>();
  cond.add<Actions::Stop>();
  // cond.add<Actions::GoToStart>();
  // cond.add<Actions::GoToEnd>();
  cond.add<Actions::Reinitialize>();
  // cond.add<Actions::Record>();
}

void TransportActions::onPlayLocal()
{
  if(!m_play)
    return;

  // Resumed with either button, the playback is still the one that was started
  if(m_scope == Scope::Stopped)
    m_scope = Scope::Local;
  onPlay(true);
  updateEnabled();
}

void TransportActions::onPlayGlobal()
{
  if(!m_play)
    return;

  if(m_scope == Scope::Stopped)
    m_scope = Scope::Global;
  onPlay(true);
  updateEnabled();
}

void TransportActions::updateEnabled()
{
  if(!m_play || !m_playGlobal)
    return;
  m_playWithoutTrigger->setEnabled(m_startHasTrigger && m_scope == Scope::Stopped);

  // The button that started the playback pauses and resumes it, wherever the
  // user navigates. The other is disabled, unless the one that started it is
  // not shown: at the root, the root's button stands for the local one, and the
  // local one, hidden, still has Space.
  switch(m_scope)
  {
    case Scope::Stopped:
      m_play->setEnabled(true);
      m_playGlobal->setEnabled(true);
      break;
    case Scope::Local:
      m_play->setEnabled(true);
      m_playGlobal->setEnabled(!m_localPlayShown);
      break;
    case Scope::Global:
      m_play->setEnabled(!m_localPlayShown);
      m_playGlobal->setEnabled(true);
      break;
  }
}

void TransportActions::setLocalPlayShown(bool shown)
{
  if(!m_play || !m_playGlobal || shown == m_localPlayShown)
    return;
  m_localPlayShown = shown;

  // Taken out of the toolbar and the menu rather than hidden: an invisible
  // action has no shortcut, and Space is this one's.
  showButtons();
  updateEnabled();
  if(m_scope != Scope::Stopped)
    onPlay(m_play->isChecked());
}

void TransportActions::setStartSync(const TimeSyncModel* sync)
{
  if(!m_playWithoutTrigger)
    return;
  disconnect(m_startSync);
  const auto update = [this](bool trigger) {
    if(std::exchange(m_startHasTrigger, trigger) != trigger)
    {
      m_playWithoutTrigger->setEnabled(trigger && m_scope == Scope::Stopped);
      showButtons();
    }
  };
  if(sync)
    m_startSync = connect(
        sync, &TimeSyncModel::activeChanged, this,
        [update, sync] { update(sync->active()); });
  update(sync && sync->active());
}

void TransportActions::showButtons()
{
  const auto show = [this](auto* in) {
    if(!in)
      return;
    in->removeAction(m_play);
    in->removeAction(m_playWithoutTrigger);
    if(m_localPlayShown)
      in->insertAction(m_playGlobal, m_play);
    if(m_startHasTrigger)
      in->insertAction(m_localPlayShown ? m_playGlobal : m_stop, m_playWithoutTrigger);
  };
  show(m_bar);
  show(m_menu);
}

void TransportActions::onPause()
{
  onPlay(false);
}

void TransportActions::onPlay(bool b)
{
  if(!m_play || !m_playGlobal)
    return;
  // Both play or both pause, whichever was clicked: the next click on either
  // has to do the opposite.
  {
    QSignalBlocker b1{m_play}, b2{m_playGlobal};
    m_play->setChecked(b);
    m_playGlobal->setChecked(b);
  }
  // Only the button that pauses shows a pause: the other, disabled, keeps
  // its play, so that the two read apart while playing
  const bool localPauses = b && (m_scope != Scope::Global || !m_localPlayShown);
  const bool globalPauses = b && (m_scope != Scope::Local || !m_localPlayShown);
  m_play->setText(localPauses ? tr("Pause") : tr("Play"));
  m_play->setData(b); // True for "pause" state (i.e. currently playing),
  // false for "play" state (i.e. currently paused)
  m_playGlobal->setText(globalPauses ? tr("Pause") : tr("Play (global)"));
  m_playGlobal->setData(b);
  updateIcons(localPauses, globalPauses);
  updateHelp(localPauses, globalPauses);
}

void TransportActions::updateHelp(bool localPauses, bool globalPauses)
{
  const QString play = score::withShortcut(
      localPauses ? tr("Pause") : tr("Play"), m_play->shortcut());
  score::setHelp(
      m_play, play,
      play
          + (localPauses ? tr("\nPause the execution.")
                         : tr("\nPlay the currently displayed interval.")));
  const QString root = score::withShortcut(
      globalPauses ? tr("Pause") : tr("Play Root"), m_playGlobal->shortcut());
  score::setHelp(
      m_playGlobal, root,
      root
          + (globalPauses
                 ? tr("\nPause the execution.")
                 : tr("\nPlay the top-level score from its start marker, or the "
                      "beginning.")));
}

void TransportActions::updateIcons(bool localPauses, bool globalPauses)
{
  if(localPauses)
    setIcons(
        m_play, QStringLiteral(":/icons/pause_on.png"),
        QStringLiteral(":/icons/pause_hover.png"), QStringLiteral(":/icons/pause_off.png"),
        QStringLiteral(":/icons/pause_disabled.png"));
  else
    setIcons(
        m_play, QStringLiteral(":/icons/play_on.png"),
        QStringLiteral(":/icons/play_hover.png"), QStringLiteral(":/icons/play_off.png"),
        QStringLiteral(":/icons/play_disabled.png"));

  if(globalPauses)
    setIcons(
        m_playGlobal, QStringLiteral(":/icons/pause_on.png"),
        QStringLiteral(":/icons/pause_hover.png"), QStringLiteral(":/icons/pause_off.png"),
        QStringLiteral(":/icons/pause_disabled.png"));
  else
    setIcons(
        m_playGlobal, QStringLiteral(":/icons/play_glob_on.png"),
        QStringLiteral(":/icons/play_glob_hover.png"),
        QStringLiteral(":/icons/play_glob_off.png"),
        QStringLiteral(":/icons/play_glob_disabled.png"));
}

void TransportActions::onStop()
{
  if(!m_play || !m_playGlobal)
    return;

  m_scope = Scope::Stopped;
  m_play->blockSignals(true);
  m_playGlobal->blockSignals(true);
  //        m_record->blockSignals(true);

  m_play->setEnabled(true);
  m_play->setChecked(false);
  m_play->setText(tr("Play"));
  setIcons(
      m_play, QStringLiteral(":/icons/play_on.png"),
      QStringLiteral(":/icons/play_hover.png"), QStringLiteral(":/icons/play_off.png"),
      QStringLiteral(":/icons/play_disabled.png"));
  m_play->setData(false);

  m_playGlobal->setEnabled(true);
  m_playGlobal->setChecked(false);
  m_playGlobal->setText(tr("Play (global)"));
  setIcons(
      m_playGlobal, QStringLiteral(":/icons/play_glob_on.png"),
      QStringLiteral(":/icons/play_glob_hover.png"),
      QStringLiteral(":/icons/play_glob_off.png"),
      QStringLiteral(":/icons/play_glob_disabled.png"));
  m_playGlobal->setData(false);
  updateHelp(false, false);
  m_playWithoutTrigger->setEnabled(m_startHasTrigger);
  //        m_record->setChecked(false);

  m_play->blockSignals(false);
  m_playGlobal->blockSignals(false);
  //        m_record->blockSignals(false);
}
}
