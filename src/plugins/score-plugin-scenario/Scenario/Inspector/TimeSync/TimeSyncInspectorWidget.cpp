// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "TimeSyncInspectorWidget.hpp"

#include <Process/Dataflow/ControlWidgets.hpp>

#include <Scenario/Commands/TimeSync/SetAutoTrigger.hpp>
#include <Scenario/Commands/TimeSync/TriggerCommandFactory/TriggerCommandFactoryList.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Inspector/MetadataWidget.hpp>
#include <Scenario/Inspector/TimeSync/TriggerInspectorWidget.hpp>

#include <Inspector/InspectorHeader.hpp>
#include <LocalTree/ScriptableScenarioComponent.hpp>

#include <score/model/Skin.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/InspectorSection.hpp>
#include <score/widgets/QuantificationWidget.hpp>
#include <score/widgets/SetIcons.hpp>
#include <score/widgets/SpinBoxes.hpp>
#include <score/widgets/TimeSpinBox.hpp>

#include <QToolButton>

#include <wobjectimpl.h>
namespace Scenario
{

TimeSyncInspectorWidget::TimeSyncInspectorWidget(
    const TimeSyncModel& object, const score::DocumentContext& ctx, QWidget* parent)
    : InspectorWidgetBase{object, ctx, parent, tr("Sync")}
    , m_model{object}
{
  setObjectName("TimeSyncInspectorWidget");
  setParent(parent);

  // metadata
  m_metadata = new MetadataWidget{m_model.metadata(), ctx.commandStack, &m_model, this};

  m_metadata->setupConnections(m_model);

  addHeader(m_metadata);

  // The icon says whether playback stops here, as in the score
  auto showKind = [this] {
    header().setIcon(QIcon{
        m_model.active() ? QStringLiteral(":/icons/trigger.png")
                         : QStringLiteral(":/icons/timenode.png")});
  };
  showKind();
  con(m_model, &TimeSyncModel::activeChanged, this, showKind);

  // Trigger
  {
    m_autotrigger = new QToolButton{};
    m_autotrigger->setIcon(makeIcons(
        QStringLiteral(":/icons/auto_trigger_on.png"),
        QStringLiteral(":/icons/auto_trigger_hover.png"),
        QStringLiteral(":/icons/auto_trigger_off.png"),
        QStringLiteral(":/icons/auto_trigger_off.png")));
    score::setHelp(
        m_autotrigger, tr("Auto-trigger"),
        tr(R"_(Auto-trigger timesyncs are timesyncs which will directly restart
their following floating scenario upon triggering.
Else, triggering the timesync will stop the following subgraph and
it will be necessary to trigger it again to restart it.
This is only relevant for subgraphs not connected
to the root of a score.)_"));

    m_autotrigger->setAutoRaise(true);
    score::setSkinIconSize(m_autotrigger, 28);
    m_autotrigger->setCheckable(true);
    m_autotrigger->setChecked(object.autotrigger());

    header().buttons()->addWidget(m_autotrigger);
    connect(m_autotrigger, &QAbstractButton::toggled, this, [&](bool t) {
      if(t != object.autotrigger())
        CommandDispatcher<>{ctx.commandStack}
            .submit<Scenario::Command::SetTimeSyncIsAutoTrigger>(object, t);
    });
    connect(&object, &TimeSyncModel::autotriggerChanged, this, [&](bool t) {
      if(t != m_autotrigger->isChecked())
        m_autotrigger->setChecked(t);
    });
  }

  {
    m_latch = new QToolButton{};
    m_latch->setIcon(makeIcons(
        QStringLiteral(":/icons/latch_trigger_on.png"),
        QStringLiteral(":/icons/latch_trigger_hover.png"),
        QStringLiteral(":/icons/latch_trigger_off.png"),
        QStringLiteral(":/icons/latch_trigger_off.png")));
    score::setHelp(
        m_latch, tr("Latch trigger"),
        tr("Latch trigger\nA latched trigger remembers a trigger received before the "
           "sync is reached, and fires it as soon as the sync waits. Otherwise a trigger "
           "is only taken while the sync waits. Pending triggers are dropped when the "
           "scenario stops."));

    m_latch->setAutoRaise(true);
    score::setSkinIconSize(m_latch, 28);
    m_latch->setCheckable(true);
    m_latch->setChecked(object.latchTrigger());

    header().buttons()->addWidget(m_latch);
    connect(m_latch, &QAbstractButton::toggled, this, [&](bool t) {
      if(t != object.latchTrigger())
        CommandDispatcher<>{ctx.commandStack}
            .submit<Scenario::Command::SetTimeSyncLatchTrigger>(object, t);
    });
    connect(&object, &TimeSyncModel::latchTriggerChanged, this, [&](bool t) {
      if(t != m_latch->isChecked())
        m_latch->setChecked(t);
    });
  }

  {
    m_isStart = new QToolButton{};
    m_isStart->setIcon(makeIcons(
        QStringLiteral(":/icons/start_on_play_on.png"),
        QStringLiteral(":/icons/start_on_play_hover.png"),
        QStringLiteral(":/icons/start_on_play_off.png"),
        QStringLiteral(":/icons/start_on_play_off.png")));
    m_isStart->setChecked(object.isStartPoint());
    score::setHelp(
        m_isStart, tr("Start on play"),
        tr(R"_(If this is checked, this time sync will start automatically when
                                   entering this scenario.)_"));

    m_isStart->setAutoRaise(true);
    score::setSkinIconSize(m_isStart, 28);
    m_isStart->setCheckable(true);
    m_isStart->setChecked(object.isStartPoint());

    header().buttons()->addWidget(m_isStart);
    connect(m_isStart, &QAbstractButton::toggled, this, [&](bool t) {
      if(t != object.isStartPoint())
        CommandDispatcher<>{ctx.commandStack}
            .submit<Scenario::Command::SetTimeSyncIsStartPoint>(object, t);
    });
    connect(&object, &TimeSyncModel::startPointChanged, this, [&](bool t) {
      if(t != m_isStart->isChecked())
        m_isStart->setChecked(t);
    });
  }

  // Synchronization
  auto musicalSync = new score::QuantificationWidget{this};
  musicalSync->setQuantification(m_model.musicalSync());

  QObject::connect(
      musicalSync, &score::QuantificationWidget::quantificationChanged, this,
      [&ctx, &object](double v) {
    if(v == object.musicalSync())
      return;
    CommandDispatcher<>{ctx.commandStack}
        .submit<Scenario::Command::SetTimeSyncMusicalSync>(object, v);
      });

  con(m_model, &TimeSyncModel::musicalSyncChanged, musicalSync,
      &score::QuantificationWidget::setQuantification);

  // Scriptable
  auto scriptable = Inspector::Header::makeScriptableButton();
  scriptable->setObjectName(QStringLiteral("SyncScriptable"));
  scriptable->setChecked(object.scriptable());
  score::setHelp(
      scriptable, tr("Scriptable"), tr("Scriptable\nPublish this trigger in the local device, under score:/triggers, "
                     "so that states, scripts and remote controllers fire it by name."));
  auto showAddress = [scriptable, &object] {
    scriptable->setToolTip(
        tr("Scriptable") + QLatin1Char('\n')
        + LocalTree::scriptableAddress(object).toString());
  };
  showAddress();
  header().buttons()->addWidget(scriptable);
  connect(scriptable, &QToolButton::toggled, this, [&ctx, &object](bool b) {
    if(b != object.scriptable())
      CommandDispatcher<>{ctx.commandStack}
          .submit<Scenario::Command::SetTimeSyncScriptable>(object, b);
  });
  con(object, &TimeSyncModel::scriptableChanged, this,
      [scriptable, showAddress](bool b) {
    if(b != scriptable->isChecked())
      scriptable->setChecked(b);
    showAddress();
  });
  con(object.metadata(), &score::ModelMetadata::NameChanged, this,
      [showAddress](const QString&) { showAddress(); });

  m_trigwidg = new TriggerInspectorWidget{
      ctx, ctx.app.interfaces<Command::TriggerCommandFactoryList>(), m_model, this};

  // Timing
  auto timing = new Inspector::Section{tr("Timing"), this};
  auto date = new score::TimeSpinBox;
  date->setEnabled(false);
  date->setTime(m_model.date());
  con(m_model, &TimeSyncModel::dateChanged, date,
      [date](const TimeVal& t) { date->setTime(t); });
  timing->rows().addRow(tr("Date"), date);
  timing->rows().addRow(tr("Quantization"), musicalSync);

  updateAreaLayout({m_trigwidg, timing});

  // display data
  updateDisplayedValues();
}

void TimeSyncInspectorWidget::updateDisplayedValues()
{
  m_trigwidg->updateExpression(m_model.expression());
}
}
