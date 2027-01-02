// Object gallery: a small tool to enumerate and live-preview every process
// ("object") the running application registers.
//
//   ObjectGallery --list [filter]
//       Print every registered process factory (name + uuid), optionally
//       filtered by a case-insensitive substring of the pretty name.
//
//   ObjectGallery [--filter <substr>] [--seconds N]
//       Open a window, instantiate each matching object in the base interval,
//       route every texture output to the window, and play — so you can watch
//       all the texture-producing objects (gfx / ISF / video / rendered 3D)
//       at once. Objects that only output geometry are still instantiated;
//       chain them through a Model Display to view them.
//
//   ObjectGallery --render <uuid | exact name> [--seconds N] [--grab <png>]
//   ObjectGallery --shader <file> [--seconds N] [--grab <png>]
//       Render one object, or one shader file, offscreen and grab a frame.
//       Exit codes: 0 = a frame was grabbed, 1 = no such object, 3 = the
//       object has no texture output, 4 = no frame, 5 = unsupported file.
//
// Built on the same MinimalGUIApplication + window-device pattern as the other
// gfx testers, and the AddProcessToInterval creation path used by the process
// sweep, so it exercises the real engine, not a hand-built graph.

#include <core/application/MinimalApplication.hpp>

#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/plugins/documentdelegate/DocumentDelegateFactory.hpp>
#include <score/tools/Bind.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <QTimer>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/thread.hpp>

// Engine::ApplicationPlugin::execution().play_interval() is private; the gfx
// testers reach it the same way.
#define private public
#include <Engine/ApplicationPlugin.hpp>
#undef private
#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/DeviceList.hpp>
#include <Gfx/TexturePort.hpp>
#include <Gfx/WindowDevice.hpp>

#include <score_test/Coverage.hpp>

#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QTemporaryDir>

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>

namespace
{
void coverage_signal_handler(int sig)
{
  score::test::flush_coverage();
  std::signal(sig, SIG_DFL);
  std::raise(sig);
}
void install_coverage_flush()
{
  std::signal(SIGSEGV, coverage_signal_handler);
  std::signal(SIGABRT, coverage_signal_handler);
}

bool matches(const QString& name, const QString& filter)
{
  return filter.isEmpty() || name.contains(filter, Qt::CaseInsensitive);
}

//! Construction data for a sweep, which has nobody to ask.
//!
//! ProcessFactory::customConstructionData() is by contract a user prompt: the
//! VST, VST3, CLAP and LV2 factories all open a modal chooser from it. Called
//! here it is a QDialog::exec() on an event loop nobody can click, so the whole
//! process wedges and the sweep times out. Every object is still instantiated;
//! a plugin host comes up with no plugin chosen, which is what a crash/render
//! sweep is checking anyway.
inline QString noConstructionData() noexcept
{
  return {};
}

QString uuid_of(const Process::ProcessModelFactory& factory)
{
  return QString::fromStdString(
      score::uuids::toByteArray(factory.concreteKey().impl()).toStdString());
}

const Process::ProcessModelFactory*
find_object(const score::GUIApplicationContext& ctx, const QString& key)
{
  auto& pl = ctx.interfaces<Process::ProcessFactoryList>();
  for(auto& factory : pl)
    if(uuid_of(factory).compare(key, Qt::CaseInsensitive) == 0)
      return &factory;
  for(auto& factory : pl)
    if(factory.prettyName() == key)
      return &factory;
  return nullptr;
}

// Opening a document queues a Stop: it has to be delivered before playing.
void play(const score::GUIApplicationContext& ctx, Scenario::IntervalModel& itv)
{
  auto& eng = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
  QTimer::singleShot(100, &itv, [&eng, &itv] {
    QCoreApplication::sendPostedEvents();
    eng.execution().play_interval(itv);
  });
}

void finish(const score::GUIApplicationContext& ctx, score::Document& doc, int rc)
{
  std::fflush(stdout);
  ctx.docManager.forceCloseDocument(ctx, doc);
  qApp->exit(rc);
}

QString arg_value(const QStringList& args, const QString& flag)
{
  const int i = args.indexOf(flag);
  return (i >= 0 && i + 1 < args.size()) ? args[i + 1] : QString{};
}

// Enumerate every registered process and print name + uuid.
int list_objects(const score::GUIApplicationContext& ctx, const QString& filter)
{
  auto& pl = ctx.interfaces<Process::ProcessFactoryList>();
  std::vector<std::pair<QString, QString>> rows;
  for(auto& factory : pl)
  {
    const QString name = factory.prettyName();
    if(!matches(name, filter))
      continue;
    rows.emplace_back(name, uuid_of(factory));
  }
  std::sort(rows.begin(), rows.end());
  for(const auto& [name, uuid] : rows)
    std::printf("%-44s %s\n", name.toUtf8().constData(), uuid.toUtf8().constData());
  std::printf("\n%zu objects.\n", rows.size());
  return 0;
}

// Open a window, instantiate every matching object, route texture outputs to
// it, and play for a while.
void run_gallery(const QString& filter, int seconds)
{
  const auto& ctx = score::GUIAppContext();

  auto doc = ctx.docManager.newDocument(
      ctx, Id<score::DocumentModel>(0),
      *ctx.interfaces<score::DocumentDelegateList>().begin());
  qApp->processEvents();

  // A window output device the texture outlets can target.
  {
    auto& device_plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    CommandDispatcher<> disp{doc->context().commandStack};
    Device::DeviceSettings settings;
    settings.name = "window";
    settings.protocol = Gfx::WindowProtocolFactory::static_concreteKey();
    disp.submit<Explorer::Command::LoadDevice>(device_plug, settings);
  }

  auto& scenario_dm
      = static_cast<Scenario::ScenarioDocumentModel&>(doc->model().modelDelegate());
  auto& itv = scenario_dm.baseInterval();

  int created = 0, textured = 0;
  auto& pl = ctx.interfaces<Process::ProcessFactoryList>();
  for(auto& factory : pl)
  {
    const QString name = factory.prettyName();
    if(!matches(name, filter))
      continue;

    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit<Scenario::Command::AddOnlyProcessToInterval>(
        itv, factory.concreteKey(), noConstructionData(), QPointF{});
    ++created;
  }

  // Point every texture output at the window so it is displayed.
  for(auto outlet : itv.findChildren<Gfx::TextureOutlet*>())
  {
    outlet->setAddress(State::AddressAccessor{{{"window"}, {}}});
    ++textured;
  }

  std::printf(
      "Gallery: %d objects instantiated, %d texture outputs routed to the "
      "window. Playing for %ds.\n",
      created, textured, seconds);
  std::fflush(stdout);

  play(ctx, itv);
  QTimer::singleShot(seconds * 1000, [&ctx, doc] {
    ctx.docManager.forceCloseDocument(ctx, *doc);
    qApp->exit(0);
  });
}

// True if the image has more than one distinct colour (i.e. actually rendered
// something, not a single flat clear-colour / transparent frame).
bool non_blank(const QImage& img)
{
  if(img.isNull() || img.width() < 2 || img.height() < 2)
    return false;
  const QRgb first = img.pixel(0, 0);
  for(int y = 0; y < img.height(); y += 4)
    for(int x = 0; x < img.width(); x += 4)
      if(img.pixel(x, y) != first)
        return true;
  return false;
}

// Grabs the offscreen window and closes the document: 0 = a frame came back.
void grab_and_finish(
    const score::GUIApplicationContext& ctx, score::Document& doc, const char* kind,
    const QString& target, const QString& grab)
{
  QTemporaryDir dir;
  const QString path = grab.isEmpty() ? dir.filePath("grab.png") : grab;
  if(QFile::exists(path) && !QFile::remove(path))
  {
    std::printf("%s  cannot replace %s\n", kind, qUtf8Printable(path));
    finish(ctx, doc, 4);
    return;
  }
  if(auto* wd = qobject_cast<Gfx::WindowDevice*>(
         doc.context().plugin<Explorer::DeviceDocumentPlugin>().list().findDevice(
             "window")))
  {
    wd->grabTo(path);
    QApplication::processEvents();
  }
  const QImage img{path};
  std::printf(
      "%s  %s  %-40s %dx%d  content=%s\n", kind, img.isNull() ? "NOFRAME" : "OK",
      target.toUtf8().constData(), img.width(), img.height(),
      non_blank(img) ? "yes" : "blank");
  finish(ctx, doc, img.isNull() ? 4 : 0);
}

// A crash during rendering kills the process with its signal: the driver that
// runs this per object treats that as the object's result.
void run_render_check(const QString& object, int seconds, const QString& grab)
{
  const auto& ctx = score::GUIAppContext();

  auto doc = ctx.docManager.newDocument(
      ctx, Id<score::DocumentModel>(0),
      *ctx.interfaces<score::DocumentDelegateList>().begin());
  qApp->processEvents();

  auto& device_plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
  {
    CommandDispatcher<> disp{doc->context().commandStack};
    Device::DeviceSettings settings;
    settings.name = "window";
    settings.protocol = Gfx::WindowProtocolFactory::static_concreteKey();
    disp.submit<Explorer::Command::LoadDevice>(device_plug, settings);
  }

  auto& scenario_dm
      = static_cast<Scenario::ScenarioDocumentModel&>(doc->model().modelDelegate());
  auto& itv = scenario_dm.baseInterval();

  const auto* factory = find_object(ctx, object);
  if(!factory)
  {
    std::printf("RENDER  no object named '%s'\n", object.toUtf8().constData());
    return finish(ctx, *doc, 1);
  }
  const QString target = factory->prettyName();
  CommandDispatcher<> disp{doc->context().commandStack};
  disp.submit<Scenario::Command::AddOnlyProcessToInterval>(
      itv, factory->concreteKey(), noConstructionData(), QPointF{});

  int textured = 0;
  for(auto outlet : itv.findChildren<Gfx::TextureOutlet*>())
  {
    // A process can keep ports that it only offers once something uses them
    const auto proc = Process::parentProcess(outlet);
    if(!proc || !ossia::contains(proc->outlets(), outlet))
      continue;
    outlet->setAddress(State::AddressAccessor{{{"window"}, {}}});
    ++textured;
  }
  if(textured == 0)
  {
    std::printf("RENDER  SKIP  %-40s (no texture output)\n", target.toUtf8().constData());
    return finish(ctx, *doc, 3);
  }

  play(ctx, itv);
  QTimer::singleShot(seconds * 1000, doc, [&ctx, doc, target, grab] {
    grab_and_finish(ctx, *doc, "RENDER", target, grab);
  });
}

// Load a shader tester file (.fs/.frag/.glsl -> ISF Shader, .cs/.comp/.csf ->
// Compute Shader) into a process, route its texture output to an offscreen
// window and render it.
void run_shader_check(const QString& path, int seconds, const QString& grab)
{
  const QFileInfo fi{path};
  const QString ext = fi.suffix().toLower();
  QString wantName;
  if(ext == "fs" || ext == "frag" || ext == "glsl")
    wantName = "ISF Shader";
  else if(ext == "cs" || ext == "comp" || ext == "csf")
    wantName = "Compute Shader";
  else
  {
    std::printf("SHADER  UNSUPPORTED  %s\n", path.toUtf8().constData());
    std::fflush(stdout);
    return qApp->exit(5);
  }

  const auto& ctx = score::GUIAppContext();
  auto doc = ctx.docManager.newDocument(
      ctx, Id<score::DocumentModel>(0),
      *ctx.interfaces<score::DocumentDelegateList>().begin());
  qApp->processEvents();

  auto& device_plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
  {
    CommandDispatcher<> disp{doc->context().commandStack};
    Device::DeviceSettings settings;
    settings.name = "window";
    settings.protocol = Gfx::WindowProtocolFactory::static_concreteKey();
    disp.submit<Explorer::Command::LoadDevice>(device_plug, settings);
  }

  auto& scenario_dm
      = static_cast<Scenario::ScenarioDocumentModel&>(doc->model().modelDelegate());
  auto& itv = scenario_dm.baseInterval();

  // The shader process is created with the file path as its construction data.
  bool created = false;
  auto& pl = ctx.interfaces<Process::ProcessFactoryList>();
  for(auto& factory : pl)
  {
    if(factory.prettyName() != wantName)
      continue;
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit<Scenario::Command::AddOnlyProcessToInterval>(
        itv, factory.concreteKey(), fi.absoluteFilePath(), QPointF{});
    created = true;
    break;
  }
  if(!created)
  {
    std::printf("SHADER  no '%s' process\n", wantName.toUtf8().constData());
    return finish(ctx, *doc, 1);
  }

  int textured = 0;
  for(auto outlet : itv.findChildren<Gfx::TextureOutlet*>())
  {
    outlet->setAddress(State::AddressAccessor{{{"window"}, {}}});
    ++textured;
  }
  if(textured == 0)
  {
    std::printf(
        "SHADER  SKIP  %-46s (no texture output)\n", fi.fileName().toUtf8().constData());
    return finish(ctx, *doc, 3);
  }

  play(ctx, itv);
  QTimer::singleShot(seconds * 1000, doc, [&ctx, doc, fi, grab] {
    grab_and_finish(ctx, *doc, "SHADER", fi.fileName(), grab);
  });
}
}

int main(int argc, char** argv)
{
  install_coverage_flush();
  QLocale::setDefault(QLocale::C);
  std::setlocale(LC_ALL, "C");

  // Register the main thread as the UI thread, as the real application does at
  // startup, so the execution engine's thread-kind checks pass when we play.
  ossia::set_thread_pinned(ossia::thread_type::Ui, 0);

  // Only the live gallery needs a visible main window; --list and --render run
  // headless (a shown window's presenter/RHI-flush is unnecessary and crashes
  // offscreen). Determine the mode from argv before the app is built.
  bool headless = false;
  for(int i = 1; i < argc; ++i)
  {
    const std::string a = argv[i];
    if(a == "--list" || a == "--render" || a == "--shader")
      headless = true;
  }

  score::MinimalGUIApplication app(argc, argv, /*show=*/!headless);

  const QStringList args = qApp->arguments();
  const bool list = args.contains("--list");
  const int seconds = arg_value(args, "--seconds").toInt() > 0
                          ? arg_value(args, "--seconds").toInt()
                          : 20;

  // Filter: value of --filter, or the trailing positional arg after --list.
  QString filter = arg_value(args, "--filter");
  if(filter.isEmpty() && list)
  {
    const int i = args.indexOf("--list");
    if(i + 1 < args.size() && !args[i + 1].startsWith("--"))
      filter = args[i + 1];
  }

  if(list)
  {
    // --list is synchronous: run once the plugins are loaded, then quit.
    QMetaObject::invokeMethod(
        &app,
        [&] {
      const int rc = list_objects(score::GUIAppContext(), filter);
      qApp->exit(rc);
        },
        Qt::QueuedConnection);
    return app.exec();
  }

  const QString grab = arg_value(args, "--grab");

  // One object per process (a driver loops over them) so a render-path crash is
  // isolated to that object.
  const QString renderTarget = arg_value(args, "--render");
  if(!renderTarget.isEmpty())
  {
    // Force the window device to render offscreen (into a readback) so grabTo
    // works without popping a window — even under X11.
    qputenv("SCORE_FORCE_OFFSCREEN_WINDOW", "window");
    const int secs = arg_value(args, "--seconds").toInt() > 0
                         ? arg_value(args, "--seconds").toInt()
                         : 2;
    QMetaObject::invokeMethod(
        &app, [renderTarget, secs, grab] { run_render_check(renderTarget, secs, grab); },
        Qt::QueuedConnection);
    return app.exec();
  }

  // --shader <file>: load a shader tester file and render it.
  const QString shaderFile = arg_value(args, "--shader");
  if(!shaderFile.isEmpty())
  {
    qputenv("SCORE_FORCE_OFFSCREEN_WINDOW", "window");
    const int secs = arg_value(args, "--seconds").toInt() > 0
                         ? arg_value(args, "--seconds").toInt()
                         : 2;
    QMetaObject::invokeMethod(
        &app, [shaderFile, secs, grab] { run_shader_check(shaderFile, secs, grab); },
        Qt::QueuedConnection);
    return app.exec();
  }

  QMetaObject::invokeMethod(
      &app, [&] { run_gallery(filter, seconds); }, Qt::QueuedConnection);
  return app.exec();
}
