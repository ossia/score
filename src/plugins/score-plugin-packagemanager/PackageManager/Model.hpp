#pragma once
#include <score/plugins/settingsdelegate/SettingsDelegateModel.hpp>

#include <QDir>
#include <QItemSelectionModel>
#include <QNetworkAccessManager>

#include <PackageManager/Downloads.hpp>
#include <PackageManager/PluginItemModel.hpp>

#include <score_plugin_packagemanager_export.h>

#include <functional>

namespace PM
{
class BlacklistCommand;

class SCORE_PLUGIN_PACKAGEMANAGER_EXPORT PluginSettingsModel
    : public score::SettingsDelegateModel
{
  W_OBJECT(PluginSettingsModel)

public:
  PluginSettingsModel(
      const UuidKey<score::SettingsDelegateFactory>& k, QSettings& set,
      const score::ApplicationContext& ctx);
  ~PluginSettingsModel();

  void refresh();
  void requestInformation(QUrl url);

  void installAddon(const Package& addon);
  void installLibrary(const Package& addon);
  void installSDK();
  void installSDKFrom(const QUrl& url);

  void handleAddonList(const QJsonObject&);
  void handleAddon(const QJsonObject&);
  void on_message(QNetworkReply* rep);
  void firstTimeLibraryDownload();
  //! Installs the default library from its repository, without the package list.
  void downloadDefaultLibrary();
  void checkAll();

  void show_progress() W_SIGNAL(show_progress);
  void update_progress(double v) W_SIGNAL(update_progress, v);
  void reset_progress() W_SIGNAL(reset_progress);
  void set_info() W_SIGNAL(set_info);
  void progress_from_bytes(qint64 received, qint64 total)
      W_SIGNAL(progress_from_bytes, received, total);
  void information(QString title, QString description)
      E_SIGNAL(SCORE_PLUGIN_PACKAGEMANAGER_EXPORT, information, title, description);
  void warning(QString title, QString description)
      E_SIGNAL(SCORE_PLUGIN_PACKAGEMANAGER_EXPORT, warning, title, description);

  void onSDKFailure(const QUrl& url, const QString& err);
  void downloadPackage(
      const Package& addon, const QString& installPath,
      std::function<QString(const QString& destination)> installed);
  //! What there is to say more than that it is installed
  QString on_packageInstallSuccess(const Package& addon, const QString& destination);
  void on_packageInstallFailure(const Package& addon, const QString& error);

  LocalPackagesModel localPlugins;
  RemotePackagesModel remotePlugins;
  QItemSelectionModel remoteSelection;

  QNetworkAccessManager mgr;
  Downloads m_downloads;
  int m_addonsToRetrieve = 0;
  bool m_firstTimeCheck{false};
};
}
