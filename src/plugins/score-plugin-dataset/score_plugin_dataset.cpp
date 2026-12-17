#include "score_plugin_dataset.hpp"

#include <score/plugins/FactorySetup.hpp>
#include <score/tools/std/HashMap.hpp>

#include <Dataset/Commands/CommandFactory.hpp>
#include <Dataset/Reader.hpp>
#include <Dataset/Readers/CSVReader.hpp>
#include <Dataset/Readers/JSONDataReader.hpp>
#include <Dataset/Readers/NPYReader.hpp>

#include <score_lib_process.hpp>
#include <score_plugin_dataset_commands_files.hpp>

score_plugin_dataset::score_plugin_dataset() = default;
score_plugin_dataset::~score_plugin_dataset() = default;

std::vector<std::unique_ptr<score::InterfaceListBase>>
score_plugin_dataset::factoryFamilies()
{
  return make_ptr_vector<score::InterfaceListBase, Dataset::ReaderList>();
}

std::vector<score::InterfaceBase*> score_plugin_dataset::factories(
    const score::ApplicationContext& ctx, const score::InterfaceKey& key) const
{
  return instantiate_factories<
      score::ApplicationContext,
      FW<Dataset::Reader, Dataset::CSVReader, Dataset::JSONDataReader,
         Dataset::NPYReader>>(ctx, key);
}

std::pair<const CommandGroupKey, CommandGeneratorMap>
score_plugin_dataset::make_commands()
{
  using namespace Dataset;
  std::pair<const CommandGroupKey, CommandGeneratorMap> cmds{
      CommandFactoryName(), CommandGeneratorMap{}};

  ossia::for_each_type<
#include <score_plugin_dataset_commands.hpp>
      >(score::commands::FactoryInserter{cmds.second});

  return cmds;
}

std::vector<score::PluginKey> score_plugin_dataset::required() const
{
  return {score_lib_process::static_key()};
}

#include <score/plugins/PluginInstances.hpp>
SCORE_EXPORT_PLUGIN(score_plugin_dataset)
