#pragma once
#include <score/plugins/settingsdelegate/SettingsDelegateFactory.hpp>

#include <Dataset/Settings/Model.hpp>
#include <Dataset/Settings/Presenter.hpp>
#include <Dataset/Settings/View.hpp>

namespace Dataset::Settings
{
SCORE_DECLARE_SETTINGS_FACTORY(
    Factory, Model, Presenter, View, "19b5604d-e68f-4b5a-82c3-1345e6119c69")
}
