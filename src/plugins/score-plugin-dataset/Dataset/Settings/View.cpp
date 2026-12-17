#include "View.hpp"

#include <score/widgets/FormWidget.hpp>
#include <score/widgets/SignalUtils.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>

#include <Dataset/Settings/Model.hpp>

namespace Dataset::Settings
{
View::View()
{
  m_widg = new score::FormWidget{tr("Data")};
  auto lay = m_widg->layout();

  SETTINGS_UI_COMBOBOX_SETUP("Dropped files", DropStorage, DropStorages{});
  SETTINGS_UI_TOGGLE_SETUP("Always show the import dialog", ShowImportDialog);
}

QWidget* View::getWidget()
{
  return m_widg;
}

SETTINGS_UI_COMBOBOX_IMPL(DropStorage)
SETTINGS_UI_TOGGLE_IMPL(ShowImportDialog)
}
