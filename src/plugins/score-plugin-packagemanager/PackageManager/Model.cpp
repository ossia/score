// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "Model.hpp"

#include <Library/LibrarySettings.hpp>
#include <Library/SupportPackages.hpp>
#include <Library/Panel/LibraryPanelDelegate.hpp>
#include <Library/ProcessWidget.hpp>

#include <core/document/DefaultLibrary.hpp>
#include <core/presenter/CoreApplicationPlugin.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegateModel.hpp>
#include <score/widgets/MessageBox.hpp>
#include <score/widgets/Notifications.hpp>

#include <core/application/ApplicationSettings.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QSet>
#include <QSettings>
#include <QStandardItemModel>
#include <QStringList>
#include <QTimer>
#include <QVariant>

#include <PackageManager/FileDownloader.hpp>
#include <PackageManager/Install.hpp>

#include <score_git_info.hpp>
#include <wobjectimpl.h>
W_OBJECT_IMPL(PM::PluginSettingsModel)
namespace PM
{
static int64_t sizeToInt(QString s) noexcept
{
  int64_t mult = 1;
  if(s.endsWith('K', Qt::CaseInsensitive)) {
    mult = 1024;
    s.resize(s.size() - 1);
  }
  else if(s.endsWith('M', Qt::CaseInsensitive)) {
    mult = 1024 * 1024;
    s.resize(s.size() - 1);
  }
  else if(s.endsWith('G', Qt::CaseInsensitive)) {
    mult = 1024 * 1024 * 1024;
    s.resize(s.size() - 1);
  }
  return mult * s.trimmed().toDouble();
}

PluginSettingsModel::PluginSettingsModel(
    const UuidKey<score::SettingsDelegateFactory>& k, QSettings& set,
    const score::ApplicationContext& ctx)
    : score::SettingsDelegateModel{k, nullptr}
    , localPlugins{ctx}
    , remoteSelection{&remotePlugins}
{
  connect(
      &mgr, &QNetworkAccessManager::finished, this, &PluginSettingsModel::on_message);

  // Replaced by the package list's version once it has been fetched.
  score::DefaultLibrary::instance().setInstaller([this] { downloadDefaultLibrary(); });

  connect(
      &m_downloads, &Downloads::progress, this,
      &PluginSettingsModel::progress_from_bytes);
  connect(&m_downloads, &Downloads::progressOf, this, [](const QString& key, qint64 a, qint64 b) {
    if(key == score::DefaultLibrary::key().toString())
      score::DefaultLibrary::instance().setProgress(a, b);
  });
  connect(&m_downloads, &Downloads::finished, this, &PluginSettingsModel::reset_progress);

  if(ctx.applicationSettings.gui)
    QTimer::singleShot(3000, this, &PluginSettingsModel::refresh);
}

PluginSettingsModel::~PluginSettingsModel()
{
  score::DefaultLibrary::instance().setInstaller({});
}

void PluginSettingsModel::refresh()
{
  // score::question() is a QDialog::exec(): with nobody to answer it, it never
  // returns.
  if(!score::interactiveSession())
    return;
  QNetworkRequest rqst{QUrl(
      "https://raw.githubusercontent.com/ossia/score-packages/refs/heads/"
      "master/addons.json")};
  mgr.get(rqst);
}

void PluginSettingsModel::handleAddonList(const QJsonObject& obj)
{
  show_progress();
  auto arr = obj["addons"].toArray();
  m_addonsToRetrieve = arr.size();
  int delay = 0;
  for(QJsonValue elt : arr)
  {
    QTimer::singleShot(
        delay, this, [this, url = QUrl(elt.toString())] { requestInformation(url); });
    delay += 16;
  }
}

void PluginSettingsModel::handleAddon(const QJsonObject& obj)
{
  RemotePackagesModel* model = &remotePlugins;

  if(m_addonsToRetrieve == (std::ssize(model->m_vec) + 1) || m_addonsToRetrieve <= 0)
    reset_progress();
  else
    update_progress(double(std::ssize(model->m_vec) + 1) / m_addonsToRetrieve);

  auto addon = Package::fromJson(obj);
  if(!addon)
    return;

  auto& add = *addon;

  if(add.uuid() == score::DefaultLibrary::key())
  {
    auto& lib = score::DefaultLibrary::instance();
    lib.setInstaller([this, pkg = add] { installLibrary(pkg); });
    lib.setAvailable(add.version, sizeToInt(add.size));
  }

  // Load images
  if(!add.smallImagePath.isEmpty())
  {
    // c.f. https://wiki.qt.io/Download_Data_from_URL
    auto dl = new score::FileDownloader{QUrl{add.smallImagePath}};
    connect(dl, &score::FileDownloader::downloaded, this, [=](QByteArray arr) {
      model->updateAddon(
          add.key, [=](Package& add) { add.smallImage.loadFromData(arr); });

      dl->deleteLater();
    });
  }

  if(!add.largeImagePath.isEmpty())
  {
    // c.f. https://wiki.qt.io/Download_Data_from_URL
    auto dl = new score::FileDownloader{QUrl{add.largeImagePath}};
    connect(dl, &score::FileDownloader::downloaded, this, [=](QByteArray arr) {
      model->updateAddon(
          add.key, [=](Package& add) { add.largeImage.loadFromData(arr); });

      dl->deleteLater();
    });
  }

  model->addAddon(std::move(add));
}

void PluginSettingsModel::on_message(QNetworkReply* rep)
{
  auto res = rep->readAll();
  auto json = QJsonDocument::fromJson(res).object();

  if(json.contains("addons"))
  {
    handleAddonList(json);
  }
  else if(json.contains("name"))
  {
    handleAddon(json);
  }
  else
  {
    qDebug() << rep->request().url().toString() << ' ' << res;
    reset_progress();
  }
  rep->deleteLater();

  if(!m_firstTimeCheck)
  {
    m_firstTimeCheck = true;
    QTimer::singleShot(1000, this, &PluginSettingsModel::firstTimeLibraryDownload);
  }
}

void PluginSettingsModel::firstTimeLibraryDownload()
{
  if(!score::interactiveSession())
    return;

  auto& defaultLibrary = score::DefaultLibrary::instance();
  if(defaultLibrary.installedVersion() < 0)
  {
    // The start screen shows it with its install action.
    if(defaultLibrary.offeredInView())
      return;

    score::notify(
        {.id = QStringLiteral("package.default"),
         .title = tr("The default library is not installed"),
         .text = tr("It provides the templates, presets and media used by the examples. "
                    "It can also be installed later from the Packages settings."),
         .actions
         = {{tr("Download it"), [] { score::DefaultLibrary::instance().install(); }}},
         .kind = score::NotificationKind::Information,
         .stays = true});
  }
  else
  {
    checkAll();
  }
}

//! A card for what could not be downloaded, with a way to try again
static void
notifyDownloadFailure(const QString& name, const QString& error, std::function<void()> retry)
{
  score::notify(
      {.id = Downloads::failureNotification(name),
       .title = QObject::tr("%1 could not be installed").arg(name),
       .text = error,
       .actions = {{QObject::tr("Try again"), std::move(retry)}},
       .kind = score::NotificationKind::Error});
}

//! Empty when it was cancelled
static void defaultLibraryFailed(const QString& error)
{
  auto& lib = score::DefaultLibrary::instance();
  // The view shows the error, with an action to try again.
  const bool shown = lib.reportedInView();
  if(error.isEmpty())
    lib.setCancelled();
  else
    lib.setFinished(false, error);
  if(!shown && !error.isEmpty())
    notifyDownloadFailure(
        QObject::tr("Default library"), error,
        [] { score::DefaultLibrary::instance().install(); });
}

void PluginSettingsModel::downloadDefaultLibrary()
{
  if(m_downloads.running(score::DefaultLibrary::key().toString()))
    return;
  const auto& lib = score::GUIAppContext().settings<Library::Settings::Model>();
  const QString lib_folder = lib.getDefaultLibraryPath();
  const QString incoming
      = QDir{lib.getPackagesPath()}.absoluteFilePath(".incoming-default");
  if(QDir dir{incoming}; dir.exists())
    dir.removeRecursively();
  QDir{}.mkpath(incoming);

  m_downloads.start(
      {.key = score::DefaultLibrary::key().toString(),
       .name = tr("Default library"),
       .url = QUrl{"https://github.com/ossia/score-user-library/archive/master.zip"},
       .destination = incoming,
       .install = [incoming, lib_folder](
                      const std::vector<QString>& res) -> std::optional<QString> {
    auto& lib = score::GUIAppContext().settings<Library::Settings::Model>();
    if(QString err; !moveExtractedPackage(incoming, res, lib_folder, err))
    {
      QDir{incoming}.removeRecursively();
      defaultLibraryFailed(err);
      return std::nullopt;
    }

    lib.rescanLibrary();
    score::DefaultLibrary::instance().setFinished(true);
    return QString{};
  },
       .failed = [incoming](const QString& err) {
    QDir{incoming}.removeRecursively();
    defaultLibraryFailed(err);
  },
       .shownElsewhere = [] { return score::DefaultLibrary::instance().reportedInView(); }});
}

void PluginSettingsModel::checkAll()
{
  auto local_model = &localPlugins;
  auto remote_model = &remotePlugins;

  std::vector<Package*> to_update;
  for(auto& addon : local_model->addons())
  {
    auto key = addon.key;
    auto it = ossia::find_if(
        remote_model->addons(), [&](auto& pkg) { return pkg.key == addon.key; });
    if(it == remote_model->addons().end())
    {
      qDebug() << "Addon " << addon.name << "not found on the server!";
      continue;
    }

    if(it->version <= addon.version)
      continue;

    to_update.push_back(&*it);
  }

  auto& ctx = score::GUIAppContext();
  auto* library = ctx.findPanel<Library::ProcessPanel>();
  if(!library)
    return;

  if(to_update.empty())
  {
    library->processWidget().setNotice({});
    return;
  }

  // The packages this is about are the ones the library lists, so the message
  // belongs where the user is looking at them rather than in a box in front of
  // whatever they were doing.
  QStringList names;
  names.reserve(to_update.size());
  for(auto pkg : to_update)
    names.push_back(pkg->name);

  const auto text = tr("%1 can be updated. <a href=\"packages\">Update</a>")
                        .arg(names.join(QStringLiteral(", ")));

  library->processWidget().setNotice(text, [&ctx] {
    if(auto* core = ctx.findGuiApplicationPlugin<score::CoreApplicationPlugin>())
      core->openSettingsPage(tr("Packages"));
  });
}

void PluginSettingsModel::requestInformation(QUrl url)
{
  QNetworkRequest rqst{url};
  mgr.get(rqst);
}

void PluginSettingsModel::installAddon(const Package& addon)
{
  const auto& lib = score::AppContext().settings<Library::Settings::Model>();
  const QString& installPath
      = addon.kind == "support" ? lib.getSupportPath() : lib.getPackagesPath();

  downloadPackage(addon, installPath, [this, addon](const QString& destination) {
    information(
        tr("Addon downloaded"),
        tr("The addon %1 has been successfully installed in :\n"
           "%2\n\n"
           "It will be built and enabled shortly.\nCheck the message "
           "console for errors if nothing happens.")
            .arg(addon.name)
            .arg(destination));
    return tr("It is built then enabled. The Message log has the errors, if any.");
  });
}

void PluginSettingsModel::installSDK()
{
  auto platform = score::addonArchitecture();

  installSDKFrom(
      QString("https://github.com/ossia/score/releases/download/%1/sdk-%2.zip")
          .arg(SCORE_TAG)
          .arg(platform));
}

void PluginSettingsModel::installSDKFrom(const QUrl& url)
{
  if(m_downloads.running(QStringLiteral("sdk")))
    return;

  // Extracted aside: half of an SDK would be taken for a whole one
  const QDir sdks{
      score::AppContext().settings<Library::Settings::Model>().getSDKPath()};
  const QString sdk_path = sdks.absoluteFilePath(SCORE_TAG_NO_V);
  const QString incoming = sdks.absoluteFilePath(
      QStringLiteral(".incoming-") + QStringLiteral(SCORE_TAG_NO_V));
  if(QDir dir{incoming}; dir.exists())
    dir.removeRecursively();
  QDir{}.mkpath(incoming);

  m_downloads.start(
      {.key = QStringLiteral("sdk"),
       .name = tr("SDK"),
       .url = url,
       .destination = incoming,
       .install = [this, url, incoming,
                   sdk_path](const std::vector<QString>&) -> std::optional<QString> {
    // Without the list of its files: the single folder it has, usr, is kept
    if(QString err; !moveExtractedPackage(incoming, {}, sdk_path, err))
    {
      QDir{incoming}.removeRecursively();
      onSDKFailure(url, err);
      return std::nullopt;
    }

    information(
        tr("SDK downloaded"),
        tr("The SDK has been successfully installed in the user library."));

    set_info();
    return QString{};
  },
       .failed = [this, url, incoming](const QString& err) {
    QDir{incoming}.removeRecursively();
    onSDKFailure(url, err);
  }});
}

void PluginSettingsModel::onSDKFailure(const QUrl& url, const QString& err)
{
  if(err.isEmpty())
    return;
  warning(
      tr("Download failed"), tr("The SDK could not be downloaded.\n\n%1").arg(err));
  notifyDownloadFailure(tr("SDK"), err, [this, url] { installSDKFrom(url); });
}

void PluginSettingsModel::installLibrary(const Package& addon)
{
  const auto& lib = score::AppContext().settings<Library::Settings::Model>();
  const QString& installPath
      = addon.kind == "support" ? lib.getSupportPath() : lib.getPackagesPath();

  downloadPackage(addon, installPath, [this, addon](const QString& destination) {
    return on_packageInstallSuccess(addon, destination);
  });
}

// Archives are extracted in a scratch folder of their own: what they contain
// at their top level, hidden entries included, is only knowable afterwards.
void PluginSettingsModel::downloadPackage(
    const Package& addon, const QString& installPath,
    std::function<QString(const QString&)> installed)
{
  const QString key = addon.uuid().toString();
  const QDir installDir{installPath};
  const QString destination = installDir.absoluteFilePath(addon.raw_name);
  const QString incoming = installDir.absoluteFilePath(".incoming-" + addon.raw_name);

  // Two installs at once would share their folder
  if(m_downloads.running(key) || m_downloads.extractsIn(incoming))
    return;

  if(addon.files.empty())
  {
    reset_progress();
    if(addon.uuid() == score::DefaultLibrary::key())
      score::DefaultLibrary::instance().setFinished(false, tr("Nothing to download"));
    return;
  }

  if(QDir dir{incoming}; dir.exists())
    dir.removeRecursively();

  if(!QDir{}.mkpath(incoming))
  {
    on_packageInstallFailure(addon, tr("Could not create %1").arg(incoming));
    return;
  }

  const auto sz_bytes = sizeToInt(addon.size);
  const bool isDefault = addon.uuid() == score::DefaultLibrary::key();
  int index = 0;
  for(const auto& f : addon.files)
  {
    m_downloads.start(
        {.key = index == 0 ? key : key + QString::number(index),
         .name = addon.name,
         .kind = addon.kind,
         .url = f,
         .destination = incoming,
         .expected = sz_bytes,
         .install = [this, addon, incoming, destination, installed,
                     last = index + 1 == int(addon.files.size())](
                        const std::vector<QString>& res) -> std::optional<QString> {
      // The last archive replaces the others: until it is there, the version
      // already installed stays
      if(!last)
      {
        QDir{incoming}.removeRecursively();
        QDir{}.mkpath(incoming);
        return QString{};
      }

      if(QString err; !moveExtractedPackage(incoming, res, destination, err))
      {
        QDir{incoming}.removeRecursively();
        on_packageInstallFailure(addon, err);
        return std::nullopt;
      }

      return installed(destination);
    },
         .failed = [this, addon, incoming](const QString& err) {
      // What was extracted before the failure is not a package: left there, it
      // would be loaded as a folder put in support/ by hand.
      QDir{incoming}.removeRecursively();
      on_packageInstallFailure(addon, err);
    },
         .shownElsewhere = [isDefault] {
      return isDefault && score::DefaultLibrary::instance().reportedInView();
    }});
    index++;
  }
}

QString PluginSettingsModel::on_packageInstallSuccess(
    const Package& addon, const QString& destination)
{
  QDir dir{destination};

  {
    QFile f{dir.absoluteFilePath("package.json")};
    if(f.open(QIODevice::WriteOnly))
    {
      QJsonObject obj;
      obj["name"] = addon.name;
      obj["raw_name"] = addon.raw_name;
      obj["version"] = addon.version;
      obj["kind"] = addon.kind;
      obj["url"] = addon.url;
      obj["short"] = addon.shortDescription;
      obj["long"] = addon.longDescription;
      obj["size"] = addon.size;
      // TODO images
      obj["key"] = QString{score::uuids::toByteArray(addon.key.impl())};

      f.write(QJsonDocument{obj}.toJson());
    }
  }

  // An update: the previous version may sit in another folder (packages were not
  // always installed under the same name), and is no use next to this one.
  const auto& lib = score::AppContext().settings<Library::Settings::Model>();
  removeOtherInstalls(
      addon.uuid(), destination, {lib.getPackagesPath(), lib.getSupportPath()});

  bool reportedInView = false;
  if(addon.uuid() == score::DefaultLibrary::key())
  {
    auto& defaultLibrary = score::DefaultLibrary::instance();
    reportedInView = defaultLibrary.reportedInView();
    score::GUIAppContext().settings<Library::Settings::Model>().rescanLibrary();
    defaultLibrary.setFinished(true);
  }

  QString remark;
  if(addon.kind == "support" && Library::isSupportPackageLoaded(addon.uuid()))
  {
    // A previous version's libraries are loaded in this process (an update, or a
    // reinstall after an uninstall), and loading the new ones next to them would
    // mix two versions of the same library.
    information(
        tr("Package updated"),
        tr("The package %1 has been updated.\nRestart score to use the new version.")
            .arg(addon.name));
    remark = tr("Restart score to use the new version of %1.").arg(addon.name);
  }
  else
  {
    if(addon.kind == "support")
      Library::loadSupportPackages(lib.getSupportPath());

    if(!reportedInView)
      information(
          tr("Package downloaded"),
          tr("The package %1 has been successfully installed in the user library.")
              .arg(addon.name));
  }

  localPlugins.registerAddon(dir.absolutePath());
  set_info();
  return remark;
}

void PluginSettingsModel::on_packageInstallFailure(
    const Package& addon, const QString& error)
{
  if(addon.uuid() == score::DefaultLibrary::key())
  {
    auto& defaultLibrary = score::DefaultLibrary::instance();
    const bool reportedInView = defaultLibrary.reportedInView();
    if(error.isEmpty())
      defaultLibrary.setCancelled();
    else
      defaultLibrary.setFinished(false, error);
    // The view shows the error, with an action to try again.
    if(reportedInView)
      return;
  }
  if(error.isEmpty())
    return;
  // What went wrong, not just that something did: a package that fails to
  // download on one machine and not another is only diagnosable from here.
  warning(
      tr("Download failed"),
      tr("The package %1 could not be downloaded.\n\n%2").arg(addon.name).arg(error));
  notifyDownloadFailure(addon.name, error, [this, addon] {
    if(addon.kind == "addon" || addon.kind == "nodes")
      installAddon(addon);
    else
      installLibrary(addon);
  });
}
}
