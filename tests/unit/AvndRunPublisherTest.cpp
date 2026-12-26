#include <AvndDevices/RunPublisher.hpp>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace std::chrono_literals;
using run = std::vector<int>;

namespace
{
struct device
{
  std::mutex mutex;
  oscr::run_publisher<run> runs;
  std::vector<run> published;

  void input(int v, auto&& on_run)
  {
    {
      std::lock_guard l{mutex};
      runs.add(run{v, v + 1000, v + 2000});
    }
    runs.publish(mutex, [&](run& r) {
      published.push_back(r);
      on_run(r);
    });
  }
  void input(int v)
  {
    input(v, [](run&) {});
  }
};
}

TEST_CASE("Avnd run publisher: a run left to a busy publisher keeps all its outputs", "[avnd][device]")
{
  device d;
  std::atomic_bool in_first{false}, release{false};
  std::thread first{[&] {
    d.input(0, [&](run& r) {
      if(r[0] != 0)
        return;
      in_first = true;
      while(!release)
        std::this_thread::yield();
    });
  }};
  while(!in_first)
    std::this_thread::yield();
  for(int i = 1; i <= 10; i++)
    d.input(i);
  release = true;
  first.join();

  REQUIRE(d.published.size() == 11);
  for(int i = 0; i <= 10; i++)
    CHECK(d.published[i] == run{i, i + 1000, i + 2000});
}

TEST_CASE("Avnd run publisher: a listener can start a run again", "[avnd][device]")
{
  device d;
  std::function<void(run&)> again = [&](run& r) {
    if(r[0] < 5)
      d.input(r[0] + 1, again);
  };
  d.input(0, again);
  REQUIRE(d.published.size() == 6);
  for(int i = 0; i <= 5; i++)
    CHECK(d.published[i][0] == i);
}

TEST_CASE("Avnd run publisher: a listener that throws does not stop publishing", "[avnd][device]")
{
  device d;
  CHECK_THROWS(d.input(0, [](run&) { throw std::runtime_error{"listener"}; }));
  d.input(1);
  REQUIRE(d.published.size() == 2);
  CHECK(d.published[1][0] == 1);
}

TEST_CASE("Avnd run publisher: past its limit the oldest waiting runs are dropped", "[avnd][device]")
{
  device d;
  const auto n = oscr::run_publisher<run>::max_pending + 10;
  {
    std::lock_guard l{d.mutex};
    for(std::size_t i = 0; i < n; i++)
      d.runs.add(run{int(i)});
  }
  d.input(int(n));
  REQUIRE(d.published.size() == oscr::run_publisher<run>::max_pending);
  CHECK(d.published.front()[0] == 11);
  CHECK(d.published.back()[0] == int(n));
}
