// Recording every address of a device that streams many values: a blob
// tracker sending 19 blobs of 6 addresses (4 vec3, 2 int) at 60 frames a
// second over OSC, recorded from the explorer's Record menu into the box of
// the main view, with the window shown.
//
// What has to hold:
//  - every address that moved gets an automation for each of its numbers,
//    bound to it, and nothing is placed for the nodes that only group them;
//  - the takes are placed in a bounded time once recording stops;
//  - the GUI thread keeps up while recording: the live view does not cost
//    more as the takes get longer.
//
// SCORE_REC_BENCH_SECONDS (default 3) and SCORE_REC_BENCH_RATE (default 60)
// change the load; the measures are printed, and appended to the file named
// by SCORE_REC_BENCH_OUT.

#include <State/Address.hpp>

#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>
#include <Device/Protocol/ProtocolList.hpp>

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/DocumentPlugin/NodeUpdateProxy.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>
#include <Explorer/Explorer/DeviceExplorerView.hpp>
#include <Explorer/Explorer/ExplorerMenuFactory.hpp>

#include <Protocols/OSC/OSCSpecificSettings.hpp>

#include <Process/LiveTake.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Automation/AutomationModel.hpp>
#include <Curve/CurveModel.hpp>
#include <Curve/Settings/CurveSettingsModel.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <Recording/ApplicationPlugin.hpp>
#include <Recording/Session/RecordSession.hpp>
#include <Recording/Settings/RecordingSettings.hpp>
#include <Recording/Takes/PlaceAddressTakes.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/document/Document.hpp>
#include <score/document/DocumentInterface.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>

#include <ossia/network/common/destination_qualifiers.hpp>

#include <QApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QMainWindow>
#include <QWindow>
#include <QMenu>
#include <QTimer>
#include <QToolButton>
#include <QUdpSocket>
#include <QWidgetAction>

#include <catch2/catch_test_macros.hpp>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>
#include <score_test/Recording.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <random>
#include <thread>

#include <optional>
#if defined(_WIN32)
#include <windows.h>
#include <psapi.h>
#else
#include <time.h>
#endif

namespace
{
// Budgets of a normal (debug or release) build. Sanitizers slow everything
// several times over: there the budgets are not checked, what is recorded is.
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
constexpr bool check_budgets = false;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
constexpr bool check_budgets = false;
#else
constexpr bool check_budgets = true;
#endif
#else
constexpr bool check_budgets = true;
#endif

using score::test::spin;
using score::test::spin_until;

constexpr int blob_ids[] = {5,   68,  97,  98,  103, 106, 110, 123, 127, 129,
                            140, 147, 148, 149, 152, 155, 156, 157, 278};
constexpr const char* vec_names[]
    = {"centroid", "velocity", "bounding_box_origin", "bounding_box_size"};
constexpr const char* int_names[] = {"id", "active"};

int envInt(const char* name, int def)
{
  if(const char* v = std::getenv(name))
    if(int n = std::atoi(v); n > 0)
      return n;
  return def;
}

void pad(QByteArray& b)
{
  do
    b.append('\0');
  while(b.size() % 4);
}

void appendBE(QByteArray& b, uint32_t v)
{
  for(int k = 3; k >= 0; k--)
    b.append(char((v >> (8 * k)) & 0xFF));
}

QByteArray oscMessage(const QByteArray& address, const char* tags, const float* f, int i)
{
  QByteArray out = address;
  pad(out);
  QByteArray t = QByteArray{","} + tags;
  pad(t);
  out.append(t);
  for(const char* c = tags; *c; c++)
  {
    uint32_t bits{};
    if(*c == 'f')
      std::memcpy(&bits, f++, 4);
    else
      bits = uint32_t(i);
    appendBE(out, bits);
  }
  return out;
}

//! Sends the blobs from a thread of its own, as a tracker would
struct BlobSender
{
  quint16 port{};
  int rate{60};
  std::atomic_bool running{true};
  std::atomic<int64_t> sent{0};
  std::thread thread;

  void start()
  {
    thread = std::thread{[this] {
      QUdpSocket sock;
      std::mt19937 rng{1};
      std::normal_distribution<float> noise{0.f, 0.01f};
      const auto t0 = std::chrono::steady_clock::now();
      int64_t frame = 0;
      while(running)
      {
        const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        for(int id : blob_ids)
        {
          const double p = id * 0.37 + t * 0.7;
          const float c[3]{float(3 + std::sin(p)) + noise(rng),
                           float(2.5 + 0.5 * std::cos(p * 1.3)) + noise(rng),
                           float(5 + 0.2 * std::sin(p * 0.5))};
          const float v[3]{float(0.01 * std::cos(p)) + noise(rng) * 0.2f,
                           noise(rng) * 0.2f, noise(rng) * 0.2f};
          const float o[3]{c[0] - 0.3f, c[1] - 0.6f, c[2] - 0.3f};
          const float s[3]{0.6f + noise(rng) * 2.f, 1.3f + noise(rng) * 2.f,
                           0.7f + noise(rng) * 2.f};
          const float* vecs[]{c, v, o, s};
          const QByteArray base = "/blob/" + QByteArray::number(id) + "/";
          for(int k = 0; k < 4; k++)
            sock.writeDatagram(
                oscMessage(base + vec_names[k], "fff", vecs[k], 0),
                QHostAddress::LocalHost, port);
          sock.writeDatagram(
              oscMessage(base + "id", "i", nullptr, id), QHostAddress::LocalHost, port);
          sock.writeDatagram(
              oscMessage(base + "active", "i", nullptr, 1), QHostAddress::LocalHost, port);
          sent += 6;
        }
        frame++;
        std::this_thread::sleep_until(
            t0 + std::chrono::microseconds(frame * 1000000 / rate));
      }
    }};
  }
  ~BlobSender()
  {
    running = false;
    if(thread.joinable())
      thread.join();
  }
};

quint16 freeUdpPort()
{
  QUdpSocket s;
  s.bind(QHostAddress::LocalHost, 0);
  return s.localPort();
}

//! Runs the event loop for `ms` without polling it: what the GUI thread does
//! meanwhile is what the application does
void idle(int ms)
{
  QEventLoop loop;
  QTimer::singleShot(ms, &loop, &QEventLoop::quit);
  loop.exec();
}

//! CPU time of the calling thread, in ms, where it can be measured
std::optional<double> threadCpuMs()
{
#if defined(__linux__) || defined(__APPLE__) || defined(__FreeBSD__)
  timespec ts{};
  if(clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) != 0)
    return std::nullopt;
  return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
#elif defined(_WIN32)
  FILETIME creation, exit, kernel, user;
  if(!GetThreadTimes(GetCurrentThread(), &creation, &exit, &kernel, &user))
    return std::nullopt;
  const auto ms = [](FILETIME t) {
    return ((uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime) / 1e4;
  };
  return ms(kernel) + ms(user);
#else
  return std::nullopt;
#endif
}

//! The memory the process uses, in MB, where it can be measured
std::optional<int64_t> rssMegabytes()
{
#if defined(__linux__)
  QFile f{"/proc/self/status"};
  if(!f.open(QIODevice::ReadOnly))
    return std::nullopt;
  for(const auto& line : f.readAll().split('\n'))
    if(line.startsWith("VmRSS:"))
      return line.mid(6).trimmed().split(' ').front().toLongLong() / 1024;
  return std::nullopt;
#elif defined(_WIN32)
  PROCESS_MEMORY_COUNTERS c{};
  if(!K32GetProcessMemoryInfo(GetCurrentProcess(), &c, sizeof(c)))
    return std::nullopt;
  return int64_t(c.WorkingSetSize >> 20);
#else
  return std::nullopt;
#endif
}

QString shown(std::optional<double> v)
{
  return v ? QString::number(*v, 'f', 0) : QStringLiteral("n/a");
}
QString shown(std::optional<int64_t> v)
{
  return v ? QString::number(*v) : QStringLiteral("n/a");
}

//! The GUI thread's share of the CPU over `ms` of an idle event loop
std::optional<double> busyDuring(int ms)
{
  const auto cpu0 = threadCpuMs();
  QElapsedTimer t;
  t.start();
  idle(ms);
  const auto cpu1 = threadCpuMs();
  if(!cpu0 || !cpu1)
    return std::nullopt;
  return 100. * (*cpu1 - *cpu0) / double(std::max<qint64>(1, t.elapsed()));
}

//! Lateness of a 10 ms timer on the GUI thread
struct EventLoopProbe
{
  QTimer timer;
  QElapsedTimer clock;
  std::vector<double> late;
  qint64 last{};
  EventLoopProbe()
  {
    late.reserve(1 << 16);
    timer.setTimerType(Qt::PreciseTimer);
    timer.setInterval(10);
    QObject::connect(&timer, &QTimer::timeout, [this] {
      const qint64 now = clock.nsecsElapsed();
      if(last != 0 && late.size() < late.capacity())
        late.push_back(std::max(0., double(now - last) / 1e6 - 10.));
      last = now;
    });
  }
  void start()
  {
    late.clear();
    last = 0;
    clock.start();
    timer.start();
  }
  void stop() { timer.stop(); }
  double quantile(double q) const
  {
    if(late.empty())
      return 0.;
    auto v = late;
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, std::size_t(q * double(v.size())))];
  }
};

QAction* actionAt(const QMenu& m, QString path)
{
  for(auto* a : m.actions())
  {
    if(a->isSeparator() || qobject_cast<QWidgetAction*>(a))
      continue;
    if(a->text() == path)
      return a;
    if(auto* sub = a->menu(); sub && path.startsWith(a->text() + "/"))
      return actionAt(*sub, path.mid(a->text().size() + 1));
  }
  return nullptr;
}

//! Clicks the button `name` of the Record choices of `section` in `path`
bool press(const QMenu& m, const QString& path, const QString& section, const QString& name)
{
  auto* a = actionAt(m, path);
  if(!a || !a->menu())
    return false;
  for(auto* act : a->menu()->actions())
    if(auto* wa = qobject_cast<QWidgetAction*>(act))
      if(auto* w = wa->defaultWidget(); w && w->objectName() == "RecordChoices"
                                        && w->property("section").toString() == section)
        if(auto* b = w->findChild<QToolButton*>(name); b && b->isEnabled())
        {
          b->click();
          return true;
        }
  return false;
}

void recordingSettings(const score::GUIApplicationContext& ctx)
{
  namespace RS = Recording::Settings;
  auto& s = ctx.settings<RS::Model>();
  s.setStart(RS::Starts{}.now);
  s.setStartOn(RS::Grids{}.none);
  s.setLengthBars(0.);
  s.setMuteSource(false);
  s.setCountIn(false);
  s.setPasses(RS::PassKinds{}.one);
  s.setPlayFromHere(false);
  s.setLoopFixedLength(false);
  s.setPlacement(RS::Placements{}.wherePlayed);
  s.setMetronome(false);
  s.setCountInOnPlay(false);
  // The defaults of the curve settings
  auto& c = ctx.settings<Curve::Settings::Model>();
  c.setSimplify(true);
  c.setSimplificationRatio(100);
}

//! The device of the tracker: /blob/<id>/<name>, the containers holding no value
Device::Node* makeDevice(score::Document& doc, quint16 port)
{
  const auto& ctx = score::GUIAppContext();
  auto& devices = doc.context().plugin<Explorer::DeviceDocumentPlugin>();
  Device::ProtocolFactory* fact{};
  for(auto& f : ctx.interfaces<Device::ProtocolFactoryList>())
    if(f.prettyName() == "OSC")
      fact = &f;
  REQUIRE(fact);
  auto settings = fact->defaultSettings();
  settings.name = "OSC";
  Protocols::OSCSpecificSettings specif;
  ossia::net::udp_configuration udp;
  udp.local = ossia::net::inbound_socket_configuration{"0.0.0.0", port};
  udp.remote = ossia::net::outbound_socket_configuration{"127.0.0.1", quint16(port + 1)};
  specif.configuration.transport = udp;
  settings.deviceSpecificSettings = QVariant::fromValue(specif);
  CommandDispatcher<>{doc.context().commandStack}.submit(
      new Explorer::Command::LoadDevice{devices, Device::Node{settings, nullptr}});
  spin(100);

  const auto find = [](Device::Node& parent, const QString& name) -> Device::Node* {
    for(auto& n : parent)
      if(n.displayName() == name)
        return &n;
    return nullptr;
  };
  Device::Node* dev = find(devices.rootNode(), "OSC");
  REQUIRE(dev);
  const auto container = [&](Device::Node& parent, const QString& name) {
    Device::AddressSettings as;
    as.name = name;
    devices.updateProxy.addAddress(Device::NodePath{parent}, as, parent.childCount());
    auto* n = find(parent, name);
    REQUIRE(n);
    return n;
  };
  auto* blob = container(*dev, "blob");
  for(int id : blob_ids)
  {
    auto* b = container(*blob, QString::number(id));
    int row = 0;
    for(auto* name : vec_names)
    {
      Device::AddressSettings as;
      as.name = name;
      as.value = ossia::vec3f{0.f, 0.f, 0.f};
      as.ioType = ossia::access_mode::BI;
      devices.updateProxy.addAddress(Device::NodePath{*b}, as, row++);
    }
    for(auto* name : int_names)
    {
      Device::AddressSettings as;
      as.name = name;
      as.value = 0;
      as.ioType = ossia::access_mode::BI;
      devices.updateProxy.addAddress(Device::NodePath{*b}, as, row++);
    }
  }
  return dev;
}
}

TEST_CASE(
    "Recording every address of a blob tracker places its takes quickly",
    "[recording][addresses][bench]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    recordingSettings(ctx);
    const int seconds = envInt("SCORE_REC_BENCH_SECONDS", 3);
    const int rate = envInt("SCORE_REC_BENCH_RATE", 60);
    const int stopLimit = envInt("SCORE_REC_BENCH_STOP_LIMIT", 120);

    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    if(ctx.mainWindow)
    {
      ctx.mainWindow->resize(1920, 1080);
      ctx.mainWindow->show();
    }
    spin(300);

    const quint16 port = freeUdpPort();
    auto* dev = makeDevice(*doc, port);
    spin(200);

    // The device selected in the explorer, as when it is clicked
    auto& explorer = Explorer::deviceExplorerFromContext(doc->context());
    Explorer::DeviceExplorerView view;
    view.setModel(&explorer);
    explorer.setView(&view);
    view.selectionModel()->select(
        explorer.modelIndexFromNode(*dev, 0),
        QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);

    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    const auto addresses = rec.selectedAddresses(doc->context());
    // The leaves: the nodes that only group them hold nothing to record
    CHECK(addresses.size() == std::size(blob_ids) * 6);

    BlobSender sender;
    sender.port = port;
    sender.rate = rate;
    sender.start();
    spin(500);

    // Record > Now, from the explorer's menu
    QMenu menu;
    for(auto& f : ctx.interfaces<Explorer::ExplorerMenuFactoryList>())
      f.setupMenu(menu, explorer, doc->context());
    EventLoopProbe probe;
    QElapsedTimer recClock;
    recClock.start();
    const int64_t sentBefore = sender.sent.load();
    REQUIRE(press(menu, "Record", "addresses", "rec-start-now"));
    REQUIRE(rec.recording(doc->context()));
    auto* session = rec.session();
    REQUIRE(session);
    QPointer<Scenario::IntervalModel> placedBox;
    bool finished = false;
    std::vector<Recording::RecordSession::Take> takes;
    QStringList warnings;
    QObject::connect(session, &Recording::RecordSession::finished, [&] {
      finished = true;
      placedBox = session->placedBox();
      takes = session->takes();
      warnings = session->warnings();
    });

    // The first second, then the last one: the live view of longer takes
    // must not cost more
    probe.start();
    const auto firstBusy = busyDuring(1000);
    probe.stop();
    const std::size_t firstSamples = probe.late.size();
    // The takes are drawn as they record: the window is on screen, the
    // live takes in its scene
    const bool exposed = ctx.mainWindow && ctx.mainWindow->windowHandle()
                         && ctx.mainWindow->windowHandle()->isExposed();
    CHECK(exposed);
    CHECK(Process::LiveTakes::instance().takes().size() == std::size(blob_ids) * 6);
    const double firstP99 = probe.quantile(0.99);
    const double firstMax = probe.quantile(1.);
    idle(std::max(0, seconds - 2) * 1000);
    probe.start();
    const auto lastBusy = busyDuring(1000);
    probe.stop();
    const std::size_t lastSamples = probe.late.size();
    // What the takes received so far, against what was sent since they
    // started: 3 numbers for each vec3 message, 1 for each int, of 6 messages
    // per blob and frame
    std::size_t received = 0;
    for(auto* t : Process::LiveTakes::instance().takes())
      received += t->valueCount();
    const int64_t sentWhileRecording = sender.sent.load() - sentBefore;
    const double lastP50 = probe.quantile(0.5);
    const double lastP99 = probe.quantile(0.99);
    const double lastMax = probe.quantile(1.);
    const auto rssAtStop = rssMegabytes();
    const int64_t recorded = recClock.elapsed();

    QElapsedTimer stopClock;
    stopClock.start();
    rec.stopSession();
    const bool done = spin_until([&] { return finished; }, stopLimit * 1000);
    const int64_t stopMs = stopClock.elapsed();
    sender.running = false;

    const auto report = QStringLiteral(
                            "record_many_addresses seconds=%1 rate=%2 sent=%3 "
                            "first_s_p99_ms=%4 first_s_max_ms=%5 last_s_p50_ms=%6 "
                            "last_s_p99_ms=%7 last_s_max_ms=%8 stop_ms=%9 stop_done=%10 "
                            "rss_at_stop_mb=%11 rss_after_mb=%12 recorded_ms=%13 exposed=%14 "
                            "gui_busy_first_s_pct=%15 gui_busy_last_s_pct=%16 "
                            "probe_samples_first=%17 probe_samples_last=%18 "
                            "values_received=%19 messages_sent=%20")
                            .arg(seconds)
                            .arg(rate)
                            .arg(sender.sent.load())
                            .arg(firstP99, 0, 'f', 1)
                            .arg(firstMax, 0, 'f', 1)
                            .arg(lastP50, 0, 'f', 1)
                            .arg(lastP99, 0, 'f', 1)
                            .arg(lastMax, 0, 'f', 1)
                            .arg(stopMs)
                            .arg(done)
                            .arg(shown(rssAtStop))
                            .arg(shown(rssMegabytes()))
                            .arg(recorded)
                            .arg(exposed)
                            .arg(shown(firstBusy))
                            .arg(shown(lastBusy))
                            .arg(firstSamples)
                            .arg(lastSamples)
                            .arg(received)
                            .arg(sentWhileRecording);
    qInfo().noquote() << report;
    if(const char* out = std::getenv("SCORE_REC_BENCH_OUT"))
    {
      QFile f{QString::fromLocal8Bit(out)};
      if(f.open(QIODevice::Append))
        f.write(report.toUtf8() + "\n");
    }

    REQUIRE(done);
    // Bounds of this configuration, generous for a loaded machine: placing
    // the takes is not minutes, the GUI keeps up while recording, nothing is
    // lost on the way
    if(check_budgets)
    {
      const int stopBound = envInt("SCORE_REC_BENCH_STOP_BOUND_MS", 30000);
      CHECK(stopMs < stopBound);
      CHECK(firstSamples >= 50);
      CHECK(lastSamples >= 50);
      CHECK(lastP99 < 100.);
      if(lastBusy)
        CHECK(*lastBusy < 90.);
      // Values drained up to the last update of the live takes: a few
      // frames late at most
      const double expected = double(sentWhileRecording) / 6. * (4 * 3 + 2);
      INFO("values received " << received << ", expected about " << expected);
      CHECK(double(received) > 0.85 * expected);
    }
    // Values reach the live takes, whatever the build
    CHECK(received > 0);
    INFO(warnings.join(" | ").toStdString());
    CHECK(warnings.filter("missing").isEmpty());
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    engine.execution().request_stop();
    spin(300);

    // An automation for each number of each address: 3 for a vec3, 1 for an int
    auto& box = score::test::base_interval(*doc);
    std::vector<const Automation::ProcessModel*> autos;
    for(auto& p : box.processes)
      if(auto* a = qobject_cast<const Automation::ProcessModel*>(&p))
        autos.push_back(a);
    CHECK(autos.size() == std::size(blob_ids) * (4 * 3 + 2));
    int centroids = 0;
    for(auto* a : autos)
    {
      const auto& addr = a->address().address;
      CHECK(addr.device == "OSC");
      REQUIRE(addr.path.size() == 3);
      CHECK(addr.path[0] == "blob");
      if(addr.path[2] == "centroid")
      {
        centroids++;
        const auto& acc = a->address().qualifiers.get().accessors;
        REQUIRE(acc.size() == 1);
        // What the tracker sent: x around 3 +- 1, y 2.5 +- 0.5, z 5 +- 0.2
        const double mid = acc[0] == 0 ? 3. : acc[0] == 1 ? 2.5 : 5.;
        CHECK(a->min() >= mid - 1.2);
        CHECK(a->max() <= mid + 1.2);
        CHECK(a->max() > a->min());
        CHECK(!a->curve().segments().empty());
      }
    }
    CHECK(centroids == int(std::size(blob_ids)) * 3);
    {
      std::size_t points = 0, maxPoints = 0;
      for(auto* a : autos)
      {
        points += a->curve().points().size();
        maxPoints = std::max(maxPoints, a->curve().points().size());
      }
      std::size_t items = 0;
      if(auto* p = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc))
        items = p->view().scene().items().size();
      const auto shape = QStringLiteral("record_many_addresses curve_points=%1 max_curve_points=%2 scene_items=%3")
                             .arg(points).arg(maxPoints).arg(items);
      qInfo().noquote() << shape;
      if(const char* out = std::getenv("SCORE_REC_BENCH_OUT"))
      {
        QFile f{QString::fromLocal8Bit(out)};
        if(f.open(QIODevice::Append))
          f.write(shape.toUtf8() + "\n");
      }
    }

    // In the node view, one under the other, in the order they were placed
    {
      std::vector<const Automation::ProcessModel*> sorted = autos;
      std::sort(sorted.begin(), sorted.end(), [](auto* a, auto* b) {
        return a->position().y() < b->position().y();
      });
      for(std::size_t i = 1; i < sorted.size(); i++)
      {
        INFO("take " << i);
        CHECK(sorted[i]->position().y() >= sorted[i - 1]->position().y() + 100.);
      }
    }

    // One undoable step: undo removes them all, redo puts them back
    doc->commandStack().undo();
    spin(100);
    CHECK(std::none_of(box.processes.begin(), box.processes.end(), [](auto& p) {
      return qobject_cast<const Automation::ProcessModel*>(&p) != nullptr;
    }));
    doc->commandStack().redo();
    spin(100);
    int after = 0;
    for(auto& p : box.processes)
      after += qobject_cast<const Automation::ProcessModel*>(&p) != nullptr;
    CHECK(after == int(autos.size()));
    explorer.setView(nullptr);
  });
}

TEST_CASE("A group selected in the explorer records what is under it", "[recording][addresses][selection]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    recordingSettings(ctx);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    const quint16 port = freeUdpPort();
    auto* dev = makeDevice(*doc, port);
    spin(200);

    const auto child = [](Device::Node& parent, const QString& name) -> Device::Node& {
      for(auto& n : parent)
        if(n.displayName() == name)
          return n;
      FAIL("no node " << name.toStdString());
      return parent;
    };
    auto& blob = child(*dev, "blob");
    auto& b110 = child(blob, "110");
    auto& b5 = child(blob, "5");

    auto& explorer = Explorer::deviceExplorerFromContext(doc->context());
    Explorer::DeviceExplorerView view;
    view.setModel(&explorer);
    explorer.setView(&view);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    // The nodes selected in the explorer, as when they are clicked
    const auto selected = [&](std::vector<Device::Node*> nodes) {
      view.selectionModel()->clearSelection();
      for(auto* n : nodes)
        view.selectionModel()->select(
            explorer.modelIndexFromNode(*n, 0),
            QItemSelectionModel::Select | QItemSelectionModel::Rows);
      auto a = rec.selectedAddresses(doc->context());
      std::sort(a.begin(), a.end(), [](auto& l, auto& r) {
        return l.toString() < r.toString();
      });
      return a;
    };
    const auto under = [](const State::Address& a, const QString& path) {
      return a.toString().startsWith("OSC:" + path + "/");
    };

    // A blob: its six addresses, not the node that groups them
    const auto one = selected({&b110});
    CHECK(one.size() == 6);
    CHECK(std::all_of(one.begin(), one.end(), [&](auto& a) { return under(a, "/blob/110"); }));

    // Every blob
    CHECK(selected({&blob}).size() == std::size(blob_ids) * 6);

    // A blob with what is under it: the same six, once each
    {
      std::vector<Device::Node*> nodes{&b110};
      for(auto& n : b110)
        nodes.push_back(&n);
      CHECK(selected(nodes) == one);
    }

    // Two blobs; a blob and an address of another
    CHECK(selected({&b110, &b5}).size() == 12);
    {
      const auto a = selected({&b110, &child(b5, "centroid")});
      CHECK(a.size() == 7);
      CHECK(std::count_if(a.begin(), a.end(), [&](auto& x) { return under(x, "/blob/110"); }) == 6);
    }

    // Recorded: an automation for each number of the blob's addresses
    selected({&b110});
    BlobSender sender;
    sender.port = port;
    sender.start();
    spin(300);
    QMenu menu;
    for(auto& f : ctx.interfaces<Explorer::ExplorerMenuFactoryList>())
      f.setupMenu(menu, explorer, doc->context());
    REQUIRE(press(menu, "Record", "addresses", "rec-start-now"));
    REQUIRE(rec.recording(doc->context()));
    auto* session = rec.session();
    REQUIRE(session);
    bool finished = false;
    QStringList warnings;
    QObject::connect(session, &Recording::RecordSession::finished, [&] {
      finished = true;
      warnings = session->warnings();
    });
    idle(1500);
    rec.stopSession();
    REQUIRE(spin_until([&] { return finished; }, 60000));
    sender.running = false;
    INFO(warnings.join(" | ").toStdString());
    CHECK(warnings.isEmpty());
    ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution().request_stop();
    spin(300);
    int autos = 0;
    for(auto& p : score::test::base_interval(*doc).processes)
      autos += qobject_cast<const Automation::ProcessModel*>(&p) != nullptr;
    CHECK(autos == 4 * 3 + 2);
    explorer.setView(nullptr);
  });
}
