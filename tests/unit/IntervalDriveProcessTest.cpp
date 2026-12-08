// A process's clock drives the interval it is in through the execution's hub,
// as its Drive interval controls say; a document saved before them loads with
// Drive interval off.

#include <Process/Execution/IntervalDrive.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessFactory.hpp>
#include <Process/ProcessList.hpp>
#include <Process/Dataflow/Port.hpp>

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
#include <Effect/EffectLayer.hpp>
#include <Process/Style/Pixmaps.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>
#include <score/graphics/widgets/QGraphicsPixmapToggle.hpp>
#include <QGraphicsRectItem>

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

//! As saved before the inlet with this id existed
Process::ProcessModel* load_json_without_inlet(
    const Process::ProcessModel& proc, const score::DocumentContext& dctx, int inlet_id)
{
  auto& pl = dctx.app.interfaces<Process::ProcessFactoryList>();
  JSONReader reader;
  reader.readFrom(proc);
  auto json = readJson(reader.toByteArray());
  auto& inlets = json["Inlets"];
  for(auto it = inlets.Begin(); it != inlets.End(); ++it)
  {
    if((*it)["id"].GetInt() == inlet_id)
    {
      inlets.Erase(it);
      break;
    }
  }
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
  const ossia::sync::follow_options s;
  drive.setSettings(s, true);
  drive.start(r.itv.get());
  r.run(2.);
  CHECK(r.date() == Catch::Approx(52.).epsilon(0).margin(0.02));

  // Drive off: the interval runs by itself from where it is
  drive.setSettings(s, false);
  CHECK_FALSE(r.itv->driven());
  const double before = r.date();
  r.run(1.);
  CHECK(r.date() == Catch::Approx(before + 1.).epsilon(0).margin(2 * dt));

  // Back on: it rejoins the clock
  drive.setSettings(s, true);
  r.run(1.);
  CHECK(r.date() == Catch::Approx(50. + r.host()).epsilon(0).margin(0.02));

  // The process stops: the interval is its own again
  drive.stop();
  CHECK_FALSE(r.itv->driven());
  CHECK(r.hub->bindings().empty());
}

TEST_CASE("a document saved before Drive interval loads with it off", "[sync][drive]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dctx = doc->context();
    auto* proc = make_process(dctx, synchronizer_uuid, 4601);
    REQUIRE(proc);
    CHECK(proc->flags() & Process::ProcessFlags::ClockSource);
    auto& drive = score::test::control_named(*proc, "Drive interval");
    CHECK(ossia::convert<bool>(drive.value()));

    // Saved with it: as saved
    {
      auto* loaded = load_json(*proc, dctx);
      REQUIRE(loaded);
      CHECK(ossia::convert<bool>(score::test::control_named(*loaded, "Drive interval").value()));
      delete loaded;
    }
    // Saved without it: off
    {
      auto* loaded = load_json_without_inlet(*proc, dctx, drive.id().val());
      REQUIRE(loaded);
      CHECK_FALSE(
          ossia::convert<bool>(score::test::control_named(*loaded, "Drive interval").value()));
      CHECK(loaded->inlets().size() == proc->inlets().size());
      delete loaded;
    }
    delete proc;
  });
}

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
    auto& drive = score::test::control_named(*proc, "Drive interval");
    btn->toggled(false);
    CHECK_FALSE(ossia::convert<bool>(drive.value()));
    CHECK(shows(pixmaps.drive_off));
    doc->commandStack().undo();
    CHECK(ossia::convert<bool>(drive.value()));
    CHECK(shows(pixmaps.drive_on));

  });
}
