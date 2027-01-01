// A file asked by several objects at once is parsed once, and its result is
// shared for as long as somebody holds it.

#include <Threedim/SharedParses.hpp>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace
{
using Parses = Threedim::SharedParses<std::string, int>;
}

TEST_CASE("a parse is shared while somebody holds it", "[threedim][shared_parses]")
{
  Parses parses;
  int made = 0;
  const auto parse = [&] { return std::make_shared<const int>(++made); };

  auto a = parses.get("a", parse);
  CHECK(parses.get("a", parse) == a);
  CHECK(made == 1);
  CHECK(*parses.get("b", parse) == 2);

  // Nothing is kept alive here.
  const std::weak_ptr<const int> alive = a;
  a.reset();
  CHECK(alive.expired());
  CHECK(*parses.get("a", parse) == 3);
}

TEST_CASE("two threads that ask for a file parse it once", "[threedim][shared_parses]")
{
  Parses parses;
  std::atomic<int> made{0}, started{0};
  std::vector<std::shared_ptr<const int>> got(4);
  std::vector<std::thread> threads;
  for(auto& result : got)
    threads.emplace_back([&] {
      started++;
      result = parses.get("a", [&] {
        // Long enough for the others to be there.
        while(started < 4)
          std::this_thread::yield();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        return std::make_shared<const int>(++made);
      });
    });
  for(auto& t : threads)
    t.join();
  CHECK(made == 1);
  for(const auto& result : got)
  {
    REQUIRE(result);
    CHECK(result == got[0]);
  }
}

TEST_CASE("a parse that fails or is given up leaves the others to try", "[threedim][shared_parses]")
{
  Parses parses;
  std::atomic<bool> first_runs{false}, second_asks{false};
  std::shared_ptr<const int> given_up;
  std::thread first{[&] {
    given_up = parses.get("a", [&]() -> std::shared_ptr<const int> {
      first_runs = true;
      while(!second_asks)
        std::this_thread::yield();
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      return nullptr;
    });
  }};
  while(!first_runs)
    std::this_thread::yield();
  second_asks = true;
  const auto result = parses.get("a", [] { return std::make_shared<const int>(7); });
  first.join();
  CHECK_FALSE(given_up);
  REQUIRE(result);
  CHECK(*result == 7);

  // The same after an exception.
  CHECK_THROWS(parses.get("b", []() -> std::shared_ptr<const int> {
    throw std::runtime_error("damaged");
  }));
  CHECK(parses.get("b", [] { return std::make_shared<const int>(8); }));
}
