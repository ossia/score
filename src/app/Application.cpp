// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "Application.hpp"

#include <score/application/ApplicationServices.hpp>
#include <score/command/Validity/ValidityChecker.hpp>
#include <score/model/Identifier.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/X11CursorScale.hpp>
#include <score/widgets/CursorTheme.hpp>
#include <score/model/path/ObjectIdentifier.hpp>
#include <score/plugins/application/GUIApplicationPlugin.hpp>
#include <score/plugins/application/NetworkSessionInterface.hpp>
#include <score/plugins/documentdelegate/DocumentDelegateFactory.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegateModel.hpp>
#include <score/selection/Selection.hpp>
#include <score/tools/Debug.hpp>
#include <score/tools/IdentifierGeneration.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/Pixmap.hpp>

#include <core/application/ApplicationRegistrar.hpp>
#include <core/application/OpenDocumentsFile.hpp>
#include <core/application/SafeQApplication.hpp>
#include <core/document/DocumentBackups.hpp>
#include <core/document/DocumentModel.hpp>
#include <core/presenter/DocumentManager.hpp>
#include <core/presenter/Presenter.hpp>
#include <core/view/Window.hpp>

#include <ossia/context.hpp>

#include <ossia-qt/qt_logger.hpp>

#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFontDatabase>
#include <QKeyEvent>
#include <QLabel>
#include <QOpenGLContext>
#include <QPainter>
#include <QPushButton>
#include <QStandardPaths>
#include <QStyleHints>
#include <QUrl>
#include <qconfig.h>
#include <qobjectdefs.h>

#if defined(QT_FEATURE_thread)
#if QT_FEATURE_thread == 1
#include <QThreadPool>
#endif
#endif

#include <score/gfx/Vulkan.hpp>
#if QT_HAS_VULKAN && __has_include(<QVulkanInstance>)
#include <QVulkanInstance>
#endif

#include <spdlog/sinks/stdout_sinks.h>
#include <spdlog/spdlog.h>

#if defined(SCORE_STATIC_PLUGINS)
#include <score_static_plugins.hpp>
#endif

#include <wobjectimpl.h>
W_OBJECT_IMPL(Application)

#if defined(SCORE_SOURCE_DIR)
#include <QFileSystemWatcher>
#endif

// Always built; only shown by itself at startup outside debug builds.
#if !defined(SCORE_DEBUG)
#define SCORE_SPLASH_SCREEN 1
#endif
#include <phantom/phantomstyle.h>

#include "StartScreen.hpp"

namespace score
{
class DocumentModel;

//! Must run after QApplication::setStyle(), which resets the widget font hash.
//!
//! Not through score::Skin::instance(): this runs before the application
//! context the Skin constructor dereferences. The Skin owns the re-apply.
static void setupApplicationFont()
{
  score::setupApplicationFont(score::defaultApplicationFont());
}

static void setQApplicationSettings(QApplication& m_app)
{
  // For release builds against a debug Qt, we build qt without any style plug-in.
  // Sadly Qt asserts so wh have to simulate the loading of a plugin (see above).
  // For older Qts we won't be debugging anyways and will be linking against distro Qt versions so we just set the style
  // manually
  m_app.setStyle(new score::ApplicationStyle{new PhantomStyle});

  // Not through score::Skin::instance(): this runs before the application
  // context the Skin constructor dereferences, and the Skin reseeds from the
  // palette left here.
  auto pal = qApp->palette();
  score::applyDefaultPalette(pal);
  qGuiApp->setPalette(pal);
}

} // namespace score

namespace
{
bool runningUnderAnUISession() noexcept
{
  const auto platform = qgetenv("QT_QPA_PLATFORM");
  if(platform == "minimal")
  {
    return false;
  }

  // Win32 and macOS always have a graphical session
#if defined(WIN32) || defined(__APPLE__)
  return true;
#else
  if(!qEnvironmentVariableIsEmpty("DISPLAY"))
    return true;
  if(!qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY"))
    return true;
  if(qgetenv("XDG_SESSION_TYPE") != "tty")
    return true;
  if(platform.contains("gl") || platform.contains("vkkhr")
     || platform.contains("linuxfb") || platform.contains("vnc")
     || platform.contains("offscreen"))
    return true;
  return false;
#endif
}

QCoreApplication*
createApplication(const score::ApplicationSettings& set, int& argc, char** argv)
{
  if(set.gui || !set.ui.isEmpty())
  {
    return new SafeQApplication{argc, argv};
  }
  else
  {
    if(runningUnderAnUISession())
      return new QGuiApplication{argc, argv};
    else
      return new QCoreApplication{argc, argv};
  }
}
}

// The zoom of the user interface settings, applied through Qt's scale factor
// unless the environment already sets one.
static void setupGraphicalZoom()
{
  double zoom = 1.;
  if(qEnvironmentVariableIsSet("QT_SCALE_FACTOR"))
  {
    zoom = qEnvironmentVariable("QT_SCALE_FACTOR").toDouble();
    if(!(zoom > 0.))
      zoom = 1.;
  }
  else
  {
    QSettings s;
    if(s.contains("Skin/Zoom"))
    {
      zoom = s.value("Skin/Zoom").toDouble();
      if(zoom != 1.)
      {
        zoom = qBound(score::minimumGlobalScaleFactor, zoom, 10.);
        qputenv("QT_SCALE_FACTOR", QString("%1").arg(zoom).toLatin1());
        qputenv("QT_SCALE_FACTOR_ROUNDING_POLICY", "PassThrough");
      }
    }
  }
  score::setupX11CursorScale(zoom);
  score::CursorTheme::setStartupZoom(zoom);
}

Application::Application(int& argc, char** argv)
    : QObject{nullptr}
{
  m_instance = this;

  QStringList l;
  for(int i = 0; i < argc; i++)
    l.append(QString::fromUtf8(argv[i]));
  appSettings.parse(l, argc, argv);

  score::setQApplicationMetadata();

  setupGraphicalZoom();

  m_app = createApplication(appSettings, argc, argv);

#if defined(QT_FEATURE_thread)
#if QT_FEATURE_thread == 1
  this->thread()->setPriority(QThread::Priority::TimeCriticalPriority);
  QThreadPool::globalInstance()->setMaxThreadCount(2);
  QThreadPool::globalInstance()->setThreadPriority(QThread::Priority::HighPriority);
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
  QThreadPool::globalInstance()->setServiceLevel(QThread::QualityOfService::High);
#endif
#endif
#endif
}

Application::Application(
    const score::ApplicationSettings& appSettings, int& argc, char** argv)
    : QObject{nullptr}
    , appSettings(appSettings)
{
  m_instance = this;
  score::setQApplicationMetadata();

  setupGraphicalZoom();

  m_app = createApplication(appSettings, argc, argv);
}

Application::~Application()
{
  this->setParent(nullptr);
  m_settings.teardownView();
  // FIXME projectSettings?

  // Presenter before view, and the order matters: score::DocumentView is a
  // QObject child of the main window, not of its Document (Document.cpp passes
  // `parentview` to the DocumentView constructor). So `delete m_view` first
  // destroys every
  // ScenarioDocumentView -- and with it the by-value ScenarioScene, the
  // BaseGraphicsObject and the ProcessGraphicsView -- while the matching
  // ScenarioDocumentPresenter is still alive under m_presenter.
  // ~ScenarioDocumentPresenter then runs against freed memory:
  // ~CentralNodalDisplay does `parent.view().view().autoScrollHandler = {}`,
  // and ScenarioDocumentView::view() is `return *m_view` on a QPointer read
  // out of the freed block, then deletes a NodalIntervalView whose parent item
  // and scene are already gone. `delete m_miniLayer` two statements earlier
  // frees a MiniScenarioView that QGraphicsScene::clear() already deleted.
  //
  // ~Document states the same order and explains it -- presenter, then view,
  // then model -- and deleting the presenter first lets that run with the
  // window still standing. It is also the order MinimalGUIApplication uses.
  //
  // The fault is not nodal-specific -- ~CentralIntervalDisplay has it too --
  // and shows up only on an exit that reaches ~Application with a document
  // still open, such as a script's Qt.exit(); the supported path
  // (Presenter::exit() -> closeAllDocuments()) closes the documents first.
  // Windows reuses the freed block before it is read back, so the pointer comes
  // out as garbage and faults there, while glibc leaves it intact and only ASan
  // flags it.
  delete m_presenter;
  // The start screen is a child of the view, which destroys it.
  delete m_view;

  score::DocumentBackups::clear();
  QCoreApplication::processEvents();

  auto& svc = score::AppServices();
  svc.filewatch.reset();
  svc.longtaskpool.reset();
  svc.taskpool.reset();
  svc.threadpool.reset();

#if QT_HAS_VULKAN
  // The process-wide QVulkanInstance is deliberately not destroyed here.
  //
  // vkDestroyInstance drops the loader's last reference to the ICD, and the
  // loader dlcloses it; with the NVIDIA stack that unload also takes
  // libGLX_nvidia down, and its destructor faults inside libnvidia-glcore while
  // GL objects from the same process are still being torn down. The result is a
  // SIGSEGV on exit, after the last frame and after every document is closed.
  //
  // Destroying it later does not help -- moving this below `delete m_app`
  // still crashes -- because the fault is in the unload itself, not
  // in the order Qt and score release their references. The process is exiting,
  // so the instance is left to the OS: nothing observable outlives it, and the
  // alternative is a crash on every windowed shutdown.
#endif
  for(auto& settings : m_settings.settings())
    settings->setParent(nullptr);
  delete m_app;
}

const score::GUIApplicationContext& Application::context() const
{
  return m_presenter->applicationContext();
}

const score::ApplicationComponents& Application::components() const
{
  return m_presenter->applicationComponents();
}

void Application::init()
{
  // Environment writes go before plug-ins start threads that may read it.
  if(appSettings.ui.isEmpty())
  {
    if(!qEnvironmentVariableIsSet("QT_QUICK_CONTROLS_STYLE"))
    {
      qputenv("QT_QUICK_CONTROLS_STYLE", "Basic");
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
      if(appSettings.gui)
        qGuiApp->styleHints()->setColorScheme(Qt::ColorScheme::Dark);
#endif
    }
  }

  if(appSettings.gui && appSettings.opengl)
  {
    auto platform = QGuiApplication::platformName();
    if(platform.contains(QStringLiteral("wayland")))
    {
      appSettings.opengl = false;
    }
    else
    {
#if !((defined(__arm__) || defined(__aarch64__)))
      QOpenGLContext ctx;
      appSettings.opengl = ctx.create() && ctx.format().majorVersion() > 1;
#else
      appSettings.opengl = true;
#endif
    }
  }
#if defined(SCORE_STATIC_PLUGINS)
  score_init_static_plugins();
#endif

  std::vector<spdlog::sink_ptr> v;
  /*
  try {
    v.push_back(std::make_shared<spdlog::sinks::stderr_sink_mt>());
  } catch (...) { }
  */
  try
  {
    v.push_back(std::make_shared<ossia::qt::log_sink>());
  }
  catch(...)
  {
  }

  ossia::context context{std::move(v)};
  ossia::logger().set_level(spdlog::level::debug);

  this->setObjectName("Application");
  this->setParent(m_app);
#if !defined(__EMSCRIPTEN__)
#if QT_CONFIG(library)
  m_app->addLibraryPath(m_app->applicationDirPath() + "/plugins");
#endif
#endif
#if defined(_MSC_VER)
  QDir::setCurrent(qApp->applicationDirPath());
  auto path = qgetenv("PATH");
  path += ";" + QCoreApplication::applicationDirPath();
  path += ";" + QCoreApplication::applicationDirPath() + "/plugins";
  qputenv("PATH", path);
  SetDllDirectoryW((wchar_t*)QCoreApplication::applicationDirPath().utf16());
  const QString dir2 = (QCoreApplication::applicationDirPath() + "/plugins");
  SetDllDirectoryW((wchar_t*)dir2.utf16());
#endif

  // MVP
  if(appSettings.gui)
  {
    score::loadApplicationResources();
    score::setQApplicationSettings(*qApp);
    score::setupApplicationFont();
    m_settings.setupView();
    //m_projectSettings.setupView();
    m_view = new score::View{this};
  }
  else if(!appSettings.ui.isEmpty())
  {
    score::loadApplicationResources();
    score::setupApplicationFont();
  }
  else
  {
    score::loadApplicationResources();
  }

  m_presenter
      = new score::Presenter{appSettings, m_settings, m_projectSettings, m_view, this};
  // Plugins
  GUIApplicationInterface::loadPluginData(m_settings, *m_presenter);

  // View
  if(appSettings.gui)
  {
    bool show_fullscreen = false;
#if defined(__EMSCRIPTEN__)
    show_fullscreen = true;
#else
    show_fullscreen = (qGuiApp->platformName() == "vnc");
#endif
    if(show_fullscreen)
    {
      m_view->setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
      m_view->showFullScreen();
    }
    else
    {
      m_view->show();
    }
  }

#if defined(__APPLE__)
  {
    if(appSettings.gui)
    {
      auto sqa = safe_cast<SafeQApplication*>(m_app);
      if(auto file = sqa->fileToOpen; QFile::exists(file))
      {
        appSettings.loadList.push_back(file);
      }
    }
  }
#endif

#if defined(SCORE_SPLASH_SCREEN)
  // --script runs on document creation: with nothing to open, skip the start screen.
  if(appSettings.gui && !appSettings.forceRestore && appSettings.loadList.empty()
     && !appSettings.hasScript)
  {
    createStartScreen();
    m_startScreen->show();
  }
#endif

  if(appSettings.gui)
  {
    m_view->sizeChanged(m_view->size());
    m_view->ready();

    auto sqa = safe_cast<SafeQApplication*>(m_app);
    connect(sqa, &SafeQApplication::fileOpened, this, [&](const QString& file) {
      auto& ctx = m_presenter->applicationContext();
      m_presenter->documentManager().loadFile(ctx, file);
    });
  }

  // --wait-load holds back the whole startup sequence: loading the documents,
  // then the plug-ins' afterStartup(), which is where --autoplay and --script
  // start their own --wait-autoplay countdown. So that one still counts from
  // the end of the load.
  if(appSettings.waitBeforeLoad > 0)
    qDebug() << "Waiting" << appSettings.waitBeforeLoad
             << "s before loading (--wait-load)";
  QTimer::singleShot(10 + 1000 * appSettings.waitBeforeLoad, [&] {
    initDocuments();

#if defined(QT_FEATURE_thread)
#if QT_FEATURE_thread == 1
    this->thread()->setPriority(QThread::Priority::TimeCriticalPriority);
    QThreadPool::globalInstance()->setMaxThreadCount(2);
    QThreadPool::globalInstance()->setThreadPriority(QThread::Priority::HighPriority);
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    QThreadPool::globalInstance()->setServiceLevel(QThread::QualityOfService::High);
#endif
#endif
#endif

    auto& ctx = m_presenter->applicationContext();
    // The plug-ins have the ability to override the boot process.
    for(auto plug : ctx.guiApplicationPlugins())
    {
      plug->afterStartup();
    }
  });
}

void Application::initDocuments()
{
  auto& ctx = m_presenter->applicationContext();
  // The plug-ins have the ability to override the boot process.
  for(auto plug : ctx.guiApplicationPlugins())
  {
    if(plug->handleLoading())
    {
      // e.g. --network-join: the plug-in provides the document
      if(m_startScreen)
        m_startScreen->dismiss();
      return;
    }
  }

  if(!appSettings.loadList.empty())
  {
    for(const auto& doc : appSettings.loadList)
      m_presenter->documentManager().loadFile(ctx, doc);
  }

  // Try to reload if there was a crash
  if(appSettings.forceRestore)
  {
    if(score::OpenDocumentsFile::exists())
    {
      m_presenter->documentManager().restoreDocuments(ctx);
    }
  }
  else if(appSettings.tryToRestore)
  {
#if defined(SCORE_SPLASH_SCREEN)
    if(m_startScreen && score::OpenDocumentsFile::exists())
    {
      m_startScreen->addLoadCrashedSession();
      connect(m_startScreen, &score::StartScreen::loadCrashedSession, this, [&]() {
        m_startScreen->close();
        m_presenter->documentManager().restoreDocuments(ctx);
      });
    }
#else
    if(score::DocumentBackups::canRestoreDocuments())
    {
      m_presenter->documentManager().restoreDocuments(ctx);
    }
#endif
  }

  // If nothing was reloaded, open a normal document
  if(!appSettings.ui.isEmpty())
  {
    // Custom UI mode always expects a new document
    openNewDocument();
  }
  else if(appSettings.hasScript)
  {
    // A script runs against the document it is given. Whatever the mode, and
    // whether or not a file was named, there has to be one: openNewDocument()
    // keeps the loaded one if it is already there.
    openNewDocument();
  }
  else
  {
    if(!m_startScreen)
      openNewDocument();
  }
}

void Application::createStartScreen()
{
  SCORE_ASSERT(!m_startScreen);
  // A child of the main window that covers it entirely.
  m_startScreen
      = new score::StartScreen{this->context().docManager.recentFiles(), m_view};

  auto& ctx = m_presenter->applicationContext();
  // The main window's shortcuts stay active under the start screen: a document
  // opened through them replaces it.
  connect(
      &m_presenter->documentManager(), &score::DocumentManager::documentChanged, this,
      [this](score::Document* doc) {
    if(doc && m_startScreen && m_startScreen->isVisible())
      m_startScreen->dismiss();
  });
  connect(m_startScreen, &score::StartScreen::openNewDocument, this, [this]() {
    m_startScreen->close();
    openNewDocument();
  });
  // Comes back if nothing was opened, rather than leaving an empty window.
  auto settle = [this](score::Document* doc) {
    if(doc)
      m_startScreen->close();
    else
      m_startScreen->reopen();
  };
  connect(
      m_startScreen, &score::StartScreen::openFile, this,
      [this, settle](const QString& file) {
    m_startScreen->hide();
    settle(m_presenter->documentManager().loadFile(
        m_presenter->applicationContext(), file));
  });
  connect(m_startScreen, &score::StartScreen::openFileDialog, this, [this, settle] {
    m_startScreen->hide();
    // Not settle(loadFile(...)): the web file dialog answers through onDone.
    m_presenter->documentManager().loadFile(
        m_presenter->applicationContext(), settle);
  });
  connect(
      m_startScreen, &score::StartScreen::openTemplate, this,
      [this, settle](const QString& file) {
    m_startScreen->hide();
    settle(m_presenter->documentManager().newDocumentFromTemplate(
        m_presenter->applicationContext(), file));
  });
  connect(m_startScreen, &score::StartScreen::exitApp, this, []() { qApp->quit(); });

  if(auto net = score::findNetworkSessionInterface(ctx))
  {
    m_startScreen->addJoinSession();
    connect(m_startScreen, &score::StartScreen::joinSession, this, [this, net] {
      m_startScreen->hide();
      net->joinSession(m_view, [this](bool joined) {
        if(joined)
          m_startScreen->close();
        else if(m_presenter->documentManager().documents().empty())
          m_startScreen->reopen();
        else
          m_startScreen->close();
      });
    });
  }
}

void Application::showStartScreen()
{
  if(!appSettings.gui || !m_presenter || m_presenter->exiting()
     || !appSettings.ui.isEmpty())
    return;

  if(!m_startScreen)
    createStartScreen();

  // reopen(), not show(): it must forget that a choice was already made.
  m_startScreen->reopen();
}

void Application::openNewDocument()
{
  auto& ctx = m_presenter->applicationContext();
  if(m_presenter->documentManager().documents().empty())
  {
    auto& documentKinds
        = m_presenter->applicationComponents().interfaces<score::DocumentDelegateList>();
    if(!documentKinds.empty() && m_presenter->documentManager().documents().empty())
    {
      m_presenter->documentManager().newDocument(
          ctx, Id<score::DocumentModel>{score::random_id_generator::getRandomId()},
          *m_presenter->applicationComponents()
               .interfaces<score::DocumentDelegateList>()
               .begin());
    }
  }
}

int Application::exec()
{
  return m_app->exec();
}

W_OBJECT_IMPL(score::StartScreen)
W_OBJECT_IMPL(score::InteractiveLabel)
