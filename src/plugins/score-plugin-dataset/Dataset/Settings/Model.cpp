#include "Model.hpp"

namespace Dataset::Settings
{
namespace Parameters
{
SETTINGS_PARAMETER_IMPL(DropStorage){
    QStringLiteral("Dataset/DropStorage"), DropStorages{}.reference};
SETTINGS_PARAMETER_IMPL(ShowImportDialog){
    QStringLiteral("Dataset/ShowImportDialog"), true};

static auto list()
{
  return std::tie(DropStorage, ShowImportDialog);
}
}

Model::Model(
    const UuidKey<score::SettingsDelegateFactory>& k, QSettings& set,
    const score::ApplicationContext& ctx)
    : score::SettingsDelegateModel{k, nullptr}
{
  score::setupDefaultSettings(set, Parameters::list(), *this);
  // The values of earlier builds
  if(m_DropStorage == QLatin1String("Reference") || m_DropStorage == QLatin1String("Embed"))
  {
    m_DropStorage = m_DropStorage == QLatin1String("Embed") ? DropStorages{}.embed
                                                            : DropStorages{}.reference;
    set.setValue(Parameters::DropStorage.key, m_DropStorage);
  }
}

bool Model::embedOnDrop() const noexcept
{
  return m_DropStorage == DropStorages{}.embed;
}

SCORE_SETTINGS_PARAMETER_CPP(QString, Model, DropStorage)
SCORE_SETTINGS_PARAMETER_CPP(bool, Model, ShowImportDialog)
}
