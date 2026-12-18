#include "score_plugin_freesound.hpp"

#include <Freesound/Browser.hpp>
#include <Freesound/ClientPreferences.hpp>
#include <Freesound/Original.hpp>
#include <Library/ContentSource.hpp>

#include <score/plugins/FactorySetup.hpp>
#include <score_plugin_library.hpp>
#include <score_plugin_audio.hpp>

namespace Freesound
{
class Source final : public Library::ContentSource
{
  SCORE_CONCRETE("31e3b9dd-22b1-43bc-ab9d-678075928d18")
public:
  QString name() const override { return QStringLiteral("Freesound"); }
  QString description() const override
  {
    return QObject::tr(
        "Search sound recordings, listen to previews and import original audio with "
        "credits.");
  }
  QUrl homepage() const override
  {
    return QUrl{QStringLiteral("https://freesound.org/")};
  }
  QWidget*
  makeBrowser(const score::GUIApplicationContext& ctx, QWidget* parent) const override
  {
    return new Browser{ctx, parent};
  }
  Library::MediaCredit mediaCreditForFile(
      const QString& file, const QString& root, std::stop_token stop) const override
  {
    return Original::mediaCreditForFile(file, root, stop);
  }
};
}

std::vector<score::PluginKey> score_plugin_freesound::required() const
{
  return {score_plugin_library::static_key(), score_plugin_audio::static_key()};
}

std::vector<score::InterfaceBase*> score_plugin_freesound::guiFactories(
    const score::GUIApplicationContext& ctx, const score::InterfaceKey& key) const
{
  return instantiate_factories<
      score::GUIApplicationContext, FW<Library::ContentSource, Freesound::Source>,
      FW<Library::External::TabFactory, Freesound::ClientPreferencesFactory>>(ctx, key);
}

#include <score/plugins/PluginInstances.hpp>
SCORE_EXPORT_PLUGIN(score_plugin_freesound)
