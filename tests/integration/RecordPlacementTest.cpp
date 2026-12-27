// Where a take goes when it is recorded from the menu of a scenario: where the
// menu was opened, whatever is selected. What was there does not change, and the
// take is shown while it records where its box will be.

#include "../unit/FakeDeviceProtocol.hpp"

#include <Device/Address/AddressSettings.hpp>
#include <Device/Protocol/DeviceInterface.hpp>

#include <Process/ApplicationPlugin.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/NodeItemGeometry.hpp>
#include <Process/LiveTake.hpp>
#include <Process/Process.hpp>

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/DocumentPlugin/NodeUpdateProxy.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>
#include <Explorer/Explorer/DeviceExplorerView.hpp>

#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/TimeSync/SetAutoTrigger.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Temporal/TemporalIntervalView.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Process/ScenarioPresenter.hpp>
#include <Scenario/Process/ScenarioView.hpp>

#include <Audio/Settings/Model.hpp>
#include <Automation/AutomationModel.hpp>
#include <Automation/Commands/ChangeAddress.hpp>
#include <Automation/Commands/SetAutomationMax.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Midi/Commands/AddNote.hpp>
#include <Midi/MidiProcess.hpp>
#include <Recording/ApplicationPlugin.hpp>
#include <Recording/Session/RecordMenus.hpp>
#include <Recording/Session/RecordSession.hpp>
#include <Recording/Settings/RecordingSettings.hpp>

#include <score/actions/ActionManager.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/network/base/device.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>

#include <QAction>
#include <QGraphicsScene>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QWidgetAction>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Recording.hpp>

#include <cmath>

#include <algorithm>
#include <optional>
#include <vector>

using score::test::spin;
using score::test::spin_until;

namespace
{
const QString device = QStringLiteral("rec");

template <typename T>
QByteArray saved(const T& object)
{
  JSONReader r;
  r.readFrom(object);
  return r.toByteArray();
}

struct Fixture
{
  const score::GUIApplicationContext& app;
  QTemporaryDir dir;
  score::Document& doc;
  const score::DocumentContext& ctx{doc.context()};
  Scenario::IntervalModel& root{score::test::base_interval(doc)};
  Scenario::ProcessModel& scenario{score::test::base_scenario(doc)};
  Explorer::DeviceExplorerView explorerView;
  Recording::ApplicationPlugin& rec{
      app.guiApplicationPlugin<Recording::ApplicationPlugin>()};
  Execution::ExecutionController& exec{
      app.guiApplicationPlugin<Engine::ApplicationPlugin>().execution()};

  //! From 3 s to 7 s, near the top, played by a trigger
  Scenario::IntervalModel* mine{};
  Process::ProcessModel* sound{};
  Midi::ProcessModel* notes{};
  QPointer<Scenario::ScenarioPresenter> shown;

  explicit Fixture(const score::GUIApplicationContext& a)
      : app{a}
      , doc{*score::test::new_document(a)}
  {
    namespace RS = Recording::Settings;
    auto& s = app.settings<RS::Model>();
    s.setStart(RS::Starts{}.now);
    s.setStartOn(RS::Grids{}.none);
    s.setPasses(RS::PassKinds{}.one);
    s.setLengthBars(0.);
    s.setCountIn(false);
    s.setPlayFromHere(false);
    s.setMuteSource(false);
    s.setMetronome(false);
    s.setCountInOnPlay(false);
    s.setPlacement(RS::Placements{}.wherePlayed);

    const int rate = app.settings<Audio::Settings::Model>().getRate();
    const QString ramp = dir.filePath("ramp.wav");
    score::test::write_ramp_wav(ramp, rate, rate * 20);
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, ctx};
    mine = &m.createBox(
        scenario, TimeVal::fromMsecs(3000), TimeVal::fromMsecs(7000), 0.1);
    m.setProperty<Scenario::TimeSyncModel::p_active>(
        Scenario::startTimeSync(*mine, scenario), true);
    sound = m.createProcessInNewSlot(
        root, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), ramp);
    notes = qobject_cast<Midi::ProcessModel*>(m.createProcessInNewSlot(
        root, Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {}));
    m.commit();
    REQUIRE(sound);
    REQUIRE(notes);
    const double length = root.duration.defaultDuration().msec();
    for(int i = 0; i < 100; i++)
      CommandDispatcher<>{ctx.commandStack}.submit(new Midi::AddNote{
          *notes, Midi::NoteData{i * 100. / length, 50. / length, 60, 100}});

    score::test::fake::registerFakeProtocol(app);
    auto& devices = ctx.plugin<Explorer::DeviceDocumentPlugin>();
    CommandDispatcher<>{ctx.commandStack}.submit(new Explorer::Command::LoadDevice{
        devices, Device::Node{score::test::fake::fakeSettings(device, {}), nullptr}});
    auto& explorer = Explorer::deviceExplorerFromContext(ctx);
    explorerView.setModel(&explorer);
    explorer.setView(&explorerView);
    for(auto& n : devices.rootNode())
      if(n.get<Device::DeviceSettings>().name == device)
      {
        Device::AddressSettings as;
        as.name = "x";
        as.value = 0.f;
        as.ioType = ossia::access_mode::BI;
        devices.updateProxy.addAddress(Device::NodePath{n}, as, 0);
        explorerView.selectionModel()->select(
            explorer.modelIndexFromNode(*n.begin(), 0),
            QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
      }
    REQUIRE(rec.selectedAddresses(ctx).size() == 1);
    spin(200);
    score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(doc)
        ->focusFrontProcess();
    shown = app.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>()
                .focusedPresenter();
  }
  ~Fixture()
  {
    for(auto port : Process::RecordArm::instance().armedIn(doc))
      Process::RecordArm::instance().setArmed(*port, false);
    exec.request_stop();
    spin(100);
    app.docManager.forceCloseDocument(app, doc);
  }

  QGraphicsScene& scene() const
  {
    return score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(doc)
        ->view()
        .scene();
  }
  Scenario::ScenarioPresenter& presenter() const
  {
    REQUIRE(shown);
    REQUIRE(&shown->model() == &scenario);
    return *shown;
  }
  QPointF at(double ms, double y) const
  {
    auto& pres = presenter();
    return pres.view().mapToScene(pres.fromScenarioPoint({TimeVal::fromMsecs(ms), y}));
  }

  void open(QMenu& menu, QPointF scenePoint) const
  {
    presenter().fillContextMenu(
        menu, {}, scenePoint,
        app.applicationPlugin<Process::ApplicationPlugin>().layerContextMenuRegistrar());
  }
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

  std::vector<std::pair<QString, QByteArray>> objects() const
  {
    std::vector<std::pair<QString, QByteArray>> res;
    const auto add = [&](const QString& kind, const auto& all) {
      for(const auto& o : all)
      {
        // It holds the others
        if(static_cast<const QObject*>(&o) != &scenario)
        {
          // Where it was looked at last: the view goes to what is recorded
          auto json = readJson(saved(o));
          for(const char* view : {"Zoom", "Center", "ViewModeSettled"})
            json.RemoveMember(view);
          res.emplace_back(kind + QString::number(o.id().val()), jsonToByteArray(json));
        }
      }
    };
    add("interval", scenario.intervals);
    add("state", scenario.states);
    add("event", scenario.events);
    add("sync", scenario.timeSyncs);
    add("process", root.processes);
    std::ranges::sort(res);
    return res;
  }

  double boxTop(const Scenario::IntervalModel& box) const
  {
    for(auto item : scene().items())
      if(item->type() == Scenario::TemporalIntervalView::Type)
        if(auto v = static_cast<Scenario::TemporalIntervalView*>(item);
           &v->presenter().model() == &box)
          return v->scenePos().y();
    FAIL("the box is not shown");
    return 0.;
  }
  std::optional<double> previewTop() const
  {
    for(auto item : scene().items())
      if(auto v = dynamic_cast<Process::LiveTakeSpan*>(item))
        return v->mapToScene(v->drawnRect().topLeft()).y();
    return {};
  }
};

enum Stop
{
  Button,
  Enter,
  FromTransport,
  Stops
};
}

TEST_CASE(
    "A take recorded at an empty place of a scenario goes there and moves nothing",
    "[recording][placement][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    enum Source
    {
      Automation,
      Messages,
      Sound,
      Notes,
      Sources
    };
    // The start of a new score is selected, or nothing
    for(const bool selected : {true, false})
      for(int source = 0; source < Sources; source++)
        for(const bool playing : {false, true})
          for(const bool onPlay : {false, true})
            for(int how = 0; how < Stops; how++)
            {
              if(playing && onPlay)
                continue;
              if(!selected && source >= Sound)
                continue;
              CAPTURE(selected, source, playing, onPlay, how);
              Fixture f{ctx};
              const bool address = source < Sound;
              // As a new score, and what is recorded
              if(!selected)
                score::SelectionDispatcher{f.ctx.selectionStack}.select(Selection{});
              else if(address)
                score::SelectionDispatcher{f.ctx.selectionStack}.select(
                    f.scenario.startEvent());
              else
                score::SelectionDispatcher{f.ctx.selectionStack}.select(
                    source == Sound ? *f.sound
                                    : static_cast<Process::ProcessModel&>(*f.notes));
              const auto isPlaying = [&] {
                return f.ctx.plugin<Execution::DocumentPlugin>().isPlaying();
              };
              const auto play = [&] {
                f.exec.request_play_global(true);
                REQUIRE(spin_until(isPlaying));
              };

              QTimer sends;
              float value = 0.f;
              auto dev
                  = f.ctx.plugin<Explorer::DeviceDocumentPlugin>().list().findDevice(
                      device);
              REQUIRE(dev);
              auto node = ossia::net::find_node(dev->getDevice()->get_root_node(), "/x");
              REQUIRE(node);
              QObject::connect(&sends, &QTimer::timeout, [&] {
                node->get_parameter()->push_value(value += 0.01f);
              });
              sends.start(20);

              if(playing)
              {
                play();
                spin(300);
              }
              const auto before = f.objects();
              std::vector<Id<Scenario::StateModel>> statesBefore;
              for(const auto& st : f.scenario.states)
                statesBefore.push_back(st.id());
              const auto step = f.doc.commandStack().currentIndex();
              const double y = 0.6, mineTop = f.boxTop(*f.mine);

              QMenu menu;
              f.open(menu, f.at(12000, y));
              const QString section = address ? "addresses" : "processes";
              if(address)
                Fixture::press(
                    menu, section, source == Messages ? "rec-into-1" : "rec-into-0");
              Fixture::press(menu, section, onPlay ? "rec-start-play" : "rec-start-now");
              const QPointer session = f.rec.session();
              REQUIRE(session);
              QPointer<Scenario::IntervalModel> box;
              QObject::connect(
                  session, &Recording::RecordSession::finished, session,
                  [&] { box = session->placedBox(); });
              if(onPlay)
              {
                spin(100);
                play();
              }
              REQUIRE(spin_until(isPlaying));
              spin(700);
              const auto preview = f.previewTop();
              switch(how)
              {
                case Button:
                  f.rec.stopSession();
                  break;
                case Enter:
                  ctx.actions.action<Actions::Stop>().action()->trigger();
                  break;
                case FromTransport:
                  f.exec.request_stop();
                  break;
              }
              REQUIRE(spin_until([&] { return !f.rec.session(); }, 5000));
              sends.stop();
              f.exec.request_stop();
              spin(200);

              REQUIRE(box);
              CHECK(box != f.mine);
              CHECK(std::abs(box->heightPercentage() - y) < 1e-3);
              if(address && !playing && !onPlay)
                CHECK(std::abs(box->date().msec() - 12000.) < 100.);
              REQUIRE(preview);
              CHECK(std::abs(*preview - f.boxTop(*box)) <= 1.);
              CHECK(f.boxTop(*f.mine) == mineTop);
              const auto after = f.objects();
              CHECK(after.size() > before.size());
              // Playing gets to it, from a new state of an event that is there
              const Scenario::StateModel* first
                  = &Scenario::startState(*box, f.scenario);
              if(const auto& lead = first->previousInterval())
                first
                    = &Scenario::startState(f.scenario.intervals.at(*lead), f.scenario);
              const auto& from = Scenario::parentEvent(*first, f.scenario);
              CHECK(
                  &from
                  == (box->date() > TimeVal::fromMsecs(7000)
                          ? &Scenario::endEvent(*f.mine, f.scenario)
                          : &f.scenario.startEvent()));
              CHECK(!ossia::contains(statesBefore, first->id()));
              for(const auto& object : before)
              {
                INFO(object.first.toStdString());
                const auto now = ossia::find_if(
                    after, [&](const auto& o) { return o.first == object.first; });
                REQUIRE(now != after.end());
                auto a = QJsonDocument::fromJson(object.second).object();
                auto b = QJsonDocument::fromJson(now->second).object();
                if(object.first == "event" + QString::number(from.id().val()))
                {
                  auto states = a["States"].toArray();
                  states.push_back(QJsonValue{first->id().val()});
                  a["States"] = states;
                  CHECK(a == b);
                }
                else
                {
                  CHECK(object.second == now->second);
                }
              }

              CHECK(f.doc.commandStack().currentIndex() == step + 1);
              f.doc.commandStack().undo();
              CHECK(f.objects() == before);
            }
  });
}

TEST_CASE(
    "The Record menu of a scenario is about what it was opened on, not about what is "
    "selected",
    "[recording][placement][menus][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto& start = Scenario::startState(*f.mine, f.scenario);
    auto& end = Scenario::endState(*f.mine, f.scenario);
    const auto target = [&](double ms, double y) {
      return Recording::targetAt(f.presenter(), f.at(ms, y));
    };
    score::SelectionDispatcher select{f.ctx.selectionStack};
    const IdentifiedObjectAbstract* selections[]
        = {&f.scenario.startEvent(), &start, &end, f.mine, f.sound};
    for(const auto* selected : selections)
    {
      CAPTURE(selected->objectName().toStdString());
      select.select(Selection{const_cast<IdentifiedObjectAbstract*>(selected)});
      spin(20);
      const auto empty = target(12000, 0.6);
      CHECK(!empty.box);
      CHECK(!empty.after);
      CHECK(empty.scenario == &f.scenario);
      CHECK(std::abs(empty.point.y - 0.6) < 1e-3);
      CHECK(std::abs(empty.point.date.msec() - 12000.) < 50.);
      const auto onBox = target(5000, 0.1);
      CHECK(onBox.box == f.mine);
      CHECK(!onBox.after);
      const auto onState = target(7000, 0.1);
      CHECK(!onState.box);
      CHECK(onState.after == &end);
      CHECK(target(3000, 0.1).after == &start);
    }
  });
}

TEST_CASE(
    "A take recorded after a state is shown where its box will be",
    "[recording][placement][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    for(const bool address : {false, true})
      for(const bool followed : {false, true})
      {
        CAPTURE(address, followed);
        Fixture f{ctx};
        auto& state = followed ? Scenario::startState(*f.mine, f.scenario)
                               : Scenario::endState(*f.mine, f.scenario);
        QTimer sends;
        float value = 0.f;
        auto dev
            = f.ctx.plugin<Explorer::DeviceDocumentPlugin>().list().findDevice(device);
        REQUIRE(dev);
        auto node = ossia::net::find_node(dev->getDevice()->get_root_node(), "/x");
        REQUIRE(node);
        QObject::connect(&sends, &QTimer::timeout, [&] {
          node->get_parameter()->push_value(value += 0.01f);
        });
        sends.start(20);
        score::SelectionDispatcher{f.ctx.selectionStack}.select(*f.sound);
        const double mineTop = f.boxTop(*f.mine);
        const auto before = f.objects();
        f.exec.request_play_from_here(TimeVal::fromMsecs(7500));
        spin(500);
        QMenu menu;
        f.open(menu, f.at(followed ? 3000 : 7000, 0.1));
        Fixture::press(menu, address ? "addresses" : "processes", "rec-start-now");
        const QPointer session = f.rec.session();
        REQUIRE(session);
        QPointer<Scenario::IntervalModel> box;
        QObject::connect(session, &Recording::RecordSession::finished, session, [&] {
          box = session->placedBox();
        });
        spin(700);
        const auto preview = f.previewTop();
        f.rec.stopSession();
        REQUIRE(spin_until([&] { return !f.rec.session(); }, 5000));
        f.exec.request_stop();
        spin(200);
        REQUIRE(box);
        CHECK(Scenario::startState(*box, f.scenario).eventId() == state.eventId());
        CHECK((&Scenario::startState(*box, f.scenario) == &state) == !followed);
        REQUIRE(preview);
        CHECK(std::abs(*preview - f.boxTop(*box)) <= 1.);
        CHECK(f.boxTop(*f.mine) == mineTop);
        f.doc.commandStack().undo();
        CHECK(f.objects() == before);
      }
  });
}

TEST_CASE(
    "Undoing a take gives back the values around it",
    "[recording][placement][undo][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    enum Way
    {
      AfterState,
      IntoBox,
      Looped,
      IntoAutomation,
      Ways
    };
    for(int way = 0; way < Ways; way++)
    {
      CAPTURE(way);
      Fixture f{ctx};
      // Before, where it goes and after: automations of the address, whose values
      // and ranges are not those of the take
      const State::AddressAccessor x{State::Address{device, {"x"}}};
      std::vector<Scenario::IntervalModel*> boxes{f.mine};
      std::vector<Automation::ProcessModel*> automations;
      Automation::ProcessModel* source{};
      {
        Scenario::Command::Macro m{
            new Scenario::Command::AddProcessInNewBoxMacro, f.ctx};
        // Played from the start of the scenario, without a trigger
        if(way != AfterState)
        {
          const auto& start
              = m.createState(f.scenario, f.scenario.startEvent().id(), 0.4);
          boxes = {&m.createIntervalAfter(
              f.scenario, start.id(), {TimeVal::fromMsecs(7000), 0.4})};
          for(int i = 1; i < 3; i++)
            boxes.push_back(&m.createIntervalAfter(
                f.scenario, boxes.back()->endState(),
                {TimeVal::fromMsecs(7000 + 10000 * i), 0.4}));
        }
        const auto add
            = [&](const Scenario::IntervalModel& box, double min, double max) {
          auto a = qobject_cast<Automation::ProcessModel*>(m.createProcessInNewSlot(
              box, Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), {}));
          REQUIRE(a);
          m.submit(new Automation::SetMin{*a, min});
          m.submit(new Automation::SetMax{*a, max});
          return a;
        };
        for(const auto* box : boxes)
        {
          automations.push_back(add(*box, 0.25, 0.75));
          m.submit(new Automation::ChangeAddress{
              *automations.back(), Device::FullAddressAccessorSettings{x, 0.25, 0.75}});
          // What they play would be the first value of the take
          m.submit(new Process::SetProcessMuted{*automations.back(), true});
        }
        if(way == IntoAutomation)
          source = add(*boxes[1], 10., 20.);
        m.commit();
      }
      spin(50);
      const auto before = f.objects();
      const auto step = f.doc.commandStack().currentIndex();

      QTimer sends;
      float value = 100.f;
      auto dev
          = f.ctx.plugin<Explorer::DeviceDocumentPlugin>().list().findDevice(device);
      REQUIRE(dev);
      auto node = ossia::net::find_node(dev->getDevice()->get_root_node(), "/x");
      REQUIRE(node);
      QObject::connect(&sends, &QTimer::timeout, [&] {
        node->get_parameter()->push_value(value += 1.f);
      });
      if(way != IntoAutomation)
        sends.start(20);
      f.exec.request_play_from_here(TimeVal::fromMsecs(7500));
      spin(500);
      if(way != AfterState)
        REQUIRE(spin_until([&] { return boxes[1]->executing(); }, 5000));
      Recording::RecordOptions options;
      if(way == Looped)
      {
        options.passes = Recording::RecordOptions::Passes::SideBySide;
        options.passBars = 0.125;
      }
      Recording::RecordSession* session{};
      if(way == AfterState)
      {
        session = f.rec.recordAddresses(
            f.scenario, {}, {x.address}, Recording::AddressPlacement::Automations,
            options, &Scenario::endState(*f.mine, f.scenario));
      }
      else if(way == IntoAutomation)
      {
        options.target = Recording::RecordOptions::Target::Into;
        options.into = automations[1];
        options.replace = true;
        session = f.rec.startSession(f.ctx, {source->outlets()[0]}, options);
      }
      else
      {
        session = f.rec.recordAddressesInto(
            *boxes[1], {x.address}, Recording::AddressPlacement::Automations, {},
            options);
      }
      REQUIRE(session);
      spin(700);
      f.rec.stopSession();
      REQUIRE(spin_until([&] { return !f.rec.session(); }, 5000));
      sends.stop();
      f.exec.request_stop();
      spin(200);

      REQUIRE(f.doc.commandStack().currentIndex() == step + 1);
      const auto after = f.objects();
      CHECK(after != before);
      for(int i = 0; i < 2; i++)
      {
        f.doc.commandStack().undo();
        const auto undone = f.objects();
        REQUIRE(undone.size() == before.size());
        for(std::size_t k = 0; k < before.size(); k++)
        {
          INFO(before[k].first.toStdString());
          CHECK((undone[k] == before[k]));
        }
        f.doc.commandStack().redo();
        CHECK(f.objects() == after);
      }
    }
  });
}

TEST_CASE("Only a box that something leads to is played", "[recording][placement][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, f.ctx};
    const auto at = [](double ms) { return TimeVal::fromMsecs(ms); };
    const auto& alone = m.createBox(f.scenario, at(500), at(2500), 0.5);
    const auto& linked
        = Recording::createLinkedBox(m, f.scenario, at(500), at(2500), 0.7);
    m.commit();
    f.exec.request_play_global(true);
    CHECK(spin_until([&] { return linked.executing(); }, 5000));
    spin(500);
    CHECK(!alone.executing());
  });
}

TEST_CASE(
    "Takes placed one after the other do not overlap as nodes",
    "[recording][placement][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    // Drawn, the title is above the position of a node, and its frame around
    const auto rect = [](const Process::ProcessModel& p) {
      return QRectF{p.position(), Scenario::nodeFootprint(p)}.adjusted(
          -2., -Process::NodeItemGeometry::TitleHeight - 2., 2., 2.);
    };
    f.exec.request_play_global(true);
    spin(500);
    QTimer sends;
    float value = 0.f;
    auto dev = f.ctx.plugin<Explorer::DeviceDocumentPlugin>().list().findDevice(device);
    auto node = ossia::net::find_node(dev->getDevice()->get_root_node(), "/x");
    REQUIRE(node);
    QObject::connect(&sends, &QTimer::timeout, [&] {
      node->get_parameter()->push_value(value += 0.01f);
    });
    sends.start(20);
    for(int i = 0; i < 3; i++)
      for(const bool address : {true, false})
      {
        std::vector<const Process::ProcessModel*> before;
        for(const auto& p : f.root.processes)
          before.push_back(&p);
        auto session = address ? f.rec.recordAddressesInto(
                                     f.root, {State::Address{device, {"x"}}},
                                     Recording::AddressPlacement::Automations, {},
                                     Recording::RecordOptions{})
                               : f.rec.startSession(f.ctx, {f.notes->outlets()[0]}, {});
        REQUIRE(session);
        spin(400);
        f.rec.stopSession();
        REQUIRE(spin_until([&] { return !f.rec.session(); }, 5000));
        for(const auto& p : f.root.processes)
        {
          if(ossia::contains(before, &p))
            continue;
          for(const auto* other : before)
            CHECK(!rect(p).intersects(rect(*other)));
        }
      }
    CHECK(f.root.processes.size() == 9);
  });
}
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#define TRACK_UUID "2c0f8d7e-6d0b-4a3c-9a49-1b5c3e6f70d2"
#include "ZzRecordProbe.inc"
