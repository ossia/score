#pragma once
#include <score/application/ApplicationContext.hpp>
#include <score/command/Command.hpp>
#include <score/command/CommandGeneratorMap.hpp>
#include <score/plugins/Interface.hpp>
#include <score/plugins/qt_interfaces/CommandFactory_QtInterface.hpp>
#include <score/plugins/qt_interfaces/FactoryFamily_QtInterface.hpp>
#include <score/plugins/qt_interfaces/FactoryInterface_QtInterface.hpp>
#include <score/plugins/qt_interfaces/GUIApplicationPlugin_QtInterface.hpp>
#include <score/plugins/qt_interfaces/PluginRequirements_QtInterface.hpp>

#include <utility>
#include <vector>

/**
 * @namespace Dataset
 * @brief Data files (CSV, JSON, NPY, ...) played on the timeline.
 *
 * Readers turn a file into a Dataset::Table; plug-ins can add readers for
 * other formats through Dataset::ReaderList.
 */
class score_plugin_dataset final
    : public score::Plugin_QtInterface
    , public score::FactoryList_QtInterface
    , public score::FactoryInterface_QtInterface
    , public score::CommandFactory_QtInterface
    , public score::ApplicationPlugin_QtInterface
{
  SCORE_PLUGIN_METADATA(1, "e5a9c1f4-7d0b-4a3e-9c2f-6b8d0e1f2a3b")

public:
  score_plugin_dataset();
  ~score_plugin_dataset() override;

private:
  std::vector<std::unique_ptr<score::InterfaceListBase>> factoryFamilies() override;

  std::vector<score::InterfaceBase*> factories(
      const score::ApplicationContext& ctx,
      const score::InterfaceKey& factoryName) const override;

  std::pair<const CommandGroupKey, CommandGeneratorMap> make_commands() override;

  std::vector<score::PluginKey> required() const override;

  score::GUIApplicationPlugin*
  make_guiApplicationPlugin(const score::GUIApplicationContext& app) override;
};
