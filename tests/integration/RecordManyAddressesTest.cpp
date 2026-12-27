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
// The same at 1002 addresses: arming them, waiting for their first value and
// placing their messages or automations do not cost more for each address
// than for 114; the automations are those of the addresses, with what they
// sent, the box shows them as a full layout does and its states play what
// they hold.
//
// SCORE_REC_BENCH_SECONDS (default 3) and SCORE_REC_BENCH_RATE (default 60)
// change the load; the measures are printed, and appended to the file named
// by SCORE_REC_BENCH_OUT.

#include <State/Address.hpp>

#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>
#include <Device/Protocol/DeviceInterface.hpp>
#include <Device/Protocol/ProtocolList.hpp>

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/DocumentPlugin/NodeUpdateProxy.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>
#include <Explorer/Explorer/DeviceExplorerView.hpp>
#include <Explorer/Explorer/ExplorerMenuFactory.hpp>

#include <Protocols/OSC/OSCSpecificSettings.hpp>

#include <Process/LayerView.hpp>
#include <Process/LiveTake.hpp>
#include <Process/State/MessageNode.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/ItemModel/MessageItemModel.hpp>
#include <Scenario/Document/Interval/LayerData.hpp>
#include <Scenario/Document/Interval/SlotHeader.hpp>
#include <Scenario/Document/Interval/SlotPresenter.hpp>
#include <Scenario/Document/Interval/Temporal/TemporalIntervalPresenter.hpp>
#include <Scenario/Document/Interval/Temporal/TemporalIntervalView.hpp>
#include <Scenario/Document/State/StateExecution.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Execution/score2OSSIA.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Automation/AutomationModel.hpp>
#include <Curve/CurveModel.hpp>
#include <Curve/Settings/CurveSettingsModel.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <Messages/MessagesModel.hpp>
#include <Recording/ApplicationPlugin.hpp>
#include <Recording/Session/RecordSession.hpp>
#include <Recording/Settings/RecordingSettings.hpp>
#include <Recording/Takes/PlaceAddressTakes.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/model/ComponentUtils.hpp>

#include <core/document/Document.hpp>
#include <score/document/DocumentInterface.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>

#include <ossia/editor/state/state.hpp>
#include <ossia/detail/hash_map.hpp>
#include <ossia/network/base/device.hpp>
#include <ossia/network/base/osc_address.hpp>
#include <ossia/network/base/parameter.hpp>
#include <ossia/network/common/destination_qualifiers.hpp>
#include <ossia/network/value/value_conversion.hpp>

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
#include <utility>
#include <vector>
#include <atomic>
#include <cmath>
#include <cstring>
#include <iterator>
#include <mutex>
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

//! The tracker's blobs, then as many more as `count` asks
std::vector<int> blobIds(int count)
{
  std::vector<int> ids(std::begin(blob_ids), std::end(blob_ids));
  ids.resize(std::min<std::size_t>(ids.size(), std::size_t(count)));
  for(int i = int(ids.size()); i < count; i++)
    ids.push_back(1000 + i);
  return ids;
}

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
  std::vector<int> ids{std::begin(blob_ids), std::end(blob_ids)};
  //! Every value holds the number of its frame, from 0
  bool numbered{};
  std::atomic_bool running{true};
  std::atomic<int64_t> frames{0};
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
        for(int id : ids)
        {
          if(numbered)
          {
            const float n[3]{float(frame), float(id), 0.f};
            const QByteArray base = "/blob/" + QByteArray::number(id) + "/";
            for(auto* name : vec_names)
              sock.writeDatagram(
                  oscMessage(base + name, "fff", n, 0), QHostAddress::LocalHost, port);
            for(auto* name : int_names)
              sock.writeDatagram(
                  oscMessage(base + name, "i", nullptr, int(frame)),
                  QHostAddress::LocalHost, port);
            sent += 6;
            continue;
          }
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
        frames = frame;
        std::this_thread::sleep_until(
            t0 + std::chrono::microseconds(frame * 1000000 / rate));
      }
    }};
  }
  void stop()
  {
    running = false;
    if(thread.joinable())
      thread.join();
  }
  ~BlobSender() { stop(); }
};

//! The datagrams the system dropped on a port, its reader being late: a loaded
//! machine loses some whatever score does. 0 where the system does not tell.
int64_t droppedDatagrams(quint16 port)
{
  int64_t dropped = 0;
  const QByteArray suffix
      = ':' + QByteArray::number(port, 16).toUpper().rightJustified(4, '0');
  for(const auto* name : {"/proc/net/udp", "/proc/net/udp6"})
  {
    QFile f{name};
    if(!f.open(QIODevice::ReadOnly))
      continue;
    for(const auto& line : f.readAll().split('\n'))
      if(const auto fields = line.simplified().split(' ');
         fields.size() > 12 && fields[1].endsWith(suffix))
        dropped += fields.back().toLongLong();
  }
  return dropped;
}

//! The addresses a device got a value for, whatever the system dropped before
struct ReceivedAddresses : Nano::Observer
{
  std::mutex mutex;
  ossia::hash_set<const ossia::net::parameter_base*> params;

  void add(const ossia::net::parameter_base& p)
  {
    std::lock_guard lock{mutex};
    params.insert(&p);
  }
  void clear()
  {
    std::lock_guard lock{mutex};
    params.clear();
  }
  QStringList sorted()
  {
    QStringList res;
    std::lock_guard lock{mutex};
    for(auto* p : params)
      res.push_back(QString::fromStdString(
          ossia::net::address_string_from_node(*p)));
    res.sort();
    return res;
  }
};

//! What `of` has and `in` has not, both sorted
std::string missingFrom(const QStringList& in, const QStringList& of)
{
  QStringList res;
  std::ranges::set_difference(of, in, std::back_inserter(res));
  return res.join(' ').toStdString();
}

quint16 freeUdpPort()
{
  QUdpSocket s;
  s.bind(QHostAddress::LocalHost, 0);
  return s.localPort();
}

//! The takes of `count` addresses over a second at 30 frames a second: each
//! address a value a frame, a third of them a little later in the frame,
//! some twice at the same date
std::vector<Recording::AddressTake> frameTakes(int count)
{
  constexpr int64_t sec = 705600000;
  std::vector<Recording::AddressTake> takes(static_cast<std::size_t>(count));
  for(int a = 0; a < count; a++)
  {
    auto& t = takes[std::size_t(a)];
    const char* name = a % 6 < 4 ? vec_names[a % 6] : int_names[a % 6 - 4];
    t.address = State::Address{
        "OSC", {"blob", QString::number(a / 6), QString::fromLatin1(name)}};
    for(int f = 0; f < 30; f++)
    {
      const int64_t date = f * sec / 30 + (a % 3 == 0 ? int64_t(a) * 1000 : 0);
      t.events.push_back({date, ossia::value{a * 1000 + f}});
      if(a % 7 == 0)
        t.events.push_back({date, ossia::value{-(a * 1000 + f)}});
    }
    t.startDate = 0;
    t.endDate = t.events.back().date + 1;
  }
  return takes;
}

void appendReport(const QString& report)
{
  qInfo().noquote() << report;
  if(const char* out = std::getenv("SCORE_REC_BENCH_OUT"))
  {
    QFile f{QString::fromLocal8Bit(out)};
    if(f.open(QIODevice::Append))
      f.write(report.toUtf8() + "\n");
  }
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

//! How long the calling thread was ready to run while the machine ran others,
//! in ms: 0 where the system does not tell
double threadWaitedMs()
{
  QFile f{"/proc/thread-self/schedstat"};
  if(!f.open(QIODevice::ReadOnly))
    return 0.;
  const auto fields = f.readAll().split(' ');
  return fields.size() >= 2 ? fields[1].toLongLong() / 1e6 : 0.;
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
  //! The machine's part in it
  double waited{};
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
    waited = -threadWaitedMs();
    clock.start();
    timer.start();
  }
  void stop()
  {
    timer.stop();
    waited += threadWaitedMs();
  }
  //! Half of the ticks the thread could have had
  bool keptUp() const
  {
    const double ms = std::max(0., clock.nsecsElapsed() / 1e6 - waited);
    return double(late.size()) >= 0.5 * ms / 10.;
  }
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
Device::Node* makeDevice(
    score::Document& doc, quint16 port,
    const std::vector<int>& ids = {std::begin(blob_ids), std::end(blob_ids)})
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
  for(int id : ids)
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
    const int64_t droppedBefore = droppedDatagrams(port);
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
    const bool firstKeptUp = probe.keptUp();
    const double firstWaited = probe.waited;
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
    const bool lastKeptUp = probe.keptUp();
    const double lastWaited = probe.waited;
    // What the takes received so far, against what was sent since they
    // started: 3 numbers for each vec3 message, 1 for each int, of 6 messages
    // per blob and frame
    std::size_t received = 0;
    for(auto* t : Process::LiveTakes::instance().takes())
      received += t->valueCount();
    const int64_t sentWhileRecording = sender.sent.load() - sentBefore;
    const int64_t dropped = droppedDatagrams(port) - droppedBefore;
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

    const auto report
        = QStringLiteral(
              "record_many_addresses seconds=%1 rate=%2 sent=%3 "
              "first_s_p99_ms=%4 first_s_max_ms=%5 last_s_p50_ms=%6 "
              "last_s_p99_ms=%7 last_s_max_ms=%8 stop_ms=%9 stop_done=%10 "
              "rss_at_stop_mb=%11 rss_after_mb=%12 recorded_ms=%13 exposed=%14 "
              "gui_busy_first_s_pct=%15 gui_busy_last_s_pct=%16 "
              "probe_samples_first=%17 probe_samples_last=%18 "
              "values_received=%19 messages_sent=%20 "
              "waited_first_ms=%21 waited_last_ms=%22 dropped_by_system=%23")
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
              .arg(sentWhileRecording)
              .arg(firstWaited, 0, 'f', 0)
              .arg(lastWaited, 0, 'f', 0)
              .arg(dropped);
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
      CHECK(firstKeptUp);
      CHECK(lastKeptUp);
      CHECK(lastP99 < 100. + lastWaited);
      if(lastBusy)
        CHECK(*lastBusy < 90.);
      // Values drained up to the last update of the live takes: a few
      // frames late at most. What the system dropped never came to score.
      const double expected
          = double(sentWhileRecording - dropped) / 6. * (4 * 3 + 2);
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

TEST_CASE(
    "Thousands of addresses selected in the explorer are listed once each in their order",
    "[recording][addresses][selection][scale]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    recordingSettings(ctx);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    // 3334 blobs of 6 addresses: 20004
    const auto ids = blobIds(3334);
    const std::size_t count = ids.size() * 6;
    auto* dev = makeDevice(*doc, freeUdpPort(), ids);
    spin(200);

    // What the explorer shows, from the top: the order they are recorded in
    std::vector<State::Address> expected;
    expected.reserve(count);
    for(auto& blob : *dev)
      for(auto& b : blob)
        for(auto& leaf : b)
          expected.push_back(Device::address(leaf).address);
    REQUIRE(expected.size() == count);

    auto& explorer = Explorer::deviceExplorerFromContext(doc->context());
    Explorer::DeviceExplorerView view;
    view.setModel(&explorer);
    explorer.setView(&view);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    const auto timed = [&](std::vector<Device::Node*> nodes) {
      view.selectionModel()->clearSelection();
      for(auto* n : nodes)
        view.selectionModel()->select(
            explorer.modelIndexFromNode(*n, 0),
            QItemSelectionModel::Select | QItemSelectionModel::Rows);
      QElapsedTimer clock;
      clock.start();
      auto a = rec.selectedAddresses(doc->context());
      return std::make_pair(std::move(a), clock.elapsed());
    };

    // The device, then the device with a blob and an address under it
    auto& blob = *dev->begin();
    auto& first = *blob.begin();
    for(const auto& nodes :
        {std::vector<Device::Node*>{dev},
         std::vector<Device::Node*>{dev, &first, &*first.begin(), &blob}})
    {
      const auto [addresses, ms] = timed(nodes);
      INFO(nodes.size() << " nodes selected, " << ms << " ms");
      CHECK(addresses == expected);
      appendReport(QStringLiteral("record_selection addresses=%1 nodes=%2 ms=%3")
                       .arg(addresses.size())
                       .arg(nodes.size())
                       .arg(ms));
      // Each address checked once: searching each among those before it is
      // 2·10⁸ comparisons here, a minute in a debug build
      if(check_budgets)
        CHECK(ms < 10000);
    }
    explorer.setView(nullptr);
  });
}

namespace
{
//! What the node of a state plays, read on the thread that plays it
std::shared_ptr<const ossia::state>
playedState(Execution::DocumentPlugin& exec, const Scenario::StateModel& st)
{
  auto* comp = score::findComponent<Execution::StateComponent>(st.components());
  if(!comp || !comp->node())
    return {};
  // The conversions made for the last changes are sent first
  spin(100);
  auto copy = std::make_shared<ossia::state>();
  auto copied = std::make_shared<std::atomic_bool>(false);
  exec.context().executionQueue.enqueue([node = comp->node(), copy, copied] {
    *copy = node->data;
    copied->store(true, std::memory_order_release);
  });
  if(!spin_until([&] { return copied->load(std::memory_order_acquire); }, 10000))
    return {};
  return copy;
}

const Scenario::TemporalIntervalPresenter*
presenterOf(score::Document& doc, const Scenario::IntervalModel& box)
{
  auto* p = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(doc);
  if(!p)
    return nullptr;
  for(auto* item : p->view().scene().items())
    if(auto* v = dynamic_cast<Scenario::TemporalIntervalView*>(item);
       v && &v->presenter().model() == &box)
      return &v->presenter();
  return nullptr;
}

//! Where the slots and layers of a box are, in the box
struct Layout
{
  double height{};
  std::vector<QPointF> headers, footers;
  std::vector<QRectF> layers;
  bool operator==(const Layout&) const = default;
};
Layout layoutOf(const Scenario::TemporalIntervalPresenter& p)
{
  Layout l;
  l.height = p.view()->height();
  for(const auto& slot : p.getSlots())
    if(auto* s = ossia::get_if<Scenario::LayerSlotPresenter>(&slot))
    {
      l.headers.push_back(s->header->pos());
      l.footers.push_back(s->footer->pos());
      for(const auto& ld : s->layers)
        if(auto* v = ld.mainView())
          l.layers.push_back(v->mapRectToItem(p.view(), v->boundingRect()));
    }
  return l;
}
}

TEST_CASE(
    "Recording many addresses from their first value arms and places quickly",
    "[recording][addresses][bench][scale]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    recordingSettings(ctx);
    ctx.settings<Curve::Settings::Model>().setPlayWhileRecording(true);
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    const auto sorted = [](std::vector<State::Address> v) {
      std::sort(v.begin(), v.end(), [](auto& l, auto& r) {
        return l.toString() < r.toString();
      });
      return v;
    };

    // Placed as automations, then as messages;
    // SCORE_REC_SCALE_PLACEMENT=automations or messages measures one
    std::vector<bool> placements{true, false};
    if(const char* env = std::getenv("SCORE_REC_SCALE_PLACEMENT"))
      placements = {QByteArray{env} == "automations"};

    // The tracker's 114 addresses, then 1002; SCORE_REC_SCALE_BLOBS=a,b,...
    // measures other sizes, in blobs of 6 addresses
    std::vector<int> sizes{int(std::size(blob_ids)), 167};
    if(const char* env = std::getenv("SCORE_REC_SCALE_BLOBS"))
    {
      sizes.clear();
      for(const auto& n : QByteArray{env}.split(','))
        if(const int b = n.toInt(); b > 0)
          sizes.push_back(b);
    }
    for(const bool asAutomations : placements)
    for(const int blobs : sizes)
    {
      const auto placement = asAutomations ? Recording::AddressPlacement::Automations
                                           : Recording::AddressPlacement::Messages;
      const auto ids = blobIds(blobs);
      const std::size_t count = ids.size() * 6;
      INFO(count << " addresses as " << (asAutomations ? "automations" : "messages"));
      auto* doc = score::test::new_document(ctx);
      REQUIRE(doc);
      const quint16 port = freeUdpPort();
      auto* dev = makeDevice(*doc, port, ids);
      spin(200);
      auto* iface = doc->context()
                        .plugin<Explorer::DeviceDocumentPlugin>()
                        .list()
                        .findDevice("OSC");
      REQUIRE(iface);

      auto& explorer = Explorer::deviceExplorerFromContext(doc->context());
      Explorer::DeviceExplorerView view;
      view.setModel(&explorer);
      explorer.setView(&view);
      view.selectionModel()->select(
          explorer.modelIndexFromNode(*dev, 0),
          QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
      const auto addresses = rec.selectedAddresses(doc->context());
      REQUIRE(addresses.size() == count);
      const auto listenedBefore = sorted(iface->listeningRequests());

      // Record automations from a point of the scenario, stopped: every
      // address is listened to, the first value starts playback from there
      auto& scenar = score::test::base_scenario(*doc);
      QElapsedTimer armClock;
      armClock.start();
      auto* session = rec.recordAddresses(
          scenar, Scenario::Point{TimeVal::fromMsecs(1000), 0.3}, addresses, placement);
      const int64_t armMs = armClock.elapsed();
      REQUIRE(session);
      REQUIRE(session->sources() == int(count));
      bool finished = false;
      QStringList warnings;
      QPointer<Scenario::IntervalModel> placedBox;
      QObject::connect(session, &Recording::RecordSession::finished, [&] {
        finished = true;
        placedBox = session->placedBox();
        warnings = session->warnings();
      });

      // Listened to: what was before, and each address once
      {
        auto expected = listenedBefore;
        expected.insert(expected.end(), addresses.begin(), addresses.end());
        expected = sorted(std::move(expected));
        expected.erase(std::unique(expected.begin(), expected.end()), expected.end());
        CHECK(sorted(iface->listeningRequests()) == expected);
      }
      auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
      REQUIRE(!exec.isPlaying());

      ReceivedAddresses received;
      REQUIRE(iface->getDevice());
      iface->getDevice()->on_message.connect<&ReceivedAddresses::add>(received);
      BlobSender sender;
      sender.port = port;
      sender.rate = 20;
      sender.ids = ids;
      QElapsedTimer firstClock;
      firstClock.start();
      sender.start();
      const bool playing = spin_until([&] { return exec.isPlaying(); }, 30000);
      const int64_t firstMs = firstClock.elapsed();
      REQUIRE(playing);
      received.clear();
      idle(1500);

      const int64_t dropped = droppedDatagrams(port);
      const auto receivedPlaying = received.sorted();
      QElapsedTimer stopClock;
      stopClock.start();
      rec.stopSession();
      const bool done = spin_until([&] { return finished; }, 300000);
      const int64_t stopMs = stopClock.elapsed();
      // Nothing more comes before the device closes: its last messages
      // are received meanwhile
      sender.stop();
      spin(300);
      REQUIRE(done);
      INFO(warnings.join(" | ").toStdString());
      CHECK(warnings.filter("missing").isEmpty());
      REQUIRE(placedBox);
      // Every address, but for those the system dropped before score could read
      // them: then each one that the device received
      QStringList all;
      for(const auto& a : addresses)
        all.push_back(a.toString());
      all.sort();
      if(dropped == 0)
        CHECK(missingFrom(receivedPlaying, all) == "");
      const auto& toRecord = dropped == 0 ? all : receivedPlaying;
      // What the box's states play: what they hold, converted afresh
      if(asAutomations)
      {
        std::size_t automations = 0;
        for(auto& p : placedBox->processes)
          automations += qobject_cast<const Automation::ProcessModel*>(&p) != nullptr;
        for(auto* st : {&Scenario::startState(*placedBox, scenar),
                        &Scenario::endState(*placedBox, scenar)})
        {
          const auto fresh = Engine::score_to_ossia::state(
              *st, *exec.context().execState, Engine::score_to_ossia::StatePlay::Execution);
          CHECK(fresh.size() == automations);
          const auto played = playedState(exec, *st);
          REQUIRE(played);
          CHECK(*played == fresh);
        }
      }
      engine.execution().request_stop();
      spin(300);

      // Nothing listened to that was not before
      CHECK(sorted(iface->listeningRequests()) == listenedBefore);

      // In the box placed: an automation for each number of each address, or
      // a process which sends every address
      std::size_t placed = 0;
      if(asAutomations)
      {
        QStringList got;
        for(auto& p : placedBox->processes)
        {
          auto* a = qobject_cast<const Automation::ProcessModel*>(&p);
          if(!a)
            continue;
          placed++;
          const auto& addr = a->address().address;
          const auto& acc = a->address().qualifiers.get().accessors;
          got.push_back(
              addr.toString()
              + (acc.empty() ? QString{} : QStringLiteral("[%1]").arg(acc.front())));
          INFO(got.back().toStdString());
          CHECK(!a->curve().segments().empty());
          CHECK(a->min() <= a->max());
          REQUIRE(addr.path.size() == 3);
          // What the tracker sent: its id, 1 for active, the centroid around
          // (3, 2.5, 5) +- 1; from what the address held when it was armed, 0
          const auto holds = [&](double v) {
            return a->min() - 1e-6 <= v && v <= a->max() + 1e-6;
          };
          if(addr.path[2] == "id")
            CHECK(holds(addr.path[1].toInt()));
          else if(addr.path[2] == "active")
            CHECK(holds(1.));
          else if(addr.path[2] == "centroid")
          {
            REQUIRE(acc.size() == 1);
            const double mid = acc[0] == 0 ? 3. : acc[0] == 1 ? 2.5 : 5.;
            CHECK((a->min() == 0. || a->min() >= mid - 1.2));
            CHECK(a->max() >= mid - 1.2);
            CHECK(a->max() <= mid + 1.2);
          }
        }
        const auto numbers = [](const QStringList& addresses) {
          QStringList res;
          for(const auto& a : addresses)
          {
            if(a.endsWith("/id") || a.endsWith("/active"))
              res.push_back(a);
            else
              for(int c = 0; c < 3; c++)
                res.push_back(a + QStringLiteral("[%1]").arg(c));
          }
          res.sort();
          return res;
        };
        got.sort();
        CHECK(std::ranges::adjacent_find(got) == got.end());
        CHECK(missingFrom(got, numbers(toRecord)) == "");
        CHECK(missingFrom(numbers(all), got) == "");

        // Where the box shows them: as a full layout puts them
        auto* shown = presenterOf(*doc, *placedBox);
        REQUIRE(shown);
        const auto before = layoutOf(*shown);
        CHECK(!before.headers.empty());
        auto& box = const_cast<Scenario::IntervalModel&>(*placedBox);
        const Scenario::SlotId first{0, Scenario::Slot::SmallView};
        const double h = box.smallView().at(0).height;
        box.setSlotHeight(first, h + 1.);
        box.setSlotHeight(first, h);
        CHECK(layoutOf(*shown) == before);
      }
      else
      {
        REQUIRE(placedBox->processes.size() == 1);
        auto* sub = qobject_cast<Messages::ProcessModel*>(&*placedBox->processes.begin());
        REQUIRE(sub);
        placed = sub->messages().size();
        QStringList sent;
        for(auto& l : sub->lanes())
          sent.push_back(l.address.address.toString());
        sent.sort();
        CHECK(missingFrom(sent, toRecord) == "");
        CHECK(missingFrom(all, sent) == "");
      }

      appendReport(QStringLiteral("record_scale addresses=%1 placement=%2 arm_ms=%3 "
                                  "first_ms=%4 stop_ms=%5 placed=%6 received=%7 "
                                  "dropped_by_system=%8")
                       .arg(count)
                       .arg(asAutomations ? "automations" : "messages")
                       .arg(armMs)
                       .arg(firstMs)
                       .arg(stopMs)
                       .arg(placed)
                       .arg(receivedPlaying.size())
                       .arg(dropped));
      if(check_budgets)
      {
        // Measured in a debug build: 114 addresses armed in 9 ms, 1002 in
        // 546 ms, when each address searched the device's requests and each
        // take shown laid out all those before it
        CHECK(armMs < 200);
        // As automations, measured in a debug build: 4.4 s for 114 addresses
        // and 403 s for 1002 when the box laid out all its layers again and
        // its states were converted again for each automation added
        if(asAutomations)
          CHECK(stopMs < (count > 200 ? 60000 : 5000));
        else
          CHECK(stopMs < 20000);
      }
      explorer.setView(nullptr);
      score::test::close_all_documents(ctx);
    }
  });
}

TEST_CASE(
    "The messages of many addresses are placed as they came",
    "[recording][messages][bench][scale]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    for(const int count : {114, 1002})
    {
      INFO(count << " addresses");
      auto* doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& scenar = score::test::base_scenario(*doc);
      const auto takes = frameTakes(count);
      // Not thinned out: a curve's simplification is of no use to messages
      Recording::CurveOptions curves;
      curves.simplify = true;
      curves.simplificationRatio = 100.;

      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      QElapsedTimer placeClock;
      placeClock.start();
      auto* box = Recording::placeAddressTakes(
          m, scenar, 0.3, takes, Recording::AddressPlacement::Messages, curves);
      const int64_t placeMs = placeClock.elapsed();
      REQUIRE(box);
      m.commit();

      REQUIRE(box->processes.size() == 1);
      auto* sub = qobject_cast<Messages::ProcessModel*>(&*box->processes.begin());
      REQUIRE(sub);
      REQUIRE(sub->lanes().size() == takes.size());

      // Every value of every address, at its date, in the order it came
      std::size_t expected = 0;
      std::vector<std::vector<std::pair<int64_t, ossia::value>>> placed(takes.size());
      for(const auto& msg : sub->messages())
        placed.at(sub->laneIndex(msg.lane)).emplace_back(msg.date.impl, msg.value);
      for(std::size_t i = 0; i < takes.size(); i++)
      {
        expected += takes[i].events.size();
        CHECK(sub->lanes()[i].address.address == takes[i].address);
        REQUIRE(placed[i].size() == takes[i].events.size());
        bool same = true;
        for(std::size_t k = 0; k < placed[i].size(); k++)
          same &= placed[i][k].first == takes[i].events[k].date
                  && placed[i][k].second == takes[i].events[k].value;
        CHECK(same);
      }
      CHECK(sub->messages().size() == expected);
      CHECK(std::ranges::is_sorted(
          sub->messages(), {}, [](const auto& msg) { return msg.date; }));

      // One step undone and done again
      doc->commandStack().undo();
      CHECK(scenar.intervals.size() == 0);
      doc->commandStack().redo();
      REQUIRE(scenar.intervals.size() == 1);

      appendReport(QStringLiteral("record_scale_messages addresses=%1 messages=%2 "
                                  "place_ms=%3")
                       .arg(count)
                       .arg(expected)
                       .arg(placeMs));
      if(check_budgets)
      {
        CHECK(placeMs < 2500);
      }
      score::test::close_all_documents(ctx);
    }
  });
}

TEST_CASE(
    "Values of many addresses waiting for playback cost the GUI little",
    "[recording][addresses][bench][scale]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    recordingSettings(ctx);
    // Armed from a point, stopped, playback started by the user: every value
    // that comes meanwhile is the first of its address
    ctx.settings<Curve::Settings::Model>().setPlayWhileRecording(false);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    const auto ids = blobIds(167);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    const quint16 port = freeUdpPort();
    auto* dev = makeDevice(*doc, port, ids);
    spin(200);
    auto& explorer = Explorer::deviceExplorerFromContext(doc->context());
    Explorer::DeviceExplorerView view;
    view.setModel(&explorer);
    explorer.setView(&view);
    view.selectionModel()->select(
        explorer.modelIndexFromNode(*dev, 0),
        QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    const auto addresses = rec.selectedAddresses(doc->context());
    REQUIRE(addresses.size() == ids.size() * 6);

    auto* session = rec.recordAddresses(
        score::test::base_scenario(*doc), Scenario::Point{TimeVal::fromMsecs(1000), 0.3},
        addresses, Recording::AddressPlacement::Messages);
    REQUIRE(session);
    bool finished = false;
    QObject::connect(session, &Recording::RecordSession::finished, [&] { finished = true; });

    BlobSender sender;
    sender.port = port;
    sender.rate = 60;
    sender.ids = ids;
    sender.start();
    idle(500);
    // Timed apart: a GUI thread that cannot keep up fires its timers late
    QElapsedTimer waited;
    waited.start();
    const int64_t sent0 = sender.sent.load();
    const auto busy = busyDuring(2000);
    const int64_t sent = sender.sent.load() - sent0;
    const int64_t waitedMs = waited.elapsed();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    CHECK(!exec.isPlaying());

    rec.stopSession();
    REQUIRE(spin_until([&] { return finished; }, 30000));
    // Nothing more comes before the device closes: its last messages
    // are received meanwhile
    sender.stop();
    spin(300);
    appendReport(QStringLiteral("record_scale_waiting addresses=%1 messages_per_s=%2 "
                                "gui_busy_pct=%3 measured_for_ms=%4")
                     .arg(addresses.size())
                     .arg(sent * 1000 / std::max<int64_t>(1, waitedMs))
                     .arg(shown(busy))
                     .arg(waitedMs));
    if(check_budgets)
    {
      // Two seconds of event loop that took two seconds: the GUI kept up.
      // Measured in a debug build at 60000 values a second: 76 to 84 % busy
      // when each value searched its address among its siblings, 63 to 66 %
      // since
      CHECK(waitedMs < 3000);
      if(busy)
        CHECK(*busy < 95.);
    }
    explorer.setView(nullptr);
    score::test::close_all_documents(ctx);
  });
}

TEST_CASE(
    "A take starts with one value per address, without the impulses that did not come, and "
    "is played",
    "[recording][messages]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    recordingSettings(ctx);
    ctx.settings<Curve::Settings::Model>().setPlayWhileRecording(true);
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    const quint16 port = freeUdpPort();
    auto* dev = makeDevice(*doc, port, {});
    auto& proxy
        = doc->context().plugin<Explorer::DeviceDocumentPlugin>().updateProxy;
    int row = 0;
    for(const auto& [name, value] :
        {std::pair{"cue", ossia::value{0}}, std::pair{"bang", ossia::value{ossia::impulse{}}}})
    {
      Device::AddressSettings as;
      as.name = name;
      as.value = value;
      as.ioType = ossia::access_mode::BI;
      proxy.addAddress(Device::NodePath{*dev}, as, row++);
    }
    spin(200);

    QUdpSocket sock;
    const auto send = [&](QByteArray message) {
      sock.writeDatagram(message, QHostAddress::LocalHost, port);
      spin(150);
    };
    const auto cue = [&](char v) {
      send(QByteArray("/cue\0\0\0\0,i\0\0\0\0\0", 15) + v);
    };
    const auto bang = [&] { send(QByteArray("/bang\0\0\0,I\0\0", 12)); };
    cue(7);
    bang();

    auto& scenar = score::test::base_scenario(*doc);
    auto* session = rec.recordAddresses(
        scenar, Scenario::Point{TimeVal::fromMsecs(1000), 0.3},
        {State::Address{"OSC", {"cue"}}, State::Address{"OSC", {"bang"}}},
        Recording::AddressPlacement::Messages);
    REQUIRE(session);
    bool finished = false;
    QPointer<Scenario::IntervalModel> box;
    QObject::connect(session, &Recording::RecordSession::finished, [&] {
      finished = true;
      box = session->placedBox();
    });
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    cue(3);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }, 30000));
    spin(300);
    cue(4);
    bang();
    rec.stopSession();
    REQUIRE(spin_until([&] { return finished; }, 30000));
    engine.execution().request_stop();
    spin(300);

    REQUIRE(box);
    REQUIRE(box->processes.size() == 1);
    auto* p = qobject_cast<Messages::ProcessModel*>(&*box->processes.begin());
    REQUIRE(p);
    std::vector<ossia::value> cues;
    int bangs = 0;
    for(const auto& m : p->messages())
    {
      if(m.value.target<ossia::impulse>())
      {
        bangs++;
        CHECK(m.date > TimeVal::zero());
      }
      else
      {
        CHECK((m.date == TimeVal::zero()) == cues.empty());
        cues.push_back(m.value);
      }
    }
    CHECK(cues == std::vector<ossia::value>{3, 4});
    CHECK(bangs == 1);

    const auto boxId = box->id();
    REQUIRE(Scenario::startState(*box, scenar).previousInterval());
    engine.execution().request_play_from_here(TimeVal::zero());
    CHECK(spin_until([&] { return scenar.intervals.at(boxId).executing(); }, 10000));
    engine.execution().request_stop();
    spin(300);

    // Nothing leads to it in a scenario it is alone in: a second one is after
    // what is played, and a box from nowhere is not played
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    const auto s = [](double v) { return TimeVal::fromMsecs(1000 * v); };
    m.createBox(scenar, s(20), s(21), 0.8);
    auto& far = Recording::createLinkedBox(m, scenar, s(30), s(31), 0.5);
    m.commit();
    const auto& lead = scenar.intervals.at(
        *Scenario::startState(far, scenar).previousInterval());
    CHECK(
        Scenario::startEvent(lead, scenar).date()
        == Scenario::endEvent(scenar.intervals.at(boxId), scenar).date());
    score::test::close_all_documents(ctx);
  });
}

TEST_CASE(
    "A minute of 114 addresses at 60 Hz is recorded as messages with none lost",
    "[recording][messages][scale]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    recordingSettings(ctx);
    ctx.settings<Curve::Settings::Model>().setPlayWhileRecording(true);
    const int seconds = envInt("SCORE_REC_MESSAGES_SECONDS", 60);
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    const quint16 port = freeUdpPort();
    auto* dev = makeDevice(*doc, port);
    spin(200);

    auto& explorer = Explorer::deviceExplorerFromContext(doc->context());
    Explorer::DeviceExplorerView view;
    view.setModel(&explorer);
    explorer.setView(&view);
    view.selectionModel()->select(
        explorer.modelIndexFromNode(*dev, 0),
        QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    const auto addresses = rec.selectedAddresses(doc->context());
    REQUIRE(addresses.size() == 114);

    auto* session = rec.recordAddresses(
        score::test::base_scenario(*doc), Scenario::Point{TimeVal::fromMsecs(1000), 0.3},
        addresses, Recording::AddressPlacement::Messages);
    REQUIRE(session);
    bool finished = false;
    QStringList warnings;
    QPointer<Scenario::IntervalModel> box;
    QObject::connect(session, &Recording::RecordSession::finished, [&] {
      finished = true;
      box = session->placedBox();
      warnings = session->warnings();
    });

    BlobSender sender;
    sender.port = port;
    sender.numbered = true;
    sender.start();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    REQUIRE(spin_until([&] { return exec.isPlaying(); }, 30000));
    idle(seconds * 1000);
    sender.stop();
    spin(500);
    const int64_t dropped = droppedDatagrams(port);
    QElapsedTimer stopClock;
    stopClock.start();
    rec.stopSession();
    REQUIRE(spin_until([&] { return finished; }, 300000));
    const int64_t stopMs = stopClock.elapsed();
    engine.execution().request_stop();
    spin(300);

    INFO(warnings.join(" | ").toStdString());
    CHECK(warnings.isEmpty());
    REQUIRE(box);
    REQUIRE(box->processes.size() == 1);
    auto* p = qobject_cast<Messages::ProcessModel*>(&*box->processes.begin());
    REQUIRE(p);
    REQUIRE(p->lanes().size() == 114);

    // Each address: every frame from its first one to the last one sent
    std::vector<std::vector<int>> frames(114);
    for(const auto& m : p->messages())
    {
      const int n = m.value.get_type() == ossia::val_type::VEC3F
                        ? int(m.value.get<ossia::vec3f>()[0])
                        : ossia::convert<int>(m.value);
      frames[p->laneIndex(m.lane)].push_back(n);
    }
    const int last = int(sender.frames) - 1;
    int64_t missing = 0;
    int latest = 0;
    for(const auto& f : frames)
    {
      REQUIRE(!f.empty());
      latest = std::max(latest, f.front());
      missing += last + 1 - f.front() - int64_t(f.size());
      if(dropped == 0)
        CHECK(f.back() == last);
      CHECK(std::ranges::is_sorted(f));
    }
    appendReport(QStringLiteral("record_messages seconds=%1 sent=%2 placed=%3 missing=%4 "
                                "first_frame=%5 stop_ms=%6 dropped_by_system=%7")
                     .arg(seconds)
                     .arg(int64_t(sender.sent))
                     .arg(p->messages().size())
                     .arg(missing)
                     .arg(latest)
                     .arg(stopMs)
                     .arg(dropped));
    // None but those the system dropped before score could read them
    CHECK(missing <= dropped);
    CHECK(last >= seconds * 59);
    if(check_budgets)
    {
      // Recorded from the first frame, or from a few later when playback
      // takes time to start
      CHECK(latest < 60);
      CHECK(stopMs < 20000);
    }
    explorer.setView(nullptr);
    score::test::close_all_documents(ctx);
  });
}
