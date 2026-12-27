#include "ClipsSettings.hpp"

#include <score/application/ApplicationContext.hpp>
#include <score/command/Dispatchers/ICommandDispatcher.hpp>
#include <score/command/SettingsCommand.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/FormWidget.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/SetIcons.hpp>
#include <score/widgets/SignalUtils.hpp>

#include <QComboBox>
#include <QFormLayout>
#include <QSettings>

#include <wobjectimpl.h>

W_OBJECT_IMPL(Clips::Settings::Model)
W_OBJECT_IMPL(Clips::Settings::View)

namespace Clips::Settings
{
namespace Parameters
{
SETTINGS_PARAMETER_IMPL(DroppedFiles){
    QStringLiteral("score_plugin_clips/DroppedFiles"),
    DroppedFilesChoices{}.ask};

static auto list()
{
  return std::tie(DroppedFiles);
}
}

Model::Model(
    const UuidKey<score::SettingsDelegateFactory>& k, QSettings& set,
    const score::ApplicationContext& ctx)
    : score::SettingsDelegateModel{k, nullptr}
{
  score::setupDefaultSettings(set, Parameters::list(), *this);
}

SCORE_SETTINGS_PARAMETER_CPP(QString, Model, DroppedFiles)

View::View()
{
  m_widg = new score::FormWidget{tr("Clips")};
  auto lay = m_widg->layout();
  SETTINGS_UI_COMBOBOX_SETUP("Files dropped on the timeline", DroppedFiles, DroppedFilesChoices{});
  score::setHelp(
      m_DroppedFiles, tr("What sounds, MIDI files and videos dropped on an interval or a scenario become. "
                         "Dropped on a track, they are always clips."));
}

QWidget* View::getWidget()
{
  return m_widg;
}

SETTINGS_UI_COMBOBOX_IMPL(DroppedFiles)

Presenter::Presenter(Model& m, View& v, QObject* parent)
    : score::GlobalSettingsPresenter{m, v, parent}
{
  SETTINGS_PRESENTER(DroppedFiles);
}

QString Presenter::settingsName()
{
  return tr("Clips");
}

QIcon Presenter::settingsIcon()
{
  return makeIcons(
      QStringLiteral(":/icons/settings_play_on.png"),
      QStringLiteral(":/icons/settings_play_off.png"),
      QStringLiteral(":/icons/settings_play_off.png"));
}
}
