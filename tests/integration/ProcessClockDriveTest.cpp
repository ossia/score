// A process that reads a clock drives the interval it is in: LTC played by a
// Sound process in the root reaches an LTC Input in a child interval, which
// then plays where the LTC is. With Drive interval off it plays by itself.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

#include <Process/Commands/SetControlValue.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/CreateProcessInNewSlot.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <Sync/Clock.hpp>
#include <Sync/TimelineSync/Model.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/document/Document.hpp>

#include <QApplication>
#include <QElapsedTimer>
#include <QTemporaryDir>

#include <catch2/catch_all.hpp>

#include <cmath>

#include <ossia/network/value/value_conversion.hpp>
#include <Inspector/InspectorWidgetList.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/Interval/Temporal/TemporalIntervalPresenter.hpp>
#include <Scenario/Document/Interval/Temporal/TemporalIntervalView.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Sync/Commands.hpp>
#include <QDir>
#include <QScrollBar>
#include <QPainter>
#include <QMenu>
#include <QToolBar>
#include <QVBoxLayout>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <ossia/sync/hub.hpp>
#include <atomic>

namespace
{
const auto ltc_input_uuid = QStringLiteral("31423401-13d3-4732-92a8-13e9d7aa56db");

void spin(int ms)
{
  QElapsedTimer t;
  t.start();
  while(t.elapsed() < ms)
    QApplication::processEvents(QEventLoop::AllEvents, 5);
}

//! 25 fps LTC from `start` seconds, as a 16-bit mono WAV at 48 kHz
void write_ltc_wav(const QString& path, int start, double seconds)
{
  constexpr int rate = 48000;
  constexpr int fps = 25;
  constexpr int bit_len = rate / fps / 80;
  const int frames = int(seconds * fps);

  QByteArray pcm;
  pcm.reserve(frames * 80 * bit_len * 2);
  int16_t level = 16000;
  auto emit = [&](int n) {
    for(int i = 0; i < n; i++)
    {
      pcm.append(char(level & 0xff));
      pcm.append(char((level >> 8) & 0xff));
    }
  };
  for(int f = 0; f < frames; f++)
  {
    const int total = start * fps + f;
    const int ff = total % fps;
    const int ss = (total / fps) % 60;
    const int mm = (total / fps / 60) % 60;
    const int hh = total / fps / 3600;
    bool bits[80]{};
    auto put = [&](int at, int value, int count) {
      for(int i = 0; i < count; i++)
        bits[at + i] = (value >> i) & 1;
    };
    put(0, ff % 10, 4);
    put(8, ff / 10, 2);
    put(16, ss % 10, 4);
    put(24, ss / 10, 3);
    put(32, mm % 10, 4);
    put(40, mm / 10, 3);
    put(48, hh % 10, 4);
    put(56, hh / 10, 2);
    const bool sync[16]{0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 1};
    for(int i = 0; i < 16; i++)
      bits[64 + i] = sync[i];
    for(bool b : bits)
    {
      level = -level;
      if(b)
      {
        emit(bit_len / 2);
        level = -level;
        emit(bit_len - bit_len / 2);
      }
      else
      {
        emit(bit_len);
      }
    }
  }

  QByteArray out;
  auto u32 = [&](quint32 v) {
    for(int i = 0; i < 4; i++)
      out.append(char((v >> (8 * i)) & 0xff));
  };
  auto u16 = [&](quint16 v) {
    out.append(char(v & 0xff));
    out.append(char((v >> 8) & 0xff));
  };
  out.append("RIFF");
  u32(36 + pcm.size());
  out.append("WAVE");
  out.append("fmt ");
  u32(16);
  u16(1);
  u16(1);
  u32(rate);
  u32(rate * 2);
  u16(2);
  u16(16);
  out.append("data");
  u32(pcm.size());
  out.append(pcm);
  score::test::write_file(path, out);
}

struct Rig
{
  score::Document* doc{};
  Scenario::IntervalModel* child{};
  Process::ProcessModel* ltc{};

  //! Where the child interval is, in seconds
  double date() const
  {
    return child->duration.playPercentage() * child->duration.defaultDuration().msec()
           / 1000.;
  }
};

Rig build(const score::GUIApplicationContext& ctx, const QString& wav)
{
  Rig r;
  r.doc = score::test::new_document(ctx);
  REQUIRE(r.doc);
  auto& dctx = r.doc->context();

  auto sound = score::test::add_process(*r.doc, score::test::sound_process_uuid, wav);
  REQUIRE(sound);

  auto& scenar = score::test::base_scenario(*r.doc);
  auto& root = score::test::base_interval(*r.doc);
  auto& doc_model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*r.doc);

  Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewSlot, dctx};
  auto& child = m.createIntervalAfter(
      scenar, Scenario::startId<Scenario::StateModel>(),
      {TimeVal::fromMsecs(20000.), 0.3});
  auto ltc = m.createProcess(
      child, UuidKey<Process::ProcessModel>::fromString(ltc_input_uuid), {}, {});
  REQUIRE(ltc);
  REQUIRE(!sound->outlets().empty());
  REQUIRE(!ltc->inlets().empty());
  m.createCable(
      doc_model, *sound->outlets().front(), *ltc->inlets().front(),
      Process::CableType::ImmediateGlutton);
  m.commit();
  (void)root;

  r.child = &child;
  r.ltc = ltc;
  return r;
}

double play_for(Rig& r, const score::GUIApplicationContext& ctx, int ms)
{
  auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
  exec.request_play_global(true);
  spin(ms);
  const double d = r.date();
  exec.request_stop();
  spin(300);
  return d;
}
}

TEST_CASE("a clock process drives the interval it is in", "[sync][integration][ltc]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& procs = ctx.interfaces<Process::ProcessFactoryList>();
    if(!procs.get(UuidKey<Process::ProcessModel>::fromString(ltc_input_uuid)))
      SKIP("score-addon-ltc is not built");

    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto wav = dir.filePath("ltc.wav");
    write_ltc_wav(wav, 5, 10.);

    auto r = build(ctx, wav);
    REQUIRE(r.ltc->flags() & Process::ProcessFlags::ClockSource);
    REQUIRE(ossia::convert<bool>(score::test::control_named(*r.ltc, "Drive interval").value()));
    // A new LTC Input reads the frame rate from the LTC
    CHECK(ossia::convert<int>(score::test::control_named(*r.ltc, "Framerate").value()) == 4);

    // Driven: the child plays where the LTC is, 5 s ahead of the root
    const double driven = play_for(r, ctx, 2000);
    INFO("driven " << driven);
    CHECK(driven > 6.2);
    CHECK(driven < 7.6);

    // Off: it plays by itself
    CommandDispatcher<>{r.doc->context().commandStack}.submit<Process::SetControlValue>(
        score::test::control_named(*r.ltc, "Drive interval"), ossia::value{false});
    const double own = play_for(r, ctx, 2000);
    INFO("own " << own);
    CHECK(own > 1.2);
    CHECK(own < 2.6);

    // Undone: driven again
    r.doc->commandStack().undo();
    REQUIRE(ossia::convert<bool>(score::test::control_named(*r.ltc, "Drive interval").value()));
    const double again = play_for(r, ctx, 2000);
    INFO("again " << again);
    CHECK(again > 6.2);
    CHECK(again < 7.6);

    // The root can follow it too, from the Clock menu
    bool listed = false;
    for(const auto& src : Sync::clockSources(r.doc->context()))
      listed |= src.process.valid() && src.process.try_find(r.doc->context()) == r.ltc;
    CHECK(listed);
  });
}

TEST_CASE("screenshot tour of clock processes", "[.tour]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto& procs = ctx.interfaces<Process::ProcessFactoryList>();
    if(!procs.get(UuidKey<Process::ProcessModel>::fromString(ltc_input_uuid)))
      SKIP("score-addon-ltc is not built");
    const QString dir = qEnvironmentVariable("SCORE_SYNC_SCREENSHOT_DIR", QDir::tempPath());
    QDir{}.mkpath(dir + "/frames");
    auto settle = [](int ms = 100) { spin(ms); };

    QTemporaryDir tmp;
    const auto wav = tmp.filePath("ltc.wav");
    write_ltc_wav(wav, 5, 12.);
    auto r = build(ctx, wav);
    auto& dctx = r.doc->context();
    r.child->metadata().setName("Follows the LTC");

    auto presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*r.doc);
    REQUIRE(presenter);
    QWidget* view = presenter->view().getWidget();
    view->window()->resize(1280, 560);
    view->window()->show();
    settle(500);
    {
      auto& scene = presenter->view().scene();
      for(auto* item : scene.items())
        if(auto* iv = dynamic_cast<Scenario::TemporalIntervalView*>(item);
           iv && &iv->presenter().model() == r.child)
          presenter->view().view().centerOn(iv->mapToScene(iv->boundingRect().center()));
      settle(100);
      auto& h = *presenter->view().view().horizontalScrollBar();
      h.setValue(h.minimum());
      settle(300);
    }

    auto& gv = presenter->view().view();
    auto shot = [&] {
      QImage img{gv.viewport()->size(), QImage::Format_ARGB32_Premultiplied};
      img.fill(QColor{"#161514"});
      QPainter p{&img};
      p.setRenderHint(QPainter::Antialiasing);
      gv.render(&p, QRectF{img.rect()}, gv.viewport()->rect());
      return img;
    };
    int frameNo = 0;
    auto& exec_ = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    auto frame = [&](const QString& name) {
      auto img = shot();
      {
        QPainter p{&img};
        QFont f = p.font();
        f.setPixelSize(15);
        f.setBold(true);
        p.setFont(f);
        p.fillRect(QRect{8, 8, 430, 52}, QColor{0, 0, 0, 170});
        p.setPen(Qt::white);
        p.drawText(
            QPoint{16, 28},
            QString("score plays at  %1 s").arg(exec_.execution_time().msec() / 1000., 0, 'f', 2));
        p.setPen(QColor{"#a6e22e"});
        p.drawText(
            QPoint{16, 50}, QString("\"%1\" is at  %2 s")
                                .arg(r.child->metadata().getName())
                                .arg(r.date(), 0, 'f', 2));
      }
      img.save(
          dir + QString("/frames/%1-%2.png").arg(name).arg(frameNo++, 4, 10, QChar('0')));
    };
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    auto record = [&](const QString& name, int ms) {
      frameNo = 0;
      exec.request_play_global(true);
      QElapsedTimer t;
      t.start();
      while(t.elapsed() < ms)
      {
        settle(80);
        frame(name);
      }
      exec.request_stop();
      settle(400);
    };

    auto inspect = [&](const Process::ProcessModel& proc, const QString& name, int height) {
      auto& inspectors = ctx.interfaces<Inspector::InspectorWidgetList>();
      QWidget host;
      auto hl = new QVBoxLayout{&host};
      for(auto w : inspectors.make(dctx, {&proc}, &host))
        hl->addWidget(w);
      host.resize(420, height);
      host.show();
      settle(300);
      host.grab().save(dir + "/" + name + ".png");
    };
    // The inspector of the clock process: Drive interval and its options
    inspect(*r.ltc, "ltc-input-inspector", 760);
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewSlot, dctx};
      for(auto [uuid, name, h] :
          {std::tuple{"11d04672-2761-4d57-8b93-68c077b334e4", "transport-inspector", 420},
           std::tuple{"6df48d7e-c0c6-451a-aaac-1687f232f16e", "timecode-format-inspector", 320},
           std::tuple{"f8c7e2a3-9b4d-4e5f-a1c2-3d4e5f6a7b8c", "midi-sync-in-inspector", 900}})
      {
        auto proc = m.createProcess(
            *r.child, UuidKey<Process::ProcessModel>::fromString(QString{uuid}), {}, {});
        REQUIRE(proc);
        inspect(*proc, name, h);
        m.removeProcess(*r.child, proc->id());
      }
      m.commit();
    }

    record("process-drive", 3500);

    CommandDispatcher<>{dctx.commandStack}.submit<Process::SetControlValue>(
        score::test::control_named(*r.ltc, "Drive interval"), ossia::value{false});
    record("process-drive-off", 3500);
    r.doc->commandStack().undo();

    // The Clock menu lists the clock process
    {
      QToolBar bar;
      auto button = new Sync::ClockButton{&bar};
      bar.addWidget(button);
      bar.show();
      button->refresh();
      settle();
      button->menu()->popup(button->mapToGlobal(QPoint{0, button->height()}));
      settle(300);
      button->menu()->grab().save(dir + "/clock-menu-processes.png");
      button->menu()->hide();
    }

    // A second follower on the same interval: the red frame
    {
      Scenario::Command::Macro m{new Sync::SetClock, dctx};
      auto ts = qobject_cast<Sync::TimelineSync::Model*>(m.createProcessInNewSlot(
          *r.child, Metadata<ConcreteKey_k, Sync::TimelineSync::Model>::get(), {}));
      REQUIRE(ts);
      m.submit(new Sync::SetClockProcess{*ts, Path<Process::ProcessModel>{*r.ltc}});
      m.commit();
    }
    settle(300);
    record("conflict", 2500);
  });
}

TEST_CASE("a clock deleted while playing stops driving its interval", "[sync][integration][ltc]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& procs = ctx.interfaces<Process::ProcessFactoryList>();
    if(!procs.get(UuidKey<Process::ProcessModel>::fromString(ltc_input_uuid)))
      SKIP("score-addon-ltc is not built");
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto wav = dir.filePath("ltc.wav");
    write_ltc_wav(wav, 5, 10.);
    auto r = build(ctx, wav);

    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    exec.request_play_global(true);
    spin(1000);
    auto& ectx = r.doc->context().plugin<Execution::DocumentPlugin>().context();
    auto bindings = [&] {
      auto n = std::make_shared<std::atomic<int>>(-1);
      ectx.executionQueue.enqueue(
          [hub = ectx.syncHub, n] { n->store(int(hub->bindings().size())); });
      for(int i = 0; i < 100 && n->load() < 0; i++)
        spin(10);
      return n->load();
    };
    CHECK(bindings() == 1);

    // The root follows it from the Clock menu, then not any more
    const Sync::ClockSource* src{};
    const auto sources = Sync::clockSources(r.doc->context());
    for(const auto& c : sources)
      if(c.process.valid() && c.process.try_find(r.doc->context()) == r.ltc)
        src = &c;
    REQUIRE(src);
    Sync::setClock(r.doc->context(), src);
    spin(300);
    CHECK(bindings() == 2);
    Sync::setClock(r.doc->context(), nullptr);
    spin(300);
    CHECK(bindings() == 1);

    CommandDispatcher<>{r.doc->context().commandStack}
        .submit<Scenario::Command::RemoveProcessFromInterval>(*r.child, r.ltc->id());
    spin(300);
    CHECK(bindings() == 0);

    exec.request_stop();
    spin(300);
  });
}
