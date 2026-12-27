// Launch in the grid, open the playing clip, replace it and undo while it plays.
// Neither the lane's elapsed time nor a repaint requested by the test is evidence
// of what the musician sees in the clip.
#include <Process/ExecutionAction.hpp>
#include <Process/Style/ScenarioStyle.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Document/Interval/FullView/FullViewIntervalPresenter.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/IntervalView.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Settings/ScenarioSettingsModel.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Audio/Settings/Model.hpp>
#include <Clips/ClipRow.hpp>
#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Launcher/LauncherView.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <core/command/CommandStack.hpp>

#include <ossia/audio/dummy_protocol.hpp>
#include <ossia/detail/triple_buffer.hpp>
#include <ossia/math/safe_math.hpp>

#include <QGraphicsScene>
#include <QImage>
#include <QPixmap>
#include <QScreen>
#include <QTemporaryDir>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Drop.hpp>
#include <score_test/Events.hpp>
#include <score_test/Mouse.hpp>
#include <score_test/Project.hpp>
#include <dr_wav.h>

#include <chrono>
#include <cmath>
#include <utility>
#include <vector>

namespace
{
using namespace Clips;
using namespace score::test;
constexpr int rate = 48000;
constexpr int scale = 1 << 20;

// The sign identifies the sound. Its magnitude encodes the sample date + 1.
void ramp(const QString& path, int frames, int sign)
{
  std::vector<float> data(frames);
  for(int i = 0; i < frames; ++i)
    data[i] = float(sign * (i + 1)) / scale;
  drwav_data_format fmt{drwav_container_riff, DR_WAVE_FORMAT_IEEE_FLOAT, 1, rate, 32};
  drwav file;
  REQUIRE(drwav_init_file_write(&file, path.toStdString().c_str(), &fmt, nullptr));
  const auto written = drwav_write_pcm_frames(&file, frames, data.data());
  drwav_uninit(&file);
  REQUIRE(written == drwav_uint64(frames));
}

struct Block
{
  int64_t frames{};
  float last{};
};

struct Output final : Execution::ExecutionAction
{
  SCORE_CONCRETE("a27d730c-0dcf-48f4-96c3-b38c65e8ffa7")
public:
  ossia::triple_buffer<Block> latest;
  int64_t frames{};
  void endTick(const ossia::audio_tick_state& t) override
  {
    if(t.frames && t.n_out > 0)
    {
      frames += int64_t(t.frames);
      latest.produce(Block{frames, t.outputs[0][t.frames - 1]});
    }
  }
};

struct Paints final : QObject
{
  int count{};
  bool eventFilter(QObject*, QEvent* e) override
  {
    count += e->type() == QEvent::Paint;
    return false;
  }
};

// Read two narrow strips of the presented window, not QWidget::grab / render.
QImage strip(QWidget& vp, QPoint at, int w, int h)
{
  CAPTURE(vp.width(), vp.height(), at.x(), at.y(), w, h);
  REQUIRE(vp.rect().contains(QRect{at, QSize{w, h}}));
  auto* window = vp.window();
  const auto pos = vp.mapTo(window, at);
  const auto image = window->screen()->grabWindow(window->winId(), pos.x(), pos.y(), w, h)
                         .toImage();
  REQUIRE(!image.isNull());
  return image;
}

double greenEnd(const QImage& strip)
{
  const auto& style = Process::Style::instance();
  const auto green = style.IntervalSolidPen(style.IntervalPlayFill()).color().rgb();
  // The crossing play line may obscure the last pixel or two.
  const auto filled = [&](int x) {
    return strip.pixelColor(x, strip.height() / 2).rgb() == green;
  };
  for(int x = strip.width() - 1; x >= 0; --x)
    if(filled(x))
    {
      CHECK(filled(x / 2));
      return (x + 1) / strip.devicePixelRatio();
    }
  return -1.;
}

// An antialiased foreground line brings a whole column towards the midpoint
// colour. Compare with the last frame so stationary grid lines don't qualify.
double appeared(const QImage& before, const QImage& after, const QColor& mid)
{
  REQUIRE(before.size() == after.size());
  const auto distance = [&](QRgb c) {
    return std::abs(qRed(c) - mid.red()) + std::abs(qGreen(c) - mid.green())
           + std::abs(qBlue(c) - mid.blue());
  };
  int best = 0, column = -1;
  for(int x = 0; x < after.width(); ++x)
  {
    int gain = 0;
    for(int y = 0; y < after.height(); ++y)
      gain += distance(before.pixel(x, y)) - distance(after.pixel(x, y));
    if(gain > best)
    {
      best = gain;
      column = x;
    }
  }
  CHECK(best > 20 * after.height());
  return column / after.devicePixelRatio();
}

// Wait for the sound, never for a good frame. The first mark can take a whole
// turn after loading. Subsequent marks must be reached on the very next pass.
struct Sound
{
  Output& output;
  int length, sign;
  Block block{};
  int position{};

  double reach(int percent)
  {
    const auto previous = block.frames;
    const auto start = position;
    const int target = length * percent / 100;
    CAPTURE(sign, percent, start);
    int64_t onset = 0;
    const bool reached = wait_until([&] {
      if(!output.latest.consume(block))
        return false;
      if(!ossia::safe_isfinite(block.last) || std::abs(block.last) > 1.)
        return true;
      position = qRound(block.last * sign * scale);
      if(!previous)
      {
        // Ignore the half-block crossfade on entry, not a bad picture.
        if(!onset && position > 0)
          onset = block.frames;
        if(!onset || block.frames - onset < 4 * 512)
          return false;
      }
      return position >= target && position < target + length / 25;
    }, previous ? 2000 : 5000);
    CAPTURE(block.last, block.frames, position);
    REQUIRE(reached);
    REQUIRE(ossia::safe_isfinite(block.last));
    REQUIRE(std::abs(block.last) <= 1.);
    REQUIRE(position >= target);
    REQUIRE(position < target + length / 25);
    if(previous)
      REQUIRE(block.frames - previous == (position - start + length) % length);
    return double(position) / length;
  }
};

void observe(Scenario::ProcessGraphicsView& gv, LauncherClip& clip, Sound& sound)
{
  auto& duration = clip.content().duration;
  REQUIRE(duration.isRigid());
  REQUIRE(duration.defaultDuration() == TimeVal::fromMsecs(sound.length * 1000 / rate));
  REQUIRE(gv.currentTimebar == &duration);
  const auto view = gv.currentView;
  REQUIRE(view);
  REQUIRE(view->isVisible());
  auto& vp = *gv.viewport();
  REQUIRE(vp.isVisible());
  const auto zero = gv.mapFromScene(view->mapToScene(0., 0.));
  const int width = qRound(view->maxWidth());
  CAPTURE(width, zero.x(), zero.y());
  REQUIRE(width >= 400);
  const auto bg = gv.palette().color(QPalette::Window);
  const auto fg = gv.palette().color(QPalette::WindowText);
  const auto mid = QColor::fromRgbF(
      (bg.redF() + fg.redF()) / 2., (bg.greenF() + fg.greenF()) / 2.,
      (bg.blueF() + fg.blueF()) / 2.);
  const auto line = [&] { return strip(vp, {zero.x(), vp.height() - 40}, width, 16); };
  Paints paints;
  vp.installEventFilter(&paints);
  double previous = sound.reach(25);
  auto before = line();
  for(int turn = 0; turn < 3; ++turn)
  {
    for(int percent : {50, 71, 90, 15})
    {
      paints.count = 0;
      const double heard = sound.reach(percent);
      CAPTURE(turn, percent, heard, previous, paints.count);
      CHECK(paints.count > 0);
      REQUIRE(gv.currentView == view);
      REQUIRE(gv.currentTimebar == &duration);
      REQUIRE(gv.timebarX());
      const auto shown = duration.playPercentage();
      const auto x = gv.mapFromScene(QPointF{*gv.timebarX(), 0.}).x() - zero.x();
      CHECK(std::abs(x - width * shown) <= 1.);
      auto after = line();
      const double green = greenEnd(strip(vp, zero, width, 1));
      // 32 ms publication + one block rounding, 32 ms GUI read, 16 ms exec,
      // one 60 Hz refresh and one block of sampling. No mark straddles zero.
      const auto follows = [&](const char* stage, double pixels, double at) {
        const double lag = (at - pixels / width) * sound.length;
        CAPTURE(stage, pixels, at, lag);
        CHECK(lag >= -2. * sound.length / width);
        CHECK(lag <= 5664. + 2. * sound.length / width);
      };
      follows("duration", width * shown, heard);
      follows("play width", view->playWidth(), heard);
      follows("green endpoint", green, heard);
      follows("new line", appeared(before, after, mid), heard);
      follows("old line erased", appeared(after, before, mid), previous);
      before = std::move(after);
      previous = heard;
    }
  }
}
}

TEST_CASE(
    "An open launcher clip shows the sounding pass across replacement and undo",
    "[launcher][execution][gui][progress]")
{
  // The execution tick borrows its actions until the document has closed.
  Output output;
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto a = dir.filePath("a.wav"), b = dir.filePath("b.wav");
  ramp(a, 2 * rate, 1);
  ramp(b, 3 * rate, -1);
  REQUIRE(qEnvironmentVariable("SCORE_AUDIO_BACKEND", "dummy") == "dummy");
  run_in_gui_app([&](const score::GUIApplicationContext& app) {
    const_cast<score::ApplicationSettings&>(app.applicationSettings).opengl = false;
    auto& settings = app.settings<Scenario::Settings::Model>();
    settings.setTimeBar(true);
    auto& audio = app.settings<Audio::Settings::Model>();
    audio.setRate(rate);
    audio.setBufferSize(512);
    audio.setDefaultOut(2);
    audio.changed();
    auto* doc = new_document(app);
    REQUIRE(doc);
    auto& ctx = doc->context();
    auto& root = base_interval(*doc);
    root.duration.setDefaultDuration(TimeVal::fromMsecs(90000.));
    CommandDispatcher<>{ctx.commandStack}.submit(new Scenario::Command::SetSceneSettings{
        root, 0., std::chrono::milliseconds{0}});
    auto* launcher = qobject_cast<Launcher::Model*>(
        add_process(*doc, "6b1f0f3a-6a0b-4b0e-9d53-3e1b7f0a4c58", {}));
    REQUIRE(launcher);
    auto* presenter
        = score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(presenter);
    auto& p = *presenter;
    auto& gv = p.view().view();
    gv.setMinimumWidth(660);
    gv.window()->resize(1700, 960);
    REQUIRE(showAndActivate(*gv.window()));
    p.setAutoScroll(false);
    auto& plug = ctx.plugin<Execution::DocumentPlugin>();
    plug.registerAction(output);
    const auto& engine = app.guiApplicationPlugin<Audio::ApplicationPlugin>().audio;
    REQUIRE(dynamic_cast<ossia::dummy_engine*>(engine.get()));
    REQUIRE(engine->effective_sample_rate == rate);
    REQUIRE(engine->effective_buffer_size == 512);
    REQUIRE(engine->effective_outputs == 2);
    CAPTURE(gv.devicePixelRatioF(), settings.getSkin().toStdString(),
            QGuiApplication::platformName().toStdString());
    REQUIRE(ctx.execTimer.interval() == 16);
    REQUIRE(ctx.coarseUpdateTimer.interval() == 32);
    REQUIRE(settings.getExecutionRefreshRate() == 60);

    const auto cell = [&](Launcher::Spot spot = Launcher::Spot::Cell) -> QPoint {
      p.setDisplayedProcess(launcher);
      settle();
      REQUIRE(p.displayedProcess() == launcher);
      CHECK_FALSE(gv.timebarX());
      for(auto* item : gv.scene()->items())
      {
        auto* grid = dynamic_cast<Launcher::View*>(item);
        if(!grid || !grid->isVisible() || &grid->launcher() != launcher)
          continue;
        // In a tall cell only the title opens the clip, not its preview.
        const auto local = spot == Launcher::Spot::Cell && !launcher->clips.empty()
                               ? grid->nameRect({0, 0}).center()
                               : grid->rect(spot, {0, 0}).center();
        REQUIRE(grid->hit(local).spot == spot);
        const auto point = gv.mapFromScene(grid->mapToScene(local));
        REQUIRE(gv.viewport()->rect().contains(point));
        return point;
      }
      FAIL("no live launcher grid");
      return {};
    };
    const auto drop = [&](const QString& file) {
      const auto at = cell();
      const auto drag = dragFiles(gv, gv.mapToScene(at), {file});
      REQUIRE(drag.accepted);
      REQUIRE(drag.dropped);
      settle();
      REQUIRE(launcher->clips.size() == 1);
      return launcher->clips.begin()->id();
    };
    const auto first = drop(a);
    {
      auto& clip = launcher->clips.at(first);
      auto placement = clip.placement();
      placement.settings.end = EndMode::Loop;
      placement.launch.quantization = 0.;
      EditBuilder edit{ctx};
      edit.place(clip, placement);
      CommandDispatcher<>{ctx.commandStack}.submit(
          new Clips::Command::EditClips{edit.finish()});
    }
    auto& stack = doc->commandStack();
    const int index = stack.currentIndex();
    auto& exec = app.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    const Scenario::IntervalModel* started{};
    int starts = 0;
    QObject listener;
    QObject::connect(&exec, &Execution::ExecutionController::aboutToPlay, &listener,
                     [&](const Scenario::IntervalModel& itv, TimeVal) {
      started = &itv;
      ++starts;
    });
    REQUIRE_FALSE(plug.isPlaying());
    const auto launch = cell(Launcher::Spot::LaunchClip);
    mouseClick(*gv.viewport(), launch);
    REQUIRE(wait_until([&] { return plug.isPlaying(); }, 2000));
    REQUIRE(starts == 1);
    REQUIRE(started == &root);

    const auto open = [&](const Id<LauncherClip>& id, Sound& sound) {
      REQUIRE(launcher->clips.size() == 1);
      auto& clip = *launcher->clips.begin();
      REQUIRE(clip.id() == id);
      REQUIRE(clip.clip().settings().end == EndMode::Loop);
      const auto title = cell();
      mouseDoubleClick(*gv.viewport(), title);
      REQUIRE(wait_until([&] { return &p.displayedInterval() == &clip.content(); }, 2000));
      settle();
      auto* full = dynamic_cast<Scenario::FullViewIntervalPresenter*>(
          p.displayedIntervalPresenter());
      REQUIRE(full);
      REQUIRE_FALSE(full->solo());
      REQUIRE(dynamic_cast<ClipRow*>(full->playedRow()));
      p.setZoomRatio(clip.content().duration.defaultDuration().impl / 600.);
      settle();
      observe(gv, clip, sound);
      CHECK(launcher->status(clip.lane()).playing == id);
      CHECK(starts == 1);
      CHECK(plug.isPlaying());
    };
    Sound initial{output, 2 * rate, 1};
    open(first, initial);
    CHECK(stack.currentIndex() == index);
    cell();
    initial.reach(70);
    const auto other = drop(b);
    REQUIRE(other != first);
    REQUIRE(stack.currentIndex() == index + 1);
    Sound replacement{output, 3 * rate, -1};
    open(other, replacement);
    REQUIRE(stack.currentIndex() == index + 1);
    stack.undo(); // while B is displayed; reopen the surviving cell
    settle();
    Sound restored{output, 2 * rate, 1};
    open(first, restored);
    // Undo resumes A where it would be had it continued to play.
    const auto elapsed = restored.block.frames - initial.block.frames;
    CHECK((initial.position + elapsed - restored.position) % initial.length == 0);
    CHECK(stack.currentIndex() == index);
    exec.request_stop();
    REQUIRE(wait_until([&] { return !plug.isPlaying() && !gv.timebarX(); }, 2000));
  });
}
