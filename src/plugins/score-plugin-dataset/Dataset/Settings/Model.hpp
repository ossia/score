#pragma once
#include <score/plugins/settingsdelegate/SettingsDelegateModel.hpp>

#include <score_plugin_dataset_export.h>

#include <verdigris>

namespace Dataset::Settings
{
//! The values of the DropStorage setting.
struct DropStorages
{
  QString reference{QStringLiteral("Linked")};
  QString embed{QStringLiteral("Embedded")};
  operator QStringList() const { return {reference, embed}; }
};

class SCORE_PLUGIN_DATASET_EXPORT Model : public score::SettingsDelegateModel
{
  W_OBJECT(Model)

  QString m_DropStorage;
  bool m_ShowImportDialog{};

public:
  Model(
      const UuidKey<score::SettingsDelegateFactory>& k, QSettings& set,
      const score::ApplicationContext& ctx);

  //! A dropped file is embedded in the document rather than referenced.
  bool embedOnDrop() const noexcept;

  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_DATASET_EXPORT, QString, DropStorage)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_DATASET_EXPORT, bool, ShowImportDialog)
};

SCORE_SETTINGS_PARAMETER(Model, DropStorage)
SCORE_SETTINGS_PARAMETER(Model, ShowImportDialog)
}
