// A process's clock drives the interval it is in through the execution's hub,
// as its follow settings say; the settings are saved with the process.

#include <Process/Execution/IntervalDrive.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessFactory.hpp>
#include <Process/ProcessList.hpp>
#include <Process/FollowSettings.hpp>
#include <Process/Inspector/FollowSettingsWidget.hpp>

#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <score/model/EntitySerialization.hpp>
#include <score/plugins/SerializableHelpers.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/dataflow/graph/tick_methods.hpp>
#include <ossia/detail/flicks.hpp>
#include <ossia/editor/expression/expression.hpp>
#include <ossia/editor/scenario/scenario.hpp>
#include <ossia/editor/scenario/time_event.hpp>
#include <ossia/editor/scenario/time_interval.hpp>
#include <ossia/editor/scenario/time_sync.hpp>
#include <ossia/sync/clock_endpoint.hpp>

#include <QCheckBox>

#include <catch2/catch_all.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>

namespace
{
constexpr double fps = ossia::flicks_per_second<double>;
constexpr int frames = 512;
constexpr double rate = 48000.;
constexpr double dt = frames / rate;

struct rig
{
  ossia::execution_state st;
  std::shared_ptr<ossia::graph_interface> graph = ossia::make_graph(ossia::graph_setup_options{});
  std::shared_ptr<ossia::scenario> scen = std::make_shared<ossia::scenario>();
  std::shared_ptr<ossia::time_interval> itv;
  std::shared_ptr<ossia::sync::hub> hub = std::make_shared<ossia::sync::hub>();
  std::shared_ptr<ossia::sync::clock_endpoint> clock
      = std::make_shared<ossia::sync::clock_endpoint>();
  int64_t frame{};

  rig()
  {
    st.sampleRate = rate;
    st.bufferSize = frames;
    st.samplesToModelRatio = fps / rate;
    st.modelToSamplesRatio = rate / fps;
    auto start_sync = scen->get_start_time_sync();
    auto e0 = std::make_shared<ossia::time_event>(
        ossia::time_event::exec_callback{}, *start_sync,
        ossia::expressions::make_expression_true());
    start_sync->insert(start_sync->get_time_events().end(), e0);
    auto end_sync = std::make_shared<ossia::time_sync>();
    scen->add_time_sync(end_sync);
    auto e1 = std::make_shared<ossia::time_event>(
        ossia::time_event::exec_callback{}, *end_sync,
        ossia::expressions::make_expression_true());
    end_sync->insert(end_sync->get_time_events().end(), e1);
    const ossia::time_value end{int64_t(1000. * fps)};
    itv = ossia::time_interval::create(
        [](auto&&...) {}, *e0, *e1, end, end, ossia::Infinite);
    scen->add_time_interval(itv);
    scen->start();
  }
  ~rig() { graph->clear(); }

  double host() const { return frame / rate; }
  double date() const { return double(itv->get_date().impl) / fps; }

  void run(double seconds)
  {
    ossia::buffer_tick tick{st, *graph, *scen, {}};
    for(int i = 0, n = int(seconds / dt); i < n; i++)
    {
      ossia::sync::source_sample s;
      s.valid = true;
      s.running = true;
      s.position = 50. + host();
      s.host_ns = int64_t(host() * 1e9);
      clock->set(s);
      hub->start_tick({s.host_ns, frames, rate});
      tick(frames, host());
      hub->end_tick({s.host_ns, frames, rate});
      frame += frames;
    }
  }
};

const auto synchronizer_uuid = UuidKey<Process::ProcessModel>::fromString(
    QStringLiteral("d479d5cc-d4cb-4180-80b1-44ec1786bca3"));
const auto gain_uuid = UuidKey<Process::ProcessModel>::fromString(
    QStringLiteral("6c158669-0f81-41c9-8cc6-45820dcda867"));

Process::ProcessModel* make_process(
    const score::DocumentContext& dctx, const UuidKey<Process::ProcessModel>& key, int id)
{
  auto& pl = dctx.app.interfaces<Process::ProcessFactoryList>();
  auto* fac = pl.get(key);
  if(!fac)
    return nullptr;
  return fac->make(
      TimeVal::fromMsecs(1000), fac->customConstructionData(),
      Id<Process::ProcessModel>{id}, dctx, &dctx.document.model());
}

void remove_member(rapidjson::Value& v, const char* key)
{
  if(v.IsObject())
  {
    v.RemoveMember(key);
    for(auto& m : v.GetObject())
      remove_member(m.value, key);
  }
  else if(v.IsArray())
  {
    for(auto& e : v.GetArray())
      remove_member(e, key);
  }
}

Process::ProcessModel* load_json(
    const Process::ProcessModel& proc, const score::DocumentContext& dctx,
    const char* remove = nullptr)
{
  auto& pl = dctx.app.interfaces<Process::ProcessFactoryList>();
  JSONReader reader;
  reader.readFrom(proc);
  auto json = readJson(reader.toByteArray());
  if(remove)
    remove_member(json, remove);
  JSONObject::Deserializer des{json};
  return deserialize_interface(pl, des, dctx, &dctx.document.model());
}

bool writes_member(const Process::ProcessModel& proc, const char* key)
{
  JSONReader reader;
  reader.readFrom(proc);
  return reader.toByteArray().contains(QByteArray("\"" + QByteArray(key) + "\""));
}

}

TEST_CASE("a process's clock drives its interval while it runs", "[sync][drive]")
{
  rig r;
  Execution::IntervalDrive drive{r.hub, r.clock};
  Process::FollowSettings s;
  drive.setSettings(s);
  drive.start(r.itv.get());
  r.run(2.);
  CHECK(r.date() == Catch::Approx(52.).epsilon(0).margin(0.02));

  // Drive off: the interval runs by itself from where it is
  s.drive = false;
  drive.setSettings(s);
  CHECK_FALSE(r.itv->driven());
  const double before = r.date();
  r.run(1.);
  CHECK(r.date() == Catch::Approx(before + 1.).epsilon(0).margin(2 * dt));

  // Back on: it rejoins the clock
  s.drive = true;
  drive.setSettings(s);
  r.run(1.);
  CHECK(r.date() == Catch::Approx(50. + r.host()).epsilon(0).margin(0.02));

  // The process stops: the interval is its own again
  drive.stop();
  CHECK_FALSE(r.itv->driven());
  CHECK(r.hub->bindings().empty());
}

TEST_CASE("follow settings are saved and loaded", "[sync][drive]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    Process::FollowSettings s;
    s.drive = false;
    s.offset = -3600.;
    s.mode = Process::FollowSettings::PositionOnly;
    s.ifNoSync = Process::FollowSettings::KeepSpeed;
    s.jumpThreshold = 0.25;
    s.maxCorrection = 0.05;
    s.timeConstant = 2.;
    s.smoothing = 0.5;
    s.deadReckoning = 0.5;
    s.estimationWindow = 0.2;
    s.filterStrength = 0.3;
    s.jamSync = true;
    {
      const QByteArray bytes = DataStreamReader::marshall(s);
      Process::FollowSettings r;
      DataStream::Deserializer d{bytes};
      d.writeTo(r);
      CHECK(r == s);
    }
    {
      JSONReader reader;
      reader.readFrom(s);
      const auto json = readJson(reader.toByteArray());
      Process::FollowSettings r;
      JSONObject::Deserializer d{json};
      d.writeTo(r);
      CHECK(r == s);
    }
    {
      // Written before follow settings existed: the defaults
      const auto json = readJson("{}");
      Process::FollowSettings r;
      r.drive = false;
      JSONObject::Deserializer d{json};
      d.writeTo(r);
      CHECK(r == Process::FollowSettings{});
    }
  });
}

TEST_CASE("the follow settings widget gives what it shows", "[sync][drive]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    Process::FollowSettingsWidget w;
    Process::FollowSettings got;
    int edits = 0;
    QObject::connect(
        &w, &Process::FollowSettingsWidget::edited, [&](const Process::FollowSettings& s) {
      got = s;
      edits++;
    });

    Process::FollowSettings s;
    s.jumpThreshold = 0.5;
    w.setSettings(s);
    CHECK(edits == 0);
    CHECK(w.settings() == s);

    auto drive = w.findChild<QCheckBox*>("drive");
    REQUIRE(drive);
    drive->setChecked(false);
    CHECK(edits == 1);
    CHECK_FALSE(got.drive);
    CHECK(got.jumpThreshold == 0.5);

    if(const auto dir = qEnvironmentVariable("SCORE_SYNC_SCREENSHOT_DIR"); !dir.isEmpty())
    {
      drive->setChecked(true);
      w.adjustSize();
      w.grab().save(dir + "/follow-settings.png");
      Process::FollowSettingsWidget ts;
      ts.setDriveToggle(false);
      ts.adjustSize();
      ts.grab().save(dir + "/follow-settings-timeline-sync.png");
    }
  });
}

TEST_CASE("a clock process keeps its follow settings when saved", "[sync][drive]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dctx = doc->context();

    auto* proc = make_process(dctx, synchronizer_uuid, 4601);
    REQUIRE(proc);
    CHECK(proc->flags() & Process::ProcessFlags::ClockSource);
    CHECK(proc->followSettings().drive);

    auto s = proc->followSettings();
    s.drive = false;
    s.jumpThreshold = 0.25;
    proc->setFollowSettings(s);

    {
      const QByteArray bytes = DataStreamReader::marshall(*proc);
      DataStream::Deserializer des{bytes};
      auto* loaded = deserialize_interface(
          dctx.app.interfaces<Process::ProcessFactoryList>(), des, dctx,
          &dctx.document.model());
      REQUIRE(loaded);
      CHECK(loaded->followSettings() == s);
      delete loaded;
    }
    {
      auto* loaded = load_json(*proc, dctx);
      REQUIRE(loaded);
      CHECK(loaded->followSettings() == s);
      delete loaded;
    }

    // Saved before processes could drive their interval: they don't
    s.drive = true;
    proc->setFollowSettings(s);
    {
      auto* loaded = load_json(*proc, dctx, "Follow");
      REQUIRE(loaded);
      CHECK_FALSE(loaded->followSettings().drive);
      delete loaded;
    }

    auto* gain = make_process(dctx, gain_uuid, 4602);
    REQUIRE(gain);
    CHECK_FALSE(gain->flags() & Process::ProcessFlags::ClockSource);
    CHECK_FALSE(writes_member(*gain, "Follow"));
    CHECK(writes_member(*proc, "Follow"));
    delete gain;
    delete proc;
  });
}

#include <Effect/EffectLayer.hpp>
#include <Process/Style/Pixmaps.hpp>

#include <score_test/Project.hpp>

#include <score/graphics/widgets/QGraphicsPixmapToggle.hpp>

#include <QGraphicsRectItem>

TEST_CASE("a clock process's header shows and toggles Drive interval", "[sync][drive]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dctx = doc->context();
    auto* proc = score::test::add_process(
        *doc, QStringLiteral("d479d5cc-d4cb-4180-80b1-44ec1786bca3"), {});
    REQUIRE(proc);
    auto* gain = score::test::add_process(
        *doc, QStringLiteral("6c158669-0f81-41c9-8cc6-45820dcda867"), {});
    REQUIRE(gain);
    QObject owner;
    QGraphicsRectItem root;

    CHECK_FALSE(Process::makeDriveButton(*gain, dctx, &owner, &root));

    auto* item = Process::makeDriveButton(*proc, dctx, &owner, &root);
    REQUIRE(item);
    auto* btn = dynamic_cast<score::QGraphicsPixmapToggle*>(item);
    REQUIRE(btn);
    auto& pixmaps = Process::Pixmaps::instance();
    auto shows = [&](const QPixmap& p) { return btn->pixmap().cacheKey() == p.cacheKey(); };
    CHECK(shows(pixmaps.drive_on));

    // Clicked: Drive off, undoably
    btn->toggled(false);
    CHECK_FALSE(proc->followSettings().drive);
    CHECK(shows(pixmaps.drive_off));
    doc->commandStack().undo();
    CHECK(proc->followSettings().drive);
    CHECK(shows(pixmaps.drive_on));

  });
}
