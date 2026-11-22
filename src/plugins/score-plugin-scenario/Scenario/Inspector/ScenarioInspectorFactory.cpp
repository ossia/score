#include "ScenarioInspectorFactory.hpp"

#include <Scenario/Commands/Scenario/Properties.hpp>

#include <score/model/Skin.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/SetIcons.hpp>

#include <QBoxLayout>
#include <QToolButton>

namespace Scenario
{

QWidget* InspectorWidgetDelegateFactory::makeProcess(
    const Process::ProcessModel& process, const score::DocumentContext& doc,
    QWidget* parent) const
{
  return wrap(const_cast<Process::ProcessModel&>(process), doc, nullptr, parent);
}

bool InspectorWidgetDelegateFactory::matchesProcess(
    const Process::ProcessModel& process) const
{
  return dynamic_cast<const Scenario::ProcessModel*>(&process);
}

void InspectorWidgetDelegateFactory::addButtons(
    const Process::ProcessModel& proc, const score::DocumentContext& doc,
    QBoxLayout* layout, QWidget* parent) const
{
  auto& model = safe_cast<const Scenario::ProcessModel&>(proc);
  // The two modes exclude each other: one can only be turned on while the
  // other is off.
  QToolButton* exclusiveButton{};
  {
    auto sigWidg = new QToolButton{parent};
    exclusiveButton = sigWidg;

    sigWidg->setIcon(makeIcons(
        QStringLiteral(":/icons/exclusive_on.png"),
        QStringLiteral(":/icons/exclusive_hover.png"),
        QStringLiteral(":/icons/exclusive_off.png"),
        QStringLiteral(":/icons/exclusive_off.png")));
    score::setHelp(
        sigWidg, QObject::tr("Exclusive"),
        QObject::tr(
            "Make the scenario operate in exclusive mode: in this mode, if an interval "
            "is "
            "started in a component, all the other components will be disabled. It is "
            "mainly useful when one wants a sub-scenario where starting a sound or a "
            "video "
            "should stop "
            "all the others."));
    sigWidg->setCheckable(true);
    sigWidg->setAutoRaise(true);
    sigWidg->setChecked(model.exclusive());
    score::setSkinIconSize(sigWidg, 28);

    QObject::connect(
        sigWidg, &QToolButton::toggled, (QObject*)&proc, [&doc, &model](bool b) {
          if(b != model.exclusive())
          {
            CommandDispatcher<> disp{doc.commandStack};
            disp.submit<Command::SetScenarioExclusive>(model, b);
          }
        });

    con(model, &Scenario::ProcessModel::exclusiveChanged, sigWidg,
        [sigWidg](bool b) { sigWidg->setChecked(b); });

    layout->addWidget(sigWidg);
  }
  {
    auto groups = new QToolButton{parent};
    groups->setIcon(makeIcons(
        QStringLiteral(":/icons/exclusive_groups_on.png"),
        QStringLiteral(":/icons/exclusive_groups_hover.png"),
        QStringLiteral(":/icons/exclusive_groups_off.png"),
        QStringLiteral(":/icons/exclusive_groups_off.png")));
    score::setHelp(
        groups, QObject::tr("Exclusive groups"),
        QObject::tr(
            "Starting an interval stops the running intervals of its exclusive "
            "group; the other groups keep playing, as the tracks of a clip launcher "
            "do. Each interval then has an Exclusive group in its inspector: None "
            "until it is given one, and it then stops nothing."));
    groups->setCheckable(true);
    groups->setAutoRaise(true);
    groups->setChecked(model.exclusiveGroups());
    score::setSkinIconSize(groups, 28);

    // One that is on can always be turned off: documents saved with both
    // on can be fixed here.
    const auto updateEnabled = [groups, exclusiveButton, &model] {
      groups->setEnabled(!model.exclusive() || model.exclusiveGroups());
      exclusiveButton->setEnabled(!model.exclusiveGroups() || model.exclusive());
    };
    updateEnabled();
    QObject::connect(
        &model, &Scenario::ProcessModel::exclusiveChanged, groups, updateEnabled);
    QObject::connect(
        &model, &Scenario::ProcessModel::exclusiveGroupsChanged, groups, updateEnabled);

    QObject::connect(
        groups, &QToolButton::toggled, (QObject*)&proc, [&doc, &model](bool b) {
      if(b != model.exclusiveGroups())
      {
        CommandDispatcher<> disp{doc.commandStack};
        disp.submit<Command::SetScenarioExclusiveGroups>(model, b);
      }
    });
    QObject::connect(
        &model, &Scenario::ProcessModel::exclusiveGroupsChanged, groups,
        [groups](bool b) {
      if(groups->isChecked() != b)
        groups->setChecked(b);
    });

    layout->addWidget(groups);
  }
}

}
