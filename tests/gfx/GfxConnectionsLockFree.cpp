// The execution tells the renderer what is connected without ever waiting for
// it: publishing takes no mutex and, once the storage has been used, allocates
// nothing. Whatever is published while the renderer updates, the last set wins.
//
// Drives the real document GfxContext through GfxExecutionAction.

#include "../unit/AllocCounter.hpp"

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Gfx.hpp>

#include <Gfx/GfxApplicationPlugin.hpp>
#include <Gfx/GfxContext.hpp>
#include <Gfx/Graph/BackgroundNode.hpp>
#include <Gfx/Graph/ISFNode.hpp>
#include <Gfx/Settings/Model.hpp>

#include <core/document/Document.hpp>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <thread>
#include <vector>

#if defined(__linux__) && !defined(__SANITIZE_ADDRESS__) \
    && !defined(__SANITIZE_THREAD__)
#if defined(__has_feature)
#if !__has_feature(address_sanitizer) && !__has_feature(thread_sanitizer)
#define COUNT_MUTEXES 1
#endif
#else
#define COUNT_MUTEXES 1
#endif
#endif

namespace
{
constinit thread_local bool counting_mutexes = false;
constinit thread_local int locked_mutexes = 0;
}

#if defined(COUNT_MUTEXES)
#include <dlfcn.h>
#include <pthread.h>

extern "C" __attribute__((visibility("default"))) int
pthread_mutex_lock(pthread_mutex_t* m) noexcept
{
  using fun = int (*)(pthread_mutex_t*);
  static std::atomic<fun> next{};
  auto f = next.load(std::memory_order_relaxed);
  if(!f)
  {
    f = reinterpret_cast<fun>(dlsym(RTLD_NEXT, "pthread_mutex_lock"));
    next.store(f, std::memory_order_relaxed);
  }
  if(counting_mutexes)
    locked_mutexes++;
  return f(m);
}
#endif

namespace
{
using pi = Gfx::port_index;
constexpr auto cable = Process::CableType::ImmediateGlutton;

void publish(Gfx::GfxExecutionAction& exec, const std::vector<Gfx::EdgeSpec>& es)
{
  const ossia::audio_tick_state st{};
  exec.startTick(st);
  for(const auto& e : es)
    exec.setEdge(e.first, e.second, e.type);
  exec.endTick(st);
}
}

TEST_CASE(
    "publishing connections takes no lock and does not allocate",
    "[gfx][incremental][realtime]")
{
  int locks = -1, allocations = -1, control = -1;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& exec = doc->context().plugin<Gfx::DocumentPlugin>().exec;

    std::vector<Gfx::EdgeSpec> direct, through;
    for(int i = 0; i < 64; i++)
    {
      direct.push_back({pi{1000 + i, 0}, pi{3000 + i, 0}, cable});
      through.push_back({pi{1000 + i, 0}, pi{2000 + i, 0}, cable});
      through.push_back({pi{2000 + i, 0}, pi{3000 + i, 0}, cable});
    }

    std::thread audio{[&] {
      for(int i = 0; i < 4; i++)
      {
        publish(exec, direct);
        publish(exec, through);
      }

      counting_mutexes = true;
      {
        std::mutex m;
        std::lock_guard l{m};
      }
      control = std::exchange(locked_mutexes, 0);

      alloc_counter::scope scope;
      for(int i = 0; i < 100; i++)
      {
        publish(exec, direct);
        publish(exec, through);
      }
      allocations = scope.allocations();
      locks = locked_mutexes;
      counting_mutexes = false;
    }};
    audio.join();
    publish(exec, {});
  });

#if defined(COUNT_MUTEXES)
  REQUIRE(control == 1);
  CHECK(locks == 0);
#endif
  CHECK(allocations == 0);
}

TEST_CASE(
    "connections published while the renderer updates end up as the last set",
    "[gfx][incremental][realtime]")
{
  std::string skip, error;
  std::array<int, 4> last_magenta{-1, -1, -1, -1}, last_green{-1, -1, -1, -1};
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& app) {
    auto& settings = app.settings<Gfx::Settings::Model>();
    settings.setVSync(false);
    settings.setGraphicsApi(Gfx::Settings::GraphicsApis{}.OpenGL);
    std::string probed;
    if(!score::test::gfx::probe_api(score::gfx::OpenGL, probed))
    {
      skip = "no OpenGL";
      return;
    }

    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Gfx::DocumentPlugin>();
    auto& g = plug.context;

    const auto build = [&](const char* file) {
      auto b = score::test::gfx::make_isf_node(
          QStringLiteral(GFX_TEST_CORPUS_DIR "/") + QString::fromUtf8(file));
      if(!b.node)
        error = b.error;
      return std::move(b.node);
    };
    auto magenta = build("isf-solid-color.fs");
    auto green = build("isf-solid-green.fs");
    if(!magenta || !green)
      return;
    auto sinkOwned = std::make_unique<score::gfx::BackgroundNode>();
    sinkOwned->shared_readback = std::make_shared<QRhiReadbackResult>();
    sinkOwned->setSize(QSize{16, 16});
    auto* sink = sinkOwned.get();

    const int32_t m = g.register_node(std::move(magenta));
    const int32_t gr = g.register_node(std::move(green));
    const int32_t s = g.register_node(std::move(sinkOwned));
    const std::vector<Gfx::EdgeSpec> a{{pi{m, 0}, pi{s, 0}, cable}};
    const std::vector<Gfx::EdgeSpec> b{{pi{gr, 0}, pi{s, 0}, cable}};

    const auto race = [&](const auto& first, const auto& last) -> std::array<int, 4> {
      std::atomic_bool done{};
      std::thread audio{[&] {
        for(int i = 0; i < 2000; i++)
        {
          publish(plug.exec, first);
          publish(plug.exec, last);
        }
        done = true;
      }};
      while(!done)
        g.updateGraph();
      audio.join();
      g.renderFrames(2);

      const auto& rb = *sink->shared_readback;
      score::test::gfx::ReadbackImage img;
      img.width = rb.pixelSize.width();
      img.height = rb.pixelSize.height();
      img.bytes = rb.data;
      if(!img.valid())
        return {-1, -1, -1, -1};
      const auto px = img.at(8, 8);
      return {px[0], px[1], px[2], px[3]};
    };
    last_magenta = race(b, a);
    last_green = race(a, b);

    publish(plug.exec, {});
    g.unregister_node(s);
    g.unregister_node(gr);
    g.unregister_node(m);
    g.renderFrames(1);
  });
  if(!skip.empty())
    SKIP(skip);
  REQUIRE(error.empty());

  CHECK(last_magenta[0] > 200);
  CHECK(last_magenta[1] < 50);
  CHECK(last_green[0] < 50);
  CHECK(last_green[1] > 200);
}
