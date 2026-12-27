#include <Process/Dataflow/PortContextMenu.hpp>
#include <Process/Dataflow/PortProbe.hpp>
#include <Process/ApplicationPlugin.hpp>
#include <Process/Commands/LoadPresetCommandFactory.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/DocumentPlugin.hpp>
#include <Process/Drop/FileDrop.hpp>
#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/ExecutionAction.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/MediaTrimmer.hpp>
#include <Process/OfflineAction/OfflineAction.hpp>
#include <Process/ProcessFactory.hpp>
#include <Process/ProcessList.hpp>
#include <Process/Thumbnail.hpp>
#include <Process/ProjectFilesApplicationPlugin.hpp>

#include <LocalTree/ProcessComponent.hpp>
#include <Magnetism/MagnetismAdjuster.hpp>

#include <score/plugins/FactorySetup.hpp>
#include <score/plugins/documentdelegate/plugin/DocumentPluginCreator.hpp>

#include <QGraphicsScene>

#include <RemoteControl/RemoteControlProvider.hpp>

#include <score_lib_process.hpp>
#include <LocalTree/ScriptableProcessComponent.hpp>

#include <score_lib_process_commands_files.hpp>
#include <wobjectimpl.h>
W_OBJECT_IMPL(Process::DataflowManager)
namespace Process
{
DataflowManager::DataflowManager() { }

DataflowManager::~DataflowManager() { }

Dataflow::CableItem* DataflowManager::createCable(
    const Process::Cable& cable, const Process::Context& m_context,
    QGraphicsScene* scene)
{
  auto ptr = &cable;
  auto it = m_cableMap.find(ptr);
  if(it == m_cableMap.end())
  {
    auto item = new Dataflow::CableItem{*ptr, m_context, nullptr};
    m_cableMap.insert({ptr, item});
    if(!item->parentItem() && scene)
      scene->addItem(item);
    cableItemCreated(item);
    return item;
  }
  else if(it->second == nullptr)
  {
    auto item = new Dataflow::CableItem{*ptr, m_context, nullptr};
    it->second = item;
    if(!item->parentItem() && scene)
      scene->addItem(item);
    cableItemCreated(item);
    return item;
  }

  return nullptr;
}
}

score_lib_process::score_lib_process()
{
  qRegisterMetaType<TimeVal>();
  qRegisterMetaType<Process::pan_weight>();
}
score_lib_process::~score_lib_process() = default;

score::ApplicationPlugin*
score_lib_process::make_applicationPlugin(const score::ApplicationContext& app)
{
  return new Process::ApplicationPlugin{app};
}

score::GUIApplicationPlugin*
score_lib_process::make_guiApplicationPlugin(const score::GUIApplicationContext& app)
{
  return new Process::ProjectFilesApplicationPlugin{app};
}

std::vector<std::unique_ptr<score::InterfaceListBase>>
score_lib_process::factoryFamilies()
{
  return make_ptr_vector<
      score::InterfaceListBase, Process::ProcessFactoryList, Process::PortFactoryList,
      LocalTree::ScriptableProcessFactoryList,
      Process::LayerFactoryList, Process::ProcessFactoryList,
      Process::ProcessDropHandlerList, Process::FileDropOnProcessHandlerList,
      Process::MagnetismAdjuster, Process::ThumbnailPainterList,
      Process::OfflineActionList, Process::MediaTrimmerList,
      Execution::ExecutionActionList, Process::PortProbeFactoryList,
      Process::PortContextMenuFactoryList, Process::NodalViewMenuFactoryList,
      LocalTree::ProcessComponentFactoryList, Process::RemoteControlProviderList,
      Process::LoadPresetCommandFactoryList, Process::ChangePortsCommandFactoryList>();
}

std::pair<const CommandGroupKey, CommandGeneratorMap> score_lib_process::make_commands()
{
  using namespace Process;
  std::pair<const CommandGroupKey, CommandGeneratorMap> cmds{
      CommandFactoryName(), CommandGeneratorMap{}};

  ossia::for_each_type<
#include <score_lib_process_commands.hpp>
      >(score::commands::FactoryInserter{cmds.second});

  return cmds;
}

#include <score/plugins/PluginInstances.hpp>
SCORE_EXPORT_PLUGIN(score_lib_process)
