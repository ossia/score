// GfxContext::place_node: a node made again while the graph runs (the undo of
// a removal, a shader edited) comes back in its place among those that feed the
// same input, where the layers are drawn and the scenes merged in that order.
// The node ids alone put it last: a camera deleted and brought back became the
// last of the cameras, and each face of a cubemap was seen by the next one
// (particles-instancing/notch-helmets-dome.score).

#include "GfxProcessDoc.hpp"

#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>

#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Gfx/Filter/Process.hpp>
#include <Gfx/GfxApplicationPlugin.hpp>
#include <Gfx/GfxExecNode.hpp>
#include <Gfx/Graph/BackgroundNode.hpp>
#include <Gfx/Graph/ImageNode.hpp>

#include <ossia/detail/thread.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <thread>
#include <vector>

TEST_CASE(
    "a node placed before another feeds the same input before it",
    "[gfx][l3][incremental][gui]")
{
  using ids = std::vector<int32_t>;
  bool ran = false;
  ids start, last, placed, wanted, crowded, wantedCrowd;

  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    if(!doc)
      return;
    auto& plug = doc->context().plugin<Gfx::DocumentPlugin>();
    auto& g = plug.context;
    auto& exec = plug.exec;

    auto sinkNode = std::make_unique<score::gfx::BackgroundNode>();
    sinkNode->shared_readback = std::make_shared<QRhiReadbackResult>();
    auto* sink = sinkNode.get();
    const auto image = [&] {
      return g.register_node(std::make_unique<score::gfx::ImagesNode>(doc->context()));
    };
    ids nodes{image(), image(), image()};
    const int32_t s = g.register_node(std::move(sinkNode));

    const auto update = [&] {
      ossia::audio_tick_state st{};
      exec.startTick(st);
      for(int32_t n : nodes)
        exec.setEdge(
            Gfx::port_index{n, 0}, Gfx::port_index{s, 0},
            Process::CableType::ImmediateGlutton);
      exec.endTick(st);
      g.updateGraph();
      ids ret;
      for(auto* e : sink->input[0]->edges)
        ret.push_back(e->source->node->nodeId);
      return ret;
    };

    start = update();
    if(start != nodes)
      return;

    // Made again without a place: last.
    g.unregister_node(nodes[1]);
    nodes = {nodes[0], nodes[2], image()};
    last = update();
    if(last != nodes)
      return;

    // In its place.
    g.unregister_node(nodes[2]);
    nodes = {nodes[0], image(), nodes[1]};
    g.place_node(nodes[1], nodes[2]);
    placed = update();
    wanted = nodes;

    // More of them than there are numbers between two others.
    for(int i = 0; i < 80; i++)
    {
      const int32_t n = image();
      g.place_node(n, nodes.back());
      nodes.insert(nodes.end() - 1, n);
    }
    nodes.push_back(image());
    crowded = update();
    wantedCrowd = nodes;

    for(int32_t n : nodes)
      g.unregister_node(n);
    g.unregister_node(s);
    g.updateGraph();
    ran = true;
  });

  CHECK(start.size() == 3);
  CHECK(last.size() == 3);
  REQUIRE(ran);
  CHECK(placed == wanted);
  CHECK(crowded == wantedCrowd);
}

// What a thread asked for keeps its order, not what two threads did: the place
// of a node can be read from the queue before the node itself.
TEST_CASE(
    "a node placed from another thread than the one that made it",
    "[gfx][l3][incremental][gui]")
{
  using ids = std::vector<int32_t>;
  ids placed, wanted;

  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Gfx::DocumentPlugin>();
    auto& g = plug.context;
    auto& exec = plug.exec;

    auto sinkNode = std::make_unique<score::gfx::BackgroundNode>();
    sinkNode->shared_readback = std::make_shared<QRhiReadbackResult>();
    auto* sink = sinkNode.get();
    const auto image = [&] {
      return g.register_node(std::make_unique<score::gfx::ImagesNode>(doc->context()));
    };
    const int32_t first = image(), last = image();
    const int32_t s = g.register_node(std::move(sinkNode));
    g.updateGraph();

    // The thread that asks for the most is read first.
    const int32_t between = image();
    std::thread{[&] {
      g.place_node(between, last);
      for(int i = 0; i < 50; i++)
        g.place_node(last, last);
    }}.join();

    wanted = {first, between, last};
    ossia::audio_tick_state st{};
    exec.startTick(st);
    for(int32_t n : wanted)
      exec.setEdge(
          Gfx::port_index{n, 0}, Gfx::port_index{s, 0},
          Process::CableType::ImmediateGlutton);
    exec.endTick(st);
    g.updateGraph();
    for(auto* e : sink->input[0]->edges)
      placed.push_back(e->source->node->nodeId);

    for(int32_t n : {first, between, last, s})
      g.unregister_node(n);
    g.updateGraph();
  });

  REQUIRE(wanted.size() == 3);
  CHECK(placed == wanted);
}

// The gfx node of a process is replaced on the execution thread when its shader
// is edited: the process brought back has to be placed before the new one.
TEST_CASE(
    "a process brought back right after the edits of the next one are undone",
    "[gfx][l3][incremental][gui]")
{
  using ids = std::vector<int32_t>;
  ids before, after, wanted;

  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Gfx::DocumentPlugin>();
    auto& g = plug.context;
    auto& itv = score::test::gfxproc::base_interval(*doc);

    const auto source = [](int i) {
      return QStringLiteral(
                 "/*{ \"ISFVSN\": \"2.0\" }*/\n"
                 "void main() { gl_FragColor = vec4(%1. / 255.); }\n")
          .arg(i);
    };
    std::vector<Id<Process::ProcessModel>> processes;
    for(int i = 0; i < 3; i++)
    {
      const auto known = processes;
      REQUIRE(score::test::gfxproc::add_process(
          ctx, *doc, "74ca45ff-92c9-44a0-8f1a-754dea05ee1b", source(i)));
      for(auto& p : itv.processes)
        if(qobject_cast<Gfx::Filter::Model*>(&p) && !ossia::contains(known, p.id()))
          processes.push_back(p.id());
    }
    REQUIRE(processes.size() == 3);

    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    const auto runCommands = [&] {
      std::thread{[&] {
        ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
        exec.runAllCommands();
      }}.join();
    };
    exec.reload(true, itv);
    runCommands();

    auto sinkNode = std::make_unique<score::gfx::BackgroundNode>();
    sinkNode->shared_readback = std::make_shared<QRhiReadbackResult>();
    auto* sink = sinkNode.get();
    const int32_t s = g.register_node(std::move(sinkNode));

    // The nodes the processes have now, in their order in the interval
    const auto nodes = [&] {
      ids ret;
      const auto& running = exec.baseScenario()->baseInterval().processes();
      for(const auto& id : processes)
      {
        auto it = running.find(id);
        REQUIRE(it != running.end());
        auto* node = dynamic_cast<Gfx::gfx_exec_node*>(it->second->node.get());
        REQUIRE(node);
        ret.push_back(node->id);
      }
      return ret;
    };
    const auto drawn = [&] {
      ossia::audio_tick_state st{};
      plug.exec.startTick(st);
      for(int32_t n : nodes())
        plug.exec.setEdge(
            Gfx::port_index{n, 0}, Gfx::port_index{s, 0},
            Process::CableType::ImmediateGlutton);
      plug.exec.endTick(st);
      g.updateGraph();
      ids ret;
      for(auto* e : sink->input[0]->edges)
        ret.push_back(e->source->node->nodeId);
      return ret;
    };
    before = drawn();
    CHECK(before == nodes());

    CommandDispatcher<>{doc->context().commandStack}
        .submit<Scenario::Command::RemoveProcessFromInterval>(itv, processes[1]);
    runCommands();
    g.updateGraph();

    auto* next = qobject_cast<Gfx::Filter::Model*>(&itv.processes.at(processes[2]));
    REQUIRE(next);
    for(int i = 10; i < 15; i++)
    {
      auto program = next->program();
      program.fragment = source(i);
      CommandDispatcher<>{doc->context().commandStack}
          .submit(new Gfx::ChangeShader{*next, program, doc->context()});
    }
    runCommands();
    g.updateGraph();

    // The edits, then the removal: no command runs in between.
    for(int i = 0; i < 6; i++)
      doc->commandStack().undo();
    REQUIRE(itv.processes.find(processes[1]) != itv.processes.end());
    runCommands();

    after = drawn();
    wanted = nodes();

    exec.clear();
    g.unregister_node(s);
    g.updateGraph();
  });

  REQUIRE(before.size() == 3);
  CHECK(after == wanted);
}
