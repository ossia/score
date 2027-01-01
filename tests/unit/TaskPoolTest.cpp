// score::TaskPool: the jobs that keep their thread for seconds have their own
// pool. As many of them as can be do not keep a short job of the shared pool,
// such as the writing of an audio recording, waiting.

#include <score/tools/ThreadPool.hpp>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <future>
#include <latch>
#include <memory>

TEST_CASE("long tasks do not hold the shared task pool", "[tools][taskpool]")
{
  const int threads = score::TaskPool::longTaskThreads();
  REQUIRE(threads >= 1);
  REQUIRE(threads <= 4);

  auto started = std::make_shared<std::latch>(threads);
  auto release = std::make_shared<std::promise<void>>();
  std::shared_future<void> blocked = release->get_future().share();
  auto done = std::make_shared<std::latch>(2 * threads);
  // Every thread of the pool busy, and as many jobs waiting behind.
  for(int i = 0; i < 2 * threads; i++)
    score::TaskPool::longTasks().post([i, threads, started, done, blocked] {
      if(i < threads)
        started->count_down();
      blocked.wait();
      done->count_down();
    });
  started->wait();

  auto ran = std::make_shared<std::promise<void>>();
  auto result = ran->get_future();
  score::TaskPool::instance().post([ran] { ran->set_value(); });
  CHECK(result.wait_for(std::chrono::seconds(10)) == std::future_status::ready);

  release->set_value();
  done->wait();
}
