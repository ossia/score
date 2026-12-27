#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/UserPorts.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Commands/Interval/SetProcessPosition.hpp>
#include <Scenario/Commands/Metadata/ChangeElementName.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval_State_Event_TimeSync.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateCommentBlock.hpp>
#include <Scenario/Commands/SameContent.hpp>
#include <Scenario/Commands/Scenario/Deletions/RemoveSelection.hpp>
#include <Scenario/Commands/Scenario/ScenarioPreset.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Commands/TimeSync/AddTrigger.hpp>
#include <Scenario/Commands/TimeSync/RemoveTrigger.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>

#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <Nodal/Process.hpp>

#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Track/TrackModel.hpp>
#include <NoteRack/Commands/NoteRackCommands.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/PlayedBy.hpp>
#include <score_test/App.hpp>
#include <score_test/EffectSequencer.hpp>
#include <score_test/NoteRack.hpp>
#include <score_test/Undo.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QPointer>

#include <array>
#include <functional>
#include <random>

using namespace score::test;
namespace fx = EffectSequencer;

namespace
{
using Key = UuidKey<Process::ProcessModel>;
const Key audio_filter
    = Key::fromString(QString{"13e1f4b0-1c2c-40e6-93ad-dfc91aac5335"});
const Key value_filter
    = Key::fromString(QString{"ae84e8b6-74ff-4259-aeeb-305d95cdfcab"});

template <typename F>
void in_document(F&& f)
{
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = new_document(ctx);
    REQUIRE(doc);
    f(ctx, *doc);
  });
}

fx::Model& sequencer(score::Document& doc, int lanes)
{
  auto& m = effects::make(doc);
  for(int i = 0; i < lanes; i++)
    fx::addLane(m, -1, audio_filter, {}, doc.context());
  return m;
}

NoteRack::Model& note_rack(score::Document& doc, int pads)
{
  auto& m = rack::make_rack(doc);
  for(int i = 0; i < pads; i++)
    NoteRack::addPad(m, -1, 36 + i, rack::js_key, rack::bell(0.5), doc.context());
  return m;
}

const State::AddressAccessor somewhere{*State::parseAddress("elsewhere:/gain")};

template <typename T>
T& added(score::Document& doc)
{
  auto p = add_process(
      doc,
      QString::fromUtf8(
          score::uuids::toByteArray(Metadata<ConcreteKey_k, T>::get().impl())),
      {});
  auto t = qobject_cast<T*>(p);
  REQUIRE(t);
  return *t;
}

Process::ProcessModel*
added_js(score::Document& doc)
{
  return add_process(doc, QStringLiteral("846a5de5-47f9-46c5-a898-013cb20951d0"), {});
}

Process::ProcessModel&
add_child(score::Document& doc, const Process::ProcessModel& host, const Key& key)
{
  auto cmd = new Scenario::Command::AddChildProcess{host, key, {}, QPointF{}};
  const auto id = cmd->processId();
  submit(doc, cmd);
  return host.asHost()->childProcesses().at(id);
}

const Clips::TrackClip&
add_clip(score::Document& doc, const Clips::Track::Model& t, int start, int length)
{
  Clips::EditBuilder edit{doc.context()};
  const auto id = edit.create(t, TimeVal::fromMsecs(start), TimeVal::fromMsecs(length));
  submit(doc, new Clips::Command::AddClips{edit.finish()});
  return t.clips.at(id);
}
}

TEST_CASE(
    "The preset of a sequencer loads on one with lanes and cables", "[undo][preset]")
{
  in_document([](auto&, score::Document& doc) {
    const int lanes = GENERATE(0, 1, 2, 3);
    CAPTURE(lanes);
    auto preset = sequencer(doc, lanes).savePreset();
    auto& before = sequencer(doc, 1);
    auto& after = sequencer(doc, 1);
    auto& m = sequencer(doc, 2);
    fx::addLanePorts(m, Process::PortType::Message, doc.context());
    connect(doc, *before.outlets()[0], *m.inlets()[0]);
    connect(doc, *m.outlets()[0], *after.inlets()[0]);
    REQUIRE(m.inlets().size() > 1);
    m.inlets()[1]->setAddress(somewhere);
    m.outlets().back()->setAddress(somewhere);

    check_undo(doc, [&] { load_preset(doc, m, preset); });
    CHECK(int(m.lanes().size()) == lanes);
    CHECK(int(m.nodes.size()) == lanes);
    REQUIRE(m.inlets().size() > 0);
    REQUIRE(m.outlets().size() > 0);
    CHECK(m.inlets()[0]->cables().size() == 1);
    CHECK(before.outlets()[0]->cables().size() == 1);
    CHECK(m.outlets()[0]->cables().size() == 1);
    CHECK(after.inlets()[0]->cables().size() == 1);
  });
}

TEST_CASE("The preset of a rack loads on one with pads and cables", "[undo][preset]")
{
  in_document([](auto&, score::Document& doc) {
    const int pads = GENERATE(0, 1, 2);
    CAPTURE(pads);
    auto preset = note_rack(doc, pads).savePreset();
    auto& after = sequencer(doc, 1);
    auto& m = note_rack(doc, 1);
    NoteRack::addPadOutlet(m, m.pads()[0].id, Process::PortType::Audio, doc.context());
    auto main = m.outletList().main(Process::PortType::Audio);
    REQUIRE(main);
    connect(doc, *main, *after.inlets()[0]);
    REQUIRE(m.outlets().size() > 1);
    m.outlets().back()->setAddress(somewhere);

    check_undo(doc, [&] { load_preset(doc, m, preset); });
    CHECK(int(m.pads().size()) == pads);
    CHECK(int(m.nodes.size()) == pads);
    main = m.outletList().main(Process::PortType::Audio);
    // Without a pad, nothing goes out of the rack of the preset.
    REQUIRE(bool(main) == (pads > 0));
    if(!main)
      return;
    CHECK(main->cables().size() == 1);
    CHECK(after.inlets()[0]->cables().size() == 1);
  });
}

TEST_CASE("A preset has the order of the cables, and which are off", "[undo][preset][cables]")
{
  in_document([](auto&, score::Document& doc) {
    const bool nested = GENERATE(false, true);
    CAPTURE(nested);
    auto& root = added<Nodal::Model>(doc);
    auto* graph = &root;
    if(nested)
      graph = static_cast<Nodal::Model*>(
          &add_child(doc, root, Metadata<ConcreteKey_k, Nodal::Model>::get()));
    auto& a = add_child(doc, *graph, value_filter);
    auto& b = add_child(doc, *graph, value_filter);
    auto& c = add_child(doc, *graph, value_filter);
    auto& first = connect(doc, *a.outlets()[0], *c.inlets()[0]);
    auto& second = connect(doc, *b.outlets()[0], *c.inlets()[0]);
    first.setOrder(-2);
    second.setOrder(-1);
    second.setEnabled(false);
    const auto preset = static_cast<Process::ProcessModel&>(root).savePreset();

    first.setOrder(-1);
    first.setEnabled(false);
    second.setOrder(-2);
    second.setEnabled(true);
    const QPointer<Process::Cable> kept = &first;
    const auto as_preset = [&](int preset_order) {
      CHECK(first.order() == preset_order);
      CHECK(second.order() == -3 - preset_order);
      CHECK(first.enabled() == (preset_order == -2));
      CHECK(second.enabled() == (preset_order == -1));
    };
    check_undo(doc, [&] { load_preset(doc, root, preset); });
    REQUIRE(kept);
    as_preset(-2);
    doc.commandStack().undo();
    REQUIRE(kept);
    as_preset(-1);
  });
}

TEST_CASE("The preset of a host has the content of its tracks", "[undo][preset][clips]")
{
  in_document([](auto& app, score::Document& doc) {
    const int kind = GENERATE(0, 1, 2, 3);
    CAPTURE(kind);
    Process::ProcessModel* root{};
    Process::ProcessModel* graph{};
    switch(kind)
    {
      case 0:
        root = graph = &added<Nodal::Model>(doc);
        break;
      case 1:
        root = graph = added_js(doc);
        break;
      case 2: {
        auto& m = sequencer(doc, 1);
        root = &m;
        graph = m.graph(m.lanes()[0]);
        break;
      }
      default: {
        auto& m = note_rack(doc, 1);
        root = &m;
        graph = m.graph(m.pads()[0]);
        break;
      }
    }
    REQUIRE(graph);

    const auto key = Metadata<ConcreteKey_k, Clips::Track::Model>::get();
    const auto track_id = add_child(doc, *graph, key).id();
    const auto track = [&]() -> Clips::Track::Model& {
      return static_cast<Clips::Track::Model&>(
          graph->asHost()->childProcesses().at(track_id));
    };
    const auto clip_id = add_clip(doc, track(), 0, 1000).id();
    add_clip(doc, track(), 2000, 1000);
    add_child(doc, *graph, value_filter);
    auto& outside = added<Nodal::Model>(doc);
    submit(doc, outside.userPorts()->makeAdd(true, Process::PortType::Audio, "In"));
    auto& in = *outside.inlets().back();
    submit(doc, track().userPorts()->makeAdd(false, Process::PortType::Audio, {}));
    connect(doc, *track().outlets().front(), in);

    // A clip with two processes linked to each other
    auto& content = track().clips.at(clip_id).content();
    const auto add = [&] {
      Scenario::Command::AddOnlyProcessToInterval cmd{content, value_filter, {}, QPointF{}};
      return cmd.redo(content, doc.context()).id();
    };
    const auto p1 = add(), p2 = add();
    connect(doc, *content.processes.at(p1).outlets()[0], *content.processes.at(p2).inlets()[0]);

    const auto preset = root->savePreset();
    const auto cables = scenario_document(doc).cables.size();
    const auto children = graph->asHost()->childProcesses().size();
    const auto as_preset = [&](std::size_t clips) {
      REQUIRE(graph->asHost()->childProcesses().size() == children);
      CHECK(track().clips.size() == clips);
      REQUIRE(track().outlets().size() == 1);
      CHECK(track().outlets().front()->cables().size() == 1);
      CHECK(in.cables().size() == 1);
      CHECK(scenario_document(doc).cables.size() == cables);
      const auto it = track().clips.find(clip_id);
      REQUIRE(it != track().clips.end());
      auto& processes = it->content().processes;
      REQUIRE(score::test::played_by(it->content()).size() == 2);
      CHECK(processes.at(p1).outlets()[0]->cables().size() == 1);
      CHECK(processes.at(p2).inlets()[0]->cables().size() == 1);
    };
    add_clip(doc, track(), 5000, 1000);
    as_preset(3);

    check_undo(doc, [&] { load_preset(doc, *root, preset); });
    as_preset(2);
    doc.commandStack().undo();
    as_preset(3);
    doc.commandStack().redo();
    as_preset(2);

    for(auto reload : {&reload_via_json, &reload_via_bytes})
    {
      auto* copy = reload(app, doc, QStringLiteral("copy"));
      REQUIRE(copy);
      CHECK(scenario_document(*copy).cables.size() == cables);
    }
  });
}

TEST_CASE("A preset with a scenario in it replaces it", "[undo][preset]")
{
  in_document([](auto&, score::Document& doc) {
    auto& graph = added<Nodal::Model>(doc);
    auto& child = static_cast<Scenario::ProcessModel&>(
        add_child(doc, graph, Metadata<ConcreteKey_k, Scenario::ProcessModel>::get()));
    submit(
        doc, new Scenario::Command::CreateInterval_State_Event_TimeSync{
                 child, child.states.begin()->id(), TimeVal::fromMsecs(2000), 0.3, false});
    REQUIRE(child.intervals.size() == 1);
    const auto preset = static_cast<Process::ProcessModel&>(graph).savePreset();
    check_undo(doc, [&] { load_preset(doc, graph, preset); });
    REQUIRE(graph.nodes.size() == 1);
    CHECK(static_cast<Scenario::ProcessModel&>(*graph.nodes.begin()).intervals.size() == 1);
  });
}

namespace
{
struct ScenarioContent
{
  std::size_t intervals, states, events, syncs, comments;
  explicit ScenarioContent(const Scenario::ProcessModel& s)
      : intervals{s.intervals.size()}
      , states{s.states.size()}
      , events{s.events.size()}
      , syncs{s.timeSyncs.size()}
      , comments{s.comments.size()}
  {
  }
  bool operator==(const ScenarioContent&) const = default;
};

//! Two boxes one after the other, with a filter each and a cable between them,
//! on a start with a trigger
void fill_scenario(score::Document& doc, const Scenario::ProcessModel& scenario)
{
  using namespace Scenario::Command;
  auto first = new CreateInterval_State_Event_TimeSync{
      scenario, scenario.startEvent().states().front(), TimeVal::fromMsecs(2000), 0.4,
      false};
  const auto a = first->createdInterval();
  const auto end = first->createdState();
  submit(doc, first);
  auto second = new CreateInterval_State_Event_TimeSync{
      scenario, end, TimeVal::fromMsecs(4000), 0.4, false};
  const auto b = second->createdInterval();
  submit(doc, second);
  const auto filter = [&](const auto& id) -> Process::ProcessModel& {
    auto cmd = new AddOnlyProcessToInterval{
        scenario.interval(id), value_filter, {}, QPointF{}};
    const auto proc = cmd->processId();
    submit(doc, cmd);
    return scenario.interval(id).processes.at(proc);
  };
  connect(doc, *filter(a).outlets()[0], *filter(b).inlets()[0]);
  submit(doc, new CreateCommentBlock{scenario, TimeVal::fromMsecs(500), 0.7});
}

Scenario::ProcessModel& scenario_in(score::Document& doc, bool hosted)
{
  if(!hosted)
    return added<Scenario::ProcessModel>(doc);
  return static_cast<Scenario::ProcessModel&>(add_child(
      doc, added<Nodal::Model>(doc),
      Metadata<ConcreteKey_k, Scenario::ProcessModel>::get()));
}

Process::Preset preset_of(const Process::ProcessModel& p)
{
  return p.savePreset();
}

//! What two presets that load the same have in common: the ids of the cables are
//! those of the document
QByteArray as_loaded(const Process::Preset& preset)
{
  auto json = readJson(preset.data);
  json.RemoveMember("Origin");
  json.RemoveMember("OriginDocument");
  if(json.HasMember("Cables"))
    for(auto& cable : json["Cables"].GetArray())
      cable[0].SetInt(0);
  return Scenario::playedContent(json);
}
}

TEST_CASE("The preset of a scenario is added to one, and undone", "[undo][preset][scenario]")
{
  in_document([](auto&, score::Document& doc) {
    const bool hosted = GENERATE(false, true);
    const bool trigger = GENERATE(false, true);
    CAPTURE(hosted, trigger);
    auto& scenario = scenario_in(doc, hosted);
    fill_scenario(doc, scenario);
    if(trigger)
      submit(doc, new Scenario::Command::AddTrigger<Scenario::ProcessModel>{
                      scenario.startTimeSync()});
    const auto preset = preset_of(scenario);
    if(trigger)
      submit(doc, new Scenario::Command::RemoveTrigger<Scenario::ProcessModel>{
                      scenario.startTimeSync()});
    const auto cables = scenario_document(doc).cables.size();

    check_undo(doc, [&] { load_preset(doc, scenario, preset); });
    CHECK(scenario.intervals.size() == 4);
    CHECK(scenario_document(doc).cables.size() == 2 * cables);
    CHECK(scenario.startTimeSync().active() == trigger);
    // What starts with the scenario of the preset starts with this one
    int at_start = 0;
    for(auto& itv : scenario.intervals)
      at_start += Scenario::startTimeSync(itv, scenario).id()
                  == scenario.startTimeSync().id();
    CHECK(at_start == 2);
    CHECK(scenario.timeSyncs.size() == 5);

    // Twice, and all of it undone
    check_undo(doc, [&] {
      load_preset(doc, scenario, preset);
      load_preset(doc, scenario, preset);
    });
    CHECK(scenario.intervals.size() == 8);
  });
}

TEST_CASE("An empty scenario becomes the one of the preset", "[undo][preset][scenario]")
{
  in_document([](auto&, score::Document& doc) {
    auto& source = scenario_in(doc, false);
    fill_scenario(doc, source);
    const auto preset = preset_of(source);
    auto& scenario = scenario_in(doc, false);
    check_undo(doc, [&] { load_preset(doc, scenario, preset); });
    CHECK(ScenarioContent{scenario} == ScenarioContent{source});
    CHECK(as_loaded(preset) == as_loaded(preset_of(scenario)));
  });
}

TEST_CASE("The preset of a scenario replaces what is in one", "[undo][preset][scenario]")
{
  in_document([](auto&, score::Document& doc) {
    using namespace Scenario::Command;
    const bool hosted = GENERATE(false, true);
    CAPTURE(hosted);
    auto& scenario = scenario_in(doc, hosted);
    fill_scenario(doc, scenario);
    const auto preset = preset_of(scenario);
    const ScenarioContent content{scenario};
    const auto cables = scenario_document(doc).cables.size();
    const auto replace = [&] {
      auto cmd = loadScenarioPreset(
          scenario, preset, ScenarioPresetContent::Replace, doc.context());
      REQUIRE(cmd);
      submit(doc, cmd);
    };

    // The same: nothing is made again
    std::vector<QPointer<Scenario::IntervalModel>> kept;
    for(auto& itv : scenario.intervals)
      kept.emplace_back(&itv);
    check_undo(doc, replace);
    CHECK(std::ranges::all_of(kept, [](const auto& p) { return !p.isNull(); }));

    // With a box more, a name and a trigger changed, and without the comment
    auto& first = *ossia::find_if(scenario.intervals, [&](const auto& itv) {
      return itv.startState() == scenario.startEvent().states().front();
    });
    const auto last = ossia::find_if(
        scenario.intervals, [&](const auto& itv) { return &itv != &first; });
    REQUIRE(last != scenario.intervals.end());
    const QPointer<Scenario::IntervalModel> changed = &*last;
    const QPointer<Scenario::IntervalModel> same = &first;
    submit(doc, new ChangeElementName{*last, QStringLiteral("other")});
    submit(doc, new AddTrigger<Scenario::ProcessModel>{
                    Scenario::endTimeSync(*last, scenario)});
    submit(doc, new RemoveSelection{scenario, {&*scenario.comments.begin()}});
    submit(doc, new CreateInterval_State_Event_TimeSync{
                    scenario, scenario.interval(last->id()).endState(),
                    TimeVal::fromMsecs(9000), 0.8, false});
    REQUIRE(scenario.intervals.size() == 3);

    auto& buses = scenario_document(doc).busIntervals;
    scenario_document(doc).addBus(changed);
    REQUIRE(buses.size() == 1);
    replace();
    CHECK(buses.empty());
    doc.commandStack().undo();
    REQUIRE(buses.size() == 1);
    CHECK(buses.front()->parent() == &scenario);

    check_undo(doc, replace);
    CHECK(ScenarioContent{scenario} == content);
    CHECK(scenario_document(doc).cables.size() == cables);
    CHECK(same);
    CHECK(!changed);
    CHECK(as_loaded(preset) == as_loaded(preset_of(scenario)));

    // From nothing to all of it
    {
      Selection all;
      for(auto& itv : scenario.intervals)
        all.append(&itv);
      for(auto& ts : scenario.timeSyncs)
        if(ts.id() != scenario.startTimeSync().id())
          all.append(&ts);
      submit(doc, new RemoveSelection{scenario, all});
    }
    check_undo(doc, replace);
    CHECK(ScenarioContent{scenario} == content);
    CHECK(scenario_document(doc).cables.size() == cables);
  });
}

TEST_CASE("What controls the gain of a removed port comes back", "[undo][cables]")
{
  in_document([](auto&, score::Document& doc) {
    auto& source = add_child(doc, added<Nodal::Model>(doc), value_filter);
    auto& graph = added<Nodal::Model>(doc);
    auto& ports = *graph.userPorts();
    submit(doc, ports.makeAdd(false, Process::PortType::Audio, "Out"));
    const auto gain = [&]() -> Process::Inlet& {
      return *qobject_cast<Process::AudioOutlet*>(graph.outlets().back())->gainInlet;
    };
    connect(doc, *source.outlets()[0], gain());
    check_undo(doc, [&] { submit(doc, ports.makeRemove(*graph.outlets().back())); });
    CHECK(scenario_document(doc).cables.size() == 0);
    CHECK(source.outlets()[0]->cables().empty());
    doc.commandStack().undo();
    CHECK(gain().cables().size() == 1);

    auto& rack = note_rack(doc, 2);
    const auto pad = rack.pads()[0].id;
    NoteRack::addPadOutlet(rack, pad, Process::PortType::Audio, doc.context());
    const auto own = [&] {
      return qobject_cast<Process::AudioOutlet*>(
          rack.outletList().own(pad, Process::PortType::Audio));
    };
    REQUIRE(own());
    connect(doc, *source.outlets()[0], *own()->gainInlet);
    check_undo(doc, [&] {
      NoteRack::removePadOutlet(rack, pad, Process::PortType::Audio, doc.context());
    });
    CHECK(source.outlets()[0]->cables().size() == 1);
    doc.commandStack().undo();
    REQUIRE(own());
    CHECK(own()->gainInlet->cables().size() == 1);
  });
}

TEST_CASE("The outlet of a pad comes back as it was", "[undo][noterack]")
{
  in_document([](auto&, score::Document& doc) {
    auto& ctx = doc.context();
    auto& m = note_rack(doc, 2);
    const auto pad = m.pads()[0].id;
    NoteRack::addPadOutlet(m, pad, Process::PortType::Audio, ctx);
    check_undo(
        doc, [&] { NoteRack::removePadOutlet(m, pad, Process::PortType::Audio, ctx); });
    CHECK(!m.outletList().own(pad, Process::PortType::Audio));
  });
}

TEST_CASE("An outlet that no pad uses is there for its cable", "[undo][noterack]")
{
  in_document([](auto&, score::Document& doc) {
    auto& ctx = doc.context();
    auto& after = sequencer(doc, 1);
    auto& m = note_rack(doc, 1);
    const auto main = [&] { return m.outletList().main(Process::PortType::Audio); };
    auto& cable = connect(doc, *main(), *after.inlets()[0]);
    const auto id = cable.id();
    NoteRack::removePad(m, m.pads()[0].id, ctx);
    REQUIRE(main());
    submit(doc, new Dataflow::RemoveCable{scenario_document(doc), cable});
    REQUIRE(main());

    check_undo(doc, [&] { load_preset(doc, m, m.savePreset()); });
    check_undo(
        doc, [&] { NoteRack::addPad(m, -1, 40, rack::js_key, rack::bell(0.5), ctx); });
    const auto& cables = scenario_document(doc).cables;
    while(m.pads().empty() || cables.find(id) == cables.end())
      REQUIRE(doc.commandStack().undoQuiet());
    CHECK(main()->cables().size() == 1);
    CHECK(cables.at(id).source().try_find(ctx) == main());
  });
}

TEST_CASE("A port of a graph comes back as it was", "[undo][nodal]")
{
  in_document([](auto&, score::Document& doc) {
    auto& graph = added<Nodal::Model>(doc);
    auto& ports = *graph.userPorts();
    submit(doc, ports.makeAdd(false, Process::PortType::Audio, "Out"));
    submit(doc, ports.makeAdd(true, Process::PortType::Message, "In"));
    auto& out = *qobject_cast<Process::AudioOutlet*>(graph.outlets().back());
    out.setGain(0.25);
    out.setPropagate(!out.propagate());
    auto& in = *graph.inlets().back();
    in.setAddress(somewhere);
    in.setAddressUse(Process::AddressUse::Off);
    check_undo(doc, [&] { submit(doc, ports.makeRemove(out)); });
    check_undo(doc, [&] { submit(doc, ports.makeRemove(*graph.inlets().back())); });
  });
}

TEST_CASE("Cables come back at their place", "[undo][cables]")
{
  in_document([](auto&, score::Document& doc) {
    auto& a = sequencer(doc, 1);
    auto& b = sequencer(doc, 1);
    auto& c = sequencer(doc, 3);
    auto& d = sequencer(doc, 1);
    auto& first = connect(doc, *a.outlets()[0], *c.inlets()[0]);
    connect(doc, *b.outlets()[0], *c.inlets()[0]);
    connect(doc, *c.outlets()[0], *d.inlets()[0]);
    connect(doc, *a.outlets()[0], *d.inlets()[0]);
    const auto cables = c.inlets()[0]->cables();
    REQUIRE(cables.size() == 2);

    auto& interval = base_interval(doc);
    const auto remove = [&](Process::ProcessModel& p) {
      submit(doc, new Scenario::Command::RemoveProcessFromInterval{interval, p.id()});
    };
    const auto undone = [&](auto&& edit) {
      const int from = doc.commandStack().currentIndex();
      check_undo(doc, edit);
      while(doc.commandStack().currentIndex() > from)
        doc.commandStack().undoQuiet();
    };

    undone(
        [&] { submit(doc, new Dataflow::RemoveCable{scenario_document(doc), first}); });
    CHECK(c.inlets()[0]->cables() == cables);
    undone([&] { remove(a); });
    CHECK(c.inlets()[0]->cables() == cables);
    undone([&] { fx::removeLane(c, c.lanes()[1].id, doc.context()); });
    undone([&] {
      while(!c.lanes().empty())
        fx::removeLane(c, c.lanes()[0].id, doc.context());
    });
    undone([&] { remove(c); });

    auto& r = note_rack(doc, 3);
    connect(doc, *r.outlets()[0], *d.inlets()[0]);
    undone([&] { NoteRack::removePad(r, r.pads()[1].id, doc.context()); });
    undone([&] { remove(r); });
  });
}

TEST_CASE("Patterns made by selecting far away go with it", "[undo][patterns]")
{
  in_document([](auto&, score::Document& doc) {
    auto& m = sequencer(doc, 1);
    REQUIRE(m.patterns().size() == 1);

    submit(doc, new fx::SetCurrentPattern{m, 3});
    auto edited = m.patterns();
    edited[0].length++;
    submit(doc, new fx::EditPatterns{m, edited});
    REQUIRE(doc.commandStack().undoQuiet());
    submit(doc, new fx::SetCurrentPattern{m, 0});
    CHECK(m.patterns().size() == 1);

    check_undo(doc, [&] {
      submit(doc, new fx::SetCurrentPattern{m, 3});
      auto patterns = m.patterns();
      patterns[3].length++;
      submit(doc, new fx::EditPatterns{m, patterns});
    });
    CHECK(m.patterns().size() == 4);
    check_undo(doc, [&] { submit(doc, new fx::SetCurrentPattern{m, 0}); });
    CHECK(m.patterns().size() == 4);
    check_undo(doc, [&] {
      submit(doc, new fx::SetCurrentPattern{m, 7});
      submit(doc, new fx::SetCurrentPattern{m, 1});
    });
    CHECK(m.patterns().size() == 4);
  });
}

TEST_CASE("A preset that is not one leaves the clips", "[clips][preset]")
{
  in_document([](auto&, score::Document& doc) {
    auto& t = added<Clips::Track::Model>(doc);
    add_clip(doc, t, 0, 1000);
    auto preset = static_cast<Process::ProcessModel&>(t).savePreset();
    preset.data = R"({"Clips": 3})";
    load_preset(doc, t, preset);
    CHECK(t.clips.size() == 1);
  });
}

TEST_CASE("A process whose name was not typed does not have one after undo", "[undo][name]")
{
  in_document([](auto& ctx, score::Document& doc) {
    auto& m = sequencer(doc, 1);
    const auto name = m.metadata().getName();
    const auto pretty = m.prettyName();
    REQUIRE(!m.metadata().touchedName());
    // As what shows the name of a process does
    QString shown;
    const auto show = [&] {
      shown = m.metadata().touchedName() ? m.metadata().getName() : m.prettyName();
    };
    QObject::connect(&m.metadata(), &score::ModelMetadata::NameChanged, &m, show);
    const auto rename = [&](const QString& to) {
      CommandDispatcher<>{doc.context().commandStack}.submit(
          new Scenario::Command::ChangeElementName<Process::ProcessModel>{m, to});
    };
    auto& stack = doc.commandStack();

    check_undo(doc, [&] { rename("Colours"); });
    CHECK(shown == "Colours");
    stack.undo();
    CHECK(m.metadata().getName() == name);
    CHECK(!m.metadata().touchedName());
    CHECK(shown == pretty);
    stack.redo();
    CHECK(m.metadata().touchedName());
    CHECK(shown == "Colours");

    // One that was typed stays
    rename("Lights");
    stack.undo();
    CHECK(shown == "Colours");
    CHECK(m.metadata().touchedName());
    // The one that it has is not an edit
    stack.undo();
    rename(name);
    CHECK(!m.metadata().touchedName());
  });
}
