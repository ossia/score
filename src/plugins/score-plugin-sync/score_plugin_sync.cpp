#include "score_plugin_sync.hpp"

#include <Device/Protocol/SyncSettings.hpp>

#include <Process/Execution/ProcessComponent.hpp>
#include <Process/ExecutionAction.hpp>
#include <Process/ProcessFactory.hpp>

#include <Sync/BuiltinEndpoints.hpp>
#include <Sync/Clock.hpp>
#include <Sync/Commands.hpp>
#include <Sync/ProjectSettings.hpp>
#include <Sync/DocumentPlugin.hpp>
#include <Sync/EndpointFactory.hpp>
#include <Sync/HubAction.hpp>
#include <ossia-config.hpp>
#if defined(OSSIA_ENABLE_LINK)
#include <Sync/Link/LinkDevice.hpp>
#endif
#include <Sync/SettingsWidget.hpp>
#include <Sync/TimelineSync/Executor.hpp>
#include <Sync/TimelineSync/Factory.hpp>

#include <score/plugins/FactorySetup.hpp>
#include <score/actions/Toolbar.hpp>
#include <score/command/Command.hpp>
#include <score/plugins/documentdelegate/plugin/DocumentPluginCreator.hpp>

#include <QToolBar>

#include <score_plugin_sync_commands_files.hpp>
#include <score/plugins/application/GUIApplicationPlugin.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

namespace
{
class ApplicationPlugin final : public score::GUIApplicationPlugin
{
public:
  using score::GUIApplicationPlugin::GUIApplicationPlugin;

protected:
  score::GUIElements makeGUIElements() override
  {
    score::GUIElements e;
    auto bar = new QToolBar{QObject::tr("Clock")};
    bar->addWidget(new Sync::ClockButton{bar});
    e.toolbars.emplace_back(
        bar, StringKey<score::Toolbar>("Clock"), Qt::BottomToolBarArea, 201);
    return e;
  }

  void on_createdDocument(score::Document& doc) override
  {
    doc.model().addPluginModel(new Sync::DocumentPlugin{doc.context(), &doc.model()});
  }
};
}

score_plugin_sync::score_plugin_sync() { }
score_plugin_sync::~score_plugin_sync() { }

std::vector<std::unique_ptr<score::InterfaceListBase>>
score_plugin_sync::factoryFamilies()
{
  return make_ptr_vector<score::InterfaceListBase, Sync::EndpointFactoryList>();
}

std::vector<score::InterfaceBase*> score_plugin_sync::factories(
    const score::ApplicationContext& ctx, const score::InterfaceKey& key) const
{
  return instantiate_factories<
      score::ApplicationContext,
      FW<Sync::EndpointFactory, Sync::MtcEndpointFactory, Sync::MidiClockEndpointFactory,
         Sync::MmcEndpointFactory, Sync::MscEndpointFactory,
         Sync::ArtnetTimecodeEndpointFactory, Sync::ArtnetTriggerEndpointFactory,
         Sync::OscCommandsEndpointFactory, Sync::OscPositionEndpointFactory,
         Sync::JackTransportEndpointFactory
#if defined(OSSIA_ENABLE_LINK)
         ,
         Sync::Link::EndpointFactory
#endif
         >,
#if defined(OSSIA_ENABLE_LINK)
      FW<Device::ProtocolFactory, Sync::Link::ProtocolFactory>,
#endif
      FW<Device::SyncSettingsFactory, Sync::SettingsFactory>,
      FW<Execution::ExecutionAction, Sync::HubAction>,
      FW<score::DocumentPluginFactory, Sync::ProjectSettings::Factory>,
      FW<Process::ProcessModelFactory, Sync::TimelineSync::ProcessFactory>,
      FW<Process::LayerFactory, Sync::TimelineSync::LayerFactory>,
      FW<Execution::ProcessComponentFactory, Sync::TimelineSync::ComponentFactory>>(
      ctx, key);
}

score::GUIApplicationPlugin*
score_plugin_sync::make_guiApplicationPlugin(const score::GUIApplicationContext& app)
{
  return new ApplicationPlugin{app};
}

std::pair<const CommandGroupKey, CommandGeneratorMap> score_plugin_sync::make_commands()
{
  using namespace Sync;
  std::pair<const CommandGroupKey, CommandGeneratorMap> cmds{
      CommandFactoryName(), CommandGeneratorMap{}};
  ossia::for_each_type<
#include <score_plugin_sync_commands.hpp>
      >(score::commands::FactoryInserter{cmds.second});
  return cmds;
}

#include <score/plugins/PluginInstances.hpp>
SCORE_EXPORT_PLUGIN(score_plugin_sync)
