// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include <algorithm>
#include "ApplicationSettings.hpp"

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QSettings>
#include <QString>
#include <QUrlQuery>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif

#include <score_git_info.hpp>

#include <thread>
namespace score
{
QString displayedVersion()
{
  QString version = QStringLiteral("%1.%2.%3")
                        .arg(SCORE_VERSION_MAJOR)
                        .arg(SCORE_VERSION_MINOR)
                        .arg(SCORE_VERSION_PATCH);
  if(!QString(SCORE_VERSION_EXTRA).isEmpty())
    version += QStringLiteral("-") + SCORE_VERSION_EXTRA;

  const int ahead = GIT_COMMITS_SINCE_RELEASE;
  const QString branch{GIT_BRANCH};
  // CMake's git module leaves a "-NOTFOUND" sentinel when it cannot read HEAD
  QString commit = QString{GIT_COMMIT}.left(8);
  if(QString{GIT_COMMIT}.contains(QStringLiteral("NOTFOUND")))
    commit.clear();
  const bool onMaster
      = branch == QStringLiteral("master") || branch == QStringLiteral("main");

  if(ahead == 0)
    return version; // exactly the release

  if(ahead > 0)
    version += QStringLiteral("+%1").arg(ahead);

  // A tarball has no commit at all and shows the bare version. A shallow clone
  // knows its commit but not the distance: it cannot pass for a release, so the
  // commit is shown even on master.
  if(!commit.isEmpty() && (!onMaster || ahead < 0))
  {
    if(!branch.isEmpty() && !onMaster)
      version += QStringLiteral(" (%1 @ %2)").arg(branch, commit);
    else
      version += QStringLiteral(" (%1)").arg(commit);
  }
  return version;
}

#if defined(__EMSCRIPTEN__)
namespace
{
//! A page has no command line, so its query string is the only way to tell it
//! anything: ?network-join=host:port&network-terminal reaches score as
//! --network-join=host:port --network-terminal.
//!
//! Everything is passed through rather than an allow-list. It is the same
//! surface the desktop build gives anyone who can start it, and narrowing it
//! here would only mean the option someone needs is the one missing -- but it
//! does mean a link can ask a page to do whatever a command line could, so a
//! deployment that is not yours is not one to open.
QStringList argumentsFromUrl()
{
  QStringList out;
  const char* raw = emscripten_run_script_string("location.search");
  if(!raw || !*raw)
    return out;

  QString search = QString::fromUtf8(raw);
  if(search.startsWith('?'))
    search.remove(0, 1);

  const QUrlQuery query{search};
  for(const auto& [key, value] : query.queryItems(QUrl::FullyDecoded))
  {
    if(key.isEmpty())
      continue;

    out += value.isEmpty() ? QStringLiteral("--%1").arg(key)
                           : QStringLiteral("--%1=%2").arg(key, value);
  }
  return out;
}
}
#endif

void ApplicationSettings::parse(QStringList cargs, int& argc, char** argv)
{
#if defined(__EMSCRIPTEN__)
  cargs += argumentsFromUrl();
#endif

  arguments = cargs;

  opengl = false;
  QCommandLineParser parser;
  parser.setApplicationDescription(
      QObject::tr("score - An interactive sequencer for the intermedia arts."));
  parser.addHelpOption();
  parser.addVersionOption();
  parser.addPositionalArgument(
      "file", QCoreApplication::translate("main", "Scenario to load."));

  QCommandLineOption noGUI("no-gui", QCoreApplication::translate("main", "Disable GUI"));
  parser.addOption(noGUI);

  QCommandLineOption noGL(
      "no-opengl", QCoreApplication::translate("main", "Disable OpenGL rendering"));
  parser.addOption(noGL);

  QCommandLineOption GL(
      "opengl", QCoreApplication::translate("main", "Enable OpenGL rendering"));
  parser.addOption(GL);

  QCommandLineOption noRestore(
      "no-restore", QCoreApplication::translate("main", "Disable auto-restore"));
  parser.addOption(noRestore);

  QCommandLineOption forceRestore(
      "force-restore", QCoreApplication::translate("main", "Force auto-restore"));
  parser.addOption(forceRestore);

  QCommandLineOption autoplayOpt(
      "autoplay", QCoreApplication::translate("main", "Auto-play the loaded scenario"));
  parser.addOption(autoplayOpt);

  QCommandLineOption vectorguiOpt(
      "vector-gui",
      QCoreApplication::translate(
          "main",
          "GUI will use vector rendering whenever possible. Slower but prettier."));
  parser.addOption(vectorguiOpt);

  QCommandLineOption no_vectorguiOpt(
      "no-vector-gui",
      QCoreApplication::translate(
          "main",
          "GUI will use pre-rendered pixmaps whenever possible. Faster but "
          "looks pixelated when zooming."));
  parser.addOption(no_vectorguiOpt);

  // --wait is the original name. It only ever delayed what happens after the
  // documents are loaded, which the name does not say, so --wait-autoplay is
  // the name to use. --wait stays as an alias so existing command lines and
  // service files keep working.
  QCommandLineOption waitAutoplayOpt(
      QStringList{"wait-autoplay", "wait"},
      QCoreApplication::translate(
          "main",
          "Wait N seconds after loading, before playing (--autoplay) and before "
          "running any --script. --wait is the former name of this option."),
      "N", "0");
  parser.addOption(waitAutoplayOpt);

  QCommandLineOption waitLoadOpt(
      "wait-load",
      QCoreApplication::translate(
          "main",
          "Wait N seconds before loading the documents given on the command "
          "line, e.g. at boot, for devices that appear after score starts. "
          "--wait-autoplay counts from the end of the load."),
      "N", "0");
  parser.addOption(waitLoadOpt);

  QCommandLineOption uiOpt(
      "ui", QCoreApplication::translate("main", "Specify an UI file to load."), "file",
      "");
  parser.addOption(uiOpt);

  // Handled by the JS plug-in; declared here so that --help lists it.
  QCommandLineOption scriptOpt(
      "script", QCoreApplication::translate("main", "Run a script at startup."),
      "Script", "");
  parser.addOption(scriptOpt);

  QCommandLineOption uiOptDebug(
      "ui-debug",
      QCoreApplication::translate(
          "main", "Specify an UI file to load (debug mode, opens the score UI)."),
      "file", "");
  parser.addOption(uiOptDebug);

#if defined(__APPLE__)
  // Bogus macOS gatekeeper BS:
  // https://stackoverflow.com/questions/55562155/qt-application-for-mac-not-being-launched
  for(auto it = cargs.begin(); it != cargs.end();)
  {
    auto& str = *it;
    if(str.startsWith("-psn"))
    {
      it = cargs.erase(it);
    }
    else
    {
      ++it;
    }
  }
#endif

  if(cargs.contains("--help") || cargs.contains("--version"))
  {
    QCoreApplication app(argc, argv);
    setQApplicationMetadata();
    parser.process(cargs);
    exit(0);
  }
  else
  {
    parser.parse(cargs);
  }

  // Remove all the positional arguments that aren't files
  // otherwise we get ./ossia-score foo.score -platform vnc
  // => {"foo.score", "vnc"}...
  QStringList args = parser.positionalArguments();
  for(auto it = args.begin(); it != args.end();)
  {
    if(QFile::exists(*it))
    {
      *it = QFileInfo{*it}.canonicalFilePath();
      ++it;
    }
    else
    {
      it = args.erase(it);
    }
  }

  hasScript = parser.isSet(scriptOpt);
  tryToRestore = !parser.isSet(noRestore);

  // A script expects the document it is given, empty or loaded. Restoring a
  // previous session hands it someone else's, and the start screen that offers
  // to do so has nobody to answer it.
  if(hasScript)
    tryToRestore = false;
  this->forceRestore = parser.isSet(forceRestore);
  gui = !parser.isSet(noGUI);

  if(parser.isSet(uiOpt))
  {
    gui = false;
    ui = parser.value(uiOpt);
    tryToRestore = false;
  }
  else if(parser.isSet(uiOptDebug))
  {
    gui = true;
    ui = parser.value(uiOptDebug);
  }

  if(parser.isSet(GL))
    opengl = true;
  if(parser.isSet(noGL))
    opengl = false;

  vector_gui = std::thread::hardware_concurrency() > 4;
  if(parser.isSet(vectorguiOpt))
    vector_gui = true;
  if(parser.isSet(no_vectorguiOpt))
    vector_gui = false;

  if(!gui)
    tryToRestore = false;
  autoplay = parser.isSet(autoplayOpt);

  if(parser.isSet(waitAutoplayOpt))
    waitAfterLoad = std::max(0, parser.value(waitAutoplayOpt).toInt());
  if(parser.isSet(waitLoadOpt))
    waitBeforeLoad = std::max(0, parser.value(waitLoadOpt).toInt());

  loadList = args;
}

void setQApplicationMetadata()
{
  if(auto env = qEnvironmentVariable("SCORE_CUSTOM_APP_ORGANIZATION_NAME");
     !env.isEmpty())
    QCoreApplication::setOrganizationName(env);
  else
    QCoreApplication::setOrganizationName("ossia");

  if(auto env = qEnvironmentVariable("SCORE_CUSTOM_APP_ORGANIZATION_DOMAIN");
     !env.isEmpty())
    QCoreApplication::setOrganizationDomain(env);
  else
    QCoreApplication::setOrganizationDomain("ossia.io");

  if(auto env = qEnvironmentVariable("SCORE_CUSTOM_APP_APPLICATION_NAME");
     !env.isEmpty())
    QCoreApplication::setApplicationName(env);
  else
    QCoreApplication::setApplicationName("score");

  QGuiApplication::setDesktopFileName("ossia-score");

  if(auto env = qEnvironmentVariable("SCORE_CUSTOM_APP_APPLICATION_VERSION");
     !env.isEmpty())
    QCoreApplication::setApplicationVersion(env);
  else
    QCoreApplication::setApplicationVersion(score::displayedVersion());

#if defined(__EMSCRIPTEN__)
  // NativeFormat would write to the in-memory filesystem, lost on reload.
  QSettings::setDefaultFormat(QSettings::WebLocalStorageFormat);
#endif
}
}
