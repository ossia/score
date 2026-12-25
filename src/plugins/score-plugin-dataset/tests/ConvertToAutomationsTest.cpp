// "Convert to automations" on a Dataset with a number, a vec2 and a text
// column at irregular times: an automation per number, where the rows are in
// time, in one undo step; the text column is reported and left out. Linear
// interpolation gives lines from row to row, Step gives stairs.

#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/OfflineAction/OfflineAction.hpp>

#include <Curve/CurveConversion.hpp>
#include <Curve/CurveModel.hpp>
#include <Curve/Segment/PointArray/PointArraySegment.hpp>

#include <Automation/AutomationModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QProgressDialog>
#include <QPushButton>
#include <QTimer>
#include <QTemporaryDir>
#include <QThread>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/ConvertToAutomations.hpp>
#include <Dataset/SettingsTabs.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Playback.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Project.hpp>

#include <cmath>
#include <functional>

using namespace score::test;
using namespace Dataset;
using Catch::Matchers::WithinAbs;

namespace
{
const QString datasetUuid = QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a");

template <typename F>
bool waitFor(F&& pred, int ms = 10000)
{
  QElapsedTimer timer;
  timer.start();
  while(!pred() && timer.elapsed() < ms)
  {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    QThread::msleep(1);
  }
  return pred();
}

// Rows at 0, 0.1, 0.4, 1 and 2 s.
//   speed: 1, 3, (missing), 7, 5
//   pos:   (0, 10), (1, 11), (2, 12), (3, 13), (4, 14)
//   label: text
constexpr double times[]{0., 0.1, 0.4, 1., 2.};

TablePtr makeTable()
{
  TableBuilder b{3};
  b.setName(0, "speed");
  b.setName(1, "pos");
  b.setName(2, "label");
  const double speed[]{1., 3., 0., 7., 5.};
  for(int r = 0; r < 5; r++)
  {
    b.time(std::llround(times[r] * 1e9));
    if(r == 2)
      b.missing(0);
    else
      b.number(0, speed[r], false);
    const float p[2]{float(r), float(r + 10)};
    b.list(1, p);
    b.text(2, std::string(1, char('a' + r)));
    b.endRow();
  }
  return b.finalize();
}

const QByteArray json = R"([
  {"time": 0,   "speed": 1,    "pos": [0, 10], "label": "a"},
  {"time": 0.1, "speed": 3,    "pos": [1, 11], "label": "b"},
  {"time": 0.4, "speed": null, "pos": [2, 12], "label": "c"},
  {"time": 1,   "speed": 7,    "pos": [3, 13], "label": "d"},
  {"time": 2,   "speed": 5,    "pos": [4, 14], "label": "e"}
])";

std::vector<Automation::ProcessModel*> automations(Scenario::IntervalModel& itv)
{
  std::vector<Automation::ProcessModel*> res;
  for(auto& p : itv.processes)
    if(auto a = qobject_cast<Automation::ProcessModel*>(&p))
      res.push_back(a);
  return res;
}

Automation::ProcessModel* named(Scenario::IntervalModel& itv, const QString& name)
{
  for(auto* a : automations(itv))
    if(a->metadata().getName() == name)
      return a;
  return nullptr;
}

double valueAt(const Automation::ProcessModel& a, double x)
{
  auto y = a.curve().valueAt(x);
  REQUIRE(y);
  return a.min() + *y * (a.max() - a.min());
}

//! The three automations of the table above, stretched over `duration`.
void checkAutomations(Scenario::IntervalModel& itv, TimeVal duration)
{
  REQUIRE(automations(itv).size() == 3);
  auto* speed = named(itv, "speed");
  auto* pos0 = named(itv, "pos.0");
  auto* pos1 = named(itv, "pos.1");
  REQUIRE(speed);
  REQUIRE(pos0);
  REQUIRE(pos1);
  for(auto* a : {speed, pos0, pos1})
  {
    CHECK(a->duration() == duration);
    CHECK(a->address().address.device.isEmpty());
  }

  CHECK(speed->min() == 1.);
  CHECK(speed->max() == 7.);
  // The column's range, for each of its floats
  CHECK(pos0->min() == 0.);
  CHECK(pos0->max() == 14.);
  CHECK(pos1->min() == 0.);
  CHECK(pos1->max() == 14.);

  // x: the time over the 2 s of the rows
  const auto x = [](double t) { return t / 2.; };
  // The missing cell is no point: 4 points, 3 segments
  CHECK(speed->curve().segments().size() == 3);
  CHECK_THAT(valueAt(*speed, x(0.)), WithinAbs(1., 1e-5));
  CHECK_THAT(valueAt(*speed, x(0.1)), WithinAbs(3., 1e-5));
  // At the missing row: between 3 at 0.1 s and 7 at 1 s
  CHECK_THAT(valueAt(*speed, x(0.4)), WithinAbs(3. + 4. * 0.3 / 0.9, 1e-5));
  CHECK_THAT(valueAt(*speed, x(1.)), WithinAbs(7., 1e-5));
  CHECK_THAT(valueAt(*speed, x(1.5)), WithinAbs(6., 1e-5));
  CHECK_THAT(valueAt(*speed, x(2.)), WithinAbs(5., 1e-5));

  CHECK(pos0->curve().segments().size() == 4);
  for(int r = 0; r < 5; r++)
  {
    CHECK_THAT(valueAt(*pos0, x(times[r])), WithinAbs(double(r), 1e-5));
    CHECK_THAT(valueAt(*pos1, x(times[r])), WithinAbs(double(r + 10), 1e-5));
  }
  // Irregular timing: halfway in time between 0.4 s and 1 s
  CHECK_THAT(valueAt(*pos1, x(0.7)), WithinAbs(12.5, 1e-5));
}

void convertOneStep(
    score::Document& doc, ProcessModel& data, TimeVal duration,
    const std::function<void()>& convert)
{
  auto& itv = base_interval(doc);
  auto& stack = doc.commandStack();
  const auto processes = itv.processes.size();
  const auto slots = itv.smallView().size();
  const int before = stack.currentIndex();

  convert();
  // Made on a worker when asked from the GUI: done once the command is there
  REQUIRE(waitFor([&] { return stack.currentIndex() != before; }));
  CHECK(stack.currentIndex() == before + 1);
  CHECK(itv.processes.size() == processes + 3);
  checkAutomations(itv, duration);
  // Each in a slot of its own, under those there were: none is stacked on
  // another layer
  REQUIRE(itv.smallView().size() == slots + 3);
  for(std::size_t i = slots; i < itv.smallView().size(); i++)
  {
    const auto& slot = itv.smallView()[i];
    REQUIRE(slot.processes.size() == 1);
    CHECK(qobject_cast<Automation::ProcessModel*>(&itv.processes.at(slot.processes.front())));
  }
  for(std::size_t i = 0; i < slots; i++)
    for(const auto& id : itv.smallView()[i].processes)
      CHECK(!qobject_cast<Automation::ProcessModel*>(&itv.processes.at(id)));

  stack.undo();
  CHECK(itv.processes.size() == processes);
  CHECK(automations(itv).empty());
  CHECK(&itv.processes.at(data.id()) == &data);

  stack.redo();
  CHECK(itv.processes.size() == processes + 3);
  checkAutomations(itv, duration);
  stack.undo();
}
}

TEST_CASE("Dataset: convert an embedded table to automations", "[dataset][automation]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = dynamic_cast<ProcessModel*>(add_process(*doc, datasetUuid, {}));
    REQUIRE(proc);
    auto& data = *proc;
    data.setStorage(StorageMode::Embedded);
    data.setTable(makeTable());
    data.setInterpolation(Interpolation::Linear);
    REQUIRE(data.duration() > TimeVal::zero());

    // What the pure part says first: the text column is left out
    {
      const auto c = automationCurves(data);
      CHECK(c.curves.size() == 3);
      CHECK(c.skipped == QStringList{"label"});
      CHECK(c.duration == data.duration());
    }

    // Through the action in the process's menu
    auto& actions = ctx.interfaces<Process::OfflineActionList>();
    const auto matching = actions.actionsForProcess(static_cast<const Process::ProcessModel&>(data).concreteKey());
    REQUIRE(matching.size() == 1);
    auto* action = matching[0];
    CHECK(action->title() == "Convert to automations");
    convertOneStep(*doc, data, data.duration(), [&] { action->apply(data, doc->context()); });

    // Only the columns with an outlet
    data.setSelectedColumns({0, 2});
    {
      const auto c = automationCurves(data);
      REQUIRE(c.curves.size() == 1);
      CHECK(c.curves[0].name == "speed");
      CHECK(c.skipped == QStringList{"label"});
    }

    // Only the rows played: 0.1 s to 1 s is the whole curve
    data.setSelectedColumns({});
    data.setRange({1, 3});
    {
      const auto c = automationCurves(data);
      REQUIRE(c.curves.size() == 3);
      const auto& pos1 = c.curves[2];
      CHECK(pos1.name == "pos.1");
      REQUIRE(pos1.segments.size() == 2);
      CHECK_THAT(pos1.segments.front().start.x(), WithinAbs(0., 1e-9));
      CHECK_THAT(pos1.segments.front().end.x(), WithinAbs(0.3 / 0.9, 1e-6));
      CHECK_THAT(pos1.segments.back().end.x(), WithinAbs(1., 1e-9));
      CHECK_THAT(pos1.segments.back().end.y(), WithinAbs(13. / 14., 1e-6));
    }
    data.setRange({});

    // Internal timing: the 2 s of the rows at the speed, not the process's
    data.setTiming(Timing::Internal);
    data.speed().setValue(2.f);
    {
      const auto c = automationCurves(data);
      CHECK(c.duration == TimeVal{ossia::time_value{int64_t(705'600'000)}});
    }
    data.speed().setValue(1.f);
    // At their own pace: 2 s
    convertOneStep(*doc, data, TimeVal{ossia::time_value{int64_t(1'411'200'000)}}, [&] {
      const auto res = convertToAutomations(data, doc->context());
      CHECK(res.created.size() == 3);
      CHECK(res.skipped == QStringList{"label"});
    });
  });
}

TEST_CASE("Dataset: convert a referenced file to automations", "[dataset][automation]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString file = canonical(dir.path()) + "/take.json";
    write_file(file, json);

    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = dynamic_cast<ProcessModel*>(add_process(*doc, datasetUuid, {}));
    REQUIRE(proc);
    auto& data = *proc;

    SettingsTabs inspector{data, doc->context(), nullptr};
    auto* convert = inspector.findChild<QPushButton*>("convert");
    REQUIRE(convert);
    CHECK_FALSE(convert->isEnabled());

    data.setInterpolation(Interpolation::Linear);
    inspector.setFile(file);
    REQUIRE(waitFor([&] { return data.status() == ProcessModel::Status::Ready; }));
    REQUIRE(data.storage() == StorageMode::Reference);
    REQUIRE(data.table()->columns.size() == 3);
    CHECK(data.table()->columns[1].width == 2);
    CHECK(convert->isEnabled());

    convertOneStep(*doc, data, data.duration(), [&] { convert->click(); });
  });
}

TEST_CASE("Dataset: stepped rows convert to stairs", "[dataset][automation]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = dynamic_cast<ProcessModel*>(add_process(*doc, datasetUuid, {}));
    REQUIRE(proc);
    auto& data = *proc;
    data.setStorage(StorageMode::Embedded);
    data.setTable(makeTable());
    data.setInterpolation(Interpolation::Step);

    const auto res = convertToAutomations(data, doc->context());
    REQUIRE(res.created.size() == 3);
    auto& itv = base_interval(*doc);
    auto* speed = named(itv, "speed");
    auto* pos1 = named(itv, "pos.1");
    REQUIRE(speed);
    REQUIRE(pos1);

    const auto x = [](double t) { return t / 2.; };
    // Between two rows, the value of the row before; the missing cell holds
    // the value before it.
    CHECK_THAT(valueAt(*speed, x(0.)), WithinAbs(1., 1e-5));
    CHECK_THAT(valueAt(*speed, x(0.05)), WithinAbs(1., 1e-5));
    CHECK_THAT(valueAt(*speed, x(0.0999)), WithinAbs(1., 1e-5));
    CHECK_THAT(valueAt(*speed, x(0.1001)), WithinAbs(3., 1e-5));
    CHECK_THAT(valueAt(*speed, x(0.4)), WithinAbs(3., 1e-5));
    CHECK_THAT(valueAt(*speed, x(0.9999)), WithinAbs(3., 1e-5));
    CHECK_THAT(valueAt(*speed, x(1.5)), WithinAbs(7., 1e-5));
    CHECK_THAT(valueAt(*speed, x(1.9999)), WithinAbs(7., 1e-5));
    // 4 values: 3 flat steps and the 3 jumps between them, each over the
    // step of x just before its row
    const auto& segs = speed->curve().sortedSegments();
    CHECK(segs.size() == 6);
    int jumps = 0;
    for(const auto* seg : segs)
      jumps += seg->end().x() > seg->start().x()
               && std::nextafter(seg->start().x(), 2.) == seg->end().x();
    CHECK(jumps == 3);
    // The last row is where the curve ends
    CHECK_THAT(segs.back()->end().x(), WithinAbs(1., 1e-9));

    for(int r = 0; r + 1 < 5; r++)
    {
      const double mid = (times[r] + times[r + 1]) / 2.;
      CHECK_THAT(valueAt(*pos1, x(mid)), WithinAbs(double(r + 10), 1e-5));
    }
  });
}

// An automation has no cubic segment: a Cubic Dataset converts to lines from
// row to row, and says so; Linear and Step say nothing.
TEST_CASE("Dataset: a Cubic Dataset converts to lines and says so", "[dataset][automation]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = dynamic_cast<ProcessModel*>(add_process(*doc, datasetUuid, {}));
    REQUIRE(proc);
    auto& data = *proc;
    data.setStorage(StorageMode::Embedded);
    data.setTable(makeTable());
    for(const auto i : {Interpolation::Step, Interpolation::Linear, Interpolation::Cubic})
    {
      INFO(int(i));
      data.setInterpolation(i);
      CHECK(automationCurves(data).linear == (i == Interpolation::Cubic));
    }
    const auto res = convertToAutomations(data, doc->context());
    REQUIRE(res.created.size() == 3);
    CHECK(res.linear);
    // Halfway between rows 0.1 s and 1 s of speed, 3 and 7: on the line
    auto* speed = named(base_interval(*doc), "speed");
    REQUIRE(speed);
    CHECK_THAT(valueAt(*speed, 0.55 / 2.), WithinAbs(5., 1e-4));
  });
}

// Rows at 0, 1, 2, 3 s, the rows played 2 to 3:
//   none:  missing everywhere
//   early: values only before the rows played
//   huge:  1e30, a constant whose range ±1 would be no range in double
//   ok:    4, 5, 6, 7
// Only huge and ok become automations; none and early are reported, not
// made into the default ramp of an automation.
TEST_CASE("Dataset: numbers without a value in the rows played make no automation", "[dataset][automation]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = dynamic_cast<ProcessModel*>(add_process(*doc, datasetUuid, {}));
    REQUIRE(proc);
    auto& data = *proc;
    TableBuilder b{4};
    b.setName(0, "none");
    b.setName(1, "early");
    b.setName(2, "huge");
    b.setName(3, "ok");
    for(int r = 0; r < 4; r++)
    {
      b.time(int64_t(r) * 1'000'000'000);
      b.missing(0);
      if(r < 2)
        b.number(1, r + 1., false);
      else
        b.missing(1);
      b.number(2, 1e30, false);
      b.number(3, 4. + r, false);
      b.endRow();
    }
    data.setStorage(StorageMode::Embedded);
    data.setTable(b.finalize());
    data.setInterpolation(Interpolation::Linear);
    data.setRange({2, 3});

    auto& itv = base_interval(*doc);
    const auto processes = itv.processes.size();
    const auto res = convertToAutomations(data, doc->context());
    CHECK(res.empty == QStringList{"none", "early"});
    CHECK(res.created.size() == 2);
    CHECK(itv.processes.size() == processes + 2);
    CHECK(named(itv, "none") == nullptr);
    CHECK(named(itv, "early") == nullptr);
    auto* huge = named(itv, "huge");
    auto* ok = named(itv, "ok");
    REQUIRE(huge);
    REQUIRE(ok);
    CHECK(huge->max() > huge->min());
    for(double x : {0., 0.5, 1.})
    {
      CHECK_THAT(valueAt(*huge, x) / 1e30, WithinAbs(1., 1e-6));
      CHECK_THAT(valueAt(*ok, x), WithinAbs(6. + x, 1e-5));
    }
  });
}

namespace
{
//! What the automation plays at x, through the curve its executor makes
float played(const Automation::ProcessModel& a, double x)
{
  const double min = a.min(), max = a.max();
  auto c = Engine::score_to_ossia::curve<double, float>(
      [](double v) { return v; }, [=](double v) -> float { return v * (max - min) + min; },
      a.curve().sortedSegments(), {});
  REQUIRE(c);
  return c->value_at(x);
}
}

// Step: each row's value plays from the row's time, at the exact sample, the
// last row too, as the Dataset plays it; with editable segments and above
// the number of points where the curve is one sampled segment.
// Internal timing at a slow speed stretches the rows: years of rows at a
// ten-thousandth of their pace do not fit in a duration, which stays the
// process's rather than wrapping around.
TEST_CASE("Dataset: a span too long for a duration at its speed", "[dataset][automation]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = dynamic_cast<ProcessModel*>(add_process(*doc, datasetUuid, {}));
    REQUIRE(proc);
    auto& data = *proc;
    TableBuilder b{1};
    b.setName(0, "x");
    for(int r = 0; r < 3; r++)
    {
      // 0, 50 and 100 days
      b.time(int64_t(r) * 50 * 86'400 * 1'000'000'000);
      b.number(0, r, false);
      b.endRow();
    }
    data.setStorage(StorageMode::Embedded);
    data.setTable(b.finalize());
    data.setTiming(Timing::Internal);

    data.speed().setValue(1.f);
    auto c = automationCurves(data);
    CHECK(c.duration.impl == std::llround(100. * 86'400e9 * 0.7056));

    data.speed().setValue(1e-4f);
    c = automationCurves(data);
    CHECK(c.duration == data.duration());
    CHECK(c.duration.impl > 0);

    // About 66 years: it fits in an int64, but a time past
    // ossia::time_value::infinite_min (about 52 years) is infinite
    data.speed().setValue(3e-3f);
    c = automationCurves(data);
    CHECK_FALSE(c.duration.infinite());
    CHECK(c.duration == data.duration());
  });
}

TEST_CASE("Dataset: stepped rows play each value from its row", "[dataset][automation]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    for(const int rows : {5, int(Curve::editableSegmentsMax) + 100})
    {
      INFO(rows << " rows");
      auto* doc = new_document(ctx);
      REQUIRE(doc);
      auto* proc = dynamic_cast<ProcessModel*>(add_process(*doc, datasetUuid, {}));
      REQUIRE(proc);
      auto& data = *proc;
      // A row every 10 ms, its value r % 3; the small one 0 1 2 2 1: no jump
      // at row 3, one at the last row
      TableBuilder b{1};
      b.setName(0, "v");
      const auto valueOf = [&](int r) {
        constexpr double small[]{0., 1., 2., 2., 1.};
        return rows == 5 ? small[r] : double(r % 3);
      };
      for(int r = 0; r < rows; r++)
      {
        b.time(int64_t(r) * 10'000'000);
        b.number(0, valueOf(r), false);
        b.endRow();
      }
      data.setStorage(StorageMode::Embedded);
      data.setTable(b.finalize());
      data.setInterpolation(Interpolation::Step);

      const auto res = convertToAutomations(data, doc->context());
      REQUIRE(res.created.size() == 1);
      auto& a = *safe_cast<Automation::ProcessModel*>(res.created[0]);
      // Above the editable maximum: one sampled segment
      CHECK((a.curve().segments().size() == 1) == (rows > 5));

      // x of a row as the conversion computes it; a sample at 48 kHz in x
      const double spanNs = double(int64_t(rows - 1) * 10'000'000);
      const double sample = 1e9 / (spanNs * 48000.);
      for(int r : {0, 1, 2, 3, 4, rows / 2, rows - 2, rows - 1})
      {
        INFO("row " << r);
        const double x = double(int64_t(r) * 10'000'000) / spanNs;
        CHECK(played(a, x) == float(valueOf(r)));
        if(r + 1 < rows)
          CHECK(played(a, x + sample) == float(valueOf(r)));
        if(r > 0)
          CHECK(played(a, x - sample) == float(valueOf(r - 1)));
      }
      // The end of the box: the last row
      CHECK(played(a, 1.) == float(valueOf(rows - 1)));
    }
  });
}

// Under its own clock the automations last what the rows last in score: at
// the time scale, over the speed. Following the box, the box's length.
TEST_CASE("Dataset: converted automations last the rows at the time scale", "[dataset][automation][scale]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = dynamic_cast<ProcessModel*>(add_process(*doc, datasetUuid, {}));
    REQUIRE(proc);
    auto& data = *proc;
    data.setStorage(StorageMode::Embedded);
    data.setTable(makeTable());
    data.setInterpolation(Interpolation::Linear);
    data.setTiming(Timing::Internal);
    // 2 s of rows; 1 s of data in 1 min: 2 min
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new SetTimeScale{data, TimeScale{1, ScaleUnit::Second, 1, ScaleUnit::Minute}});
    const auto twoMinutes = TimeVal{ossia::time_value{int64_t(120) * 705'600'000}};
    CHECK(automationCurves(data).duration == twoMinutes);
    CHECK(data.scaledDuration() == twoMinutes);
    // Speed multiplies the scale
    data.speed().setValue(2.f);
    CHECK(automationCurves(data).duration == TimeVal{ossia::time_value{int64_t(60) * 705'600'000}});
    data.speed().setValue(1.f);
    // The curves are the same, stretched: x from 0 to 1 either way
    const auto c = automationCurves(data);
    REQUIRE(!c.curves.empty());
    REQUIRE(!c.curves[0].segments.empty());
    CHECK_THAT(c.curves[0].segments.back().end.x(), WithinAbs(1., 1e-9));
    convertOneStep(*doc, data, twoMinutes, [&] {
      const auto res = convertToAutomations(data, doc->context());
      CHECK(res.created.size() == 3);
    });

    // Following the box: the box decides
    data.setTiming(Timing::FollowsParent);
    CHECK(automationCurves(data).duration == data.duration());
  });
}

// Months on the calendar: twelve months of data in twelve seconds exactly,
// the automation's points a twelfth apart, as the node plays them.
TEST_CASE("Dataset: converted automations of months on the calendar", "[dataset][automation][scale]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    using namespace Dataset::calendar;
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = dynamic_cast<ProcessModel*>(add_process(*doc, datasetUuid, {}));
    REQUIRE(proc);
    auto& data = *proc;
    data.setStorage(StorageMode::Embedded);
    TableBuilder b{1};
    b.setName(0, "a");
    for(int k = 0; k < 13; k++)
    {
      b.time(daysFromCivil(2024 + k / 12, unsigned(k % 12 + 1), 1) * 86'400 * int64_t(1'000'000'000));
      b.number(0, k % 2, false);
      b.endRow();
    }
    data.setTable(b.finalize());
    Recipe r;
    r.timeColumn = 0;
    r.timeUnit = TimeUnit::EpochNanoseconds;
    data.setRecipe(r);
    data.setInterpolation(Interpolation::Linear);
    data.setTiming(Timing::Internal);
    const auto seconds = [](int64_t s) { return TimeVal{ossia::time_value{s * 705'600'000}}; };

    CommandDispatcher<>{doc->context().commandStack}.submit(
        new SetTimeScale{data, TimeScale{1, ScaleUnit::Month, 1, ScaleUnit::Second, true}});
    CHECK(automationCurves(data).duration == seconds(12));
    CHECK(data.scaledDuration() == seconds(12));
    const auto c = automationCurves(data);
    REQUIRE(!c.curves.empty());
    const auto& segs = c.curves[0].segments;
    REQUIRE(segs.size() == 12);
    for(std::size_t k = 0; k < segs.size(); k++)
      CHECK_THAT(segs[k].start.x(), WithinAbs(double(k) / 12., 1e-9));

    // On the average months: 366 days of 2024 are a little more
    data.setTimeScale(TimeScale{1, ScaleUnit::Month, 1, ScaleUnit::Second, false});
    const auto avg = automationCurves(data).duration;
    CHECK(std::abs(avg.impl - std::llround(366. * 86'400. / double(monthSeconds) * 705'600'000.)) <= 2);
  });
}

TEST_CASE(
    "Dataset: a large table converts on a worker, the GUI going on, and can be cancelled",
    "[dataset][automation]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = dynamic_cast<ProcessModel*>(add_process(*doc, datasetUuid, {}));
    REQUIRE(proc);
    auto& data = *proc;
    // 4 columns of 1.5 million rows: seconds of curves in a debug build
    constexpr int64_t rows = 1'500'000;
    {
      TableBuilder b{4};
      for(int c = 0; c < 4; c++)
        b.setName(std::size_t(c), "c" + std::to_string(c));
      b.reserve(rows);
      for(int64_t r = 0; r < rows; r++)
      {
        b.time(r * 1'000'000);
        for(int c = 0; c < 4; c++)
          b.number(std::size_t(c), float((r * (c + 1)) % 1000), false);
        b.endRow();
      }
      data.setStorage(StorageMode::Embedded);
      data.setTable(b.finalize());
    }
    data.setInterpolation(Interpolation::Linear);
    auto& itv = base_interval(*doc);
    auto& stack = doc->commandStack();
    auto& actions = ctx.interfaces<Process::OfflineActionList>();
    auto* action = actions.get(ConvertToAutomations::static_concreteKey());
    REQUIRE(action);

    // The GUI thread is free while the curves are made: a timer of the event
    // loop keeps firing, the action returns at once
    for(const bool cancel : {true, false})
    {
      INFO("cancel " << cancel);
      const int before = stack.currentIndex();
      const auto processes = itv.processes.size();
      int64_t longestGap = 0, ticks = 0;
      QElapsedTimer sinceTick;
      QTimer timer;
      timer.setInterval(5);
      QObject::connect(&timer, &QTimer::timeout, [&] {
        if(sinceTick.isValid())
          longestGap = std::max(longestGap, int64_t(sinceTick.elapsed()));
        sinceTick.start();
        ticks++;
      });
      timer.start();
      QElapsedTimer call;
      call.start();
      action->apply(data, doc->context());
      const int64_t returned = int64_t(call.elapsed());
      CHECK(returned < 200);
      // Shown once it takes a while, with a button to cancel
      QProgressDialog* dialog{};
      REQUIRE(waitFor([&] {
        dialog = qApp->findChild<QProgressDialog*>(QStringLiteral("DatasetConverting"));
        for(auto* w : QApplication::topLevelWidgets())
          if(!dialog && w->objectName() == QStringLiteral("DatasetConverting"))
            dialog = qobject_cast<QProgressDialog*>(w);
        return dialog && dialog->isVisible();
      }, 5000));
      if(cancel)
      {
        dialog->cancel();
        REQUIRE(waitFor([&] {
          return !qApp->findChild<QObject*>(QStringLiteral("DatasetConverting"))
                 && std::ranges::none_of(QApplication::topLevelWidgets(), [](QWidget* w) {
                      return w->objectName() == QStringLiteral("DatasetConverting")
                             && w->isVisible();
                    });
        }, 60000));
        run_events_for(200);
        CHECK(stack.currentIndex() == before);
        CHECK(itv.processes.size() == processes);
        continue;
      }
      REQUIRE(waitFor([&] { return stack.currentIndex() != before; }, 600000));
      timer.stop();
      std::printf(
          "Convert 4 x %lld rows: returned in %lld ms, longest gap of the GUI %lld ms over %lld "
          "ticks\n",
          (long long)rows, (long long)returned, (long long)longestGap, (long long)ticks);
      // One undo step: 4 automations, each in a slot of its own
      CHECK(stack.currentIndex() == before + 1);
      CHECK(itv.processes.size() == processes + 4);
      stack.undo();
      CHECK(itv.processes.size() == processes);
    }
  });
}

// The rows chosen (the process's range): the curves are those rows only,
// from the first of them at 0 to the last at 1; under the own clock they
// last what those rows last.
TEST_CASE("Dataset: converted automations of a row range", "[dataset][automation][range]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = dynamic_cast<ProcessModel*>(add_process(*doc, datasetUuid, {}));
    REQUIRE(proc);
    auto& data = *proc;
    data.setStorage(StorageMode::Embedded);
    data.setTable(makeTable());
    data.setInterpolation(Interpolation::Linear);
    data.setTiming(Timing::Internal);
    // Rows 3 and 4: from 1 s to 2 s
    CommandDispatcher<>{doc->context().commandStack}.submit(new SetRange{data, RowRange{3, 4}});
    const auto c = automationCurves(data);
    CHECK(c.duration == TimeVal::fromMsecs(1000.));
    const AutomationCurve* pos0{};
    for(const auto& curve : c.curves)
      if(curve.name == "pos.0")
        pos0 = &curve;
    REQUIRE(pos0);
    // One segment: row 3 at 0, row 4 at 1
    REQUIRE(pos0->segments.size() == 1);
    CHECK_THAT(pos0->segments.front().start.x(), WithinAbs(0., 1e-9));
    CHECK_THAT(pos0->segments.back().end.x(), WithinAbs(1., 1e-9));
    const auto y = [&](double v) { return (v - pos0->min) / (pos0->max - pos0->min); };
    CHECK_THAT(pos0->segments.front().start.y(), WithinAbs(y(3.), 1e-6));
    CHECK_THAT(pos0->segments.back().end.y(), WithinAbs(y(4.), 1e-6));
    // Undone: every row again
    doc->commandStack().undo();
    CHECK(automationCurves(data).duration == TimeVal::fromMsecs(2000.));
  });
}

// A column of booleans at 0, 1, 2, 3 s, played linearly: it plays as steps,
// and converts to them, not to ramps between false and true.
TEST_CASE("Dataset: booleans convert to steps whatever the interpolation", "[dataset][automation]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = dynamic_cast<ProcessModel*>(add_process(*doc, datasetUuid, {}));
    REQUIRE(proc);
    auto& data = *proc;
    TableBuilder b{1};
    b.setName(0, "flag");
    for(int r = 0; r < 4; r++)
    {
      b.time(int64_t(r) * 1'000'000'000);
      b.boolean(0, r % 2 == 1);
      b.endRow();
    }
    auto t = b.finalize();
    REQUIRE(t->columns[0].type == ossia::val_type::BOOL);
    data.setStorage(StorageMode::Embedded);
    data.setTable(t);
    data.setInterpolation(Interpolation::Linear);

    const auto res = convertToAutomations(data, doc->context());
    REQUIRE(res.created.size() == 1);
    auto* flag = named(base_interval(*doc), "flag");
    REQUIRE(flag);
    const auto x = [](double s) { return s / 3.; };
    CHECK_THAT(valueAt(*flag, x(0.5)), WithinAbs(0., 1e-5));
    CHECK_THAT(valueAt(*flag, x(1.5)), WithinAbs(1., 1e-5));
    CHECK_THAT(valueAt(*flag, x(2.5)), WithinAbs(0., 1e-5));
    CHECK_THAT(valueAt(*flag, x(2.9999)), WithinAbs(0., 1e-5));
  });
}

// A Dataset that starts one second into its rows: its automations start
// there too, as it plays; the offset is part of what a conversion on a
// worker compares when it is done.
TEST_CASE("Dataset: converted automations start where the Dataset starts", "[dataset][automation]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto* proc = dynamic_cast<ProcessModel*>(add_process(*doc, datasetUuid, {}));
    REQUIRE(proc);
    auto& data = *proc;
    data.setStorage(StorageMode::Embedded);
    data.setTable(makeTable());
    data.setInterpolation(Interpolation::Linear);
    const auto source = AutomationSource::of(data);
    data.setStartOffset(TimeVal::fromMsecs(1000));
    CHECK(!(AutomationSource::of(data) == source));

    const auto res = convertToAutomations(data, doc->context());
    REQUIRE(res.created.size() == 3);
    for(auto* p : res.created)
      CHECK(p->startOffset() == TimeVal::fromMsecs(1000));
    // One step: undone, no automation is left
    doc->commandStack().undo();
    CHECK(automations(base_interval(*doc)).empty());
  });
}
