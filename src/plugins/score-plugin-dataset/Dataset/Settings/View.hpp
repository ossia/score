#pragma once
#include <score/plugins/settingsdelegate/SettingsDelegateView.hpp>

#include <verdigris>

class QCheckBox;
class QComboBox;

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

private:
  QWidget* getWidget() override;

  score::FormWidget* m_widg{};
};
}
