// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "score_plugin_library.hpp"

#include <Library/ContentSource.hpp>
#include <Library/ExternalSettingsFactory.hpp>
#include <Library/LibraryInterface.hpp>
#include <Library/Met/Source.hpp>
#include <Library/LibrarySettings.hpp>
#include <Library/Objaverse/Source.hpp>
#include <Library/Panel/LibraryPanelFactory.hpp>
#include <Library/Photos/Source.hpp>
#include <Library/ProcessWidget.hpp>
#include <Library/ToxSam/Source.hpp>

#include <score/plugins/FactorySetup.hpp>

score_plugin_library::score_plugin_library()
{
#if defined(SCORE_STATIC_PLUGINS)
  Q_INIT_RESOURCE(discover_model_catalog);
#endif
}

score_plugin_library::~score_plugin_library() { }

std::vector<std::unique_ptr<score::InterfaceListBase>>
score_plugin_library::factoryFamilies()
{
  return make_ptr_vector<
      score::InterfaceListBase, Library::LibraryInterfaceList, Library::ContentSourceList,
      Library::External::TabFactoryList>();
}
std::vector<score::InterfaceBase*> score_plugin_library::guiFactories(
    const score::GUIApplicationContext& ctx, const score::InterfaceKey& key) const
{
  return instantiate_factories<
      score::ApplicationContext,
      FW<score::PanelDelegateFactory, Library::UserPanelFactory,
         Library::ProjectPanelFactory, Library::ProcessPanelFactory>,
      FW<Library::LibraryInterface, Library::LibraryDocumentLoader,
         Library::PresetLibraryHandler>,
      FW<Library::ContentSource, Library::MetSource, Library::UnsplashSource, Library::PexelsSource,
         Library::ToxSamSource, Library::ObjaverseSource>,
      FW<Library::External::TabFactory, Library::External::UnsplashTabFactory,
         Library::External::PexelsTabFactory>,
      FW<score::SettingsDelegateFactory, Library::Settings::Factory,
         Library::External::Factory>>(ctx, key);
}

#include <score/plugins/PluginInstances.hpp>
SCORE_EXPORT_PLUGIN(score_plugin_library)
