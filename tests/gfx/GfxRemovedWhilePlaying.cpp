// A gfx process removed while playing: the ports of its node are freed with
// the node, on the UI thread, not by the commands that run on audio.

#include <Process/ExecutionCommand.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>

#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Gfx/Text/Process.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/document/Document.hpp>

#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/detail/thread.hpp>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Project.hpp>

#include <array>
#include <atomic>
#include <cstdlib>
#include <new>
#include <vector>

// The frees of the ports, by the thread that watches them: every operator
// new and delete is replaced, in this test binary only
#include "../unit/AllocCounter.hpp"

namespace
{
std::size_t watchPorts(const ossia::graph_node& node)
{
  for(auto& w : alloc_counter::watched)
    w = nullptr;
  std::size_t k = 0;
  for(auto* p : node.root_inputs())
    alloc_counter::watched.at(k++) = dynamic_cast<const void*>(p);
  for(auto* p : node.root_outputs())
    alloc_counter::watched.at(k++) = dynamic_cast<const void*>(p);
  alloc_counter::watched_frees = 0;
  return k;
}

//! The pending execution commands, run as the audio thread runs them; each
//! is kept afterwards, as the tick hands it to the GC queue. Returns how many
//! of the watched objects they freed.
int runExecFreeing(Execution::DocumentPlugin& plug)
{
  alloc_counter::watched_frees = 0;
  std::vector<Execution::ExecutionCommand> retired;
  ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
  Execution::ExecutionCommand c;
  while(plug.context().executionQueue.try_dequeue(c))
  {
    alloc_counter::watching = true;
    c();
    alloc_counter::watching = false;
    retired.push_back(std::move(c));
  }
  ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  return alloc_counter::watched_frees.exchange(0);
}
}

TEST_CASE(
    "Gfx processes: removed while playing, their ports are freed off the audio thread",
    "[gfx][execution][rt]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& itv = score::test::base_interval(*doc);
    auto add = new Scenario::Command::AddOnlyProcessToInterval{
        itv, Metadata<ConcreteKey_k, Gfx::Text::Model>::get(), {}, QPointF{}};
    CommandDispatcher<>{doc->context().commandStack}.submit(add);
    const auto id = add->processId();
    REQUIRE(itv.processes.find(id) != itv.processes.end());

    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, score::test::base_interval(*doc));
    score::test::run_exec(plug);
    REQUIRE(plug.baseScenario());

    auto& comps = plug.baseScenario()->baseInterval().processes();
    auto it = comps.find(id);
    REQUIRE(it != comps.end());
    std::shared_ptr<ossia::graph_node> node = it->second->node;
    REQUIRE(node);
    const std::size_t ports = watchPorts(*node);
    REQUIRE(ports == 9);
    std::weak_ptr<ossia::graph_node> weak = node;
    node.reset();

    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Scenario::Command::RemoveProcessFromInterval{
            score::test::base_interval(*doc), id});
    CHECK(comps.find(id) == comps.end());

    // The commands take the node out of the graph on audio: no port freed there
    CHECK(runExecFreeing(plug) == 0);
    if(auto n = weak.lock())
    {
      CHECK(n->root_inputs().size() == 8);
      CHECK(n->root_outputs().size() == 1);
    }

    // The GC queue releases the node on the UI thread, and its ports with it
    alloc_counter::watching = true;
    for(int i = 0; i < 8 && !weak.expired(); i++)
    {
      plug.contextData()->processEditCommands();
      QCoreApplication::processEvents();
    }
    alloc_counter::watching = false;
    CHECK(weak.expired());
    CHECK(alloc_counter::watched_frees.exchange(0) == int(ports));
    for(auto& w : alloc_counter::watched)
      w = nullptr;

    plug.clear();
  });
}
