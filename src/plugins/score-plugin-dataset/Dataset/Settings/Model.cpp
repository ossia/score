#include "Model.hpp"

#include <Dataset/Readers/MappedFile.hpp>

#include <algorithm>

namespace Dataset::Settings
{
namespace Parameters
{
SETTINGS_PARAMETER_IMPL(DropStorage){
    QStringLiteral("Dataset/DropStorage"), DropStorages{}.reference};
SETTINGS_PARAMETER_IMPL(ShowImportDialog){
    QStringLiteral("Dataset/ShowImportDialog"), true};
SETTINGS_PARAMETER_IMPL(MemoryBudget){
    QStringLiteral("Dataset/MemoryBudget"), int(detail::defaultMemoryBudget >> 20)};
SETTINGS_PARAMETER_IMPL(InMemoryFiles){
    QStringLiteral("Dataset/InMemoryFiles"), int(detail::defaultInMemoryFileLimit >> 20)};
SETTINGS_PARAMETER_IMPL(SortQuestion){
    QStringLiteral("Dataset/SortQuestion"), defaultSortQuestionMiB};

static auto list()
{
  return std::tie(DropStorage, ShowImportDialog, MemoryBudget, InMemoryFiles, SortQuestion);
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
  // The readers run on workers: they read the limit, not this model
  detail::setInMemoryFileLimit(int64_t(std::max(0, m_InMemoryFiles)) << 20);
  QObject::connect(this, &Model::InMemoryFilesChanged, this, [](int mib) {
    detail::setInMemoryFileLimit(int64_t(std::max(0, mib)) << 20);
  });
  // What a record batch may say it decompresses to
  detail::setMemoryBudget(memoryBudgetBytes());
  QObject::connect(this, &Model::MemoryBudgetChanged, this, [this](int) {
    detail::setMemoryBudget(memoryBudgetBytes());
  });
}

bool Model::embedOnDrop() const noexcept
{
  return m_DropStorage == DropStorages{}.embed;
}

SCORE_SETTINGS_PARAMETER_CPP(QString, Model, DropStorage)
SCORE_SETTINGS_PARAMETER_CPP(bool, Model, ShowImportDialog)
SCORE_SETTINGS_PARAMETER_CPP(int, Model, MemoryBudget)
SCORE_SETTINGS_PARAMETER_CPP(int, Model, InMemoryFiles)
SCORE_SETTINGS_PARAMETER_CPP(int, Model, SortQuestion)

int64_t Model::memoryBudgetBytes() const noexcept
{
  return int64_t(std::max(1, m_MemoryBudget)) << 20;
}

int64_t Model::sortQuestionBytes() const noexcept
{
  return int64_t(std::max(1, m_SortQuestion)) << 20;
}
}
