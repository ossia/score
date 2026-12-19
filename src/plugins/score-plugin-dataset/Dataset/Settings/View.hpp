#pragma once
#include <score/plugins/settingsdelegate/SettingsDelegateView.hpp>

#include <verdigris>

class QCheckBox;
class QComboBox;
class QSpinBox;

namespace score
{
class FormWidget;
}

namespace Dataset::Settings
{
class View : public score::GlobalSettingsView
{
  W_OBJECT(View)
public:
  View();

  SETTINGS_UI_COMBOBOX_HPP(DropStorage)
  SETTINGS_UI_TOGGLE_HPP(ShowImportDialog)
  SETTINGS_UI_SPINBOX_HPP(MemoryBudget)
  SETTINGS_UI_SPINBOX_HPP(InMemoryFiles)
  SETTINGS_UI_SPINBOX_HPP(SortQuestion)

private:
  QWidget* getWidget() override;

  score::FormWidget* m_widg{};
};
}
