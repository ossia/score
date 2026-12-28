#pragma once
#include <score/application/ApplicationContext.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/plugins/InterfaceList.hpp>
#include <score/plugins/PluginInstances.hpp>
#include <score/plugins/qt_interfaces/CommandFactory_QtInterface.hpp>
#include <score/plugins/qt_interfaces/FactoryFamily_QtInterface.hpp>
#include <score/plugins/qt_interfaces/FactoryInterface_QtInterface.hpp>
#include <score/plugins/qt_interfaces/GUIApplicationPlugin_QtInterface.hpp>
#include <score/plugins/qt_interfaces/PluginRequirements_QtInterface.hpp>
#include <score/tools/std/Optional.hpp>

#include <core/application/ApplicationLocale.hpp>
#include <core/plugin/PluginDependencyGraph.hpp>

#include <QString>
#include <QStringList>

#include <score_lib_base_export.h>

#include <vector>
namespace score
{
struct ApplicationContext;
class GUIApplicationRegistrar;
class Plugin_QtInterface;
struct Addon;

/**
 * \namespace PluginLoader
 * \brief Classes and functions used at the plug-in loading step.
 */
namespace PluginLoader
{

enum class PluginLoadingError
{
  NoError,
  Blacklisted,
  NotAPlugin,
  AlreadyLoaded,
  UnknownError
};

QStringList addonsDir();
QStringList pluginsDir();

SCORE_LIB_BASE_EXPORT void loadPluginsInAllFolders(
    std::vector<score::Addon>& availablePlugins, QStringList additional = {});

SCORE_LIB_BASE_EXPORT void
loadAddonsInAllFolders(std::vector<score::Addon>& availablePlugins);

SCORE_LIB_BASE_TEST_EXPORT
std::pair<score::Plugin_QtInterface*, PluginLoadingError>
loadPlugin(const QString& fileName, const std::vector<score::Addon>& availablePlugins);

SCORE_LIB_BASE_TEST_EXPORT
std::optional<score::Addon> makeAddon(
    const QString& addon_path, const QJsonObject& json_addon,
    const std::vector<score::Addon>& availablePlugins);

inline void initializePlugins(const auto& plugins)
{
  ApplicationLocale::restore();
  for(auto* plugin : plugins)
  {
    PluginLocaleGuard guard;
    plugin->initialize();
  }
}

template <typename Registrar_T>
void registerPluginsImpl(
    const std::vector<score::Addon>& availablePlugins, Registrar_T& registrar,
    const score::GUIApplicationContext& context)
{
  // Load what the plug-ins have to offer.
  for(const score::Addon& addon : availablePlugins)
  {
    PluginLocaleGuard guard;
    auto commands_plugin = dynamic_cast<CommandFactory_QtInterface*>(addon.plugin);
    if(commands_plugin)
    {
      auto [key, cmds] = invokePlugin([&] { return commands_plugin->make_commands(); });
      registrar.registerCommands(key, std::move(cmds));
    }

    auto factories_plugin = dynamic_cast<FactoryInterface_QtInterface*>(addon.plugin);
    if(factories_plugin)
    {
      for(auto& factory_family : registrar.components().factories)
      {
        const score::ApplicationContext& base_ctx = context;
        // Register core factories
        for(auto* new_factory : invokePlugin([&] {
              return factories_plugin->factories(base_ctx, factory_family.first);
            }))
        {
          factory_family.second->insert(std::unique_ptr<InterfaceBase>(new_factory));
        }

        // Register GUI factories
        for(auto* new_factory : invokePlugin([&] {
              return factories_plugin->guiFactories(context, factory_family.first);
            }))
        {
          factory_family.second->insert(std::unique_ptr<InterfaceBase>(new_factory));
        }
      }
    }
  }
}

template <typename Registrar_T>
void registerPlugins(
    const std::vector<score::Addon>& availablePlugins, Registrar_T& registrar,
    const score::GUIApplicationContext& context)
{
  for(const score::Addon& addon : availablePlugins)
  {
    PluginLocaleGuard guard;
    if(auto i = dynamic_cast<ApplicationPlugin_QtInterface*>(addon.plugin))
    {
      if(auto plug = invokePlugin([&] { return i->make_applicationPlugin(context); }))
        registrar.registerApplicationPlugin(plug);
      if(auto plug = invokePlugin([&] { return i->make_guiApplicationPlugin(context); }))
        registrar.registerGUIApplicationPlugin(plug);
    }
  }
  registerPluginsImpl(availablePlugins, registrar, context);
}

/**
 * @brief loadPlugins
 * @tparam Registrar_T see score::ApplicationRegistrar
 * @tparam Context_T see score::ApplicationContext
 * Reloads all the plug-ins.
 * Note: for now this is unsafe after the first loading.
 */
template <typename Registrar_T, typename Context_T>
void loadPlugins(Registrar_T& registrar, const Context_T& context)
{
  // Here, the plug-ins that are effectively loaded.
  std::vector<score::Addon> availablePlugins;

  // Load static plug-ins
  for(auto score_plug : score::staticPlugins())
  {
    PluginLocaleGuard guard;
    score::Addon addon;
    addon.plugin = score_plug;
    addon.key = score_plug->key();
    addon.corePlugin = true;
    availablePlugins.push_back(std::move(addon));
  }

  loadPluginsInAllFolders(availablePlugins);
  loadAddonsInAllFolders(availablePlugins);

  // First bring in the plugin objects
  registrar.registerAddons(availablePlugins);

  // Here, it is important not to collapse all the for-loops
  // because for instance a ApplicationPlugin from plugin B might require the
  // factory
  // from plugin A to be loaded prior.
  // Load all the factories.
  for(const score::Addon& addon : availablePlugins)
  {
    PluginLocaleGuard guard;
    auto facfam_interface = dynamic_cast<FactoryList_QtInterface*>(addon.plugin);

    if(facfam_interface)
    {
      for(auto&& elt : facfam_interface->factoryFamilies())
      {
        registrar.registerFactory(std::move(elt));
      }
    }
  }

  // Load all the application context plugins.
  // We have to order them according to their dependencies
  PluginDependencyGraph graph{availablePlugins};
  const auto& add = graph.sortedAddons();
  if(!add.empty())
  {
    registerPlugins(add, registrar, context);
  }
}
}
}
