// The Record entry of a track: what is armed, selected, or selected in the
// explorer is recorded in a new clip of that track, armed or not.

#include <Device/Address/AddressSettings.hpp>
#include <Device/Protocol/DeviceInterface.hpp>

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/DocumentPlugin/NodeUpdateProxy.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>
#include <Explorer/Explorer/DeviceExplorerView.hpp>

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/UserPorts.hpp>
#include <Process/DocumentPlugin.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/Layer/LayerContextMenu.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/LiveTake.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <Scenario/Application/TakeHost.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Application/TakeHost.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Temporal/TemporalIntervalPresenter.hpp>
#include <Scenario/Document/Interval/Temporal/TemporalIntervalView.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>

#include <Audio/Settings/Model.hpp>
#include <Automation/AutomationModel.hpp>
#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Commands/Edit.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/Operations.hpp>
#include <Clips/Track/TrackModel.hpp>
#include <Scenario/Document/Minimap/Minimap.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Process/Commands/Properties.hpp>
#include <Clips/Track/TrackView.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Messages/MessagesModel.hpp>
#include <Midi/Commands/AddNote.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Midi/MidiNote.hpp>
#include <Midi/MidiProcess.hpp>
#include <Recording/ApplicationPlugin.hpp>
#include <Recording/Panel/RecordingPanelWidget.hpp>
#include <Recording/Session/RecordSession.hpp>
#include <Recording/Settings/RecordingSettings.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/selection/SelectionDispatcher.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/network/base/device.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>

#include <QApplication>
#include <QLabel>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QItemSelectionModel>
#include <QMenu>
#include <QPainter>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QToolButton>
#include <QWidgetAction>

#include <algorithm>
#include <functional>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/PlayedBy.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>
#include <score_test/Recording.hpp>

#include "../unit/FakeDeviceProtocol.hpp"

namespace
{
using score::test::spin;
using score::test::spin_until;

const QString device = QStringLiteral("rec");

struct Fixture
{
  const score::GUIApplicationContext& app;
  score::Document& doc;
  const score::DocumentContext& ctx{doc.context()};
  Scenario::IntervalModel* box{};
  Clips::Track::Model* track{};
  Explorer::DeviceDocumentPlugin& devices{ctx.plugin<Explorer::DeviceDocumentPlugin>()};
  Explorer::DeviceExplorerView view;
  Process::DataflowManager dfm;
  FocusDispatcher fd;
  Process::Context pctx{ctx, dfm, fd};
  Recording::ApplicationPlugin& plug{app.guiApplicationPlugin<Recording::ApplicationPlugin>()};
  Engine::ApplicationPlugin& engine{app.guiApplicationPlugin<Engine::ApplicationPlugin>()};

  Fixture(
      const score::GUIApplicationContext& a, score::Document& d, double length = 20000.,
      int depth = 1)
      : app{a}
      , doc{d}
  {
    namespace RS = Recording::Settings;
    auto& s = app.settings<RS::Model>();
    s.setStart(RS::Starts{}.now);
    s.setStartOn(RS::Grids{}.none);
    s.setPasses(RS::PassKinds{}.one);
    s.setMidiQuantize(RS::Quantizes{}.none);
    s.setInputLatency(0);
    s.setEngineLatency(false);
    s.setMetronome(false);
    s.setCountInOnPlay(false);
    s.setLengthBars(0.);
    s.setCountIn(false);
    s.setPlayFromHere(false);
    s.setMuteSource(false);
    s.setPlacement(RS::Placements{}.wherePlayed);

    // Not at the start of the document, nor its track the first process
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, ctx};
    auto& scenar = score::test::base_scenario(doc);
    auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
    auto& wait = m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(300), 0.1});
    box = &m.createIntervalAfter(
        scenar, wait.endState(), {TimeVal::fromMsecs(300. + length), 0.1});
    for(int i = 1; i < depth; ++i)
    {
      auto* nested = qobject_cast<Scenario::ProcessModel*>(m.createProcessInNewSlot(
          *box, Metadata<ConcreteKey_k, Scenario::ProcessModel>::get(), {}));
      REQUIRE(nested);
      box->setSlotHeight({0, Scenario::Slot::SmallView}, 500.);
      auto& start = m.createState(*nested, nested->startEvent().id(), 0.1);
      box = &m.createIntervalAfter(*nested, start.id(), {TimeVal::fromMsecs(length), 0.1});
    }
    track = qobject_cast<Clips::Track::Model*>(m.createProcessInNewSlot(
        *box, Metadata<ConcreteKey_k, Clips::Track::Model>::get(), {}));
    m.commit();
    REQUIRE(track);
  }

  template <typename T>
  T& add(const QString& data = {})
  {
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, ctx};
    auto p = m.createProcessInNewSlot(*box, Metadata<ConcreteKey_k, T>::get(), data);
    m.commit();
    REQUIRE(p);
    return safe_cast<T&>(*p);
  }

  Device::Node* node() const
  {
    for(auto& n : devices.rootNode())
      if(n.get<Device::DeviceSettings>().name == device)
        return &n;
    return nullptr;
  }

  void addAddresses()
  {
    score::test::fake::registerFakeProtocol(app);
    CommandDispatcher<>{ctx.commandStack}.submit(new Explorer::Command::LoadDevice{
        devices, Device::Node{score::test::fake::fakeSettings(device, {}), nullptr}});
    REQUIRE(node());
    for(const auto& [name, value] :
        {std::pair<QString, ossia::value>{"x", 0.f}, {"s", std::string{}}})
    {
      Device::AddressSettings as;
      as.name = name;
      as.value = value;
      as.ioType = ossia::access_mode::BI;
      devices.updateProxy.addAddress(
          Device::NodePath{*node()}, as, node()->childCount());
    }
    auto& explorer = Explorer::deviceExplorerFromContext(ctx);
    view.setModel(&explorer);
    explorer.setView(&view);
    for(auto& n : *node())
      view.selectionModel()->select(
          explorer.modelIndexFromNode(n, 0),
          QItemSelectionModel::Select | QItemSelectionModel::Rows);
    REQUIRE(plug.selectedAddresses(ctx).size() == 2);
  }

  void push(const std::string& name, ossia::value v)
  {
    auto dev = devices.list().findDevice(device);
    REQUIRE(dev);
    auto n = ossia::net::find_node(dev->getDevice()->get_root_node(), "/" + name);
    REQUIRE(n);
    n->get_parameter()->push_value(std::move(v));
  }

  void fill(QMenu& menu, TimeVal date = {})
  {
    for(auto& f : app.interfaces<Scenario::TakeHostMenuList>())
      f.setupMenu(menu, *track, date, {}, pctx);
  }

  //! The buttons of what the menu records: "processes" or "addresses"
  static QWidget* choices(const QMenu& menu, const QString& section)
  {
    for(auto a : menu.actions())
    {
      if(auto sub = a->menu())
        if(auto w = choices(*sub, section))
          return w;
      if(auto wa = qobject_cast<QWidgetAction*>(a))
        if(auto w = wa->defaultWidget();
           w && w->objectName() == "RecordChoices" && w->property("section") == section)
          return w;
    }
    return nullptr;
  }
  static void press(const QMenu& menu, const QString& section, const QString& button)
  {
    auto w = choices(menu, section);
    REQUIRE(w);
    auto b = w->findChild<QToolButton*>(button);
    REQUIRE(b);
    REQUIRE(b->isEnabled());
    b->click();
  }

  void play()
  {
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] {
      return ctx.plugin<Execution::DocumentPlugin>().isPlaying();
    }));
    spin(800);
  }

  template <typename F>
  std::vector<Recording::RecordSession::Take>
  record(const QString& section, const QString& into, F&& during)
  {
    QMenu menu;
    fill(menu);
    return record(menu, section, into, during);
  }
  template <typename F>
  std::vector<Recording::RecordSession::Take>
  record(const QMenu& menu, const QString& section, const QString& into, F&& during)
  {
    if(!into.isEmpty())
      press(menu, section, into);
    press(menu, section, "rec-start-now");
    REQUIRE(plug.session());
    bool finished = false;
    std::vector<Recording::RecordSession::Take> takes;
    const QPointer session = plug.session();
    QObject::connect(session, &Recording::RecordSession::finished, [&] {
      takes = session->takes();
      finished = true;
    });
    during();
    plug.stopSession();
    REQUIRE(spin_until([&] { return finished; }));
    engine.execution().request_stop();
    spin(200);
    return takes;
  }
};

//! `length`: of the interval of the track, in ms
template <typename F>
void inApp(F&& f, double length = 20000.)
{
  score::test::run_in_app([&](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Fixture fix{app, *doc, length};
    f(fix);
  });
}
}

TEST_CASE("The menu of a track has one Record entry", "[recording][clips][menus]")
{
  inApp([](Fixture& f) {
    QMenu menu;
    f.fill(menu);
    REQUIRE(menu.actions().size() == 1);
    CHECK(menu.actions()[0]->text() == "Record");
    // Nothing to record: it says what to do
    CHECK(!Fixture::choices(menu, "processes"));
    CHECK(!Fixture::choices(menu, "addresses"));

    // Not from itself into itself
    score::SelectionDispatcher{f.ctx.selectionStack}.select(*f.track);
    QMenu own;
    f.fill(own);
    CHECK(!Fixture::choices(own, "processes"));

    // Nor when it is what is armed
    score::SelectionDispatcher{f.ctx.selectionStack}.select(Selection{});
    auto& arm = Process::RecordArm::instance();
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        f.track->userPorts()->makeAdd(false, Process::PortType::Audio, {}));
    arm.setArmed(*f.track, true);
    REQUIRE(arm.armed(*f.track));
    QMenu armed;
    f.fill(armed);
    CHECK(!Fixture::choices(armed, "processes"));
    auto& sound = f.add<Media::Sound::ProcessModel>();
    arm.setArmed(sound, true);
    bool isArmed{};
    CHECK(
        f.plug.portsToRecord(f.ctx, &isArmed, f.track)
        == std::vector{Process::RecordArm::mainOutput(sound)});
    CHECK(isArmed);
    arm.setArmed(sound, false);
    arm.setArmed(*f.track, false);
  });
}

TEST_CASE("The menu of a clip records what was selected before the click", "[recording][clips][menus]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Fixture f{app, *doc};
    QTemporaryDir dir;
    const auto ramp = dir.filePath("ramp.wav");
    score::test::write_ramp_wav(ramp, 48000, 48000 * 20);
    auto& sound = f.add<Media::Sound::ProcessModel>(ramp);
    Clips::EditBuilder edit{f.ctx};
    const auto id = edit.create(
        *f.track, TimeVal::fromMsecs(12000), TimeVal::fromMsecs(3000));
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        new Clips::Command::AddClips{edit.finish()});
    auto& clip = f.track->clips.at(id);

    // The document's, for its focus
    const Process::Context& pctx
        = score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc)
              ->context();
    QGraphicsScene scene;
    QGraphicsView gv{&scene};
    QGraphicsRectItem root{QRectF{0., 0., 2000., 500.}};
    scene.addItem(&root);
    auto fact = app.interfaces<Process::LayerFactoryList>().findDefaultFactory(*f.track);
    REQUIRE(fact);
    std::unique_ptr<Process::LayerView> view{
        fact->makeLayerView(*f.track, pctx, &root)};
    std::unique_ptr<Process::LayerPresenter> presenter{
        fact->makeLayerPresenter(*f.track, view.get(), pctx, nullptr)};
    presenter->setHeight(100.);
    presenter->setWidth(2000., 2000.);
    presenter->on_zoomRatioChanged(TimeVal::fromMsecs(10).impl);

    const auto open = [&](QMenu& menu, QPointF pos) {
      QGraphicsSceneMouseEvent ev{QEvent::GraphicsSceneMousePress};
      ev.setButton(Qt::RightButton);
      ev.setButtons(Qt::RightButton);
      ev.setPos(pos);
      ev.setScenePos(view->mapToScene(pos));
      scene.sendEvent(view.get(), &ev);
      QApplication::processEvents();
      Process::LayerContextMenuManager mgr;
      presenter->fillContextMenu(menu, {}, view->mapToScene(pos), mgr);
    };

    score::SelectionDispatcher{f.ctx.selectionStack}.select(sound);
    QMenu menu;
    open(menu, {1300, 50});
    // The rest of the menu is for the clip
    CHECK(clip.selection.get());
    CHECK(!sound.selection.get());
    REQUIRE(Fixture::choices(menu, "processes"));
    f.play();
    const auto takes = f.record(menu, "processes", {}, [] { spin(400); });
    REQUIRE(takes.size() == 1);
    REQUIRE(f.track->clips.size() == 2);
    const auto& recorded = *f.track->clipsByDate()[0];
    REQUIRE(score::test::played_by(recorded.content()).size() == 1);
    CHECK(qobject_cast<const Media::Sound::ProcessModel*>(
        &*score::test::played_by(recorded.content()).front()));

    // The clip was already what was selected. What was recorded stays armed.
    Process::RecordArm::instance().setArmed(sound, false);
    score::SelectionDispatcher{f.ctx.selectionStack}.select(clip);
    QMenu again;
    open(again, {1300, 50});
    CHECK(!Fixture::choices(again, "processes"));

    // Next to the clips, for what is recorded to be a new one
    score::SelectionDispatcher{f.ctx.selectionStack}.select(sound);
    QMenu beside;
    open(beside, {1800, 50});
    CHECK(!sound.selection.get());
    CHECK(f.track->selection.get());
    CHECK(Fixture::choices(beside, "processes"));

    // What is selected goes before what is armed.
    auto& other = f.add<Media::Sound::ProcessModel>(ramp);
    Process::RecordArm::instance().setArmed(other, true);
    score::SelectionDispatcher{f.ctx.selectionStack}.select(sound);
    QMenu armed;
    open(armed, {1800, 50});
    const std::function<bool(const QMenu&)> says = [&](const QMenu& m) {
      return std::ranges::any_of(m.actions(), [&](QAction* a) {
        return a->text().startsWith("The selected processes")
               || (a->menu() && says(*a->menu()));
      });
    };
    CHECK(says(armed));
    Process::RecordArm::instance().setArmed(other, false);

    presenter.reset();
    view.reset();
    scene.removeItem(&root);
  });
}

TEST_CASE("Sounds are recorded in a clip from the menu of its track", "[recording][clips][audio]")
{
  inApp([](Fixture& f) {
    QTemporaryDir dir;
    const int rate = f.app.settings<Audio::Settings::Model>().getRate();
    const auto ramp = dir.filePath("ramp.wav");
    score::test::write_ramp_wav(ramp, rate, rate * 20);
    auto& sound = f.add<Media::Sound::ProcessModel>(ramp);
    sound.metadata().setName("Kick");
    score::SelectionDispatcher{f.ctx.selectionStack}.select(sound);
    const auto processes = f.box->processes.size();
    const auto step = f.doc.commandStack().currentIndex();
    REQUIRE(!f.track->armed());

    f.play();
    const auto takes = f.record("processes", {}, [] { spin(600); });
    REQUIRE(takes.size() == 1);
    CHECK(f.box->processes.size() == processes);
    REQUIRE(f.track->clips.size() == 1);
    CHECK(f.doc.commandStack().currentIndex() == step + 1);

    const auto& clip = *f.track->clips.begin();
    REQUIRE(score::test::played_by(clip.content()).size() == 1);
    CHECK(clip.metadata().getName() == "Kick");
    CHECK(clip.content().metadata().getName() == "Kick");
    int channels{};
    const auto rec = score::test::read_wav(
        safe_cast<Media::Sound::ProcessModel&>(*score::test::played_by(clip.content()).front())
            .file()
            ->absoluteFileName(),
        channels);
    REQUIRE(!rec.empty());
    const auto first = std::llround(rec[0] * 1e6) - 1;
    const auto at = std::llround(
        clip.start().impl / ossia::flicks_per_second<double> * rate);
    CHECK(std::abs(first - at) <= 2);

    f.doc.commandStack().undo();
    CHECK(f.track->clips.size() == 0);
    f.doc.commandStack().redo();
    REQUIRE(f.track->clips.size() == 1);
    CHECK(f.track->clips.begin()->metadata().getName() == "Kick");
  });
}

TEST_CASE(
    "Side by side in a track, each pass is a clip on the one file",
    "[recording][clips][audio][passes]")
{
  inApp([](Fixture& f) {
    QTemporaryDir dir;
    const int rate = f.app.settings<Audio::Settings::Model>().getRate();
    const auto ramp = dir.filePath("ramp.wav");
    score::test::write_ramp_wav(ramp, rate, rate * 20);
    auto& sound = f.add<Media::Sound::ProcessModel>(ramp);

    f.play();
    Recording::RecordOptions opt;
    opt.passes = Recording::RecordOptions::Passes::SideBySide;
    opt.passBars = 0.25;
    opt.takesHost = f.track;
    Recording::RecordSession session{f.ctx, opt};
    REQUIRE(session.addSource(*sound.outlets()[0]));
    bool finished = false;
    QObject::connect(&session, &Recording::RecordSession::finished, [&] { finished = true; });
    REQUIRE(session.start());
    spin(1900);
    session.stop();
    REQUIRE(spin_until([&] { return finished; }));
    f.engine.execution().request_stop();
    spin(200);

    REQUIRE(f.track->clips.size() >= 3);
    std::vector<const Clips::TrackClip*> clips;
    for(auto& c : f.track->clips)
      clips.push_back(&c);
    std::ranges::sort(clips, {}, [](auto c) { return c->start().impl; });
    QString file;
    for(std::size_t i = 0; i < clips.size(); i++)
    {
      INFO(i);
      REQUIRE(score::test::played_by(clips[i]->content()).size() == 1);
      auto& take = safe_cast<Media::Sound::ProcessModel&>(
          *score::test::played_by(clips[i]->content()).front());
      const auto path = take.file()->absoluteFileName();
      if(i == 0)
        file = path;
      CHECK(path == file);
      CHECK(!take.loops());
      if(i + 1 < clips.size())
      {
        CHECK(std::abs(clips[i]->content().duration.defaultDuration().msec() - 500.) < 1.);
        CHECK(std::abs((clips[i + 1]->start() - clips[i]->start()).msec() - 500.) < 1.);
      }
      int channels{};
      const auto rec = score::test::read_wav(path, channels);
      const auto in_file = std::llround(take.startOffset().msec() * rate / 1000.) * channels;
      REQUIRE(in_file >= 0);
      REQUIRE(in_file < std::ssize(rec));
      const auto heard = std::llround(rec[in_file] * 1e6) - 1;
      const auto at = std::llround(
          clips[i]->start().impl / ossia::flicks_per_second<double> * rate);
      CHECK(std::abs(heard - at) <= 2);
    }
  });
}

TEST_CASE(
    "Recorded in an interval that is there, it keeps its length and what follows stays",
    "[recording][passes][length]")
{
  using Passes = Recording::RecordOptions::Passes;
  const auto passes
      = GENERATE(Passes::One, Passes::Alternatives, Passes::SideBySide, Passes::LastOnly);
  CAPTURE(int(passes));
  inApp([&](Fixture& f) {
    QTemporaryDir dir;
    const int rate = f.app.settings<Audio::Settings::Model>().getRate();
    const auto ramp = dir.filePath("ramp.wav");
    score::test::write_ramp_wav(ramp, rate, rate * 20);
    auto& sound = f.add<Media::Sound::ProcessModel>(ramp);
    auto& scenar = score::test::base_scenario(f.doc);
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, f.ctx};
    auto& from = m.createState(scenar, scenar.startEvent().id(), 0.6);
    auto& into = m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(7000), 0.6});
    m.createIntervalAfter(scenar, into.endState(), {TimeVal::fromMsecs(9000), 0.6});
    m.commit();
    const auto placed = [&] {
      std::vector<std::pair<TimeVal, TimeVal>> res;
      for(auto& itv : scenar.intervals)
        res.emplace_back(itv.date(), itv.duration.defaultDuration());
      return res;
    };
    const auto before = placed();
    const auto processes = into.processes.size();

    f.play();
    Recording::RecordOptions opt;
    opt.passes = passes;
    opt.passBars = 0.25;
    opt.takesInto = &into;
    Recording::RecordSession session{f.ctx, opt};
    REQUIRE(session.addSource(*sound.outlets()[0]));
    bool finished = false;
    QObject::connect(&session, &Recording::RecordSession::finished, [&] { finished = true; });
    REQUIRE(session.start());
    spin(1400);
    session.stop();
    REQUIRE(spin_until([&] { return finished; }));
    f.engine.execution().request_stop();
    spin(200);
    CHECK(into.processes.size() > processes);
    CHECK(placed() == before);
  });
}

TEST_CASE(
    "A take in a clip that plays is at the position of the clip",
    "[recording][clips][launcher]")
{
  inApp([](Fixture& f) {
    QTemporaryDir dir;
    const int rate = f.app.settings<Audio::Settings::Model>().getRate();
    const auto ramp = dir.filePath("ramp.wav");
    score::test::write_ramp_wav(ramp, rate, rate * 20);
    auto& sound = f.add<Media::Sound::ProcessModel>(ramp);
    auto& launcher = f.add<Clips::Launcher::Model>();
    Clips::EditBuilder edit{f.ctx};
    const auto lane = addLane(edit, launcher);
    const auto id = edit.create(
        launcher, lane, Id<Process::Scene>{1}, TimeVal::fromMsecs(10000));
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        new Clips::Command::AddClips{edit.finish()});
    auto& content = launcher.clips.at(id).content();

    f.play();
    spin(700);
    Clips::Launcher::launch(launcher, {.clip = id, .quantization = 0.});
    const auto position = [&] {
      return content.duration.playPercentage() * content.duration.defaultDuration().msec();
    };
    REQUIRE(spin_until([&] { return position() > 200.; }));

    Recording::RecordOptions opt;
    opt.takesInto = &content;
    Recording::RecordSession session{f.ctx, opt};
    REQUIRE(session.addSource(*sound.outlets()[0]));
    bool finished = false;
    QObject::connect(&session, &Recording::RecordSession::finished, [&] { finished = true; });
    const double earliest = position();
    REQUIRE(session.start());
    spin(400);
    const double latest = position();
    session.stop();
    REQUIRE(spin_until([&] { return finished; }));
    f.engine.execution().request_stop();
    spin(200);
    REQUIRE(session.takes().size() == 1);
    REQUIRE(session.takes()[0].placed);
    const double at = -session.takes()[0].placed->startOffset().msec();
    CHECK(at >= earliest - 50.);
    CHECK(at <= latest);
  });
}

TEST_CASE("A take goes on past the default duration of an interval that still runs", "[recording][clips][audio][flexible]")
{
  const bool armed = GENERATE(false, true);
  const bool loops = GENERATE(false, true);
  inApp([=](Fixture& f) {
    CAPTURE(armed, loops);
    QTemporaryDir dir;
    const int rate = f.app.settings<Audio::Settings::Model>().getRate();
    const auto ramp = dir.filePath("ramp.wav");
    score::test::write_ramp_wav(ramp, rate, rate * 20);
    auto& sound = f.add<Media::Sound::ProcessModel>(ramp);
    score::SelectionDispatcher{f.ctx.selectionStack}.select(sound);
    // A second, then until its trigger
    f.box->duration.setMinDuration(TimeVal::zero());
    f.box->duration.setMaxInfinite(true);
    f.box->duration.setRigid(false);
    auto& scenar = score::test::base_scenario(f.doc);
    Scenario::endTimeSync(*f.box, scenar).setActive(true);
    auto& set = f.app.settings<Recording::Settings::Model>();
    if(loops)
    {
      set.setLengthBars(1.);
      set.setPasses(Recording::Settings::PassKinds{}.last);
    }
    if(armed)
      f.track->setArmed(true);

    f.play();
    std::vector<Recording::RecordSession::Take> takes;
    if(armed)
    {
      f.plug.recordSelection(f.ctx);
      REQUIRE(f.plug.session());
      QObject::connect(f.plug.session(), &Recording::RecordSession::finished, [&] {
        takes = f.plug.session()->takes();
      });
      spin(3500);
      CHECK(f.plug.session());
      f.plug.stopSession();
      REQUIRE(spin_until([&] { return !f.plug.session(); }));
      f.engine.execution().request_stop();
      spin(200);
    }
    else
    {
      takes = f.record("processes", {}, [] { spin(3500); });
    }
    REQUIRE(takes.size() == 1);
    REQUIRE(f.track->clips.size() == 1);
    const auto& clip = *f.track->clips.begin();
    const auto all = takes[0].endDate - takes[0].startDate;
    CHECK(TimeVal{all}.msec() > 3000.);
    // The whole of it, past the end of the interval, which keeps its duration
    CHECK(clip.end().msec() > 2000.);
    CHECK(f.box->duration.defaultDuration() == TimeVal::fromMsecs(1500));
    if(loops)
      return;
    CHECK((clip.end() - clip.start()).impl == all);
    CHECK(clip.content().duration.defaultDuration().impl == all);

    // Heard there when it plays again
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        new Process::SetProcessMuted{sound, true});
    f.track->setArmed(false);
    const auto out = Process::RecordArm::mainOutput(*f.track);
    REQUIRE(out);
    f.play();
    const auto session = f.plug.startSession(f.ctx, {out}, {});
    REQUIRE(session);
    QString file;
    QObject::connect(session, &Recording::RecordSession::finished, session, [&, session] {
      REQUIRE(session->takes().size() == 1);
      file = session->takes()[0].file;
    });
    spin(2500);
    f.plug.stopSession();
    REQUIRE(spin_until([&] { return !f.plug.session(); }));
    f.engine.execution().request_stop();
    spin(100);
    Process::RecordArm::instance().setArmed(*f.track, false);
    Process::RecordArm::instance().setArmed(sound, false);
    int channels{};
    const auto heard = score::test::read_wav(file, channels);
    const auto at = std::size_t(rate * 1.8) * channels;
    REQUIRE(heard.size() > at);
    CHECK(heard[at] > heard[0]);
  }, 1500.);
}

TEST_CASE("What records in a track is shown in it, on the row and at the date of its clip", "[recording][clips][live][gui]")
{
  const bool covers = GENERATE(false, true);
  score::test::run_in_gui_app([=](const score::GUIApplicationContext& app) {
    CAPTURE(covers);
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Fixture f{app, *doc, 1500.};
    QTemporaryDir dir;
    const auto ramp = dir.filePath("ramp.wav");
    score::test::write_ramp_wav(ramp, 48000, 48000 * 20);
    auto& sound = f.add<Media::Sound::ProcessModel>(ramp);
    f.box->duration.setMinDuration(TimeVal::zero());
    f.box->duration.setMaxInfinite(true);
    f.box->duration.setRigid(false);
    Scenario::endTimeSync(*f.box, score::test::base_scenario(f.doc)).setActive(true);
    if(covers)
    {
      Clips::EditBuilder edit{f.ctx};
      edit.create(*f.track, TimeVal::zero(), TimeVal::fromMsecs(6000));
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Clips::Command::AddClips{edit.finish()});
    }
    f.track->setArmed(true);
    auto pres = score::IDocument::get<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(pres);
    pres->setZoomRatio(TimeVal::fromMsecs(10).impl);
    spin(50);
    QPointer<Clips::Track::View> view;
    for(auto item : pres->view().scene().items())
      if(auto v = dynamic_cast<Clips::Track::View*>(item))
        view = v;
    REQUIRE(view);

    f.play();
    REQUIRE(f.plug.startSession(f.ctx, {sound.outlets()[0]}, {}));
    const auto span = [&]() -> Process::LiveTakeSpan* {
      for(auto item : pres->view().scene().items())
        if(auto v = dynamic_cast<Process::LiveTakeSpan*>(item);
           v && v->take()->host == f.track)
          return v;
      return nullptr;
    };
    const auto recorded = [&]() -> int64_t {
      if(const auto* v = span(); v && v->take()->recording)
        return v->take()->end - v->take()->start;
      return 0;
    };
    REQUIRE(spin_until([&] { return recorded() >= TimeVal::fromMsecs(300).impl; }));
    const auto initial = recorded();
    const auto drawn
        = [&] { return view->mapRectFromItem(span(), span()->drawnRect()); };
    const auto first = drawn();
    const double x = TimeVal{span()->take()->start}.toPixels(view->zoomRatio());
    CHECK(std::abs(first.left() - x) <= 1.5);
    CHECK(std::abs(first.top()) <= 1.);
    CHECK(std::abs(first.height() - (covers ? view->height() / 2. : view->height())) <= 1.);
    // Past the end of the interval too. Measure time on the take: a busy
    // engine need not keep up with the wall clock.
    REQUIRE(spin_until([&] {
      return recorded() >= initial + TimeVal::fromMsecs(1500).impl;
    }));
    const auto last = drawn();
    const double width = TimeVal{recorded()}.toPixels(view->zoomRatio());
    CHECK(std::abs(last.width() - width) <= 1.5);
    CHECK(last.left() == first.left());
    CHECK(last.width() > first.width() + 100.);
    CHECK(last.right() > view->width());
    CHECK(last.top() == first.top());

    // The clip is where it was shown
    QObject::connect(f.plug.session(), &Recording::RecordSession::finished, [&] {
      CHECK(!span());
      const Clips::TrackClip* made{};
      for(const auto& clip : f.track->clips)
        if(clip.start() > TimeVal::zero())
          made = &clip;
      REQUIRE(made);
      const auto rect = view->rect(*made);
      CHECK(std::abs(rect.left() - last.left()) <= 1.5);
      CHECK(std::abs(rect.top() - last.top()) <= 1.);
      CHECK(std::abs(rect.height() - last.height()) <= 1.);
    });
    f.plug.stopSession();
    REQUIRE(spin_until([&] { return !f.plug.session(); }));
    REQUIRE(f.track->clips.size() == (covers ? 2 : 1));
    // An overrun is represented by its box, even on an overlapping row.
    spin(200);
    REQUIRE(&pres->displayedInterval() == &score::test::base_interval(*doc));
    CHECK(!pres->isNodal());
    CHECK(f.box->duration.defaultDuration() == TimeVal::fromMsecs(1500));
    REQUIRE(view);
    CHECK(pres->view().visibleSceneRect().intersects(view->sceneBoundingRect()));
    Process::RecordArm::instance().setArmed(sound, false);
    f.engine.execution().request_stop();
    spin(100);
  });
}

TEST_CASE("The takes of an armed track have the names of their sources", "[recording][clips][audio]")
{
  inApp([](Fixture& f) {
    QTemporaryDir dir;
    const auto ramp = dir.filePath("ramp.wav");
    score::test::write_ramp_wav(ramp, 48000, 48000 * 20);
    auto& sound = f.add<Media::Sound::ProcessModel>(ramp);
    sound.metadata().setName("Kick");
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        new Clips::SetTrackArmed{*f.track, true});
    REQUIRE(f.track->armed());
    Process::RecordArm::instance().setArmed(sound, true);

    for(const std::size_t count : {1, 2})
    {
      f.play();
      REQUIRE(f.plug.startSession(
          f.ctx, f.plug.portsToRecord(f.ctx, nullptr, f.track), f.plug.defaultOptions()));
      REQUIRE(f.plug.session());
      bool finished = false;
      QObject::connect(
          f.plug.session(), &Recording::RecordSession::finished,
          [&] { finished = true; });
      spin(500);
      CHECK(ossia::any_of(Process::LiveTakes::instance().takes(), [&](const auto* take) {
        return take->host == f.track && take->recording;
      }));
      f.plug.stopSession();
      REQUIRE(spin_until([&] { return finished; }));
      f.engine.execution().request_stop();
      spin(200);
      REQUIRE(f.track->clips.size() == count);
    }
    Process::RecordArm::instance().setArmed(sound, false);

    QStringList names;
    for(const auto& clip : f.track->clips)
      names << clip.metadata().getName();
    names.sort();
    CHECK(names == QStringList{"Kick", "Kick.1"});
  });
}

TEST_CASE("Notes are recorded in a clip from the menu of its track", "[recording][clips][midi]")
{
  inApp([](Fixture& f) {
    auto& midi = f.add<Midi::ProcessModel>();
    while(!midi.notes.empty())
      midi.notes.remove(*midi.notes.begin());
    // From 2 s to 2.2 s of the box
    midi.notes.add(new Midi::Note{
        Id<Midi::Note>{1}, Midi::NoteData{0.1, 0.01, Midi::midi_size_t(64), 100}, &midi});
    score::SelectionDispatcher{f.ctx.selectionStack}.select(midi);
    const auto processes = f.box->processes.size();

    f.play();
    f.record("processes", {}, [] { spin(2500); });
    CHECK(f.box->processes.size() == processes);
    REQUIRE(f.track->clips.size() == 1);
    const auto& clip = *f.track->clips.begin();
    REQUIRE(score::test::played_by(clip.content()).size() == 1);
    auto roll = qobject_cast<Midi::ProcessModel*>(&*score::test::played_by(clip.content()).front());
    REQUIRE(roll);
    REQUIRE(roll->notes.size() == 1);
    const auto& note = *roll->notes.begin();
    CHECK(note.pitch() == 64);
    const double at = clip.start().msec() + note.start() * roll->duration().msec();
    CHECK(std::abs(at - 2000.) < 15.);
  });
}

TEST_CASE("Notes are recorded past the default duration of an interval that still runs", "[recording][clips][midi][flexible]")
{
  inApp([](Fixture& f) {
    auto& notes = f.add<Midi::ProcessModel>();
    for(int i = 0; i < 5; i++)
      CommandDispatcher<>{f.ctx.commandStack}.submit(new Midi::AddNote{
          notes, Midi::NoteData{i * 0.2, 0.1, Midi::midi_size_t(60 + i), 100}});
    CommandDispatcher<>{f.ctx.commandStack}.submit(new Process::SetLoop{notes, true});
    score::SelectionDispatcher{f.ctx.selectionStack}.select(notes);
    f.box->duration.setMinDuration(TimeVal::zero());
    f.box->duration.setMaxInfinite(true);
    f.box->duration.setRigid(false);
    Scenario::endTimeSync(*f.box, score::test::base_scenario(f.doc)).setActive(true);
    f.play();
    const auto takes = f.record("processes", {}, [] { spin(3500); });
    REQUIRE(takes.size() == 1);
    REQUIRE(f.track->clips.size() == 1);
    const auto& clip = *f.track->clips.begin();
    CHECK((clip.end() - clip.start()).msec() > 3000.);
    const auto played = score::test::played_by(clip.content());
    REQUIRE(played.size() == 1);
    const auto recorded = qobject_cast<const Midi::ProcessModel*>(played.front());
    REQUIRE(recorded);
    double last = 0.;
    for(const auto& note : recorded->notes)
      last = std::max(last, note.start() * recorded->duration().msec());
    CHECK(clip.start().msec() + last > 2500.);
  }, 1500.);
}

TEST_CASE("What is recorded from an inlet in a track goes back to it from the track", "[recording][clips][cables]")
{
  inApp([](Fixture& f) {
    QTemporaryDir dir;
    const auto ramp = dir.filePath("ramp.wav");
    score::test::write_ramp_wav(ramp, 48000, 48000 * 20);
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, f.ctx};
    auto gain = m.createProcessInNewSlot(
        *f.box,
        UuidKey<Process::ProcessModel>::fromString(
            QStringLiteral("6c158669-0f81-41c9-8cc6-45820dcda867")),
        QString{});
    m.commit();
    REQUIRE(gain);
    auto& inlet = *gain->inlets()[0];
    f.track->setArmed(true);
    f.play();
    REQUIRE(f.plug.startSession(f.ctx, {&inlet}, {}));
    spin(500);
    f.plug.stopSession();
    REQUIRE(spin_until([&] { return !f.plug.session(); }));
    REQUIRE(f.track->clips.size() == 1);
    REQUIRE(inlet.cables().size() == 1);
    const auto cable = inlet.cables().front().try_find(f.ctx);
    REQUIRE(cable);
    const auto source = cable->source().try_find(f.ctx);
    REQUIRE(source);
    CHECK(Process::parentProcess(source) == f.track);
    f.doc.commandStack().undo();
    CHECK(inlet.cables().empty());
    CHECK(f.track->clips.size() == 0);
    f.doc.commandStack().redo();
    CHECK(inlet.cables().size() == 1);
    Process::RecordArm::instance().setArmed(inlet, false);
    f.engine.execution().request_stop();
    spin(100);
  });
}

TEST_CASE("Addresses are recorded in a clip from the menu of its track", "[recording][clips][addresses]")
{
  inApp([](Fixture& f) {
    f.addAddresses();
    const auto processes = f.box->processes.size();
    const auto step = f.doc.commandStack().currentIndex();
    const bool messages = GENERATE(false, true);

    f.play();
    f.record("addresses", messages ? "rec-into-1" : "rec-into-0", [&] {
      spin(300);
      f.push("x", 0.25f);
      spin(200);
      f.push("s", std::string{"a"});
      f.push("x", 0.75f);
      spin(200);
    });
    CHECK(f.box->processes.size() == processes);
    REQUIRE(f.track->clips.size() == 1);
    CHECK(f.doc.commandStack().currentIndex() == step + 1);
    const auto& clip = *f.track->clips.begin();
    CHECK(clip.start() > TimeVal::fromMsecs(400));
    CHECK(clip.start() < TimeVal::fromMsecs(2500));

    Messages::ProcessModel* sent{};
    Automation::ProcessModel* curve{};
    for(auto* proc : score::test::played_by(clip.content()))
    {
      auto& p = *proc;
      // From the start of the clip
      CHECK(p.startOffset() == TimeVal::zero());
      if(auto m = qobject_cast<Messages::ProcessModel*>(&p))
        sent = m;
      else if(auto a = qobject_cast<Automation::ProcessModel*>(&p))
        curve = a;
    }
    REQUIRE(sent);
    CHECK(bool(curve) == !messages);
    if(curve)
      CHECK(std::abs(curve->max() - 0.75) < 1e-6);
    std::vector<ossia::value> values;
    for(const auto& m : sent->messages())
      values.push_back(m.value);
    CHECK(ossia::contains(values, ossia::value{std::string{"a"}}));
    CHECK(ossia::contains(values, ossia::value{0.75f}) == messages);

    f.doc.commandStack().undo();
    CHECK(f.track->clips.size() == 0);
  });
}

TEST_CASE("Playback starts at the date of the point in a clip which starts later in its content", "[recording][clips]")
{
  inApp([](Fixture& f) {
    const auto ms = [](double t) { return TimeVal::fromMsecs(t); };
    Clips::EditBuilder edit{f.ctx};
    const auto id = edit.create(*f.track, ms(2000), ms(10000));
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        new Clips::Command::AddClips{edit.finish()});
    auto& clip = f.track->clips.at(id);
    {
      Clips::EditBuilder cut{f.ctx};
      auto placed = clip.placement();
      placed.settings.contentStart = ms(500);
      cut.place(clip, placed);
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Clips::Command::MoveClips{cut.finish()});
    }
    REQUIRE(clip.start() == ms(2000));
    REQUIRE(clip.placement().settings.contentStart == ms(500));

    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, f.ctx};
    auto scenario = qobject_cast<Scenario::ProcessModel*>(m.createProcessInNewSlot(
        clip.content(), Metadata<ConcreteKey_k, Scenario::ProcessModel>::get(), {}));
    REQUIRE(scenario);
    auto& from = m.createState(*scenario, scenario->startEvent().id(), 0.1);
    auto& inner = m.createIntervalAfter(*scenario, from.id(), {ms(700), 0.1});
    m.commit();
    const auto& state = scenario->state(inner.endState());

    Recording::RecordOptions options;
    options.playFromHere = true;
    const int into = GENERATE(0, 1, 2);
    if(into == 1)
      options.takesAfter = &state;
    else if(into == 2)
    {
      options.takesIn = scenario;
      options.takesDate = ms(700);
    }

    QTemporaryDir dir;
    Recording::RecordSession session{f.ctx, options};
    if(into == 0)
    {
      f.addAddresses();
      REQUIRE(session.addAddress(State::Address{device, {"x"}}));
      session.placeInNewBox(*scenario, {ms(700), 0.2}, {}, {}, true);
    }
    else
    {
      const int rate = f.app.settings<Audio::Settings::Model>().getRate();
      const auto ramp = dir.filePath("ramp.wav");
      score::test::write_ramp_wav(ramp, rate, rate * 20);
      auto& sound = f.add<Media::Sound::ProcessModel>(ramp);
      REQUIRE(session.addSource(*sound.outlets()[0]));
    }

    std::optional<TimeVal> played;
    QObject::connect(
        &f.engine.execution(), &Execution::ExecutionController::aboutToPlay, &session,
        [&](const Scenario::IntervalModel&, TimeVal date) { played = date; });
    bool finished = false;
    QObject::connect(
        &session, &Recording::RecordSession::finished, [&] { finished = true; });
    REQUIRE(session.start());
    REQUIRE(spin_until([&] { return played.has_value(); }));
    CHECK(*played == f.box->date() + ms(2000) - ms(500) + ms(700));

    spin(300);
    f.engine.execution().request_stop();
    REQUIRE(spin_until([&] { return finished; }));
  });
}

TEST_CASE("A take goes where the track plays it back, whatever its offset and loop", "[recording][clips]")
{
  inApp([](Fixture& f) {
    const auto ms = [](double t) { return TimeVal::fromMsecs(t); };
    struct Case
    {
      double offset, loop, start;
      double at, contentStart, length;
    };
    const auto c = GENERATE(
        Case{0, 0, 2000, 2000, 0, 3000}, Case{1000, 0, 2000, 3000, 0, 3000},
        Case{1000, 4000, 4500, 1500, 0, 3000}, Case{-3000, 0, 2000, 0, 1000, 2000});
    CAPTURE(c.offset, c.loop, c.start);
    f.track->setStartOffset(ms(c.offset));
    if(c.loop > 0)
    {
      f.track->setLoopDuration(ms(c.loop));
      f.track->setLoops(true);
    }

    const auto host = f.app.interfaces<Scenario::TakeHostList>().of(*f.track);
    REQUIRE(host);
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, f.ctx};
    REQUIRE(host->makeInterval(m, *f.track, {ms(c.start), ms(3000), ms(3000), {}}));
    m.commit();
    REQUIRE(f.track->clips.size() == 1);
    const auto placed = f.track->clips.begin()->placement();
    CHECK(placed.start == ms(c.at));
    CHECK(placed.settings.contentStart == ms(c.contentStart));
    CHECK(placed.settings.length == ms(c.length));
    CHECK(placed.settings.end != Clips::EndMode::Loop);
  });
}

TEST_CASE("What a track cannot play where it was recorded goes beside it", "[recording][clips][audio]")
{
  inApp([](Fixture& f) {
    const auto ms = [](double t) { return TimeVal::fromMsecs(t); };
    enum Case
    {
      Shifted,
      Before,
      OverLoop
    };
    const auto c = GENERATE(Shifted, Before, OverLoop);
    CAPTURE(int(c));
    f.track->setStartOffset(ms(c == Shifted ? 1000. : c == Before ? -15000. : 0.));
    if(c == OverLoop)
    {
      f.track->setLoopDuration(ms(300));
      f.track->setLoops(true);
    }
    QTemporaryDir dir;
    const int rate = f.app.settings<Audio::Settings::Model>().getRate();
    const auto ramp = dir.filePath("ramp.wav");
    score::test::write_ramp_wav(ramp, rate, rate * 20);
    auto& sound = f.add<Media::Sound::ProcessModel>(ramp);
    score::SelectionDispatcher{f.ctx.selectionStack}.select(sound);
    const auto processes = f.box->processes.size();

    f.play();
    const auto takes = f.record("processes", {}, [] { spin(600); });
    REQUIRE(takes.size() == 1);
    REQUIRE(takes[0].placed);
    auto& take = safe_cast<Media::Sound::ProcessModel&>(*takes[0].placed);
    int channels{};
    const auto rec = score::test::read_wav(take.file()->absoluteFileName(), channels);
    REQUIRE(!rec.empty());
    // When the first sample was played, in the interval
    const double played = (std::llround(rec[0] * 1e6) - 1) * 1000. / rate;
    if(c == Shifted)
    {
      CHECK(f.box->processes.size() == processes);
      REQUIRE(f.track->clips.size() == 1);
      const auto& clip = *f.track->clips.begin();
      CHECK(std::abs(clip.start().msec() - played - 1000.) < 0.1);
      CHECK(std::abs(take.startOffset().msec()) < 0.1);
    }
    else
    {
      CHECK(f.track->clips.size() == 0);
      CHECK(f.box->processes.size() == processes + 1);
      CHECK(take.parent() == f.box);
      CHECK(std::abs(take.startOffset().msec() + played) < 0.1);
    }
  });
}

TEST_CASE("An armed track is in the recording panel", "[recording][clips][gui][undo]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    Fixture f{app, *doc};
    Recording::RecordingPanelWidget panel{app};
    panel.setDocument(&f.ctx);
    const auto& rows = panel.rows();
    const auto settled = [&]() -> std::size_t {
      spin(20);
      return rows.size();
    };
    CHECK(settled() == 0);

    CommandDispatcher<> disp{f.ctx.commandStack};
    disp.submit(new Clips::SetTrackArmed{*f.track, true});
    REQUIRE(settled() == 1);
    CHECK(rows[0]->process == f.track);
    CHECK(!rows[0]->port);
    CHECK(rows[0]->where->text().contains(f.box->metadata().getName()));

    auto& stack = doc->commandStack();
    stack.undo();
    CHECK(settled() == 0);
    stack.redo();
    REQUIRE(settled() == 1);

    // From there too, as an edit of the document
    rows[0]->arm->click();
    CHECK(!f.track->armed());
    CHECK(settled() == 0);
    stack.undo();
    CHECK(f.track->armed());
    REQUIRE(settled() == 1);

    // Beside what is recorded
    disp.submit(new Scenario::Command::AddOnlyProcessToInterval{
        *f.box, Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {}, QPointF{}});
    Midi::ProcessModel* roll{};
    for(auto& p : f.box->processes)
      if(auto midi = qobject_cast<Midi::ProcessModel*>(&p))
        roll = midi;
    REQUIRE(roll);
    auto& arm = Process::RecordArm::instance();
    arm.setArmed(*roll, true);
    REQUIRE(settled() == 2);
    CHECK(rows[0]->process == f.track);
    CHECK(rows[1]->process == roll);
    arm.setArmed(*roll, false);
    CHECK(settled() == 1);

    // Gone with its track, and back with it
    const auto id = f.track->id();
    disp.submit(new Scenario::Command::RemoveProcessFromInterval{*f.box, id});
    CHECK(settled() == 0);
    stack.undo();
    REQUIRE(settled() == 1);
    CHECK(rows[0]->process == &f.box->processes.at(id));

    // That of another document
    auto* other = score::test::new_document(app);
    panel.setDocument(&other->context());
    CHECK(settled() == 0);
    panel.setDocument(&f.ctx);
    CHECK(settled() == 1);
  });
}

namespace
{
//! Whether the view shows this of the interval displayed
bool isInSight(
    const Scenario::ScenarioDocumentPresenter& pres, const TimeVal& start,
    const TimeVal& end)
{
  const auto shown = pres.view().visibleSceneRect();
  return start.toPixels(pres.zoomRatio()) >= shown.left() - 1.
         && end.toPixels(pres.zoomRatio()) <= shown.right() + 1.;
}

struct Shown
{
  Fixture f;
  QTemporaryDir dir;
  Media::Sound::ProcessModel* sound{};
  Scenario::ScenarioDocumentPresenter& pres;

  Shown(const score::GUIApplicationContext& app, score::Document& doc, int depth = 1)
      : f{app, doc, 20000., depth}
      , pres{*score::IDocument::get<Scenario::ScenarioDocumentPresenter>(doc)}
  {
    const auto ramp = dir.filePath("ramp.wav");
    score::test::write_ramp_wav(ramp, 48000, 48000 * 20);
    sound = &f.add<Media::Sound::ProcessModel>(ramp);
    spin(100);
  }
  ~Shown()
  {
    auto& arm = Process::RecordArm::instance();
    arm.setArmed(*sound, false);
    arm.setArmed(*f.track, false);
  }
  const Clips::TrackClip& record(int ms, ZoomRatio* beforeReveal = nullptr)
  {
    f.track->setArmed(true);
    f.play();
    REQUIRE(f.plug.startSession(f.ctx, {sound->outlets()[0]}, {}));
    spin(ms);
    if(beforeReveal)
    {
      QObject::connect(f.plug.session(), &Recording::RecordSession::finished, [&] {
        REQUIRE(f.track->clips.size() == 1);
        const auto& clip = *f.track->clips.begin();
        // Pan away just before the queued reveal. The take occupies 95.2% of
        // the viewport: fitting it with margins must not zoom in slightly.
        auto& map = pres.view().minimap();
        const double scale
            = map.width() / pres.displayedInterval().duration.guiDuration().msec();
        const double left = 10000. * scale;
        map.restoreHandles(left, left + (clip.end() - clip.start()).msec() * scale / 0.952);
        *beforeReveal = pres.zoomRatio();
        const auto start = f.box->date() + clip.start();
        const auto end = f.box->date() + clip.end();
        REQUIRE(!isInSight(pres, start, end));
        REQUIRE(
            end.toPixels(*beforeReveal) - start.toPixels(*beforeReveal)
            > 0.95 * pres.view().viewportRect().width());
      });
    }
    f.plug.stopSession();
    REQUIRE(spin_until([&] { return !f.plug.session(); }));
    f.engine.execution().request_stop();
    spin(300);
    REQUIRE(f.track->clips.size() == 1);
    return *f.track->clips.begin();
  }
};
}

TEST_CASE("The view goes to what was recorded, if it is not all in sight", "[recording][clips][view][gui]")
{
  enum Before
  {
    InSight,
    Nodes,
    Further,
    TooClose,
    NearFit
  };
  const auto before = GENERATE(InSight, Nodes, Further, TooClose, NearFit);
  score::test::run_in_gui_app([=](const score::GUIApplicationContext& app) {
    CAPTURE(int(before));
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Shown s{app, *doc};
    auto& pres = s.pres;
    auto& root = score::test::base_interval(*doc);
    REQUIRE(&pres.displayedInterval() == &root);
    const auto ms = before == TooClose ? 100 : 6000;
    pres.reveal({{&root, nullptr, TimeVal::zero(), root.duration.defaultDuration()}});
    auto& map = pres.view().minimap();
    const double whole = root.duration.guiDuration().msec();
    const double from = before == Further ? 12000. : 0.;
    map.restoreHandles(
        from / whole * map.width(), (from + ms) / whole * map.width());
    spin(100);
    if(before == Nodes)
      pres.setNodalMode(true);
    spin(100);
    auto zoom = pres.zoomRatio();
    const auto rect = pres.view().visibleSceneRect();

    const auto step = doc->commandStack().currentIndex();
    const auto& clip = s.record(700, before == NearFit ? &zoom : nullptr);
    CHECK(pres.zoomRatio() >= zoom * (1. - 1e-6));
    CHECK(doc->commandStack().currentIndex() == step + 1);
    CHECK(&pres.displayedInterval() == &root);
    CHECK(!pres.isNodal());
    const auto date = s.f.box->date();
    CHECK(isInSight(pres, date + clip.start(), date + clip.end()));
    if(before == InSight)
    {
      const auto now = pres.view().visibleSceneRect();
      INFO(rect.x() << " " << rect.y() << " " << rect.width() << " " << rect.height() << " -> "
           << now.x() << " " << now.y() << " " << now.width() << " " << now.height());
      CHECK(now == rect);
    }
    if(before == InSight || before == Further)
      CHECK(std::abs(pres.zoomRatio() / zoom - 1.) < 1e-3);
    if(before == TooClose)
    {
      CHECK(pres.zoomRatio() > zoom);
      // And no further than it takes
      CHECK(
          (clip.end() - clip.start()).toPixels(pres.zoomRatio())
          > 0.85 * pres.view().visibleSceneRect().width());
    }

    // An undo leaves the view alone
    const auto after = pres.view().visibleSceneRect();
    const auto at = pres.zoomRatio();
    doc->commandStack().undo();
    spin(100);
    CHECK(s.f.track->clips.size() == 0);
    CHECK(&pres.displayedInterval() == &root);
    CHECK(pres.zoomRatio() == at);
    CHECK(pres.view().visibleSceneRect() == after);
  });
}

TEST_CASE("A recorded child clip comes into view on its own row", "[recording][clips][view][gui]")
{
  const int depth = GENERATE(1, 2, 3);
  score::test::run_in_gui_app([=](const score::GUIApplicationContext& app) {
    CAPTURE(depth);
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Shown s{app, *doc, depth};
    auto& root = score::test::base_interval(*doc);
    auto& pres = s.pres;
    auto& map = pres.view().minimap();
    root.setSlotHeight({0, Scenario::Slot::FullView}, 6000.);
    spin(100);
    const double scale = map.width() / root.duration.guiDuration().msec();
    map.restoreHandles(10000. * scale, 12000. * scale);
    pres.view().view().verticalScrollBar()->setValue(0);
    spin(100);
    const auto zoom = pres.zoomRatio();
    const auto before = pres.view().visibleSceneRect();
    const auto step = doc->commandStack().currentIndex();
    if(depth == 2)
      pres.setNodalMode(true);
    const auto& clip = s.record(700);
    REQUIRE(&pres.displayedInterval() == &root);
    CHECK(!pres.isNodal());
    CHECK(pres.zoomRatio() >= zoom * (1. - 1e-6));
    const auto shown = pres.view().visibleSceneRect();
    Clips::Track::View* track{};
    for(auto* item : pres.view().scene().items())
      if(auto* v = dynamic_cast<Clips::Track::View*>(item); v && &v->track() == s.f.track)
        track = v;
    REQUIRE(track);
    REQUIRE(track->isVisible());
    const auto rect = track->mapRectToScene(track->rect(clip));
    REQUIRE(!rect.isEmpty());
    CHECK(rect.right() < before.left());
    CHECK(rect.top() > before.bottom());
    CHECK(shown.adjusted(-1., -1., 1., 1.).contains(rect));

    // Both handles must already mark the new viewport without a second zoom.
    const double pixels = root.duration.guiDuration().toPixelsRaw(pres.zoomRatio());
    CHECK(std::abs(map.leftHandle() - shown.left() * map.width() / pixels) < 1.);
    CHECK(std::abs(map.rightHandle() - shown.right() * map.width() / pixels) < 1.);
    const auto bounds = map.sceneBoundingRect();
    QImage image{bounds.size().toSize(), QImage::Format_RGB32};
    image.fill(Qt::transparent);
    QPainter painter{&image};
    map.scene()->render(&painter, QRectF{}, bounds);
    painter.end();
    const auto ink = Process::Style::instance().MinimapPen().color().rgb();
    for(const double handle : {map.leftHandle(), map.rightHandle() - 1.})
    {
      const int x = int(handle);
      REQUIRE(x >= 0);
      REQUIRE(x < image.width());
      // The miniature scenario draws the interval across the upper corners.
      CHECK(image.pixel(x, image.height() - 3) == ink);
    }
    CHECK(doc->commandStack().currentIndex() == step + 1);
    doc->commandStack().undo();
    spin(100);
    CHECK(s.f.track->clips.empty());
    CHECK(pres.view().visibleSceneRect() == shown);
    if(depth == 1)
    {
      // Playback can still follow the playhead past the revealed range.
      pres.setAutoScroll(true);
      s.f.play();
      CHECK(spin_until([&] {
        return pres.view().visibleSceneRect().left() > shown.left() + 50.;
      }));
      s.f.engine.execution().request_stop();
      spin(100);
      CHECK(doc->commandStack().currentIndex() == step);
    }
  });
}

TEST_CASE("What was recorded in a folded box is shown by the box", "[recording][clips][view][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Shown s{app, *doc};
    s.f.box->setSmallViewVisible(false);
    spin(50);
    const double zoom = s.pres.zoomRatio();
    const auto& clip = s.record(700);
    CHECK(&s.pres.displayedInterval() == &score::test::base_interval(*doc));
    CHECK(!s.pres.isNodal());
    CHECK(!s.f.box->smallViewVisible());
    const auto start = s.f.box->date();
    CHECK(isInSight(s.pres, start + clip.start(), start + clip.end()));
    CHECK(isInSight(s.pres, start, start + s.f.box->duration.defaultDuration()));
    CHECK(s.pres.zoomRatio() >= zoom * (1. - 1e-6));
  });
}

TEST_CASE("The view never zooms in, nor goes in a box, to what is recorded", "[recording][view][gui]")
{
  // How deep the box with the place is
  const int depth = GENERATE(1, 2, 3);
  const bool nodes = GENERATE(false, true);
  const double seconds = GENERATE(2., 50., 200.);
  score::test::run_in_gui_app([=](const score::GUIApplicationContext& app) {
    CAPTURE(depth, nodes, seconds);
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& ctx = doc->context();
    auto& root = score::test::base_interval(*doc);
    const Scenario::ProcessModel* scenar = &score::test::base_scenario(*doc);
    std::vector<Scenario::IntervalModel*> boxes;
    boxes.reserve(depth);
    const Process::ProcessModel* last{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, ctx};
      for(int i = 0; i < depth; i++)
      {
        auto& box = m.createBox(
            *scenar, TimeVal::fromMsecs(40000. / (i + 1)),
            TimeVal::fromMsecs(40000. / (i + 1) + 40000. / (i + 1)), 0.05);
        // Under others, out of sight
        for(int k = 0; i == 0 && k < 4; k++)
          m.createProcessInNewSlot(
              box, Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), {});
        last = m.createProcessInNewSlot(
            box,
            i + 1 < depth ? Metadata<ConcreteKey_k, Scenario::ProcessModel>::get()
                          : Metadata<ConcreteKey_k, Automation::ProcessModel>::get(),
            {});
        REQUIRE(last);
        scenar = qobject_cast<const Scenario::ProcessModel*>(last);
        boxes.push_back(&box);
      }
      m.commit();
    }
    spin(100);
    auto& pres = *score::IDocument::get<Scenario::ScenarioDocumentPresenter>(*doc);
    // From the start, with that many in the view
    root.duration.setGuiDuration(TimeVal::fromMsecs(200000));
    auto& map = pres.view().minimap();
    const double whole = root.duration.guiDuration().sec();
    map.restoreHandles(0., std::min(1., seconds / whole) * map.width());
    pres.view().view().verticalScrollBar()->setValue(0);
    spin(50);
    const double zoom = pres.zoomRatio();
    if(nodes)
    {
      pres.setNodalMode(true);
      spin(100);
    }

    const auto start = TimeVal::fromMsecs(1000), end = TimeVal::fromMsecs(2000);
    pres.reveal({{boxes.back(), last, start, end}});
    spin(300);
    CHECK(&pres.displayedInterval() == &root);
    CHECK(!pres.isNodal());
    // The ratio is a duration per pixel
    CHECK(pres.zoomRatio() >= zoom * (1. - 1e-6));
    TimeVal date;
    for(auto box : boxes)
      date += box->date();
    CHECK(isInSight(pres, date + start, date + end));
    // The process too, in height
    const auto shown = pres.view().visibleSceneRect();
    bool found = false;
    for(auto item : pres.view().scene().items())
      if(auto v = dynamic_cast<Scenario::TemporalIntervalView*>(item))
        if(auto p = &v->presenter().model(); p == boxes.back())
        {
          const auto& rack = v->presenter().getSlots();
          REQUIRE(!rack.empty());
          const auto* layer = rack.back().getLayerSlot();
          REQUIRE(layer);
          REQUIRE(!layer->layers.empty());
          const auto* child = layer->layers.back().mainView();
          REQUIRE(child);
          REQUIRE(child->isVisible());
          const double y = child->sceneBoundingRect().top();
          INFO(y << " in " << shown.top() << " " << shown.bottom());
          CHECK(y >= shown.top() - 40.);
          CHECK(y <= shown.bottom() - 40.);
          found = true;
        }
    CHECK(found);
  });
}

TEST_CASE("The view goes to the box or the curves recorded from addresses", "[recording][addresses][view][gui]")
{
  const bool intoBox = GENERATE(false, true);
  score::test::run_in_gui_app([=](const score::GUIApplicationContext& app) {
    CAPTURE(intoBox);
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    // In the box: past its end
    Fixture f{app, *doc, intoBox ? 1000. : 20000.};
    f.addAddresses();
    f.box->duration.setMinDuration(TimeVal::zero());
    f.box->duration.setMaxInfinite(true);
    f.box->duration.setRigid(false);
    auto& scenar = score::test::base_scenario(*doc);
    Scenario::endTimeSync(*f.box, scenar).setActive(true);
    auto& pres = *score::IDocument::get<Scenario::ScenarioDocumentPresenter>(*doc);
    auto& root = score::test::base_interval(*doc);
    if(!intoBox)
      pres.setNodalMode(true);
    spin(100);

    f.play();
    const auto addresses = f.plug.selectedAddresses(f.ctx);
    Recording::RecordOptions options;
    const auto session
        = intoBox ? f.plug.recordAddressesInto(
                        *f.box, addresses, Recording::AddressPlacement::Automations, {},
                        options)
                  : f.plug.recordAddresses(
                        scenar, {TimeVal::fromMsecs(1000), 0.6}, addresses,
                        Recording::AddressPlacement::Automations, options);
    REQUIRE(session);
    for(int i = 0; i < 15; i++)
    {
      f.push("x", float(i % 5) / 5.f);
      spin(100);
    }
    const QPointer ended{session};
    Scenario::IntervalModel* made{};
    int64_t start{}, end{};
    QObject::connect(session, &Recording::RecordSession::finished, [&] {
      made = ended->placedBox();
      REQUIRE(!ended->takes().empty());
      start = ended->takes()[0].startDate;
      end = ended->takes()[0].endDate;
    });
    f.plug.stopSession();
    REQUIRE(spin_until([&] { return !f.plug.session(); }));
    f.engine.execution().request_stop();
    spin(300);
    CHECK(!pres.isNodal());
    if(intoBox)
    {
      CHECK(f.box->duration.defaultDuration() == TimeVal::fromMsecs(1000));
      CHECK(TimeVal{end}.msec() > 1500.);
      CHECK(start < end);
      // The box, which ends before
      CHECK(&pres.displayedInterval() == &root);
      CHECK(isInSight(
          pres, f.box->date(), f.box->date() + f.box->duration.defaultDuration()));
    }
    else
    {
      REQUIRE(made);
      CHECK(&pres.displayedInterval() == &root);
      CHECK(isInSight(pres, made->date(), made->date() + made->duration.defaultDuration()));
    }
  });
}

TEST_CASE("What a launcher plays is not looked for from outside of it", "[recording][clips][view][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Shown s{app, *doc};
    auto& launcher = s.f.add<Clips::Launcher::Model>();
    Clips::EditBuilder edit{s.f.ctx};
    const auto lane = addLane(edit, launcher);
    const auto id = edit.create(
        launcher, lane, Id<Process::Scene>{1}, TimeVal::fromMsecs(1000));
    CommandDispatcher<>{s.f.ctx.commandStack}.submit(
        new Clips::Command::AddClips{edit.finish()});
    auto& content = launcher.clips.at(id).content();
    const auto shown = &s.pres.displayedInterval();
    s.pres.reveal({{&content, nullptr, TimeVal::zero(), TimeVal::fromMsecs(100)}});
    spin(100);
    CHECK(&s.pres.displayedInterval() == shown);
    // From inside, as anywhere else
    s.pres.setDisplayedInterval(&content);
    spin(100);
    s.pres.setNodalMode(true);
    s.pres.reveal({{&content, nullptr, TimeVal::zero(), TimeVal::fromMsecs(100)}});
    spin(100);
    CHECK(&s.pres.displayedInterval() == &content);
    CHECK(!s.pres.isNodal());
  });
}
