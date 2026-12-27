// A pattern selector can add patterns past the end. Its automation should
// instead cover the patterns the musician has when drawing it.
#include <Process/Dataflow/Cable.hpp>
#include <Process/DocumentPlugin.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Curve/Commands/UpdateCurve.hpp>
#include <Curve/CurveModel.hpp>

#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioPresenter.hpp>

#include <Automation/AutomationModel.hpp>
#include <Automation/Commands/SetAutomationMax.hpp>
#include <Dataflow/PortItem.hpp>
#include <EffectSequencer/LaneSeam.hpp>
#include <Library/ProcessPicker.hpp>

#include <score/selection/SelectionDispatcher.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/DocumentPresenter.hpp>

#include <ossia/dataflow/graph_edge.hpp>
#include <ossia/dataflow/nodes/effect_lanes.hpp>
#include <ossia/network/domain/domain.hpp>

#include <QMenu>
#include <QMimeData>
#include <QScopedValueRollback>

#include <Patternist/Commands/PatternProperties.hpp>
#include <Patternist/PatternNode.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/EffectSequencer.hpp>
#include <score_test/Process.hpp>
#include <score_test/Stepper.hpp>

namespace
{
using Notes = Patternist::ProcessModel;
using Effects = EffectSequencer::Model;
using AutomationModel = Automation::ProcessModel;

template <typename T>
T& add(score::Document& doc)
{
  auto* p = score::test::add_process(
      doc,
      QString::fromUtf8(
          score::uuids::toByteArray(Metadata<ConcreteKey_k, T>::get().impl())),
      {});
  REQUIRE(p);
  return static_cast<T&>(*p);
}

template <typename T>
void resizePatterns(score::Document& doc, T& m, int count)
{
  auto patterns = m.patterns();
  patterns.resize(count, patterns.front());
  using Edit = std::conditional_t<
      std::is_same_v<T, Notes>, Patternist::UpdatePatterns,
      EffectSequencer::EditPatterns>;
  CommandDispatcher<>{doc.context().commandStack}.submit(
      new Edit{m, std::move(patterns)});
  REQUIRE(std::ssize(m.patterns()) == count);
}

const Process::Cable& connection(
    score::Document& doc, const AutomationModel& a, const Process::ControlInlet& ctrl)
{
  REQUIRE(a.outlet->cables().size() == 1);
  const auto& cable = a.outlet->cables().front().find(doc.context());
  CHECK(cable.type() == Process::CableType::ImmediateGlutton);
  CHECK(cable.enabled());
  CHECK(cable.source().try_find(doc.context()) == a.outlet.get());
  CHECK(cable.sink().try_find(doc.context()) == &ctrl);
  CHECK_FALSE(Scenario::followsScenes(ctrl));
  return cable;
}

enum class Route
{
  Menu,
  Interval,
  Scenario
};

AutomationModel& create(score::Document& doc, Process::ControlInlet& ctrl, Route route)
{
  auto& stack = doc.commandStack();
  auto& root = score::test::base_interval(doc);
  const auto count = root.processes.size();
  const auto cables = ctrl.cables().size();
  const int index = stack.currentIndex();
  Process::DataflowManager dfm;
  FocusDispatcher focus;
  Process::Context ctx{doc.context(), dfm, focus};
  Dataflow::AutomatablePortItem item{ctrl, ctx, nullptr};
  auto& scenario = score::test::base_scenario(doc);
  score::SelectionDispatcher{doc.context().selectionStack}.select(scenario.startEvent());
  const auto boxes = scenario.intervals.size();
  const bool box = route == Route::Scenario;
  if(route != Route::Menu)
  {
    QMimeData mime;
    mime.setData(score::mime::port(), {});
    {
      QScopedValueRollback<Dataflow::PortItem*> drag{
          Dataflow::PortItem::clickedPort, &item};
      const auto& app = doc.context().app;
      if(box)
      {
        QApplication::processEvents();
        static_cast<Scenario::ScenarioDocumentPresenter&>(
            *doc.presenter()->presenterDelegate())
            .focusFrontProcess();
        auto* pres = app.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>()
                         .focusedPresenter();
        REQUIRE(pres);
        REQUIRE(&pres->model() == &scenario);
        REQUIRE(
            app.interfaces<Scenario::DropHandlerList>().drop(*pres, {300., 60.}, mime));
      }
      else
      {
        REQUIRE(app.interfaces<Scenario::IntervalDropHandlerList>().drop(
            doc.context(), root, {200, 300}, mime));
      }
    }
    CHECK(stack.currentIndex() == index);
    Library::ProcessPicker* picker{};
    for(int i = 0; i < 100 && !picker; i++)
    {
      QApplication::processEvents();
      for(auto* w : QApplication::topLevelWidgets())
        if(auto* p = dynamic_cast<Library::ProcessPicker*>(w); p && p->isVisible())
          picker = p;
    }
    REQUIRE(picker);
    picker->setSearch(QStringLiteral("Automation"));
    REQUIRE(picker->processes().value(0) == QStringLiteral("Automation (float)"));
    REQUIRE(picker->accept());
  }
  else
  {
    QMenu menu;
    item.setupMenu(menu, doc.context());
    QAction* action{};
    for(auto* act : menu.actions())
      if(act->text() == QObject::tr("Create automation"))
      {
        REQUIRE_FALSE(action);
        action = act;
      }
    REQUIRE(action);
    REQUIRE(action->isEnabled());
    action->trigger();
    CHECK(stack.currentIndex() == index);
  }
  QApplication::processEvents();
  REQUIRE(stack.currentIndex() == index + 1);
  REQUIRE(root.processes.size() == count + !box);
  REQUIRE(scenario.intervals.size() == boxes + box);
  REQUIRE(ctrl.cables().size() == cables + 1);
  const auto& from
      = ctrl.cables().back().find(doc.context()).source().find(doc.context());
  auto* a = qobject_cast<AutomationModel*>(from.parent());
  REQUIRE(a);
  const auto id = a->id();
  auto* interval = qobject_cast<Scenario::IntervalModel*>(a->parent());
  REQUIRE(interval);
  const auto parent = interval->id();
  if(box)
  {
    CHECK(Scenario::startTimeSync(*interval, scenario).isStartPoint());
    CHECK(interval->processes.size() == 1);
  }
  else
    CHECK(interval == &root);
  const auto cable = connection(doc, *a, ctrl).id();
  stack.undo();
  CHECK(root.processes.size() == count);
  CHECK(scenario.intervals.size() == boxes);
  CHECK(ctrl.cables().size() == cables);
  stack.redo();
  auto& restored = static_cast<AutomationModel&>(
      (box ? scenario.intervals.at(parent) : root).processes.at(id));
  CHECK(connection(doc, restored, ctrl).id() == cable);
  return restored;
}

void flat(const AutomationModel& a, double max, double y)
{
  CHECK(a.min() == 0.);
  CHECK(a.max() == max);
  const auto curve = a.curve().toCurveData();
  REQUIRE(curve.size() == 1);
  CHECK(curve.front().start == QPointF{0., y});
  CHECK(curve.front().end == QPointF{1., y});
}
}

TEMPLATE_TEST_CASE(
    "The pattern automation starts in the selector's current list",
    "[pattern][automation][gui]", Notes, Effects)
{
  const auto route = GENERATE(Route::Menu, Route::Interval, Route::Scenario);
  CAPTURE(route);
  score::test::run_in_gui_app([=](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = add<TestType>(*doc);
    Process::ControlInlet& selector = *m.patternSelect;
    REQUIRE(m.patterns().size() == 1);
    flat(create(*doc, selector, route), 1., 0.);
    doc->commandStack().undo();
    selector.setValue(4);
    REQUIRE(m.patterns().size() == 5);
    flat(create(*doc, selector, route), 4., 1.);
    doc->commandStack().undo();
    // Name the last pattern before leaving the last one: otherwise
    // selecting an earlier pattern trims the unused tail.
    auto patterns = m.patterns();
    patterns.back().name = "Last";
    m.setPatterns(patterns);
    selector.setValue(2);
    REQUIRE(m.patterns().size() == 5);
    flat(create(*doc, selector, route), 4., .5);
    CHECK(selector.id() == Id<Process::Port>{std::is_same_v<TestType, Notes> ? 0 : 1});
    CHECK(selector.domain().get().convert_min<float>() == 0.f);
    CHECK(selector.domain().get().convert_max<float>() == 127.f);
    for(auto [port, lo, hi] :
        {std::tuple{m.ratchet.get(), 1., 8.}, std::tuple{m.pace.get(), -1., 1.}})
    {
      auto& other = create(*doc, *port, route);
      CHECK(other.min() == lo);
      CHECK(other.max() == hi);
    }
  });
}

TEMPLATE_TEST_CASE(
    "Resizing the pattern list leaves both original and edited automations alone",
    "[pattern][automation][gui]", Notes, Effects)
{
  const bool edited = GENERATE(false, true);
  const int initial = GENERATE(1, 5);
  score::test::run_in_gui_app([=](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& stack = doc->commandStack();
    auto& m = add<TestType>(*doc);
    if(initial == 5)
      resizePatterns(*doc, m, initial);
    auto& a = create(*doc, *m.patternSelect, Route::Menu);
    const auto cable = connection(*doc, a, *m.patternSelect).id();
    const auto playerId = m.id();
    const auto automationId = a.id();
    const int maximum = initial == 5 ? 4 : 1;
    if(edited)
    {
      CommandDispatcher<> cmd{doc->context().commandStack};
      cmd.submit(new Automation::SetMin{a, -1.});
      cmd.submit(new Automation::SetMax{a, 7.});
      auto segments = a.curve().toCurveData();
      REQUIRE(segments.size() == 1);
      segments.push_back(segments.front());
      segments.back().id = Id<Curve::SegmentModel>{1};
      segments.front().following = segments.back().id;
      segments.back().previous = segments.front().id;
      segments.front().end = segments.back().start = QPointF{.5, .25};
      segments.back().end.setY(.75);
      cmd.submit(new Curve::UpdateCurve{a.curve(), segments});
      for(int i = 0; i < 3; ++i)
        stack.undo();
      flat(a, maximum, 0.);
      for(int i = 0; i < 3; ++i)
        stack.redo();
    }
    const auto verify = [&](score::Document& d, int n) {
      auto& root = score::test::base_interval(d);
      auto& player = static_cast<TestType&>(root.processes.at(playerId));
      REQUIRE(std::ssize(player.patterns()) == n);
      auto& saved = static_cast<AutomationModel&>(root.processes.at(automationId));
      CHECK(connection(d, saved, *player.patternSelect).id() == cable);
      CHECK(saved.min() == (edited ? -1. : 0.));
      CHECK(saved.max() == (edited ? 7. : maximum));
      const auto segments = saved.curve().toCurveData();
      REQUIRE(segments.size() == (edited ? 2 : 1));
      CHECK(segments.front().start == QPointF{0., 0.});
      CHECK(segments.back().end == QPointF{1., edited ? .75 : 0.});
      if(edited)
      {
        CHECK(segments.front().end == QPointF{.5, .25});
        CHECK(segments.back().start == segments.front().end);
      }
    };
    verify(*doc, initial);
    const int changed = initial == 5 ? 1 : 5;
    resizePatterns(*doc, m, changed);
    verify(*doc, changed);
    stack.undo();
    verify(*doc, initial);
    stack.redo();
    verify(*doc, changed);
    const auto json = score::test::save_as_json(*doc);
    score::test::close_all_documents(ctx);
    auto* reopened = score::test::load_json(ctx, json);
    REQUIRE(reopened);
    verify(*reopened, changed);
    auto& player = static_cast<TestType&>(
        score::test::base_interval(*reopened).processes.at(playerId));
    const auto fresh = create(*reopened, *player.patternSelect, Route::Interval).id();
    REQUIRE(fresh != automationId);
    score::test::replay_last_command(*reopened);
    auto& next = static_cast<AutomationModel&>(
        score::test::base_interval(*reopened).processes.at(fresh));
    flat(next, changed == 5 ? 4. : 1., 0.);
    verify(*reopened, changed);
  });
}

namespace
{
void prepare(score::Document&, Notes& m, int count)
{
  m.switchQuantification->setValue(0.f);
  std::vector<Patternist::Pattern> patterns(count);
  for(int i = 0; i < count; ++i)
  {
    auto& p = patterns[i];
    p.length = 4;
    p.division = 64;
    p.lanes.push_back(
        Patternist::Lane{
            std::vector<Patternist::Note>(4, Patternist::Note::Note), uint8_t(60 + i)});
    Patternist::normalize(p);
  }
  m.setPatterns(patterns);
}

void prepare(score::Document& doc, Effects& m, int count)
{
  using namespace score::test::effects;
  m.quantization->setValue(0.f);
  const UuidKey<Process::ProcessModel> filter{"13e1f4b0-1c2c-40e6-93ad-dfc91aac5335"};
  std::vector<EffectSequencer::Pattern> patterns;
  patterns.reserve(count);
  for(int i = 0; i < count; ++i)
  {
    const auto id = addLane(m, -1, filter, {}, doc.context());
    REQUIRE(id != 0);
    auto& effect = effect_in(m, *m.lane(id));
    score::test::control_named(effect, "Expression")
        .setValue(
            "for (var i := 0; i < x[]; i += 1) { out[i] := x[i] * "
            + std::to_string((i + 1) / 8.) + "; }");
    std::vector<std::string_view> rows(i + 1, "----");
    rows.back() = "1111";
    patterns.push_back(pattern(m, rows));
  }
  m.setPatterns(std::move(patterns));
}

// Feed unity to the actual input of the effect lanes.
void feed(score::test::Stepper& play, Effects& m)
{
  auto& exec = play.plug.context();
  auto& [node, in] = exec.setup.inlets.at(m.inlet(Process::PortType::Audio));
  auto source = std::make_shared<
      score::test::effects::lambda_node<ossia::audio_inlet, ossia::audio_outlet>>();
  source->f = [&play](auto&, ossia::audio_outlet& out, const auto&) {
    out->set_channels(2);
    for(int c = 0; c < 2; ++c)
      out->channel(c).assign(play.frames, 1.);
  };
  source->prepare(*exec.execState);
  exec.execGraph->add_node(source);
  exec.execGraph->connect(exec.execGraph->allocate_edge(
      ossia::immediate_glutton_connection{}, &source->out, in, source, node));
  play.between = [source] { source->request(ossia::token_request{}); };
}
}

TEMPLATE_TEST_CASE(
    "Pattern automation sends the index through the cable and plays that pattern",
    "[pattern][automation][playback]", Notes, Effects)
{
  const int count = GENERATE(1, 5);
  score::test::run_in_gui_app([=](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = add<TestType>(*doc);
    prepare(*doc, m, count);
    auto& a = create(*doc, *m.patternSelect, Route::Interval);
    auto& stack = doc->commandStack();
    score::test::Stepper play{*doc, 256};
    play.commands();
    auto& setup = play.plug.context().setup;
    constexpr bool notes = std::is_same_v<TestType, Notes>;
    using Node
        = std::conditional_t<notes, Patternist::pattern_node, ossia::effect_grid_node>;
    if constexpr(!notes)
      feed(play, m);
    const auto plateau = [&](double y) {
      auto segments = a.curve().toCurveData();
      REQUIRE(segments.size() == 1);
      segments.front().start.setY(y);
      segments.front().end.setY(y);
      CommandDispatcher<>{doc->context().commandStack}.submit(
          new Curve::UpdateCurve{a.curve(), segments});
    };
    const auto hear = [&](float raw, int index) {
      CAPTURE(count, raw, index);
      const auto before = stack.currentIndex();
      QApplication::processEvents();
      play.commands();
      const auto& [node, input] = setup.inlets.at(m.patternSelect.get());
      auto* sequencer = dynamic_cast<Node*>(node.get());
      REQUIRE(sequencer);
      REQUIRE(input == &sequencer->pattern_select);
      const auto* out
          = static_cast<ossia::value_outlet*>(setup.outlets.at(a.outlet.get()).second);
      bool on = false, off = false;
      // Cover several MIDI steps and let the wet/dry ramp settle.
      for(int i = 0; i < 32; ++i)
      {
        play.tick();
        if constexpr(notes)
          for(const auto& msg : sequencer->out->messages)
          {
            if(cmidi2_ump_get_midi2_note_note(msg.data) != 60 + index)
              continue;
            const auto code = cmidi2_ump_get_status_code(msg.data);
            on |= code == CMIDI2_STATUS_NOTE_ON;
            off |= code == CMIDI2_STATUS_NOTE_OFF;
          }
      }
      const auto& data = (*out)->get_data();
      REQUIRE_FALSE(data.empty());
      CHECK(data.back().timestamp == 0);
      CHECK(data.back().value.get_type() == ossia::val_type::FLOAT);
      CHECK(ossia::convert<float>(data.back().value) == raw);
      REQUIRE(input->sources.size() == 1);
      CHECK(input->sources.front()->out == out);
      CHECK(sequencer->shown.pattern.load() == index);
      if constexpr(notes)
      {
        CHECK(on);
        CHECK(off);
      }
      else
      {
        auto* audio = static_cast<ossia::audio_outlet*>(
            setup.outlets.at(m.outlet(Process::PortType::Audio)).second);
        REQUIRE((*audio)->channels() > 0);
        REQUIRE_FALSE((*audio)->channel(0).empty());
        CHECK((*audio)->channel(0).back() == Catch::Approx((index + 1) / 8.));
      }
      CHECK(m.currentPattern() == 0);
      CHECK(stack.currentIndex() == before);
    };
    hear(0.f, 0);
    if(count == 5)
    {
      plateau(.5);
      hear(2.f, 2);
      plateau(1.);
      hear(4.f, 4);
      resizePatterns(*doc, m, 2);
      hear(4.f, 1);
      resizePatterns(*doc, m, 1);
      hear(4.f, 0);
      stack.undo();
      stack.undo();
      hear(4.f, 4);

      // After a restart a quantized request waits, but must not survive the
      // removal of the requested pattern while waiting for the bar.
      play.stop();
      plateau(0.);
      if constexpr(notes)
        m.switchQuantification->setValue(1.f);
      else
        m.quantization->setValue(1.f);
      score::test::Stepper restart{*doc, 256};
      restart.tick();
      const auto& inlets = restart.plug.context().setup.inlets;
      auto* node = dynamic_cast<Node*>(inlets.at(m.patternSelect.get()).first.get());
      REQUIRE(node);
      CHECK(node->shown.pattern.load() == 0);
      plateau(1.);
      QApplication::processEvents();
      restart.tick();
      CHECK(node->shown.pending.load() == 4);
      resizePatterns(*doc, m, 1);
      QApplication::processEvents();
      restart.tick();
      CHECK(node->shown.pending.load() == -1);
      CHECK(node->shown.pattern.load() == 0);
    }
    else
    {
      plateau(1.);
      hear(1.f, 0);
      CHECK(m.patterns().size() == 1);
    }
  });
}
