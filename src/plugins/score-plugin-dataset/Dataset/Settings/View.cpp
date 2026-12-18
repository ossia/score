#include "View.hpp"

#include <score/widgets/FormWidget.hpp>
#include <score/widgets/SignalUtils.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QSpinBox>

#include <Dataset/Settings/Model.hpp>

namespace Dataset::Settings
{
View::View()
{
  m_widg = new score::FormWidget{tr("Data")};
  auto lay = m_widg->layout();

  SETTINGS_UI_COMBOBOX_SETUP("Dropped files", DropStorage, DropStorages{});
  SETTINGS_UI_TOGGLE_SETUP("Always show the import dialog", ShowImportDialog);
  SETTINGS_UI_SPINBOX_SETUP("Memory budget", MemoryBudget);
  m_MemoryBudget->setRange(16, 1 << 20);
  m_MemoryBudget->setSuffix(tr(" MiB"));
  m_MemoryBudget->setToolTip(
      tr("Larger files are streamed from disk and cannot be edited"));
  SETTINGS_UI_SPINBOX_SETUP("Load in memory up to", InMemoryFiles);
  m_InMemoryFiles->setRange(0, 1 << 20);
  m_InMemoryFiles->setSuffix(tr(" MiB"));
  m_InMemoryFiles->setToolTip(
      tr("A data file up to this size is read into memory when it is opened; a "
         "larger one is mapped. A mapped file that another program shortens while "
         "it is read can stop score."));
}

QWidget* View::getWidget()
{
  return m_widg;
}

SETTINGS_UI_COMBOBOX_IMPL(DropStorage)
SETTINGS_UI_TOGGLE_IMPL(ShowImportDialog)
SETTINGS_UI_SPINBOX_IMPL(MemoryBudget)
SETTINGS_UI_SPINBOX_IMPL(InMemoryFiles)
}
