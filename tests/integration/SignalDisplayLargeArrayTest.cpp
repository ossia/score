// Signal display fed large arrays at the rate a process outputs them, as
// Arraygen does: every mode has to repaint within a frame, whatever came in.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <Process/Dataflow/Port.hpp>
#include <Process/DocumentPlugin.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/ProcessList.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/graphics/widgets/QGraphicsCombo.hpp>

#include <core/document/Document.hpp>

#include <QApplication>
#include <QElapsedTimer>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QImage>
#include <QPainter>
#include <QThread>

#include <Ui/SignalDisplay.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace
{
const QString signalDisplayUuid = QStringLiteral("9906e563-ddeb-4ecd-908c-952baee2a0a5");

using namespace Ui::SignalDisplay;

//! The monitor clock refreshes the views a few times
void settle(int ms)
{
  QElapsedTimer t;
  t.start();
  do
  {
    QApplication::processEvents();
    QThread::msleep(2);
  } while(t.elapsed() < ms);
}

//! What Signal display pushes for one array of `n` values received at `time`
void push(SignalMonitor& mon, ArrayFrame& frame, int n, double time, double duration)
{
  Sample s;
  s.position = float(time / duration);
  s.time = time;
  s.count = std::min(n, max_components);
  frame.count = std::min(n, max_array);
  for(int i = 0; i < frame.count; i++)
    frame.v[i] = float(std::sin(i * 0.37 + time * 3.));
  std::copy_n(frame.v.begin(), s.count, s.v.begin());
  mon.samples.push(s);
  mon.arrays.produce(frame);
}
}

namespace
{
#if defined(NDEBUG)
constexpr double frame_ms = 16.;
#else
constexpr double frame_ms = 50.; // Unoptimized, maybe with coverage counters
#endif

//! Feeds a minute of lists of `values` values and times every mode
void repaintsWithinAFrame(int values)
{
  score::test::run_in_gui_app([values](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = score::test::add_process(*doc, signalDisplayUuid, {});
    if(!proc)
      SKIP("the ui plug-in is not built");
    auto& dc = doc->context();

    Process::DataflowManager dfm;
    FocusDispatcher fd;
    Process::Context pctx{dc, dfm, fd};
    QGraphicsScene scene;
    auto* root = new QGraphicsRectItem{QRectF{0., 0., 2000., 1000.}};
    scene.addItem(root);
    // A view refreshes only while it is shown in one
    QGraphicsView gview{&scene};

    auto& layers = dc.app.interfaces<Process::LayerFactoryList>();
    auto* lf = layers.findDefaultFactory(*proc);
    REQUIRE(lf);
    auto* view = lf->makeLayerView(*proc, pctx, root);
    REQUIRE(view);
    auto* presenter = lf->makeLayerPresenter(*proc, view, pctx, nullptr);
    REQUIRE(presenter);
    presenter->on_zoomRatioChanged(1.);
    presenter->parentGeometryChanged();
    presenter->setWidth(640., 640.);
    presenter->setHeight(320.);

    auto monitor = std::make_shared<SignalMonitor>();
    proc->setMonitor(monitor);
    auto* mode = qobject_cast<Process::ControlInlet*>(proc->inlets()[4]);
    REQUIRE(mode);
    settle(50);
    REQUIRE(monitor->watched());

    // A minute of 1024 values, 375 times a second: buffers of 128 frames at
    // 48 kHz. The views take them as they come, as the monitor clock ticks.
    constexpr double rate = 375., seconds = 60., duration = 120.;
    auto frame = std::make_unique<ArrayFrame>();
    const int total = int(rate * seconds);
    for(int i = 0; i < total;)
    {
      for(int k = 0; k < 256 && i < total; k++, i++)
        push(*monitor, *frame, values, i / rate, duration);
      settle(Process::MonitorLink::refreshInterval() + 4);
    }
    settle(100);
    REQUIRE(monitor->samples.dropped() == 0);

    // As a node, then as large as a view gets
    const QSize sizes[]{{640, 320}, {1600, 900}};
    int extra = 0;
    for(const QSize size : sizes)
    {
      presenter->setWidth(size.width(), size.width());
      presenter->setHeight(size.height());
      QImage img{size, QImage::Format_ARGB32_Premultiplied};
      for(int m = 0; m <= int(Mode::Histogram); m++)
      {
        mode->setValue(m);
        // The modes that take the array as it comes need one more
        push(*monitor, *frame, values, seconds + (extra++) / rate, duration);
        settle(60);

        std::vector<double> ms;
        for(int k = 0; k < 5; k++)
        {
          img.fill(Qt::transparent);
          QPainter p{&img};
          QElapsedTimer t;
          t.start();
          scene.render(&p, QRectF{}, view->sceneBoundingRect());
          ms.push_back(t.nsecsElapsed() / 1e6);
        }
        if(const auto dir = qEnvironmentVariable("SIGNAL_DISPLAY_SHOTS"); !dir.isEmpty())
          img.save(QStringLiteral("%1/%2_%3.png")
                       .arg(dir)
                       .arg(size.width())
                       .arg(QLatin1String(mode_names[m].data(), mode_names[m].size())));
        std::sort(ms.begin(), ms.end());
        const double median = ms[ms.size() / 2];
        std::printf(
            "signal-display paint %4d values %4dx%-4d %-10s %8.2f ms\n", values, size.width(),
            size.height(), mode_names[m].data(), median);
        std::fflush(stdout);
        INFO("mode " << mode_names[m] << " at " << size.width() << "x" << size.height());
        CHECK(median < frame_ms);
      }
    }

    proc->setMonitor({});
    delete presenter;
  });
}
}

TEST_CASE(
    "Signal display repaints within a frame when fed large arrays",
    "[integration][ui][signal_display]")
{
  repaintsWithinAFrame(1024);
}

// Up to eight curves are antialiased, however many values they hold
TEST_CASE(
    "Signal display repaints antialiased curves within a frame",
    "[integration][ui][signal_display]")
{
  repaintsWithinAFrame(8);
}

TEST_CASE(
    "The mode switch of a monitoring view goes away when the view is small",
    "[integration][ui][signal_display]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = score::test::add_process(*doc, signalDisplayUuid, {});
    if(!proc)
      SKIP("the ui plug-in is not built");
    auto& dc = doc->context();

    Process::DataflowManager dfm;
    FocusDispatcher fd;
    Process::Context pctx{dc, dfm, fd};
    QGraphicsScene scene;
    auto* root = new QGraphicsRectItem{QRectF{0., 0., 2000., 1000.}};
    scene.addItem(root);
    QGraphicsView gview{&scene};

    auto* lf = dc.app.interfaces<Process::LayerFactoryList>().findDefaultFactory(*proc);
    REQUIRE(lf);
    auto* view = lf->makeLayerView(*proc, pctx, root);
    REQUIRE(view);
    auto* presenter = lf->makeLayerPresenter(*proc, view, pctx, nullptr);
    REQUIRE(presenter);
    presenter->on_zoomRatioChanged(1.);
    presenter->parentGeometryChanged();

    score::QGraphicsCombo* combo{};
    for(auto* item : view->childItems())
      if(auto* c = dynamic_cast<score::QGraphicsCombo*>(item))
        combo = c;
    REQUIRE(combo);

    const auto shown = [&](double w, double h) {
      presenter->setWidth(w, w);
      presenter->setHeight(h);
      return combo->isVisible();
    };
    CHECK(shown(640., 320.));
    // Too low, too narrow, both
    CHECK(!shown(640., 30.));
    CHECK(!shown(40., 320.));
    CHECK(!shown(48., 18.));
    // Back when there is room again, down to just enough
    CHECK(shown(200., 120.));
    const double w = Process::ModeSwitch::position.x() + combo->boundingRect().width() + 2.;
    CHECK(shown(w, Process::ModeSwitch::min_view_height));
    CHECK(!shown(w - 1., Process::ModeSwitch::min_view_height));
    CHECK(!shown(w, Process::ModeSwitch::min_view_height - 1.));

    delete presenter;
  });
}
