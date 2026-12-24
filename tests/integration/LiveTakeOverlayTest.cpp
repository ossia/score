// A take recorded into a process is shown over that process while it records,
// in the timeline and in the full view: not in a band below every slot.

#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/LiveTake.hpp>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QPaintEvent>
#include <QPixmap>
#include <limits>
#include <QMouseEvent>
#include <QToolButton>
#include <QLabel>
#include <Recording/Panel/RecordingPanelWidget.hpp>
#include <QPainter>
#include <QPaintDevice>
#include <QPaintEngine>
#include <QElapsedTimer>
#include <algorithm>
#include <cmath>
#include <QImage>
#include <Recording/ApplicationPlugin.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Process/ProcessList.hpp>
#include <core/document/DocumentModel.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <Audio/Settings/Model.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <Automation/AutomationModel.hpp>
#include <Automation/Commands/SetAutomationMax.hpp>
#include <Media/MediaFileHandle.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Process/Execution/ProcessComponent.hpp>
#include <score/model/ComponentUtils.hpp>
#include <Midi/Commands/AddNote.hpp>
#include <Midi/MidiProcess.hpp>
#include <LocalTree/LocalTreeDocumentPlugin.hpp>
#include <Recording/ApplicationPlugin.hpp>
#include <Recording/Session/RecordSession.hpp>
#include <Recording/Takes/PlaceAddressTakes.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>
#include <catch2/catch_approx.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <libremidi/reader.hpp>
#include <Process/Drop/ProcessDropHandler.hpp>
#include <score/command/Dispatchers/RuntimeDispatcher.hpp>
#include <QMimeData>
#include <QUrl>
#include <catch2/catch_test_macros.hpp>
#include <dr_wav.h>
#include <Scenario/Document/Tempo/TempoProcess.hpp>
#include <Curve/Segment/Linear/LinearSegment.hpp>
#include <Curve/CurveModel.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/TakeFiles.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>
#include <score_test/Recording.hpp>
#include <Process/LayerView.hpp>
#include <Process/LiveTake.hpp>
#include <Scenario/Document/Interval/IntervalPresenter.hpp>
#include <Scenario/Document/Interval/IntervalView.hpp>
#include <Scenario/Document/Interval/LayerData.hpp>
#include <Scenario/Document/Interval/SlotPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <score/document/DocumentInterface.hpp>

using score::test::spin;
using score::test::spin_until;

TEST_CASE("A take into an automation is shown over it in the full view", "[recording][live][into][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = score::test::base_interval(*doc);
    Automation::ProcessModel* source{};
    Automation::ProcessModel* target{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      source = static_cast<Automation::ProcessModel*>(m.createProcessInNewSlot(
          root, Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), {}));
      target = static_cast<Automation::ProcessModel*>(m.createProcessInNewSlot(
          root, Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), {}));
      m.commit();
    }
    REQUIRE(source);
    REQUIRE(target);
    score::test::settle();

    auto* presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(presenter);
    auto& scene = presenter->view().scene();
    const Scenario::IntervalPresenter* full{};
    for(auto* item : scene.items())
      if(auto* v = dynamic_cast<Scenario::IntervalView*>(item);
         v && &v->presenter().model() == &root)
        full = &v->presenter();
    REQUIRE(full);
    QRectF layer;
    for(const auto& slot : full->getSlots())
      if(auto* s = ossia::get_if<Scenario::LayerSlotPresenter>(&slot))
        for(const auto& l : s->layers)
          if(&l.model() == target && l.mainView())
            layer = l.mainView()->sceneBoundingRect();
    REQUIRE(!layer.isEmpty());

    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    Recording::RecordOptions opt;
    opt.target = Recording::RecordOptions::Target::Into;
    opt.into = target;
    Recording::RecordSession session{doc->context(), opt};
    REQUIRE(session.addSource(*source->outlets()[0]));
    bool finished = false;
    QObject::connect(&session, &Recording::RecordSession::finished, [&] { finished = true; });
    REQUIRE(session.start());
    spin(800);

    Process::LiveTakeSpan* span{};
    for(auto* item : scene.items())
      if(auto* s = dynamic_cast<Process::LiveTakeSpan*>(item); s && s->isVisible())
        span = s;
    REQUIRE(span);
    const QRectF shown = span->sceneBoundingRect();
    INFO("layer " << layer.y() << " + " << layer.height() << ", take " << shown.y() << " + "
                  << shown.height());
    // Over the target's layer, as high
    CHECK(std::abs(shown.top() - layer.top()) < 2.);
    CHECK(std::abs(shown.height() - layer.height()) < 2.);
    // At the target's scale
    REQUIRE(span->take()->range);
    CHECK(span->take()->range->first == target->min());
    CHECK(span->take()->range->second == target->max());

    session.stop();
    REQUIRE(spin_until([&] { return finished; }));
    engine.execution().request_stop();
    spin(200);
  });
}

TEST_CASE("Values recorded into a curve are drawn at the curve's scale", "[recording][live][into][scale]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    // The highest row a drawing reaches
    const auto top = [](const QImage& img) {
      for(int y = 0; y < img.height(); y++)
        for(int x = 0; x < img.width(); x++)
          if(qAlpha(img.pixel(x, y)) > 0)
            return y;
      return -1;
    };
    const auto draw = [&](std::optional<std::pair<double, double>> range) {
      Process::LiveTake take{nullptr, Process::LiveTake::Values, "t"};
      take.range = range;
      take.start = 0;
      take.end = 1000;
      take.addValue(0, 0., 0);
      take.addValue(500, 1., 0);
      QImage img{200, 100, QImage::Format_ARGB32};
      img.fill(Qt::transparent);
      {
        QPainter p{&img};
        take.paintContent(p, QRectF{0, 0, 200, 100}, 0, 1000);
      }
      return top(img);
    };
    // Scaled to what it received, 1 is at the top
    CHECK(draw({}) < 10);
    // In a curve going to 2, 1 is half way up
    const int half = draw(std::make_pair(0., 2.));
    INFO("top of the drawing " << half);
    CHECK(half > 45);
    CHECK(half < 55);
  });
}

TEST_CASE("The Recording panel lists the armed processes and what they play", "[recording][panel][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = score::test::base_interval(*doc);
    Midi::ProcessModel* roll{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      roll = static_cast<Midi::ProcessModel*>(m.createProcessInNewSlot(
          root, Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {}));
      REQUIRE(roll);
      // A note every quarter
      std::vector<Midi::NoteData> notes;
      const int quarters = int(roll->duration().impl / 352800000);
      for(int i = 0; i < quarters; i++)
        notes.emplace_back(double(i) / quarters, 0.5 / quarters, 60, 100);
      m.submit(new Midi::ReplaceNotes{*roll, notes, 0, 127, roll->duration()});
      m.commit();
    }

    Recording::RecordingPanelWidget panel{ctx};
    panel.setDocument(&doc->context());
    panel.show();
    CHECK(panel.rows().empty());

    auto& arm = Process::RecordArm::instance();
    arm.setArmed(*roll, true);
    QApplication::processEvents();
    REQUIRE(panel.rows().size() == 1);
    CHECK(panel.rows()[0]->process == roll);
    // Its main output, the port armed
    CHECK(panel.rows()[0]->port == roll->outlets()[0]);

    // Its light comes on while it plays
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    float lit = 0.f;
    QElapsedTimer t;
    t.start();
    while(t.elapsed() < 2500)
    {
      spin(20);
      panel.refreshLevels();
      if(!panel.rows().empty())
        lit = std::max(lit, panel.rows()[0]->level);
    }
    CHECK(lit > 0.5f);
    engine.execution().request_stop();
    spin(300);

    // Clicking its name selects it
    REQUIRE(!panel.rows().empty());
    auto* name = panel.rows()[0]->widget->findChildren<QLabel*>().value(0);
    REQUIRE(name);
    {
      const QPointF at{2., 2.};
      QMouseEvent press{
          QEvent::MouseButtonPress, at, name->mapToGlobal(at), Qt::LeftButton,
          Qt::LeftButton, Qt::NoModifier};
      QApplication::sendEvent(name, &press);
    }
    const auto sel = doc->context().selectionStack.currentSelection();
    CHECK(sel.size() == 1);
    CHECK(sel.contains(roll));

    // Its toggle disarms it
    panel.rows()[0]->arm->click();
    CHECK(!arm.armed(*roll));
    QApplication::processEvents();
    CHECK(panel.rows().empty());
  });
}

TEST_CASE("A take of a known length is shown that long, where it will be placed", "[recording][live][length]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    constexpr int64_t second = 705600000;
    QGraphicsScene scene;
    Process::LiveTake take{nullptr, Process::LiveTake::Midi, "t"};
    Process::LiveTakeSpan span{take, nullptr};
    scene.addItem(&span);
    // A pixel a millisecond
    span.setGeometry(second / 1000., 0., 100.);
    take.recording = true;
    take.start = 6 * second;
    take.end = 7 * second;
    take.length = 8 * second;
    take.loopOrigin = 0;
    take.changed();
    QApplication::processEvents();
    // Where recorded: from where it started, its whole length
    CHECK(span.drawnRect().left() == Catch::Approx(6000.));
    CHECK(span.drawnRect().width() == Catch::Approx(8000.));

    // Turned: the loop from the start of the box
    take.turned = true;
    take.changed();
    QApplication::processEvents();
    CHECK(span.drawnRect().left() == Catch::Approx(0.));
    CHECK(span.drawnRect().width() == Catch::Approx(8000.));
    scene.removeItem(&span);
  });
}


TEST_CASE("The Recording panel follows an armed process renamed or deleted", "[recording][panel][gui][stale]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = score::test::base_interval(*doc);
    Midi::ProcessModel* roll{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      roll = static_cast<Midi::ProcessModel*>(m.createProcessInNewSlot(
          root, Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {}));
      REQUIRE(roll);
      m.commit();
    }
    Recording::RecordingPanelWidget panel{ctx};
    panel.setDocument(&doc->context());
    panel.show();
    auto& arm = Process::RecordArm::instance();
    arm.setArmed(*roll, true);
    QApplication::processEvents();
    REQUIRE(panel.rows().size() == 1);

    // Renamed: the row says so
    const auto shown = [&] {
      QStringList texts;
      for(auto* l : panel.findChildren<QLabel*>())
        texts.push_back(l->text());
      return texts.join(" ");
    };
    roll->metadata().setName("Bassline");
    QApplication::processEvents();
    QApplication::processEvents();
    CHECK(shown().contains("Bassline"));

    // Deleted: no row left for it
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Scenario::Command::RemoveProcessFromInterval{root, roll->id()});
    QApplication::processEvents();
    QApplication::processEvents();
    CHECK(panel.rows().empty());
    CHECK(arm.armedIn(*doc).empty());
  });
}

namespace
{
//! Counts what a painter is asked to draw: the points of its paths, polygons
//! and lines. Not QPicture, which a Qt can be built without.
class CountingDevice final : public QPaintDevice
{
public:
  int64_t points() const noexcept { return m_engine.points; }
  QPaintEngine* paintEngine() const override { return &m_engine; }

private:
  struct Engine final : QPaintEngine
  {
    int64_t points{};
    Engine()
        : QPaintEngine{QPaintEngine::AllFeatures}
    {
    }
    bool begin(QPaintDevice*) override { return true; }
    bool end() override { return true; }
    void updateState(const QPaintEngineState&) override { }
    void drawPath(const QPainterPath& p) override { points += p.elementCount(); }
    void drawPolygon(const QPointF*, int n, PolygonDrawMode) override { points += n; }
    void drawPolygon(const QPoint*, int n, PolygonDrawMode) override { points += n; }
    void drawLines(const QLineF*, int n) override { points += 2 * n; }
    void drawLines(const QLine*, int n) override { points += 2 * n; }
    void drawRects(const QRectF*, int n) override { points += 4 * n; }
    void drawRects(const QRect*, int n) override { points += 4 * n; }
    void drawPoints(const QPointF*, int n) override { points += n; }
    void drawPoints(const QPoint*, int n) override { points += n; }
    void drawPixmap(const QRectF&, const QPixmap&, const QRectF&) override { points += 4; }
    void drawTextItem(const QPointF&, const QTextItem&) override { points += 4; }
    Type type() const override { return QPaintEngine::User; }
  };
  int metric(PaintDeviceMetric m) const override
  {
    switch(m)
    {
      case PdmWidth:
        return 400;
      case PdmHeight:
        return 60;
      case PdmDevicePixelRatio:
        return 1;
      case PdmDevicePixelRatioScaled:
        return int(devicePixelRatioFScale());
      case PdmDpiX:
      case PdmDpiY:
      case PdmPhysicalDpiX:
      case PdmPhysicalDpiY:
        return 96;
      default:
        return QPaintDevice::metric(m);
    }
  }
  mutable Engine m_engine;
};
}

TEST_CASE("A live take costs as much to draw after a million values as after a thousand", "[recording][live][perf]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    constexpr int64_t second = 705600000;
    // What the painter is asked to draw, counted, and how long that takes:
    // the fastest of a few
    std::vector<double> ms;
    const auto drawn = [&](int count) {
      Process::LiveTake take{nullptr, Process::LiveTake::Values, "t"};
      take.recording = true;
      take.start = 0;
      for(int i = 0; i < count; i++)
        for(int c = 0; c < 3; c++)
          take.addValue(int64_t(i) * 60 * second / count, std::sin(i * 0.01 + c), c);
      take.end = 60 * second;
      int64_t points{};
      std::vector<double> times;
      for(int k = 0; k < 20; k++)
      {
        CountingDevice device;
        QPainter p{&device};
        QElapsedTimer t;
        t.start();
        take.paintContent(p, QRectF{0, 0, 400, 60}, 0, take.end);
        times.push_back(t.nsecsElapsed() / 1e6);
        p.end();
        if(k == 0)
          points = device.points();
        else
          CHECK(device.points() == points);
      }
      ms.push_back(*std::min_element(times.begin(), times.end()));
      return points;
    };
    const auto few = drawn(1000);
    const auto many = drawn(1'000'000);
    INFO("points for 1000 values: " << few << ", for 1000000: " << many);
    INFO("ms for 1000 values: " << ms[0] << ", for 1000000: " << ms[1]);
    // As long, give or take: no pass over every value
    CHECK(ms[1] < 10. * std::max(ms[0], 0.2));
    CHECK(few > 0);
    // Bounded by the 400 pixel columns, not by the values
    CHECK(many < 4 * std::max<int64_t>(few, 400 * 3));

    // A part of it: only what is shown
    Process::LiveTake take{nullptr, Process::LiveTake::Values, "t"};
    for(int i = 0; i < 100; i++)
      take.addValue(i * second, double(i), 0);
    take.start = 0;
    take.end = 100 * second;
    QImage img{100, 50, QImage::Format_ARGB32};
    img.fill(Qt::transparent);
    {
      QPainter p{&img};
      take.paintContent(p, QRectF{0, 0, 100, 50}, 40 * second, 50 * second);
    }
    // Values from 40 to 50 of a range of 0 to 99: drawn in the lower half
    int topmost = img.height();
    for(int y = 0; y < img.height() && topmost == img.height(); y++)
      for(int x = 0; x < img.width(); x++)
        if(qAlpha(img.pixel(x, y)) > 0)
        {
          topmost = y;
          break;
        }
    CHECK(topmost > 20);
    CHECK(topmost < 35);
  });
}

namespace
{
constexpr int64_t flicksPerSecond = 705600000;

//! A live take's span in a view of its own, drawn as on screen: from the
//! cached drawing, of which only what was changed is drawn again
struct SpanView
{
  QGraphicsScene scene;
  QGraphicsView view{&scene};
  Process::LiveTakeSpan* span{};
  SpanView(Process::LiveTake& take, double zoom)
  {
    span = new Process::LiveTakeSpan{take, nullptr};
    scene.addItem(span);
    span->setGeometry(zoom, 0., 100.);
    scene.setSceneRect(0., 0., 700., 110.);
    view.setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    view.setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    view.setFrameShape(QFrame::NoFrame);
    view.setAlignment(Qt::AlignLeft | Qt::AlignTop);
    view.resize(700, 110);
    view.show();
    settleView();
  }
  ~SpanView() { scene.removeItem(span); delete span; }
  void settleView()
  {
    for(int i = 0; i < 5; i++)
      QApplication::processEvents();
  }
  QImage grab()
  {
    settleView();
    return view.viewport()->grab().toImage().convertToFormat(QImage::Format_ARGB32);
  }
};

int differingPixels(const QImage& a, const QImage& b)
{
  if(a.size() != b.size())
    return std::numeric_limits<int>::max();
  int n = 0;
  for(int y = 0; y < a.height(); y++)
    for(int x = 0; x < a.width(); x++)
      n += a.pixel(x, y) != b.pixel(x, y);
  return n;
}

void addWave(Process::LiveTake& t, int64_t from, int64_t to, int count)
{
  t.changedFrom = std::numeric_limits<int64_t>::max();
  for(int i = 0; i < count; i++)
  {
    const int64_t d = from + (to - from) * i / count;
    t.addValue(d, std::sin(double(d) / flicksPerSecond * 20.), 0);
  }
}
}

TEST_CASE("A live take drawn again after a zoom is drawn as a new one", "[recording][live][cache]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    Process::LiveTake take{nullptr, Process::LiveTake::Values, "zoom"};
    take.recording = true;
    take.start = 0;
    take.end = flicksPerSecond / 2;
    addWave(take, 0, take.end, 500);
    // 200 pixels wide, then 400: the take still starts at 0
    SpanView shown{take, double(take.end) / 200.};
    take.changed();
    shown.grab();
    // Nothing new since: as the recording session leaves it between updates
    take.changedFrom = std::numeric_limits<int64_t>::max();
    shown.span->setGeometry(double(take.end) / 400., 0., 100.);
    const auto zoomed = shown.grab();
    SpanView fresh{take, double(take.end) / 400.};
    CHECK(differingPixels(zoomed, fresh.grab()) == 0);
  });
}

TEST_CASE("A live take that grows has its header drawn again where it was and where it goes", "[recording][live][cache]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    Process::LiveTake take{
        nullptr, Process::LiveTake::Values, "a rather long address name of a take"};
    take.recording = true;
    take.start = 0;
    take.end = flicksPerSecond / 5;
    addWave(take, 0, take.end, 200);
    // A pixel a millisecond: 200 pixels, then 210 within the same second
    const double zoom = flicksPerSecond / 1000.;
    SpanView shown{take, zoom};
    take.changed();
    shown.grab();
    // What the view draws again
    struct Painted final : QObject
    {
      QRegion region;
      bool eventFilter(QObject*, QEvent* e) override
      {
        if(e->type() == QEvent::Paint)
          region += static_cast<QPaintEvent*>(e)->region();
        return false;
      }
    } painted;
    shown.view.viewport()->installEventFilter(&painted);
    const QString status = take.status();
    const int64_t from = take.end;
    take.end = flicksPerSecond / 5 + flicksPerSecond / 100;
    // Values in the range it had: its scale stays
    take.changedFrom = std::numeric_limits<int64_t>::max();
    const double lowest = take.lowest, highest = take.highest;
    for(int i = 0; i < 10; i++)
      take.addValue(from + (take.end - from) * i / 10, 0., 0);
    REQUIRE(take.lowest == lowest);
    REQUIRE(take.highest == highest);
    take.changed();
    shown.settleView();
    REQUIRE(take.status() == status);
    const QRegion dirty = painted.region;
    // The status, right-aligned in the header, moved by 10 pixels: where it
    // was and where it is are drawn again, not only what the take gained
    for(int x : {130, 160, 190, 205})
    {
      INFO("x " << x);
      CHECK(dirty.contains(QPoint{x, 9}));
    }
    shown.view.viewport()->removeEventFilter(&painted);
  });
}

TEST_CASE("A live take's values hold until the next, drawn whole or in parts alike", "[recording][live]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    // A burst of 1000 values in the first tenth of a second, nothing until a
    // value at 2 s, the take going on until 3 s
    Process::LiveTake take{nullptr, Process::LiveTake::Values, "burst"};
    take.recording = true;
    take.start = 0;
    for(int i = 0; i < 1000; i++)
      take.addValue(int64_t(i) * flicksPerSecond / 10000, (i % 2) ? 0.2 : 0.8, 0);
    take.addValue(2 * flicksPerSecond, 0., 0);
    take.end = 3 * flicksPerSecond;
    const QRectF r{0., 0., 600., 100.};
    const auto draw = [&](QRectF part) {
      QImage img{600, 100, QImage::Format_ARGB32};
      img.fill(Qt::transparent);
      QPainter p{&img};
      p.setClipRect(part);
      const auto at = [&](double x) { return int64_t(x / r.width() * double(take.end)); };
      take.paintContent(p, part, at(part.left()), at(part.right()));
      return img;
    };
    const auto whole = draw(r);
    // The rows lit in a column
    const auto rows = [](const QImage& img, int x) {
      std::vector<int> v;
      for(int y = 0; y < img.height(); y++)
        if(qAlpha(img.pixel(x, y)) > 0)
          v.push_back(y);
      return v;
    };
    // In the silence: the last value of the burst, held, the same everywhere
    const auto a = rows(whole, 100), b = rows(whole, 250), c = rows(whole, 390);
    REQUIRE(!a.empty());
    CHECK(a == b);
    CHECK(b == c);
    CHECK(a.size() <= 2);
    // After the last value, held up to the end of the take
    CHECK(!rows(whole, 500).empty());
    CHECK(rows(whole, 500) != a);
    // In parts, as a partial repaint draws them: the same pixels
    for(auto part : {QRectF{80., 0., 240., 100.}, QRectF{300., 0., 300., 100.}, QRectF{0., 0., 30., 100.}})
    {
      INFO("part " << part.left() << " " << part.width());
      const auto img = draw(part);
      int diff = 0;
      for(int y = 0; y < 100; y++)
        for(int x = int(part.left()); x < int(part.right()); x++)
          diff += img.pixel(x, y) != whole.pixel(x, y);
      CHECK(diff == 0);
    }
  });
}

TEST_CASE("A live take given values out of order costs as much after a million values as after a thousand", "[recording][live][perf]")
{
  // Values of one tick are queued in the order the port has them, not that
  // of their dates: each such pair, late in the take, costs the same however
  // long the take is
  const auto ms = [](int count) {
    Process::LiveTake take{nullptr, Process::LiveTake::Values, "late"};
    for(int i = 0; i < count; i++)
      take.addValue(int64_t(i) * 100, std::sin(i * 0.01), 0);
    std::vector<double> times;
    int64_t date = int64_t(count) * 100;
    for(int k = 0; k < 5; k++)
    {
      QElapsedTimer t;
      t.start();
      for(int j = 0; j < 100; j++, date += 100)
      {
        take.addValue(date + 50, 1., 0);
        take.addValue(date + 10, -1., 0);
      }
      times.push_back(t.nsecsElapsed() / 1e6);
    }
    const auto& s = take.values[0];
    REQUIRE(std::is_sorted(s.dates.begin(), s.dates.end()));
    REQUIRE(s.size() == std::size_t(count) + 1000);
    CHECK(s.range(std::size_t(count), s.size()) == std::pair{-1., 1.});
    std::sort(times.begin(), times.end());
    return times[2];
  };
  const double few = ms(1000);
  const double many = ms(1'000'000);
  INFO("ms for 200 values late in 1000: " << few << ", in 1000000: " << many);
  CHECK(many < 10. * std::max(few, 0.2));
}

TEST_CASE("A live take draws values that differ little from a large offset", "[recording][live]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    // Integers past what a float holds exactly: 1000000001 and 1000000002
    // are the same float
    Process::LiveTake take{nullptr, Process::LiveTake::Values, "offset"};
    take.recording = true;
    take.start = 0;
    take.addValue(0, 1000000001., 0);
    take.addValue(flicksPerSecond, 1000000002., 0);
    take.end = 2 * flicksPerSecond;
    REQUIRE(take.values.size() == 1);
    CHECK(take.values[0].value(0) == 1000000001.);
    CHECK(take.values[0].value(1) == 1000000002.);
    CHECK(take.values[0].range(0, 2) == std::pair{1000000001., 1000000002.});

    QImage img{600, 100, QImage::Format_ARGB32};
    img.fill(Qt::transparent);
    {
      QPainter p{&img};
      take.paintContent(p, QRectF{0., 0., 600., 100.}, 0, take.end);
    }
    const auto rows = [&](int x) {
      std::vector<int> v;
      for(int y = 0; y < img.height(); y++)
        if(qAlpha(img.pixel(x, y)) > 0)
          v.push_back(y);
      return v;
    };
    // Each value drawn in the take, the lower one lower
    const auto first = rows(150), second = rows(450);
    REQUIRE(!first.empty());
    REQUIRE(!second.empty());
    CHECK(first.front() > second.back());
  });
}

TEST_CASE("A live take keeps its values in the order of their dates, finite only", "[recording][live]")
{
  Process::LiveTake take{nullptr, Process::LiveTake::Values, "order"};
  take.addValue(300, 3., 0);
  take.addValue(20, 1., 0);
  take.addValue(400, 4., 0);
  take.addValue(250, 2., 0);
  take.addValue(500, std::numeric_limits<double>::quiet_NaN(), 0);
  take.addValue(600, std::numeric_limits<double>::infinity(), 0);
  REQUIRE(take.values.size() == 1);
  const auto& s = take.values[0];
  REQUIRE(s.dates.size() == 4);
  CHECK(std::is_sorted(s.dates.begin(), s.dates.end()));
  CHECK(s.dates[0] == 20);
  CHECK(s.value(0) == 1.);
  CHECK(s.value(1) == 2.);
  CHECK(s.value(3) == 4.);
  CHECK(s.range(0, 4) == std::pair{1., 4.});
  CHECK(s.range(1, 3) == std::pair{2., 3.});
  CHECK(take.lowest == 1.);
  CHECK(take.highest == 4.);
  CHECK(take.changedFrom == 20);
}
