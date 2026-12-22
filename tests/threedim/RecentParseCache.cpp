// The parses a loader port shares between its runs: found again for a while,
// then let go of, with or without another use of the cache.

#include <Threedim/RecentParseCache.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <memory>
#include <string>

namespace
{
using Cache = Threedim::RecentParseCache<int>;
using namespace std::chrono_literals;

Cache::Key key(const char* name)
{
  return Cache::key(name, "bytes");
}
}

TEST_CASE("a parse is found again, then expires without a lookup", "[threedim][parse_cache]")
{
  Cache cache;
  auto data = std::make_shared<const int>(1);
  const std::weak_ptr<const int> alive = data;
  cache.store(key("a"), std::move(data), 100);
  REQUIRE(cache.find(key("a")));
  CHECK_FALSE(cache.find(key("b")));

  cache.expire(Cache::clock::now() + 10s);
  CHECK_FALSE(alive.expired());
  cache.expire(Cache::clock::now() + 31s);
  CHECK(alive.expired());
}

TEST_CASE("the application drops an expired parse by itself", "[threedim][parse_cache]")
{
  int argc = 1;
  char name[] = "test";
  char* argv[] = {name, nullptr};
  QCoreApplication app{argc, argv};

  Cache cache{20ms};
  // Twice: the timer runs again for what is stored after it fired.
  for(int i = 0; i < 2; i++)
  {
    CAPTURE(i);
    auto data = std::make_shared<const int>(i);
    const std::weak_ptr<const int> alive = data;
    cache.store(key("a"), std::move(data), 100);
    REQUIRE_FALSE(alive.expired());
    QElapsedTimer t;
    t.start();
    while(!alive.expired() && t.elapsed() < 5000)
      QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    CHECK(alive.expired());
  }
}

TEST_CASE("the parses kept fit in a budget of bytes", "[threedim][parse_cache]")
{
  Cache cache{30s, 1000};
  cache.store(key("a"), std::make_shared<const int>(1), 400);
  cache.store(key("b"), std::make_shared<const int>(2), 400);
  // The oldest goes to make room.
  cache.store(key("c"), std::make_shared<const int>(3), 500);
  CHECK_FALSE(cache.find(key("a")));
  CHECK(cache.find(key("b")));
  CHECK(cache.find(key("c")));

  // Larger than the budget: not kept, and nothing goes for it.
  auto data = std::make_shared<const int>(4);
  const std::weak_ptr<const int> alive = data;
  cache.store(key("d"), std::move(data), 1001);
  CHECK(alive.expired());
  CHECK(cache.find(key("b")));
  CHECK(cache.find(key("c")));
}
