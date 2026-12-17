// The Dataset layer painted offscreen, as a slot shows it: one lane per
// column, the data where its timing puts it, a million rows within a frame.

#include <Process/DocumentPlugin.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/ProcessList.hpp>

#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>

#include <core/document/Document.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>
#include <QTimer>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QImage>
#include <QPainter>
#include <QTemporaryDir>

#include <ossia/dataflow/exec_state_facade.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/token_request.hpp>
#include <ossia/detail/hash_map.hpp>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/Executor.hpp>
#include <Dataset/LayerView.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Readers/JSONDataReader.hpp>
#include <Dataset/Settings/Model.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Project.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

using namespace score::test;
using namespace Dataset;

namespace
{
const QString datasetUuid = QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a");

//! `rows` rows over 10 s: a sine, a ramp, and a label every 1000 rows.
TablePtr bigTable(int64_t rows)
{
  TableBuilder b{3};
  b.setName(0, "sine");
  b.setUnit(0, "V");
  b.setName(1, "ramp");
  b.setName(2, "label");
  b.reserve(rows);
  for(int64_t i = 0; i < rows; i++)
  {
    b.time(i * 10'000'000'000 / rows);
    b.number(0, std::sin(double(i) * 0.001), false);
    b.number(1, double(i), true);
    if(i % 1000 == 0)
      b.text(2, "mark " + std::to_string(i / 1000));
    else
      b.missing(2);
    b.endRow();
  }
  return b.finalize();
}

struct Layer
{
  Process::DataflowManager dfm;
  FocusDispatcher fd;
  Process::Context pctx;
  QGraphicsScene scene;
  QGraphicsRectItem* root{};
  LayerView* view{};
  std::unique_ptr<Process::LayerPresenter> presenter;

  Layer(score::Document& doc, ProcessModel& proc, QSizeF size, ZoomRatio zoom)
      : pctx{doc.context(), dfm, fd}
  {
    root = new QGraphicsRectItem{QRectF{0., 0., 4000., 2000.}};
    root->setPen(Qt::NoPen);
    scene.addItem(root);
    auto& layers = doc.context().app.interfaces<Process::LayerFactoryList>();
    auto* lf = layers.findDefaultFactory(proc);
    REQUIRE(lf);
    view = dynamic_cast<LayerView*>(lf->makeLayerView(proc, pctx, root));
    REQUIRE(view);
    presenter.reset(lf->makeLayerPresenter(proc, view, pctx, nullptr));
    REQUIRE(presenter);
    presenter->on_zoomRatioChanged(zoom);
    presenter->setWidth(size.width(), size.width());
    presenter->setHeight(size.height());
  }

  QImage render() const
  {
    const QRectF r = view->sceneBoundingRect();
    QImage img{r.size().toSize(), QImage::Format_ARGB32_Premultiplied};
    img.fill(Qt::transparent);
    QPainter p{&img};
    const_cast<QGraphicsScene&>(scene).render(&p, QRectF{}, r);
    return img;
  }
};

//! Pixels that are not the background in `r`
int painted(const QImage& img, QRect r)
{
  r &= img.rect();
  int n = 0;
  for(int y = r.top(); y <= r.bottom(); y++)
  {
    const auto* line = reinterpret_cast<const QRgb*>(img.constScanLine(y));
    for(int x = r.left(); x <= r.right(); x++)
      n += qAlpha(line[x]) != 0;
  }
  return n;
}

//! Rows of `r` with something painted in its columns [x0, x1]
std::pair<int, int> verticalExtent(const QImage& img, int x0, int x1, int y0, int y1)
{
  int top = -1, bottom = -1;
  for(int y = y0; y <= y1; y++)
    if(painted(img, QRect{QPoint{x0, y}, QPoint{x1, y}}) > 0)
    {
      if(top < 0)
        top = y;
      bottom = y;
    }
  return {top, bottom};
}

ProcessModel& addDataset(score::Document& doc)
{
  auto* proc = dynamic_cast<ProcessModel*>(add_process(doc, datasetUuid, {}));
  REQUIRE(proc);
  return *proc;
}
}

TEST_CASE("Dataset layer: a million rows paint within a frame", "[dataset][layer]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& proc = addDataset(*doc);
    proc.setStorage(StorageMode::Embedded);
    proc.setTable(bigTable(1'000'000));
    REQUIRE(proc.outlets().size() == 3);

    // A slot of 1600 x 600: three lanes of 200 px
    constexpr int W = 1600, H = 600;
    Layer layer{*doc, proc, QSizeF(W, H), 1.};
    REQUIRE(layer.view->laneCount() == 3);
    CHECK(layer.view->message().isEmpty());
    // FollowsParent: the 10 s across the width
    CHECK(std::abs(layer.view->pxPerNs() * 10e9 - W) < 1.);

    std::vector<double> ms;
    QImage img;
    for(int k = 0; k < 5; k++)
    {
      QElapsedTimer t;
      t.start();
      img = layer.render();
      ms.push_back(t.nsecsElapsed() / 1e6);
    }
    std::sort(ms.begin(), ms.end());
    std::printf("dataset layer paint 1M rows %dx%d: %.2f ms\n", W, H, ms[ms.size() / 2]);
    std::fflush(stdout);
    // Pyramid queries per pixel column: far from the cost of a million
    // segments. Generous for unoptimized and sanitized builds.
    CHECK(ms[ms.size() / 2] < 250.);

    if(const auto dir = qEnvironmentVariable("DATASET_LAYER_SHOTS"); !dir.isEmpty())
      img.save(dir + "/dataset_layer_1M.png");
    REQUIRE(img.size() == QSize(W, H));
    // Every lane draws, right of its label, up to the end of the data
    for(int lane = 0; lane < 3; lane++)
    {
      INFO("lane " << lane);
      const int top = lane * 200;
      CHECK(painted(img, QRect{QPoint{300, top + 20}, QPoint{W - 1, top + 199}}) > 100);
      CHECK(painted(img, QRect{QPoint{W - 40, top + 1}, QPoint{W - 1, top + 199}}) > 0);
    }

    // The sine fills its lane from its min to its max in any part of it
    {
      const auto [t, b] = verticalExtent(img, 800, 810, 0, 199);
      CHECK(t >= 0);
      CHECK(t <= 6);
      CHECK(b >= 192);
    }
    // The ramp goes up across the width: low on the left, high on the right
    {
      const auto [lt, lb] = verticalExtent(img, 310, 312, 202, 399);
      const auto [rt, rb] = verticalExtent(img, W - 12, W - 10, 202, 399);
      CHECK(lt > 300);
      CHECK(rb < 220);
    }

    // The playhead is drawn where the row playing is
    {
      const int x = int(std::lround(2.5e9 * layer.view->pxPerNs()));
      const QImage before = layer.render();
      proc.setPlayhead(250'000, 2.5);
      const QImage after = layer.render();
      int changed = 0;
      for(int y = 0; y < H; y++)
        for(int dx = -1; dx <= 1; dx++)
          changed += before.pixel(x + dx, y) != after.pixel(x + dx, y);
      CHECK(changed > H / 2);
      proc.setPlayhead(-1, -1.);
    }
  });
}

TEST_CASE("Dataset layer: Internal timing draws the rows at their times", "[dataset][layer]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& proc = addDataset(*doc);
    proc.setStorage(StorageMode::Embedded);
    proc.setTable(bigTable(10'000));
    proc.setSelectedColumns({1});
    proc.setTiming(Timing::Internal);

    // 10 s of data, at 40 px per second: 400 px
    constexpr int W = 1600, H = 200;
    const ZoomRatio zoom = 705'600'000. / 40.;
    Layer layer{*doc, proc, QSizeF(W, H), zoom};
    REQUIRE(layer.view->laneCount() == 1);
    CHECK(std::abs(layer.view->pxPerNs() * 10e9 - 400.) < 0.01);
    CHECK(layer.view->periodPx() == 0.);

    auto img = layer.render();
    CHECK(painted(img, QRect{QPoint{300, 20}, QPoint{399, H - 1}}) > 0);
    CHECK(painted(img, QRect{QPoint{410, 0}, QPoint{W - 1, H - 1}}) == 0);

    // Twice as fast: half as long
    proc.speed().setValue(2.f);
    CHECK(std::abs(layer.view->pxPerNs() * 10e9 - 200.) < 0.01);
    img = layer.render();
    CHECK(painted(img, QRect{QPoint{210, 0}, QPoint{W - 1, H - 1}}) == 0);
    proc.speed().setValue(1.f);

    // Looping: again after each period, the 10 s and one row interval
    proc.loop().setValue(true);
    const double period = layer.view->periodPx();
    CHECK(std::abs(period - 400.) < 0.01);
    img = layer.render();
    for(int k = 1; k < 4; k++)
    {
      INFO("loop " << k);
      const int x = int(k * period);
      CHECK(painted(img, QRect{QPoint{x + 300, 20}, QPoint{x + 390, H - 1}}) > 0);
    }
  });
}

TEST_CASE(
    "Dataset layer: a loop's playhead is in the repetition playing", "[dataset][layer]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& proc = addDataset(*doc);
    proc.setStorage(StorageMode::Embedded);
    proc.setTable(bigTable(10'000));
    proc.setSelectedColumns({1});
    proc.setTiming(Timing::Internal);
    proc.loop().setValue(true);

    // 10 s of data and a 1 ms row interval, at 40 px per second: a
    // repetition every 400 px, four in the layer
    constexpr int W = 1600, H = 200;
    Layer layer{*doc, proc, QSizeF(W, H), 705'600'000. / 40.};
    REQUIRE(std::abs(layer.view->periodPx() - 400.) < 0.01);
    const QImage before = layer.render();

    // Played from 22.5 s of the process: the third repetition, at 2.5 s
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, base_interval(*doc));
    run_exec(plug);
    REQUIRE(plug.baseScenario());
    auto& state = *plug.contextData()->execState;
    state.bufferSize = 512;
    state.sampleRate = 48000;
    state.modelToSamplesRatio = 48000. / 705'600'000.;
    auto& procs = plug.baseScenario()->baseInterval().processes();
    auto it = procs.find(proc.id());
    REQUIRE(it != procs.end());
    auto node = std::dynamic_pointer_cast<dataset_node>(it->second->node);
    REQUIRE(node);
    constexpr int64_t flicksPerSample = 705'600'000 / 48000;
    constexpr int64_t start = 1'080'000; // 22.5 s
    for(int64_t s = start; s < start + 2048; s += 512)
    {
      ossia::token_request t{
          ossia::time_value{s * flicksPerSample},
          ossia::time_value{(s + 512) * flicksPerSample},
          ossia::time_value{100 * 705'600'000LL},
          ossia::time_value{0},
          1.,
          ossia::time_signature{4, 4},
          120.};
      static_cast<ossia::graph_node&>(*node).run(t, ossia::exec_state_facade{&state});
    }

    // The row playing comes back on the execution timer
    auto& timer = doc->context().execTimer;
    timer.start(5);
    QElapsedTimer wait;
    wait.start();
    while(proc.playheadRow() < 0 && wait.elapsed() < 5000)
    {
      QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
      QThread::msleep(1);
    }
    timer.stop();
    REQUIRE(proc.playheadRow() >= 0);
    CHECK(proc.playheadTime() > 2.5);
    CHECK(proc.playheadTime() < 2.6);

    const QImage after = layer.render();
    const int x = int(std::lround(proc.playheadTime() * 40.));
    auto changed = [&](int x0) {
      int n = 0;
      for(int y = 0; y < H; y++)
        for(int dx = -1; dx <= 1; dx++)
          n += before.pixel(x0 + dx, y) != after.pixel(x0 + dx, y);
      return n;
    };
    for(int k = 0; k < 4; k++)
    {
      INFO("repetition " << k);
      if(k == 2)
        CHECK(changed(800 + x) > H / 2);
      else
        CHECK(changed(400 * k + x) == 0);
    }
    plug.clear();
  });
}

TEST_CASE("Dataset layer: vectors, lists and states", "[dataset][layer]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& proc = addDataset(*doc);

    SECTION("vec2 and ragged columns")
    {
      std::string json = "[";
      for(int i = 0; i < 200; i++)
      {
        if(i)
          json += ",";
        json += "{\"t\":" + std::to_string(i * 0.05) + ",\"v\":[" + std::to_string(i) + ","
                + std::to_string(200 - i) + "],\"l\":["
                + (i % 3 == 0 ? std::string{"1,2,3"} : std::to_string(i)) + "]}";
      }
      json += "]";
      Recipe r;
      r.timeColumn = 0;
      Progress progress;
      QString err;
      auto t = JSONDataReader::readData(json, r, progress, err);
      INFO(err.toStdString());
      REQUIRE(t);
      REQUIRE(t->columns.size() == 2);
      CHECK(t->columns[0].storage == Storage::Numeric);
      CHECK(t->columns[0].width == 2);
      CHECK(t->columns[1].storage == Storage::Ragged);
      proc.setStorage(StorageMode::Embedded);
      proc.setTable(t);

      Layer layer{*doc, proc, QSizeF(800, 400), 1.};
      REQUIRE(layer.view->laneCount() == 2);
      const auto img = layer.render();
      // Both floats of the vec2: one rising, one falling, in two colours
      ossia::hash_set<QRgb> colours;
      for(int y = 20; y < 200; y++)
        for(int x = 200; x < 790; x++)
          if(qAlpha(img.pixel(x, y)))
            colours.insert(img.pixel(x, y));
      CHECK(colours.size() >= 2);
      CHECK(painted(img, QRect{QPoint{200, 220}, QPoint{790, 399}}) > 50);
    }

    SECTION("missing file")
    {
      QTemporaryDir dir;
      REQUIRE(dir.isValid());
      Layer layer{*doc, proc, QSizeF(800, 200), 1.};
      CHECK(layer.view->message() == "Drop a data file here");

      const QString missing = canonical(dir.path()) + "/gone.csv";
      CommandDispatcher<>{doc->context().commandStack}.submit(new SetSource{proc, missing});
      // Reading is asynchronous: loading until the worker answers
      if(proc.status() == ProcessModel::Status::Loading)
        CHECK(layer.view->message().startsWith("Loading gone.csv"));
      QElapsedTimer t;
      t.start();
      while(proc.status() != ProcessModel::Status::Error && t.elapsed() < 10000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
      REQUIRE(proc.status() == ProcessModel::Status::Error);
      CHECK(layer.view->message() == "Missing file: " + missing);
      CHECK(layer.view->laneCount() == 0);
      CHECK(painted(layer.render(), QRect{0, 0, 800, 200}) > 0);

      // The file appears: the lanes replace the message
      write_file(missing, "time,x\n0,1\n1,2\n");
      proc.reload();
      t.restart();
      while(proc.status() != ProcessModel::Status::Ready && t.elapsed() < 10000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
      REQUIRE(proc.status() == ProcessModel::Status::Ready);
      CHECK(layer.view->message().isEmpty());
      // No time column in the recipe: "time" is a column too
      CHECK(layer.view->laneCount() == 2);
    }
  });
}
