// When a lane of an effect sequencer plays: with the score, always, or only during its
// steps.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/EffectSequencer.hpp>
#include <score_test/PortsProcess.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <EffectSequencer/LaneSeam.hpp>
#include <EffectSequencer/Model.hpp>
#include <Nodal/Process.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioEditor.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <core/command/CommandStack.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>

namespace
{
using namespace score::test::effects;
using score::test::PortsProcess;
using audio_player = player<ossia::audio_inlet, ossia::audio_outlet>;
const auto ports_key = Metadata<ConcreteKey_k, PortsProcess>::get();
constexpr double input = 0.5;

template <typename F>
void withLane(F&& f)
{
  score::test::run_in_app([&](const score::GUIApplicationContext& app) {
    score::test::register_ports_process(app);
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& ctx = doc->context();
    auto& m = make(*doc);
    Scenario::Command::Macro macro{new AddLaneMacro, ctx};
    REQUIRE(addLane(macro, m, 0, ports_key, QStringLiteral("audio>audio"), ctx));
    macro.commit();
    setPattern(m, ctx, pattern(m, {"1000000011000000"}, 16));
    f(*doc, ctx, m);
  });
}

void edit(Model& m, const score::DocumentContext& ctx, auto f)
{
  auto lanes = m.lanes();
  f(lanes.front());
  CommandDispatcher<>{ctx.commandStack}.submit(new EditLanes{m, std::move(lanes)});
}

struct Heard
{
  std::vector<double> out;
  //! For each buffer, whether the effect was computed
  std::vector<bool> ran;
};

score::test::answering& nodeOf(const player_base& p, const Process::ProcessModel& proc)
{
  auto& all = p.plug.context().setup.inlets;
  const auto it = all.find(proc.inlets()[0]);
  REQUIRE(it != all.end());
  const auto node = dynamic_cast<score::test::answering*>(it->second.first.get());
  REQUIRE(node);
  return *node;
}

Process::ProcessModel& effect(const Model& m)
{
  const auto graph = m.graph(m.lanes().front());
  REQUIRE(graph);
  if(graph->concreteKey() == ports_key)
    return *graph;
  return effect_in(m, m.lanes().front());
}

Heard play(score::Document& doc, Model& m, double seconds)
{
  Heard res;
  audio_player p{doc, m};
  p.source->f = [&](auto&, ossia::audio_outlet& out, const auto&) {
    out->set_channels(2);
    for(auto& c : *out)
      c.assign(p.buffer, input);
  };
  p.sink->f = [&](ossia::audio_inlet& in, auto&, const auto&) {
    for(int i = 0; i < p.buffer; i++)
      res.out.push_back(
          in->channels() > 0 && in->channel(0).size() > std::size_t(i)
              ? in->channel(0)[i]
              : 0.);
  };
  auto& node = nodeOf(p, effect(m));
  p.before = [&] { node.in.clear(); };
  p.after = [&] { res.ran.push_back(!node.in.empty()); };
  p.run(seconds);
  return res;
}

double share(const std::vector<bool>& ran)
{
  return double(std::count(ran.begin(), ran.end(), true)) / double(ran.size());
}
}

TEST_CASE("A lane only computed during its steps sounds the same", "[effects][plays]")
{
  withLane([](score::Document& doc, const score::DocumentContext& ctx, Model& m) {
    const auto before = play(doc, m, 5.);
    CHECK(share(before.ran) == 1.);
    edit(m, ctx, [](Lane& l) { l.plays = Plays::DuringSteps; });
    const auto after = play(doc, m, 5.);
    REQUIRE(after.out.size() == before.out.size());
    std::size_t different = 0;
    for(std::size_t i = 0; i < before.out.size(); i++)
      different += std::abs(before.out[i] - after.out[i]) > 1e-9;
    CHECK(different == 0);
    // 3 steps of 16, the buffers around them
    CHECK(share(after.ran) < 0.3);
    CHECK(share(after.ran) > 0.18);
  });
}

TEST_CASE("A bypassed lane is not computed", "[effects][plays]")
{
  withLane([](score::Document& doc, const score::DocumentContext& ctx, Model& m) {
    const auto plays
        = GENERATE(Plays::WithScore, Plays::Always, Plays::DuringSteps);
    edit(m, ctx, [&](Lane& l) {
      l.plays = plays;
      l.bypassed = true;
    });
    const auto heard = play(doc, m, 1.);
    CHECK(share(heard.ran) == 0.);
    CHECK(heard.out.back() == Catch::Approx(input));
  });
}

TEST_CASE("A lane that always plays is never closed", "[effects][plays]")
{
  withLane([](score::Document& doc, const score::DocumentContext& ctx, Model& m) {
    edit(m, ctx, [](Lane& l) { l.plays = Plays::Always; });
    setPattern(m, ctx, pattern(m, {GENERATE("1000", "0000")}));
    const auto heard = play(doc, m, 1.);
    CHECK(share(heard.ran) == 1.);
    const auto from = heard.out.begin() + 4096;
    CHECK(std::all_of(from, heard.out.end(), [](double v) {
      return std::abs(v - score::test::own_level) < 1e-6;
    }));
  });
}

TEST_CASE("When a lane plays is saved, and absent by default", "[effects][plays][undo]")
{
  withLane([](score::Document& doc, const score::DocumentContext& ctx, Model& m) {
    const auto before = score::test::save_as_json(doc);
    CHECK_FALSE(before.contains("\"Plays\""));
    edit(m, ctx, [](Lane& l) { l.plays = Plays::DuringSteps; });
    const auto after = score::test::save_as_json(doc);
    CHECK(after.contains("\"Plays\""));
    for(auto other : {score::test::reload_via_json(score::GUIAppContext(), doc),
                      score::test::reload_via_bytes(score::GUIAppContext(), doc)})
    {
      REQUIRE(other);
      CHECK(score::test::save_as_json(*other) == after);
    }
    doc.commandStack().undo();
    CHECK(score::test::save_as_json(doc) == before);
  });
}

TEST_CASE("The steps of a lane that always plays are told in it", "[effects][plays]")
{
  score::test::run_in_app([&](const score::GUIApplicationContext& app) {
    score::test::register_ports_process(app);
    auto doc = score::test::new_document(app);
    auto& ctx = doc->context();
    auto& m = make(*doc);
    Scenario::Command::Macro macro{new AddLaneMacro, ctx};
    REQUIRE(addLane(macro, m, 0, laneGraphKey(), {}, ctx));
    macro.commit();
    const auto graph = qobject_cast<Nodal::Model*>(m.graph(m.lanes().front()));
    REQUIRE(graph);
    for(auto* ports : {"audio>audio", "value>value"})
      REQUIRE(Scenario::addChildProcess(ctx, *graph, ports_key, ports, {}));
    Process::ProcessModel* listener{};
    for(auto& p : graph->nodes)
      if(p.concreteKey() == ports_key && p.inlets()[0]->type() == Process::PortType::Message)
        listener = &p;
    REQUIRE(listener);
    if(const auto cmd = makeAddStepPort(*graph, 2))
      CommandDispatcher<>{ctx.commandStack}.submit(cmd);
    const auto gate = stepPorts(*graph)[2];
    REQUIRE(gate);
    const auto inner = graph->innerPort(*gate);
    REQUIRE(inner);
    auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    CommandDispatcher<>{ctx.commandStack}.submit(new Dataflow::CreateCable{
        model, getStrongId(model.cables), Process::CableType::ImmediateGlutton, *inner,
        *listener->inlets()[0]});
    edit(m, ctx, [](Lane& l) { l.plays = Plays::Always; });
    setPattern(m, ctx, pattern(m, {"1000"}));

    audio_player p{*doc, m};
    auto& node = nodeOf(p, *listener);
    std::vector<float> got;
    p.after = [&] {
      for(auto& in : node.in)
        got.insert(got.end(), in.values.begin(), in.values.end());
      node.in.clear();
    };
    p.run(2. * 4 * step - 0.01);
    CHECK(got == std::vector<float>{1.f, 0.f, 1.f, 0.f});
  });
}

TEST_CASE("What is in a lane starts again at each of its steps", "[effects][plays]")
{
  withLane([](score::Document& doc, const score::DocumentContext& ctx, Model& m) {
    const auto plays = GENERATE(Plays::WithScore, Plays::Always, Plays::DuringSteps);
    edit(m, ctx, [&](Lane& l) {
      l.plays = plays;
      l.restarts = true;
    });
    setPattern(m, ctx, pattern(m, {"0010000011000000"}, 16));

    audio_player p{doc, m};
    auto& node = nodeOf(p, effect(m));
    // Where in the score the content is at its beginning
    std::vector<int64_t> starts;
    int64_t at = 0;
    bool continuous = true;
    int64_t expected = -1;
    node.on_token = [&](const ossia::token_request& tk) {
      if(tk.prev_date.impl == 0 && tk.length_sample > 0)
      {
        starts.push_back(at + tk.start_sample);
        expected = tk.date.impl;
      }
      else if(expected >= 0 && plays != Plays::DuringSteps)
      {
        continuous &= tk.prev_date.impl == expected;
        expected = tk.date.impl;
      }
    };
    p.before = [&] { node.in.clear(); };
    p.after = [&] { at += p.buffer; };
    p.run(16 * step);
    const auto sample = [&](int n) { return p.at(n * step); };
    const std::vector<int64_t> wanted{0, sample(2), sample(8), sample(9)};
    REQUIRE(starts.size() >= wanted.size());
    for(std::size_t i = 0; i < wanted.size(); i++)
      CHECK(std::abs(starts[i] - wanted[i]) <= 1);
    CHECK(continuous);
  });
}

TEST_CASE("Restarting at each step is saved, and absent by default", "[effects][plays][undo]")
{
  withLane([](score::Document& doc, const score::DocumentContext& ctx, Model& m) {
    const auto before = score::test::save_as_json(doc);
    CHECK_FALSE(before.contains("\"Restarts\""));
    edit(m, ctx, [](Lane& l) { l.restarts = true; });
    const auto after = score::test::save_as_json(doc);
    CHECK(after.contains("\"Restarts\""));
    for(auto other : {score::test::reload_via_json(score::GUIAppContext(), doc),
                      score::test::reload_via_bytes(score::GUIAppContext(), doc)})
    {
      REQUIRE(other);
      CHECK(score::test::save_as_json(*other) == after);
    }
    doc.commandStack().undo();
    CHECK(score::test::save_as_json(doc) == before);
  });
}
