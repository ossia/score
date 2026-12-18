#include "score_plugin_dataset.hpp"

#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/GenericProcessFactory.hpp>
#include <Process/ProcessFactory.hpp>

#include <score/plugins/FactorySetup.hpp>
#include <score/tools/std/HashMap.hpp>

#include <Dataset/ApplicationPlugin.hpp>
#include <Dataset/Commands/CommandFactory.hpp>
#include <Dataset/Commands/Commands.hpp>
#include <Dataset/ConvertToAutomations.hpp>
#include <Dataset/DropHandler.hpp>
#include <Dataset/Executor.hpp>
#include <Dataset/Inspector.hpp>
#include <Dataset/LayerFactory.hpp>
#include <Dataset/LayerPresenter.hpp>
#include <Dataset/LayerView.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Reader.hpp>
#include <Dataset/Readers/CSVReader.hpp>
#include <Dataset/Readers/JSONDataReader.hpp>
#include <Dataset/Readers/NPYReader.hpp>
#if defined(SCORE_DATASET_ARROW)
#include <Dataset/Readers/ArrowReader.hpp>
#endif
#if defined(SCORE_DATASET_PARQUET)
#include <Dataset/Readers/ParquetReader.hpp>
#endif
#include <Dataset/Settings/Factory.hpp>

#include <score_lib_process.hpp>
#include <score_plugin_automation.hpp>
#include <score_plugin_scenario.hpp>
#include <score_plugin_dataset_commands_files.hpp>
#if defined(SCORE_DATASET_GPU)
#include <score_plugin_gfx.hpp>
#endif

namespace Dataset
{
using ProcessFactory = Process::ProcessFactory_T<Dataset::ProcessModel>;
}

score_plugin_dataset::score_plugin_dataset() = default;
score_plugin_dataset::~score_plugin_dataset() = default;

score::GUIApplicationPlugin* score_plugin_dataset::make_guiApplicationPlugin(
    const score::GUIApplicationContext& app)
{
  return new Dataset::ApplicationPlugin{app};
}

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
         Dataset::NPYReader
#if defined(SCORE_DATASET_ARROW)
         ,
         Dataset::ArrowReader
#endif
#if defined(SCORE_DATASET_PARQUET)
         ,
         Dataset::ParquetReader
#endif
         >,
      FW<Process::ProcessModelFactory, Dataset::ProcessFactory>,
      FW<Process::LayerFactory, Dataset::LayerFactory>,
      FW<Inspector::InspectorWidgetFactory, Dataset::InspectorFactory>,
      FW<Execution::ProcessComponentFactory, Dataset::ExecutorFactory>,
      FW<score::SettingsDelegateFactory, Dataset::Settings::Factory>,
      FW<Process::ProcessDropHandler, Dataset::DropHandler>,
      FW<Process::FileDropOnProcessHandler, Dataset::NodeDropHandler>,
      FW<Process::OfflineAction, Dataset::ConvertToAutomations>>(ctx, key);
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
  return {
      score_lib_process::static_key(), score_plugin_automation::static_key(),
      score_plugin_scenario::static_key()
#if defined(SCORE_DATASET_GPU)
          ,
      score_plugin_gfx::static_key()
#endif
  };
}

#include <score/plugins/PluginInstances.hpp>
SCORE_EXPORT_PLUGIN(score_plugin_dataset)
