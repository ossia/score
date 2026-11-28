#pragma once
#include <score/command/Command.hpp>
#include <score/command/CommandGeneratorMap.hpp>
#include <score/plugins/qt_interfaces/CommandFactory_QtInterface.hpp>
#include <score/plugins/qt_interfaces/FactoryFamily_QtInterface.hpp>
#include <score/plugins/qt_interfaces/FactoryInterface_QtInterface.hpp>
#include <score/plugins/qt_interfaces/GUIApplicationPlugin_QtInterface.hpp>
#include <score/plugins/qt_interfaces/PluginRequirements_QtInterface.hpp>

#include <verdigris>

class score_plugin_sync final
    : public score::Plugin_QtInterface
    , public score::FactoryInterface_QtInterface
    , public score::FactoryList_QtInterface
    , public score::ApplicationPlugin_QtInterface
    , public score::CommandFactory_QtInterface
{
  SCORE_PLUGIN_METADATA(1, "f3a0c1b2-8d4e-4f5a-9b6c-0d1e2f3a4b5c")
public:
  score_plugin_sync();
  ~score_plugin_sync() override;

private:
  std::vector<score::InterfaceBase*> factories(
      const score::ApplicationContext& ctx,
      const score::InterfaceKey& key) const override;
  std::vector<std::unique_ptr<score::InterfaceListBase>> factoryFamilies() override;
  score::GUIApplicationPlugin*
  make_guiApplicationPlugin(const score::GUIApplicationContext& app) override;
  std::pair<const CommandGroupKey, CommandGeneratorMap> make_commands() override;
};
