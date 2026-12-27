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

// The frees of some objects, by the thread that watches them: every operator
// new and delete is replaced (in this test binary only).
namespace freed
{
inline constinit thread_local bool watching = false;
inline std::array<std::atomic<const void*>, 32> watched{};
inline std::atomic<int> hits{0};

inline void note(void* p) noexcept
{
  if(!watching || !p)
    return;
  for(auto& w : watched)
    if(w.load(std::memory_order_relaxed) == p)
      hits.fetch_add(1, std::memory_order_relaxed);
}
inline void* allocate(std::size_t n) noexcept
{
  return std::malloc(n ? n : 1);
}
inline void* allocate(std::size_t n, std::align_val_t al) noexcept
{
  auto a = std::max(static_cast<std::size_t>(al), sizeof(void*));
  n = ((n ? n : 1) + a - 1) / a * a;
#if defined(_WIN32)
  return _aligned_malloc(n, a);
#else
  return std::aligned_alloc(a, n);
#endif
}
inline void release(void* p) noexcept
{
  note(p);
  std::free(p);
}
inline void release_aligned(void* p) noexcept
{
  note(p);
#if defined(_WIN32)
  _aligned_free(p);
#else
  std::free(p);
#endif
}
}

// clang-format off
void* operator new(std::size_t n)
{ if(void* p = freed::allocate(n)) return p; throw std::bad_alloc{}; }
void* operator new[](std::size_t n)
{ if(void* p = freed::allocate(n)) return p; throw std::bad_alloc{}; }
void* operator new(std::size_t n, const std::nothrow_t&) noexcept { return freed::allocate(n); }
void* operator new[](std::size_t n, const std::nothrow_t&) noexcept { return freed::allocate(n); }
void* operator new(std::size_t n, std::align_val_t al)
{ if(void* p = freed::allocate(n, al)) return p; throw std::bad_alloc{}; }
void* operator new[](std::size_t n, std::align_val_t al)
{ if(void* p = freed::allocate(n, al)) return p; throw std::bad_alloc{}; }
void* operator new(std::size_t n, std::align_val_t al, const std::nothrow_t&) noexcept
{ return freed::allocate(n, al); }
void* operator new[](std::size_t n, std::align_val_t al, const std::nothrow_t&) noexcept
{ return freed::allocate(n, al); }
void operator delete(void* p) noexcept { freed::release(p); }
void operator delete[](void* p) noexcept { freed::release(p); }
void operator delete(void* p, std::size_t) noexcept { freed::release(p); }
void operator delete[](void* p, std::size_t) noexcept { freed::release(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { freed::release(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { freed::release(p); }
void operator delete(void* p, std::align_val_t) noexcept { freed::release_aligned(p); }
void operator delete[](void* p, std::align_val_t) noexcept { freed::release_aligned(p); }
void operator delete(void* p, std::size_t, std::align_val_t) noexcept { freed::release_aligned(p); }
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept { freed::release_aligned(p); }
void operator delete(void* p, std::align_val_t, const std::nothrow_t&) noexcept { freed::release_aligned(p); }
void operator delete[](void* p, std::align_val_t, const std::nothrow_t&) noexcept { freed::release_aligned(p); }
// clang-format on

namespace
{
std::size_t watchPorts(const ossia::graph_node& node)
{
  for(auto& w : freed::watched)
    w = nullptr;
  std::size_t k = 0;
  for(auto* p : node.root_inputs())
    freed::watched.at(k++) = dynamic_cast<const void*>(p);
  for(auto* p : node.root_outputs())
    freed::watched.at(k++) = dynamic_cast<const void*>(p);
  freed::hits = 0;
  return k;
}

//! The pending execution commands, run as the audio thread runs them; each
//! is kept afterwards, as the tick hands it to the GC queue. Returns how many
//! of the watched objects they freed.
int runExecFreeing(Execution::DocumentPlugin& plug)
{
  freed::hits = 0;
  std::vector<Execution::ExecutionCommand> retired;
  ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
  Execution::ExecutionCommand c;
  while(plug.context().executionQueue.try_dequeue(c))
  {
    freed::watching = true;
    c();
    freed::watching = false;
    retired.push_back(std::move(c));
  }
  ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  return freed::hits.exchange(0);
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
    freed::watching = true;
    for(int i = 0; i < 8 && !weak.expired(); i++)
    {
      plug.contextData()->processEditCommands();
      QCoreApplication::processEvents();
    }
    freed::watching = false;
    CHECK(weak.expired());
    CHECK(freed::hits.exchange(0) == int(ports));
    for(auto& w : freed::watched)
      w = nullptr;

    plug.clear();
  });
}
