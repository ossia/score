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
#include <QMouseEvent>
#include <QToolButton>
#include <QLabel>
#include <Recording/Panel/RecordingPanelWidget.hpp>
#include <QPainter>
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
      take.values = {{0, 0.}, {500, 1.}};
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
    CHECK(span.boundingRect().left() == Catch::Approx(6000.));
    CHECK(span.boundingRect().width() == Catch::Approx(8000.));

    // Turned: the loop from the start of the box
    take.turned = true;
    take.changed();
    QApplication::processEvents();
    CHECK(span.boundingRect().left() == Catch::Approx(0.));
    CHECK(span.boundingRect().width() == Catch::Approx(8000.));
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
