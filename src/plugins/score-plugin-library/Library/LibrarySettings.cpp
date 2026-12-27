#include <Library/LibrarySettings.hpp>
#include <Library/SupportPackages.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Command.hpp>
#include <score/command/Dispatchers/ICommandDispatcher.hpp>
#include <score/command/SettingsCommand.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/FormWidget.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/SetIcons.hpp>

#include <core/application/ApplicationSettings.hpp>

#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QFormLayout>
#include <QLineEdit>
#include <QStandardPaths>

#include <wobjectimpl.h>

W_OBJECT_IMPL(Library::Settings::View)
W_OBJECT_IMPL(Library::Settings::Model)

namespace Library::Settings
{

namespace Parameters
{
SETTINGS_PARAMETER_IMPL(RootPath){QStringLiteral("Library/RootPath"), ""};
SETTINGS_PARAMETER_IMPL(PresetFiles){QStringLiteral("Library/PresetFiles"), "Ask"};

static auto list()
{
  return std::tie(RootPath, PresetFiles);
}
}

static void initUserLibrary(const QDir& userlib)
{
  userlib.mkpath("./medias");
  userlib.mkpath("./presets");
  userlib.mkpath("./devices");
  userlib.mkpath("./cues");
  userlib.mkpath("./snippets");
}

Model::Model(
    const UuidKey<score::SettingsDelegateFactory>& k, QSettings& set,
    const score::ApplicationContext& ctx)
    : score::SettingsDelegateModel{k, nullptr}
{
  score::setupDefaultSettings(set, Parameters::list(), *this);
  if(m_RootPath.isEmpty())
  {
    // Note : not done in the SETTINGS_PARAMETER_IMPL as it does not work well due to
    // being init before main()
    setRootPath(score::defaultLibraryRootPath());
  }

  for(auto& path : {getPackagesPath(), getUserLibraryPath()})
  {
    QDir{path}.mkpath(".");
  }
  initUserLibrary(getUserLibraryPath());

  // Folders the package manager could not remove while they were in use, and
  // what interrupted installs left.
  for(const QString& root : {getPackagesPath(), getSupportPath()})
  {
    removeMarkedPackageFolders(root);
    removeInterruptedInstalls(root);
  }

  // Make the native libraries shipped by "support" packages loadable by the addons.
  loadSupportPackages(getSupportPath());
}

QString Model::getPackagesPath() const noexcept
{
  return m_RootPath + "/packages";
}

QString Model::getDefaultLibraryPath() const noexcept
{
  return m_RootPath + "/packages/default";
}

QString Model::getUserLibraryPath() const noexcept
{
  return m_RootPath + "/packages/user";
}

QString Model::getUserPresetsPath() const noexcept
{
  return m_RootPath + "/packages/user/presets";
}

QString Model::getSDKPath() const noexcept
{
  return m_RootPath + "/sdk";
}

QString Model::getSupportPath() const noexcept
{
  return m_RootPath + "/support";
}

QStringList Model::getIncludePaths() const noexcept
{
  QStringList ret;

  // Add everything in the current project folder
  // FIXME!

  // Add everything in the user lib
  {
    QString defaultLibPath = getUserLibraryPath() + QDir::separator() + "scripts"
                             + QDir::separator() + "include";
    if(QFileInfo fi(defaultLibPath); fi.isDir())
    {
      ret.push_back(fi.canonicalFilePath());
    }
  }

  // Add everything in the custom packages
  {
    QDirIterator dir{getPackagesPath(), QDirIterator::FollowSymlinks};

    while(dir.hasNext())
    {
      dir.next();
      if(dir.fileInfo().isDir())
      {
        QDir d{dir.filePath() + QDir::separator() + "library"};
        if(d.exists() && !d.isEmpty())
        {
          ret.push_back(d.canonicalPath());
        }
      }
    }
  }

  // Add everything in the default package
  {
    QString defaultLibPath = getDefaultLibraryPath() + QDir::separator() + "Scripts"
                             + QDir::separator() + "include";
    if(QFileInfo fi(defaultLibPath); fi.isDir())
    {
      ret.push_back(fi.canonicalFilePath());
    }
  }

  // Custom helper env var if needed
  if(auto paths = qEnvironmentVariable("SCORE_ADDITIONAL_SCRIPT_INCLUDE_PATHS");
     !paths.isEmpty())
  {
    auto p = paths.split(QDir::listSeparator());
    p.removeAll("");
    for(auto& path : p)
    {
      ret.push_back(std::move(path));
    }
  }

  return ret;
}

SCORE_SETTINGS_PARAMETER_CPP(QString, Model, RootPath)
SCORE_SETTINGS_PARAMETER_CPP(QString, Model, PresetFiles)

Presenter::Presenter(Model& m, View& v, QObject* parent)
    : score::GlobalSettingsPresenter{m, v, parent}
{
  SETTINGS_PRESENTER(RootPath);
  SETTINGS_PRESENTER(PresetFiles);
}

QString Presenter::settingsName()
{
  return tr("Library");
}

QIcon Presenter::settingsIcon()
{
  return makeIcons(
      QStringLiteral(":/icons/settings_library_on.png"),
      QStringLiteral(":/icons/settings_library_off.png"),
      QStringLiteral(":/icons/settings_library_off.png"));
}

View::View()
{
  m_widg = new score::FormWidget{tr("Library")};

  auto lay = m_widg->layout();

  SETTINGS_UI_PATH_SETUP("Default Path", RootPath);

  m_PresetFiles = new QComboBox{m_widg};
  m_PresetFiles->addItem(tr("Ask"), QStringLiteral("Ask"));
  m_PresetFiles->addItem(tr("Copy them with the preset"), QStringLiteral("Copy"));
  m_PresetFiles->addItem(tr("Keep them where they are"), QStringLiteral("Keep"));
  score::setHelp(
      m_PresetFiles,
      tr("When a preset, a snippet or a layer is saved, what to do with the files it "
         "uses that are neither beside it nor in the library."));
  lay->addRow(tr("Files of saved presets"), m_PresetFiles);
  connect(m_PresetFiles, &QComboBox::currentIndexChanged, this, [this](int i) {
    PresetFilesChanged(m_PresetFiles->itemData(i).toString());
  });
}

SETTINGS_UI_PATH_IMPL(RootPath)
SETTINGS_UI_COMBOBOX_IMPL(PresetFiles)
QWidget* View::getWidget()
{
  return m_widg;
}
}

namespace Library
{
bool isUserLibraryFile(const QString& path)
{
  if(path.isEmpty())
    return false;
  const QString user = QDir::cleanPath(
      score::GUIAppContext().settings<Library::Settings::Model>().getUserLibraryPath());
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
  constexpr auto cs = Qt::CaseInsensitive;
#else
  constexpr auto cs = Qt::CaseSensitive;
#endif
  return QDir::cleanPath(QFileInfo{path}.absoluteFilePath()).startsWith(user + "/", cs);
}
}
