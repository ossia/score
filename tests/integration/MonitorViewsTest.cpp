// The views of the monitoring processes: what a double click forgets, where a
// drop on them goes, and, with MONITOR_SHOTS set to a folder, pictures of each
// of them at the sizes a node takes.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/DocumentPlugin.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <score/document/DocumentContext.hpp>

#include <core/document/Document.hpp>

#include <QApplication>
#include <QElapsedTimer>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsSceneDragDropEvent>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeData>
#include <QPainter>
#include <QThread>

#include <Ui/AudioScope.hpp>
#include <Ui/BufferView.hpp>
#include <Ui/Loudness.hpp>
#include <Ui/MidiDisplay.hpp>
#include <Ui/SignalDisplay.hpp>
#include <Ui/Spectrum.hpp>
#include <Ui/Tuner.hpp>
#include <Ui/VUMeter.hpp>
#include <Ui/ValueDisplay.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <functional>
#include <memory>
#include <numbers>
#include <vector>

namespace
{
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

//! Stands for the node around a view: views tell it from a slot by its type
struct NodeStandIn final : QGraphicsRectItem
{
  using QGraphicsRectItem::QGraphicsRectItem;
  int type() const override { return Process::NodeItem::Type; }
};

//! A process shown by its layer, as a node shows it
struct Shown
{
  QGraphicsScene scene;
  QGraphicsView gview{&scene};
  QGraphicsRectItem* root{};
  Process::DataflowManager dfm;
  FocusDispatcher fd;
  Process::Context pctx;
  Process::ProcessModel* proc{};
  Process::LayerView* view{};
  Process::LayerPresenter* presenter{};

  Shown(score::Document& doc, const QString& uuid)
      : pctx{doc.context(), dfm, fd}
  {
    root = new NodeStandIn{QRectF{0., 0., 2000., 1000.}};
    scene.addItem(root);
    proc = score::test::add_process(doc, uuid, {});
    if(!proc)
      return;
    auto* lf
        = doc.context().app.interfaces<Process::LayerFactoryList>().findDefaultFactory(*proc);
    view = lf->makeLayerView(*proc, pctx, root);
    presenter = lf->makeLayerPresenter(*proc, view, pctx, nullptr);
    presenter->on_zoomRatioChanged(1.);
    presenter->parentGeometryChanged();
    resize(260., 150.);
  }
  ~Shown()
  {
    if(proc)
      proc->setMonitor({});
    delete presenter;
  }

  void resize(double w, double h)
  {
    presenter->setWidth(w, w);
    presenter->setHeight(h);
  }

  Process::ComboBox* mode() const
  {
    for(auto* inlet : proc->inlets())
      if(auto* c = qobject_cast<Process::ComboBox*>(inlet))
        if(c->name() == QStringLiteral("Mode"))
          return c;
    return nullptr;
  }

  QImage render()
  {
    const QRectF r = view->sceneBoundingRect();
    QImage img{r.size().toSize() + QSize{8, 8}, QImage::Format_ARGB32_Premultiplied};
    img.fill(QColor(0x30, 0x10, 0x30));
    QPainter p{&img};
    p.fillRect(QRectF{4., 4., r.width(), r.height()}, QColor(0x1c, 0x1c, 0x1c));
    scene.render(&p, QRectF{QPointF{4., 4.}, r.size()}, r);
    return img;
  }

  void press(QPointF pos)
  {
    QGraphicsSceneMouseEvent ev{QEvent::GraphicsSceneMousePress};
    ev.setButton(Qt::LeftButton);
    ev.setButtons(Qt::LeftButton);
    ev.setPos(pos);
    ev.setScenePos(view->mapToScene(pos));
    ev.setScreenPos(QPoint{100, 100});
    scene.sendEvent(view, &ev);
  }
  void doubleClick(QPointF pos)
  {
    press(pos);
    press(pos);
  }
};

const QString signalDisplayUuid = QStringLiteral("9906e563-ddeb-4ecd-908c-952baee2a0a5");
const QString valueDisplayUuid = QStringLiteral("3f4a41f2-fa39-420f-ab0f-0af6b8409edb");
const QString midiDisplayUuid = QStringLiteral("a2b6c7f1-3d54-4e9a-9c21-8f0d5e73b104");
const QString audioScopeUuid = QStringLiteral("57966fbd-574f-48cc-9e26-74397352f3dd");
const QString spectrumUuid = QStringLiteral("277e8d4c-afea-490f-bf45-21ac2180871c");
const QString tunerUuid = QStringLiteral("bc22f3ed-7ee8-4de4-80c4-cae2f372b2d7");
const QString meterUuid = QStringLiteral("0d0a3152-8ee9-4472-8a97-457b8bd6e56a");
const QString loudnessUuid = QStringLiteral("a39302dc-502f-479a-b849-8eb0ea4cc7e3");
const QString bufferViewUuid = QStringLiteral("4c1f7a2e-93b8-4d56-a0e1-6b2d8f3c9e14");

//! Elements of six floats: a helix, each point in the colour of where it is
Ui::BufferView::Frame helix(int count)
{
  Ui::BufferView::Frame f;
  f.layout.type = Ui::BufferView::ElementType::Float;
  f.layout.components = 6;
  f.count = f.available = count;
  f.buffer_bytes = f.read_bytes = int64_t(count) * 24;
  f.values.reserve(std::size_t(count) * 6);
  for(int i = 0; i < count; i++)
  {
    const float t = float(i) / count;
    const float a = t * 40.f;
    const float x = 3.f * std::cos(a), y = 10.f * t - 5.f, z = 3.f * std::sin(a);
    f.values.insert(
        f.values.end(), {x, y, z, 0.5f + x / 6.f, t, 0.5f + z / 6.f});
  }
  return f;
}

void pushSignal(Ui::SignalDisplay::SignalMonitor& mon, int components, double time)
{
  using namespace Ui::SignalDisplay;
  static ArrayFrame frame;
  Sample s;
  s.position = float(std::fmod(time / 10., 1.));
  s.time = time;
  s.count = components;
  for(int i = 0; i < components; i++)
    s.v[i] = float(std::sin(time * (2. + i) + i));
  frame.count = 64;
  for(int i = 0; i < frame.count; i++)
    frame.v[i] = float(std::sin(i * 0.3 + time * 3.));
  mon.samples.push(s);
  mon.arrays.produce(frame);
}

//! Two channels of a 440 Hz sine, the second a little lower and later
void writeAudio(Process::SampleRing& ring, uint64_t& at, int frames)
{
  std::vector<float> l(frames), r(frames);
  for(int i = 0; i < frames; i++)
  {
    const double t = double(at + i) / 48000.;
    l[i] = float(0.8 * std::sin(2. * std::numbers::pi * 440. * t));
    r[i] = float(0.5 * std::sin(2. * std::numbers::pi * 440. * t + 0.6));
  }
  at += frames;
  ring.set_rate(48000.);
  ring.write(2, frames, [&](int c) { return c == 0 ? l.data() : r.data(); });
}

void sendDrag(QGraphicsScene& scene, QEvent::Type type, QPointF scenePos, QMimeData& mime)
{
  QGraphicsSceneDragDropEvent e{type};
  e.setScenePos(scenePos);
  e.setMimeData(&mime);
  e.setPossibleActions(Qt::MoveAction | Qt::CopyAction);
  e.setProposedAction(Qt::CopyAction);
  e.setDropAction(Qt::CopyAction);
  QApplication::sendEvent(&scene, &e);
}
}

TEST_CASE("A double click on a monitoring view forgets what it shows", "[integration][ui][monitor]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);

    {
      Shown s{*doc, valueDisplayUuid};
      if(!s.proc)
        SKIP("the ui plug-in is not built");
      auto* view = static_cast<Ui::ValueDisplay::Node::Layer*>(s.view);
      auto* out = qobject_cast<Process::ControlOutlet*>(s.proc->outlets()[0]);
      REQUIRE(out);
      out->setValue(std::vector<ossia::value>{0, 1.5f, 2.5f});
      REQUIRE(!view->txt_cache.isEmpty());
      // One press goes on to the node
      s.press({40., 40.});
      settle(600);
      CHECK(!view->txt_cache.isEmpty());
      s.doubleClick({40., 40.});
      CHECK(view->txt_cache.isEmpty());
      // What comes next shows
      out->setValue(std::vector<ossia::value>{2, 3.5f});
      CHECK(!view->txt_cache.isEmpty());
    }

    {
      Shown s{*doc, signalDisplayUuid};
      auto* view = static_cast<Ui::SignalDisplay::Node::Layer*>(s.view);
      auto mon = std::make_shared<Ui::SignalDisplay::SignalMonitor>();
      s.proc->setMonitor(mon);
      settle(50);
      for(int i = 0; i < 40; i++)
        pushSignal(*mon, 8, i * 0.01);
      settle(80);
      REQUIRE(view->m_components == 8);
      for(int i = 40; i < 80; i++)
        pushSignal(*mon, 2, i * 0.01);
      settle(80);
      // The six that no longer come are still shown
      CHECK(view->m_components == 8);
      s.doubleClick({100., 80.});
      CHECK(view->m_components == 0);
      for(int i = 80; i < 120; i++)
        pushSignal(*mon, 2, i * 0.01);
      settle(80);
      CHECK(view->m_components == 2);
    }
  });
}

TEST_CASE(
    "Tuner: a flat low B and a sharp low E move the needle either side of centre",
    "[integration][ui][monitor][tuner]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Shown s{*doc, tunerUuid};
    if(!s.proc)
      SKIP("the ui plug-in is not built");
    Ui::Tuner::Node node;
    node.prepare({.input_channels = 1, .frames = 256, .rate = 48000.});
    s.proc->setMonitor(node.monitor);
    settle(80);
    REQUIRE(node.monitor->watched());
    double samples[256]{};
    double* channel = samples;
    node.inputs.audio.samples = &channel;
    node.inputs.audio.channels = 1;
    node(256);
    settle(80);

    for(const double hz : {30.2, 41.9})
    {
      CAPTURE(hz);
      for(int block = 0; block < 20; ++block)
      {
        for(int i = 0; i < 256; ++i)
        {
          const double t = 2. * std::numbers::pi * hz * (block * 256 + i) / 48000.;
          samples[i]
              = 0.02 * std::sin(t) + 0.1 * std::sin(2 * t) + 0.05 * std::sin(3 * t);
        }
        node(256);
      }
      settle(80);
      const auto img = s.render();
      int needle = 0;
      for(int y = img.height() / 2; y < img.height(); ++y)
        for(int x = 0; x < img.width(); ++x)
          if(img.pixel(x, y) == qRgb(235, 45, 40))
            needle += x < img.width() / 2 ? -1 : 1;
      if(hz < 35.)
        CHECK(needle < 0);
      else
        CHECK(needle > 0);
    }
  });
}

TEST_CASE("A drop on a monitoring view goes to its node", "[integration][ui][monitor]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = score::test::add_process(*doc, signalDisplayUuid, {});
    if(!proc)
      SKIP("the ui plug-in is not built");

    Process::DataflowManager dfm;
    FocusDispatcher fd;
    Process::Context pctx{doc->context(), dfm, fd};
    QGraphicsScene scene;
    QGraphicsView gview{&scene};
    auto* root = new QGraphicsRectItem{QRectF{0., 0., 2000., 1000.}};
    scene.addItem(root);
    auto* node = new Process::NodeItem{*proc, pctx, TimeVal::fromMsecs(10000), root};
    node->setPos(200., 200.);

    Process::LayerView* layer{};
    std::function<void(QGraphicsItem*)> find = [&](QGraphicsItem* item) {
      for(auto* child : item->childItems())
      {
        if(auto* l = dynamic_cast<Process::LayerView*>(child))
          layer = l;
        find(child);
      }
    };
    find(node);
    REQUIRE(layer);
    REQUIRE(layer->boundingRect().width() > 60.);

    int on_node = 0, presets = 0;
    QObject guard;
    QObject::connect(
        node, &Process::NodeItem::dropReceived, &guard,
        [&](const QPointF&, const QMimeData&) { on_node++; });
    QObject::connect(
        layer, &Process::LayerView::presetDropReceived, &guard,
        [&](const QPointF&, const QMimeData&) { presets++; });

    // What the scene does of a drag that enters, moves and is dropped
    const auto drop = [&](QPointF at, QMimeData& mime) {
      for(auto type :
          {QEvent::GraphicsSceneDragEnter, QEvent::GraphicsSceneDragMove,
           QEvent::GraphicsSceneDragMove, QEvent::GraphicsSceneDrop})
        sendDrag(scene, type, at, mime);
    };

    // A process of the library, in the middle of the view and near its edges
    const QRectF r = layer->sceneBoundingRect();
    QMimeData process;
    process.setData(score::mime::processdata(), "{}");
    drop(r.center(), process);
    CHECK(on_node == 1);
    drop(r.topLeft() + QPointF{30., 30.}, process);
    CHECK(on_node == 2);
    drop(r.bottomRight() - QPointF{3., 3.}, process);
    CHECK(on_node == 3);
    CHECK(presets == 0);

    // A preset is for the process of the view
    QMimeData preset;
    preset.setData(score::mime::processpreset(), "{}");
    drop(r.center(), preset);
    CHECK(presets == 1);
    CHECK(on_node == 3);

    delete node;
  });
}

TEST_CASE("Pictures of the monitoring views at the sizes of a node", "[.shots]")
{
  const QString dir = qEnvironmentVariable("MONITOR_SHOTS");
  if(dir.isEmpty())
    SKIP("MONITOR_SHOTS is not set");

  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);

    const QSizeF sizes[]{{260., 150.}, {180., 34.}, {110., 46.}, {64., 150.}};
    // `feed` is called between repaints for as long as the view is shown
    const auto shoot = [&](const QString& name, const QString& uuid,
                           std::function<void(Shown&)> start, std::function<void()> feed) {
      Shown s{*doc, uuid};
      if(!s.proc)
        return;
      start(s);
      auto* mode = s.mode();
      const int modes = mode ? int(mode->alternatives.size()) : 1;
      for(int m = 0; m < modes; m++)
      {
        if(mode)
          mode->setValue(mode->alternatives[m].second);
        for(const QSizeF size : sizes)
        {
          s.resize(size.width(), size.height());
          for(int k = 0; k < 12; k++)
          {
            feed();
            settle(12);
          }
          s.render().save(QStringLiteral("%1/%2_%3_%4x%5.png")
                              .arg(dir, name)
                              .arg(m)
                              .arg(int(size.width()))
                              .arg(int(size.height())));
        }
      }
    };

    {
      auto mon = std::make_shared<Ui::SignalDisplay::SignalMonitor>();
      double t = 0.;
      for(int comps : {3, 12})
        shoot(
            QStringLiteral("signal%1").arg(comps), signalDisplayUuid,
            [&](Shown& s) { s.proc->setMonitor(mon); }, [&] {
          for(int i = 0; i < 20; i++, t += 0.004)
            pushSignal(*mon, comps, t);
        });
    }
    {
      Process::ControlOutlet* out{};
      int seq = 0;
      shoot(
          QStringLiteral("value"), valueDisplayUuid,
          [&](Shown& s) { out = qobject_cast<Process::ControlOutlet*>(s.proc->outlets()[0]); },
          [&] {
        out->setValue(std::vector<ossia::value>{seq, float(seq) * 0.25f});
        seq++;
      });
    }
    {
      auto mon = std::make_shared<Ui::MidiDisplay::MidiMonitor>();
      uint64_t seq = 0;
      double t = 0.;
      shoot(
          QStringLiteral("midi"), midiDisplayUuid,
          [&](Shown& s) { s.proc->setMonitor(mon); }, [&] {
        const int pitch = 48 + int(seq % 24);
        Ui::MidiDisplay::MidiEvent on;
        on.seq = seq++;
        on.t = t;
        on.status = 0x90;
        on.d1 = pitch;
        on.d2 = 100;
        on.size = 3;
        mon->events.push(on);
        Ui::MidiDisplay::MidiEvent cc = on;
        cc.seq = seq++;
        cc.status = 0xB0;
        cc.d1 = 7;
        cc.d2 = uint8_t(seq % 127);
        mon->events.push(cc);
        Ui::MidiDisplay::MidiEvent off = on;
        off.seq = seq++;
        off.t = t + 0.08;
        off.status = 0x80;
        mon->events.push(off);
        t += 0.1;
        Ui::MidiDisplay::HeldNotes held;
        held.now = t;
        held.window = 8.;
        mon->held.produce(held);
      });
    }
    {
      auto mon = std::make_shared<Ui::AudioScope::ScopeMonitor>();
      uint64_t at = 0;
      shoot(
          QStringLiteral("scope"), audioScopeUuid, [&](Shown& s) { s.proc->setMonitor(mon); },
          [&] { writeAudio(mon->ring, at, 600); });
    }
    {
      auto mon = std::make_shared<Ui::Spectrum::SpectrumMonitor>();
      uint64_t at = 0;
      shoot(
          QStringLiteral("spectrum"), spectrumUuid, [&](Shown& s) { s.proc->setMonitor(mon); },
          [&] { writeAudio(mon->ring, at, 600); });
    }
    {
      auto mon = std::make_shared<Ui::Tuner::TunerMonitor>();
      uint64_t at = 0;
      shoot(
          QStringLiteral("tuner"), tunerUuid, [&](Shown& s) { s.proc->setMonitor(mon); },
          [&] { writeAudio(mon->ring, at, 600); });
    }
    {
      auto mon = std::make_shared<Ui::VUMeter::MeterMonitor>();
      Process::ComboBox* mode{};
      shoot(
          QStringLiteral("meter"), meterUuid,
          [&](Shown& s) {
        s.proc->setMonitor(mon);
        mode = s.mode();
      },
          [&] {
        Ui::VUMeter::Frame f;
        f.channels = 2;
        f.mode = mode ? Ui::VUMeter::Mode(ossia::convert<int>(mode->value())) : Ui::VUMeter::Mode{};
        f.level[0] = 0.7f;
        f.level[1] = 0.3f;
        f.secondary[0] = 0.4f;
        f.secondary[1] = 0.15f;
        f.hold[0] = 0.9f;
        f.hold[1] = 0.5f;
        f.bits[0] = 0xFFFF00;
        f.bits[1] = 0xFFF000;
        f.clipped = 1;
        mon->frames.produce(f);
      });
    }
    {
      auto mon = std::make_shared<Ui::BufferView::BufferMonitor>();
      shoot(
          QStringLiteral("buffer"), bufferViewUuid,
          [&](Shown& s) { s.proc->setMonitor(mon); },
          [&] { mon->frames.produce(helix(20000)); });
    }
    {
      auto mon = std::make_shared<Ui::Loudness::LoudnessMonitor>();
      uint64_t seq = 0;
      shoot(
          QStringLiteral("loudness"), loudnessUuid, [&](Shown& s) { s.proc->setMonitor(mon); },
          [&] {
        Ui::Loudness::Readings r;
        r.sequence = ++seq;
        r.momentary = -18. + 4. * std::sin(seq * 0.3);
        r.short_term = -20. + 2. * std::sin(seq * 0.1);
        r.integrated = -21.3;
        r.range = 6.2;
        r.true_peak = -1.2;
        r.duration = seq * 0.1;
        r.running = true;
        for(int i = 0; i < int(r.histogram.size()); i++)
          r.histogram[i] = uint32_t(100. * std::exp(-std::pow((i - 90) / 12., 2.)));
        mon->readings.produce(r);
      });
    }
  });
}

// With BUFFER_DUMPS set to a folder of vertex attributes taken from models,
// each a .json (ctype, components, stride, offset, count) and the .bin of its
// buffer: pictures of Buffer view showing them as points, in that folder.
TEST_CASE("Pictures of Buffer view showing the attributes of models", "[.dumps]")
{
  const QString dir = qEnvironmentVariable("BUFFER_DUMPS");
  if(dir.isEmpty())
    SKIP("BUFFER_DUMPS is not set");

  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Shown s{*doc, bufferViewUuid};
    if(!s.proc)
      SKIP("the ui plug-in is not built");
    auto mon = std::make_shared<Ui::BufferView::BufferMonitor>();
    s.proc->setMonitor(mon);
    s.resize(300., 240.);
    auto* mode = s.mode();
    REQUIRE(mode);

    for(const QString& name : QDir{dir}.entryList({QStringLiteral("*.json")}, QDir::Files))
    {
      QFile meta{dir + "/" + name};
      REQUIRE(meta.open(QIODevice::ReadOnly));
      const auto obj = QJsonDocument::fromJson(meta.readAll()).object();
      // Buffer view has no 16 bit integers
      if(obj["ctype"].toInt() != 5126)
        continue;
      const QString base = name.chopped(5);
      QFile bin{dir + "/" + base + ".bin"};
      REQUIRE(bin.open(QIODevice::ReadOnly));
      const QByteArray bytes = bin.readAll();

      Ui::BufferView::Frame f;
      f.layout.type = Ui::BufferView::ElementType::Float;
      f.layout.components = obj["components"].toInt();
      f.layout.stride = obj["stride"].toInt();
      f.layout.offset = obj["offset"].toInt();
      const int64_t count = obj["count"].toInt();
      f.values.resize(std::size_t(count) * f.layout.components);
      f.count = Ui::Monitor::Buffer::decode(
          f.layout,
          std::span<const unsigned char>{
              reinterpret_cast<const unsigned char*>(bytes.constData()),
              std::size_t(bytes.size())},
          f.values);
      REQUIRE(f.count == count);
      f.available = f.count;
      f.buffer_bytes = f.read_bytes = bytes.size();

      for(int m = int(Ui::BufferView::Mode::XY); m <= int(Ui::BufferView::Mode::XYZRGB); m++)
      {
        mode->setValue(mode->alternatives[m].second);
        // Until the view shows this buffer
        for(int k = 0; k < 10; k++)
        {
          // The exchange takes what it is given
          mon->frames.produce(Ui::BufferView::Frame{f});
          settle(Process::MonitorLink::refreshInterval() + 8);
        }
        s.render().save(QStringLiteral("%1/%2_%3.png")
                            .arg(dir, base)
                            .arg(QLatin1String(
                                Ui::BufferView::mode_names[m].data(),
                                Ui::BufferView::mode_names[m].size())));
      }
    }
  });
}
