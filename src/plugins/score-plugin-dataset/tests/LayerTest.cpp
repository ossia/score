// The Dataset layer painted offscreen, as a slot shows it: one lane per
// column, the data where its timing puts it, a million rows within a frame.

#include <Process/DocumentPlugin.hpp>
#include <Process/Monitoring/Paint.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/ProcessList.hpp>

#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/graphics/widgets/QGraphicsCombo.hpp>
#include <score/document/DocumentContext.hpp>

#include <core/document/Document.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFontMetricsF>
#include <QThread>
#include <QTimer>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QImage>
#include <QPainter>
#include <QStyleOptionGraphicsItem>
#include <QTemporaryDir>

#include <ossia/dataflow/exec_state_facade.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/token_request.hpp>
#include <ossia/detail/hash_map.hpp>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/DataView.hpp>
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
#include <atomic>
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

//! Whether two colours are within `tol` on each channel
bool closeTo(QRgb a, QColor b, int tol = 40)
{
  return std::abs(qRed(a) - b.red()) <= tol && std::abs(qGreen(a) - b.green()) <= tol
         && std::abs(qBlue(a) - b.blue()) <= tol && qAlpha(a) > 128;
}

//! Rows of [y0, y1] with a pixel near `c` in the columns [x0, x1]: the trace,
//! not the grid lines
std::pair<int, int> traceExtent(const QImage& img, int x0, int x1, int y0, int y1, QColor c)
{
  int top = -1, bottom = -1;
  for(int y = std::max(0, y0); y <= std::min(img.height() - 1, y1); y++)
    for(int x = x0; x <= x1; x++)
      if(closeTo(img.pixel(x, y), c))
      {
        if(top < 0)
          top = y;
        bottom = y;
        break;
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
    // Under the header line, three lanes sharing the height
    const auto l = layer.view->currentLayout();
    REQUIRE(l.shown == ViewMode::Curves);
    REQUIRE(l.lanes.size() == 3);
    CHECK(l.body.top() == DataView::headerHeight);
    // Every lane draws, right of its labels, up to the end of the data
    for(int lane = 0; lane < 3; lane++)
    {
      INFO("lane " << lane);
      const QRect r = l.lanes[lane].rect.toAlignedRect();
      CHECK(painted(img, QRect{QPoint{300, r.top() + 20}, QPoint{W - 1, r.bottom()}}) > 100);
      CHECK(painted(img, QRect{QPoint{W - 40, r.top() + 1}, QPoint{W - 1, r.bottom()}}) > 0);
    }

    // The sine fills its lane from its min to its max in any part of it,
    // below the line of its name
    {
      const QRectF r = l.lanes[0].rect;
      const auto [t, b] = traceExtent(
          img, 800, 810, int(r.top()), int(r.bottom()) - 1,
          layer.view->dataView().color(0));
      CHECK(t >= 0);
      CHECK(t <= r.top() + 10.);
      CHECK(b >= r.bottom() - 8.);
    }
    // The ramp goes up across the width: low on the left, high on the right
    {
      const QRectF r = l.lanes[1].rect;
      const QColor c = layer.view->dataView().color(1);
      const auto [lt, lb]
          = traceExtent(img, 310, 312, int(r.top()) + 2, int(r.bottom()) - 1, c);
      // Left of the ticks, which are at the right of the data
      const auto [rt, rb]
          = traceExtent(img, W - 80, W - 78, int(r.top()) + 2, int(r.bottom()) - 1, c);
      CHECK(lt >= 0);
      CHECK(rt >= 0);
      CHECK(lt > r.center().y());
      CHECK(rb < r.top() + 30.);
    }

    // The row playing changes nothing: score draws the playhead over the layer
    {
      const QImage before = layer.render();
      proc.setPlayhead(250'000, 2.5);
      CHECK(layer.render() == before);
      proc.setPlayhead(-1, -1.);
    }
  });
}

TEST_CASE(
    "Dataset layer: zoomed in far, only what the view shows is drawn", "[dataset][layer]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& proc = addDataset(*doc);
    proc.setStorage(StorageMode::Embedded);
    proc.setTable(bigTable(1'000'000));

    // A box of a month at the timeline's closest zoom is about a billion
    // pixels wide; a view shows 1600 of them, in the middle
    constexpr double W = 1e8;
    constexpr int VW = 1600, H = 600;
    for(auto mode : {ViewMode::Curves, ViewMode::Strip, ViewMode::Rows})
    {
      INFO("view mode " << int(mode));
      proc.setViewMode(mode);
      Layer layer{*doc, proc, QSizeF(W, H), 1000.};
      QGraphicsView view{&layer.scene};
      view.setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
      view.setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
      view.setFrameShape(QFrame::NoFrame);
      view.resize(VW, H);
      layer.scene.setSceneRect(layer.view->sceneBoundingRect());
      view.centerOn(layer.view->mapToScene(QPointF{W / 2., H / 2.}));

      QImage img{VW, H, QImage::Format_ARGB32_Premultiplied};
      img.fill(Qt::transparent);
      QElapsedTimer t;
      t.start();
      view.viewport()->render(&img);
      const double ms = t.nsecsElapsed() / 1e6;
      std::printf("dataset layer paint, %g px wide, mode %d: %.2f ms\n", W, int(mode), ms);
      std::fflush(stdout);
      // Painting all of it takes minutes, and holds the GUI meanwhile
      CHECK(ms < 250.);
      CHECK(painted(img, img.rect()) > 1000);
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
    "Dataset layer: playing a loop draws no playhead of its own", "[dataset][layer]")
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

    // Still reported for the editor, not drawn in the layer
    CHECK(layer.render() == before);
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
      // Its columns were not known when it was chosen: they have no outlet
      // until they are taken, in a step, and the layer says so
      CHECK(layer.view->laneCount() == 0);
      CHECK(layer.view->message().contains("time, x"));
      REQUIRE(proc.changedColumns());
      CommandDispatcher<>{doc->context().commandStack}.submit(
          new UpdateColumns{proc, *proc.changedColumns()});
      CHECK(layer.view->message().isEmpty());
      // No time column in the recipe: "time" is a column too
      CHECK(layer.view->laneCount() == 2);
    }
  });
}

namespace
{
//! A cell of Strip as painted: from one separator to the next, and whether
//! it shows a text
struct PaintedCell
{
  int x0{}, x1{};
  bool text{};
};

//! The cells of a row of Strip in an image: runs of a fill between the
//! separators, in the background colour, at the row's top
std::vector<PaintedCell> paintedCells(const QImage& img, const QRectF& row, int from, int to)
{
  std::vector<PaintedCell> cells;
  const QColor bg = Process::Monitoring::background();
  // The line right of the names: a translucent white over the background
  const QColor line = Process::Monitoring::majorGridColor();
  const double a = line.alphaF();
  const QColor lineOver = QColor::fromRgbF(
      float(bg.redF() + (line.redF() - bg.redF()) * a),
      float(bg.greenF() + (line.greenF() - bg.greenF()) * a),
      float(bg.blueF() + (line.blueF() - bg.blueF()) * a));
  const int y = int(row.top()) + 2;
  int start = -1;
  QRgb fill{};
  for(int x = from; x <= to; x++)
  {
    const QRgb px = img.pixel(x, y);
    // The background between cells, the line right of the names
    const bool sep = qAlpha(px) == 0 || closeTo(px, bg, 6) || closeTo(px, lineOver, 6);
    if(!sep && start < 0)
    {
      start = x;
      fill = px;
    }
    if((sep || x == to) && start >= 0)
    {
      PaintedCell c{start, sep ? x - 1 : x, false};
      // Its text: pixels far from its fill, in the middle of the row
      int ink = 0;
      for(int ty = int(row.center().y()) - 3; ty <= int(row.center().y()) + 3; ty++)
        for(int tx = c.x0 + 1; tx < c.x1; tx++)
        {
          const QRgb t = img.pixel(tx, ty);
          ink += std::abs(qRed(t) - qRed(fill)) + std::abs(qGreen(t) - qGreen(fill))
                     + std::abs(qBlue(t) - qBlue(fill))
                 > 150;
        }
      c.text = ink >= 3;
      cells.push_back(c);
      start = -1;
    }
  }
  return cells;
}
}

TEST_CASE(
    "Dataset layer: Strip cells hold their text whole above the zoom threshold, and zooming in never hides one",
    "[dataset][layer][strip]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& proc = addDataset(*doc);
    proc.setStorage(StorageMode::Embedded);
    // 10 s, a row per ms: a sine, a ramp of integers up to 4 digits, a text
    // held between changes that are not on the grid's ticks
    {
      TableBuilder b{3};
      b.setName(0, "sine");
      b.setName(1, "ramp");
      b.setName(2, "label");
      b.reserve(10'000);
      for(int64_t i = 0; i < 10'000; i++)
      {
        b.time(i * 1'000'000);
        b.number(0, std::sin(double(i) * 0.001), false);
        b.number(1, double(i), true);
        if(i % 1370 == 0)
          b.text(2, "mark " + std::to_string(i / 1370));
        else
          b.missing(2);
        b.endRow();
      }
      proc.setTable(b.finalize());
    }
    proc.setSelectedColumns({0, 1, 2});
    proc.setTiming(Timing::Internal);
    proc.setViewMode(ViewMode::Strip);

    constexpr int W = 1200, H = 160;
    // The data at its own times, the timeline's graduations as the grid
    std::vector<double> pxPerSecond;
    for(double p = 15.; p < 6000.; p *= 1.19)
      pxPerSecond.push_back(p);
    for(bool delta : {false, true})
    {
      proc.setStripDelta(delta);
      INFO("delta " << delta);
      std::vector<std::vector<std::vector<PaintedCell>>> seen;
      std::vector<double> textLeft;
      for(double p : pxPerSecond)
      {
        Layer layer{*doc, proc, QSizeF(W, H), 705'600'000. / p};
        const auto l = layer.view->currentLayout();
        REQUIRE(l.shown == ViewMode::Strip);
        const QImage img = layer.render();
        const int dataEnd = std::min(W - 1, int(10. * p) - 1);
        std::vector<std::vector<PaintedCell>> lanes;
        for(std::size_t lane = 0; lane < l.lanes.size(); lane++)
          lanes.push_back(paintedCells(img, l.lanes[lane].sub.front(), 0, dataEnd));
        seen.push_back(std::move(lanes));
      }

      // The narrowest cell a text needs, a number of 4 digits, its sign and
      // point: each cell at least that wide, the first one too, and each
      // shows its text
      const double minimum
          = std::ceil(QFontMetricsF{Process::Monitoring::smallFont()}.horizontalAdvance(
                QStringLiteral("-0.0000")))
            + 6.;
      // A row per ms: text once a text-wide cell holds at most
      // maxRowsPerTextCell rows, thin cells of colour only below
      const auto showsText = [&](double p) {
        return p / 1000. * double(DataView::maxRowsPerTextCell) >= minimum;
      };
      REQUIRE(!showsText(pxPerSecond.front()));
      REQUIRE(showsText(pxPerSecond.back()));
      for(std::size_t z = 0; z < pxPerSecond.size(); z++)
      {
        INFO(pxPerSecond[z] << " px/s");
        if(!showsText(pxPerSecond[z]))
        {
          for(std::size_t lane = 0; lane < seen[z].size(); lane++)
          {
            INFO("lane " << lane);
            const auto& cells = seen[z][lane];
            REQUIRE(cells.size() >= 2);
            // No text; zoomed out, a cell per tick, narrower than a text
            CHECK(std::ranges::none_of(cells, [](const auto& c) { return c.text; }));
            if(z == 0)
              CHECK(std::ranges::any_of(cells, [&](const auto& c) {
                return c.x1 - c.x0 + 2 < minimum - 1.;
              }));
          }
          continue;
        }
        for(std::size_t lane = 0; lane < seen[z].size(); lane++)
        {
          INFO("lane " << lane);
          const auto& cells = seen[z][lane];
          REQUIRE(cells.size() >= 2);
          // Whole cells: not cut by the end of the image or of the data
          for(std::size_t i = 0; i + 1 < cells.size(); i++)
          {
            const auto& c = cells[i];
            INFO("cell " << c.x0 << "-" << c.x1);
            CHECK(c.x1 - c.x0 + 2 >= minimum - 1.);
            // Changes: the first cell has none to show
            if(!(delta && i == 0) && !(delta && lane == 2))
              CHECK(c.text);
          }
        }
      }

      // Zooming in: where a text was, a text is. The changes of a text
      // column are said once, in the cell where they happen: as many of
      // them, nearer to where they happen.
      for(std::size_t z = 0; z + 1 < pxPerSecond.size(); z++)
      {
        const double a = pxPerSecond[z], b = pxPerSecond[z + 1];
        for(std::size_t lane = 0; lane < seen[z].size(); lane++)
        {
          const auto& before = seen[z][lane];
          const auto& after = seen[z + 1][lane];
          INFO(a << " -> " << b << " px/s, lane " << lane);
          if(delta && lane == 2)
          {
            // The times both show
            const double t0 = std::max(before.front().x0 / a, after.front().x0 / b);
            const double t1 = std::min(before.back().x0 / a, after.back().x0 / b);
            const auto said = [&](const std::vector<PaintedCell>& cells, double px) {
              int n = 0;
              for(std::size_t i = 0; i + 1 < cells.size(); i++)
              {
                const double t = (cells[i].x0 + cells[i].x1) / 2. / px;
                n += cells[i].text && t > t0 && t < t1;
              }
              return n;
            };
            CHECK(said(after, b) + 1 >= said(before, a));
            continue;
          }
          for(std::size_t i = 0; i + 1 < before.size(); i++)
          {
            const auto& c = before[i];
            if(!c.text)
              continue;
            const double t = (c.x0 + c.x1) / 2. / a;
            const int x = int(t * b);
            for(std::size_t j = 0; j + 1 < after.size(); j++)
              if(after[j].x0 <= x && x <= after[j].x1)
              {
                INFO("t = " << t);
                CHECK(after[j].text);
              }
          }
        }
      }
    }
  });
}

TEST_CASE(
    "Dataset layer: one switch of the reading, Changes among its entries, no header line",
    "[dataset][layer]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& proc = addDataset(*doc);
    proc.setStorage(StorageMode::Embedded);
    proc.setTable(bigTable(1'000));
    Layer layer{*doc, proc, QSizeF(800, 300), 705'600'000. / 100.};
    auto* mode = layer.view->modeSwitch();
    REQUIRE(mode);
    // Nothing else in the corner: the changes are an entry of the switch
    int combos = 0;
    for(auto* child : layer.view->childItems())
      combos += dynamic_cast<score::QGraphicsCombo*>(child) != nullptr;
    CHECK(combos == 1);

    auto& stack = doc->commandStack();
    const int before = stack.currentIndex();
    // Changes: the strip and its changes, one step
    mode->setValue(Reading{ViewMode::Strip, true}.index());
    mode->sliderReleased();
    CHECK(proc.viewMode() == ViewMode::Strip);
    CHECK(proc.stripDelta());
    CHECK(stack.currentIndex() == before + 1);
    // Rows from there: the changes go with Strip
    mode->setValue(Reading{ViewMode::Rows, false}.index());
    mode->sliderReleased();
    CHECK(proc.viewMode() == ViewMode::Rows);
    CHECK_FALSE(proc.stripDelta());
    CHECK(stack.currentIndex() == before + 2);
    stack.undo();
    CHECK(proc.viewMode() == ViewMode::Strip);
    CHECK(proc.stripDelta());
    CHECK(mode->value() == 2);
    stack.undo();
    CHECK(proc.viewMode() == ViewMode::Curves);
    CHECK_FALSE(proc.stripDelta());
    CHECK(mode->value() == 0);

    // The header: no file, rows nor times right of the switch
    const auto o = layer.view->options();
    CHECK(layer.view->dataView().status(o, false).isEmpty());
    const auto l = layer.view->currentLayout();
    const QImage img = layer.render();
    const QRectF right{
        mode->pos().x() + mode->boundingRect().width() + 4., l.header.top(), 500.,
        l.header.height()};
    CHECK(painted(img, right.toAlignedRect()) == 0);
  });
}

// What the layer says when there are no rows to draw: nothing yet, a file
// too large to play from the file (the editor's Source tab loads it whole),
// a missing file. With DATASET_SCREEN_DIR set, each saved there.
TEST_CASE("Dataset layer: its messages point at what the user can do", "[dataset][layer]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& proc = addDataset(*doc);
    Layer layer{*doc, proc, QSizeF(800, 160), 1.};
    const auto shot = [&](const char* name) {
      const QByteArray env = qgetenv("DATASET_SCREEN_DIR");
      if(env.isEmpty())
        return;
      layer.render().save(QString::fromUtf8(env) + "/" + name + ".png");
    };
    const auto settle = [&](ProcessModel::Status s) {
      QElapsedTimer t;
      t.start();
      while(proc.status() != s && t.elapsed() < 10000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
      return proc.status() == s;
    };

    CHECK(layer.view->message() == "Drop a data file here");
    shot("layer-empty");

    // About 1.6 MB of JSON, which cannot be played from the file
    const QString big = canonical(dir.path()) + "/big.json";
    {
      QByteArray json = "[";
      for(int i = 0; i < 40'000; i++)
        json += (i ? "," : "") + QByteArray{"{\"time\":"} + QByteArray::number(i)
                + ".5,\"value\":" + QByteArray::number(i % 97) + ",\"pad\":\"xxxx\"}";
      json += "]";
      write_file(big, json);
    }
    auto& settings = ctx.settings<Settings::Model>();
    const int budget = settings.getMemoryBudget();
    settings.setMemoryBudget(1);
    Recipe r;
    r.format = "json";
    r.timeColumn = 0;
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new SetRecipe{proc, r});
    disp.submit(new SetSource{proc, big});
    REQUIRE(settle(ProcessModel::Status::Error));
    REQUIRE(proc.wholeFileSize() > 0);
    INFO(layer.view->message().toStdString());
    CHECK(layer.view->message().startsWith(proc.loadError()));
    CHECK(layer.view->message().endsWith("\nOpen the editor to load it anyway"));
    CHECK_FALSE(layer.view->message().contains("inspector"));
    shot("layer-too-large");
    settings.setMemoryBudget(budget);

    const QString missing = canonical(dir.path()) + "/gone.csv";
    disp.submit(new SetSource{proc, missing});
    REQUIRE(settle(ProcessModel::Status::Error));
    CHECK(layer.view->message() == "Missing file: " + missing);
    shot("layer-missing");
  });
}

namespace
{
std::atomic_int g_inactivePainterWarnings{};
QtMessageHandler g_previousHandler{};
void countInactivePainter(QtMsgType t, const QMessageLogContext& c, const QString& m)
{
  if(m.contains(QLatin1String("Painter not active"))
     || m.contains(QLatin1String("Painter must be active")))
    g_inactivePainterWarnings++;
  else if(g_previousHandler)
    g_previousHandler(t, c, m);
}
}

// A device that cannot be painted on (a QOpenGLWidget viewport where GL is not
// supported, as under Xvfb) gives a painter that is not active: the layer of
// a table of hundreds of columns drew through it thousands of times a frame,
// each a warning (the samples test's slow close of a 704-column table).
TEST_CASE("Dataset layer: a wide table draws nothing through a painter that is not active", "[dataset][layer]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& proc = addDataset(*doc);
    proc.setStorage(StorageMode::Embedded);
    constexpr int columns = 700;
    {
      TableBuilder b{columns};
      for(int c = 0; c < columns; c++)
        b.setName(c, "c" + std::to_string(c));
      for(int64_t i = 0; i < 200; i++)
      {
        b.time(i * 50'000'000);
        for(int c = 0; c < columns; c++)
          b.number(c, double((i * 7 + c) % 13), true);
        b.endRow();
      }
      proc.setTable(b.finalize());
    }
    for(ViewMode mode : {ViewMode::Curves, ViewMode::Strip, ViewMode::Rows})
    {
      INFO("mode " << int(mode));
      proc.setViewMode(mode);
      Layer layer{*doc, proc, QSizeF(1200, 300), 705'600'000. / 100.};
      // Drawn on an image: something is painted
      CHECK(painted(layer.render(), QRect{0, 0, 1200, 300}) > 0);

      g_inactivePainterWarnings = 0;
      g_previousHandler = qInstallMessageHandler(countInactivePainter);
      QPainter inactive;
      QStyleOptionGraphicsItem opt;
      opt.exposedRect = layer.view->boundingRect();
      layer.view->paint(&inactive, &opt, nullptr);
      qInstallMessageHandler(g_previousHandler);
      CHECK(g_inactivePainterWarnings == 0);
    }
  });
}

// The layer draws the rows where they play: on the calendar, the first of
// each month a month apart, as the node plays them; the time scale changed by
// a command draws them again.
TEST_CASE("Dataset layer: months on the calendar draw where they play", "[dataset][layer][scale]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    using namespace Dataset::calendar;
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& proc = addDataset(*doc);
    proc.setStorage(StorageMode::Embedded);
    TableBuilder b{1};
    b.setName(0, "a");
    for(int k = 0; k < 13; k++)
    {
      b.time(daysFromCivil(2024 + k / 12, unsigned(k % 12 + 1), 1) * 86'400 * int64_t(1'000'000'000));
      b.number(0, k, false);
      b.endRow();
    }
    proc.setTable(b.finalize());
    Recipe r;
    r.timeColumn = 0;
    r.timeUnit = TimeUnit::EpochNanoseconds;
    proc.setRecipe(r);
    proc.setTiming(Timing::Internal);
    Layer layer{*doc, proc, QSizeF(1200, 200), 705'600'000. / 100.};
    constexpr double month = double(monthSeconds) * 1e9;
    // Where the layer draws row k: its time as the view's rows map it
    struct Drawn
    {
      const DataView& view;
      double rowNs(int64_t k) const
      {
        const Rows r = view.rows();
        return double(Playback::rowTime(r, Playback::computeSpan(r, {}), k));
      }
    };
    const auto drawn = [&] { return Drawn{layer.view->dataView()}; };
    // Average months: February is 31 days in
    CHECK(drawn().rowNs(1) == 31. * 86'400e9);
    CHECK(layer.view->calendar() == Calendar::None);

    auto& stack = doc->commandStack();
    CommandDispatcher<>{doc->context().commandStack}.submit(new SetTimeScale{
        proc, TimeScale{1, ScaleUnit::Month, 1, ScaleUnit::Second, true}});
    CHECK(layer.view->calendar() == Calendar::Months);
    for(int k = 0; k < 13; k++)
      CHECK(drawn().rowNs(k) == double(k) * month);
    stack.undo();
    CHECK(layer.view->calendar() == Calendar::None);
    CHECK(drawn().rowNs(1) == 31. * 86'400e9);
  });
}

// The rows chosen (the process's range), at their own times: the layer draws
// those rows, from the first of them, as the node plays them; undone, all.
TEST_CASE("Dataset layer: a row range draws its rows only", "[dataset][layer][range]")
{
  run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    auto& proc = addDataset(*doc);
    proc.setStorage(StorageMode::Embedded);
    proc.setTable(bigTable(10'000));
    proc.setSelectedColumns({1});
    proc.setTiming(Timing::Internal);

    // 10 s of data at 40 px per second: 400 px; the first half: 200 px
    constexpr int W = 1600, H = 200;
    const ZoomRatio zoom = 705'600'000. / 40.;
    Layer layer{*doc, proc, QSizeF(W, H), zoom};
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new SetRange{proc, RowRange{0, 4999}});
    auto img = layer.render();
    CHECK(painted(img, QRect{QPoint{150, 20}, QPoint{199, H - 1}}) > 0);
    CHECK(painted(img, QRect{QPoint{210, 0}, QPoint{W - 1, H - 1}}) == 0);

    doc->commandStack().undo();
    CHECK(proc.range() == RowRange{});
    img = layer.render();
    CHECK(painted(img, QRect{QPoint{300, 20}, QPoint{399, H - 1}}) > 0);
  });
}
