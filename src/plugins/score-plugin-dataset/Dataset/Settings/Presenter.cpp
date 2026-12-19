#include "Presenter.hpp"

#include <score/command/Command.hpp>
#include <score/command/Dispatchers/ICommandDispatcher.hpp>
#include <score/command/SettingsCommand.hpp>
#include <score/widgets/SetIcons.hpp>

#include <Dataset/Settings/Model.hpp>
#include <Dataset/Settings/View.hpp>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Dataset::Settings::Model)
W_OBJECT_IMPL(Dataset::Settings::View)

namespace Dataset::Settings
{
Presenter::Presenter(Model& m, View& v, QObject* parent)
    : score::GlobalSettingsPresenter{m, v, parent}
{
  SETTINGS_PRESENTER(DropStorage);
  SETTINGS_PRESENTER(ShowImportDialog);
  SETTINGS_PRESENTER(MemoryBudget);
  SETTINGS_PRESENTER(InMemoryFiles);
  SETTINGS_PRESENTER(SortQuestion);
}

QString Presenter::settingsName()
{
  return tr("Data");
}

QIcon Presenter::settingsIcon()
{
  return makeIcons(
      QStringLiteral(":/icons/settings_library_on.png"),
      QStringLiteral(":/icons/settings_library_off.png"),
      QStringLiteral(":/icons/settings_library_off.png"));
}
}
