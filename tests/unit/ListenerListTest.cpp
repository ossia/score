// The list of a device's value listeners: called from device threads and the
// audio thread without waiting, while the GUI connects, disconnects and
// destroys listeners.

#include <Device/Protocol/ListenerList.hpp>

#include <catch2/catch_all.hpp>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <vector>

namespace
{
using List = Device::ListenerList<const int&>;
using namespace std::chrono_literals;

struct Listener
{
  // Written by the calls: a call into a destroyed listener is a heap
  // use-after-free for ASan and a race with its destruction for TSan
  std::vector<std::atomic_int> seen = std::vector<std::atomic_int>(16);
  std::atomic_bool retired{false};
  std::atomic_int calls{0};
  std::atomic_int lateCalls{0};
  void on(const int& v)
  {
    if(retired.load())
      lateCalls++;
    seen[std::size_t(v) % seen.size()]++;
    calls++;
  }
};

//! Stays inside its call until told to leave
struct Blocking
{
  std::atomic_bool inside{false};
  std::atomic_bool leave{false};
  std::atomic_int calls{0};
  void on(const int&)
  {
    calls++;
    inside = true;
    while(!leave.load())
      std::this_thread::yield();
    inside = false;
  }
};

struct Counting
{
  std::atomic_int calls{0};
  void on(const int&) { calls++; }
};

template <typename F>
bool eventually(F f, std::chrono::milliseconds limit = 5s)
{
  const auto end = std::chrono::steady_clock::now() + limit;
  while(!f())
  {
    if(std::chrono::steady_clock::now() > end)
      return false;
    std::this_thread::yield();
  }
  return true;
}
}

TEST_CASE("A listener is connected once and disconnected once", "[device][listeners]")
{
  List list;
  Counting a, b;
  const auto la = List::make<&Counting::on>(a);
  const auto lb = List::make<&Counting::on>(b);
  CHECK(list.empty());
  CHECK(list.connect(la));
  CHECK(!list.connect(la));
  CHECK(list.connect(lb));
  list(1);
  CHECK(a.calls == 1);
  CHECK(b.calls == 1);

  CHECK(list.disconnect(la));
  CHECK(!list.disconnect(la));
  list(2);
  CHECK(a.calls == 1);
  CHECK(b.calls == 2);
  // No call in flight: nothing to wait for
  CHECK(list.quiescent());

  CHECK(list.disconnect(lb));
  CHECK(list.empty());
  list(3);
  CHECK(b.calls == 2);
}

TEST_CASE(
    "A listener disconnected while a call runs it is waited for without blocking "
    "the other calls",
    "[device][listeners][threads]")
{
  List list;
  Blocking blocking;
  Counting counting;
  list.connect(List::make<&Blocking::on>(blocking));
  list.connect(List::make<&Counting::on>(counting));

  std::thread stuck{[&] { list(0); }};
  REQUIRE(eventually([&] { return blocking.inside.load(); }));

  // The owner stops the listener; the call in flight still runs it
  list.disconnect(List::make<&Blocking::on>(blocking));
  CHECK(!list.quiescent());

  // Other threads keep calling meanwhile: they neither wait nor reach it
  std::atomic_bool run{true};
  std::atomic_int done{0};
  std::vector<std::thread> callers;
  for(int i = 0; i < 3; i++)
    callers.emplace_back([&] {
      while(run.load())
      {
        list(1);
        done++;
      }
    });
  REQUIRE(eventually([&] { return done.load() > 1000; }));
  CHECK(blocking.calls == 1);
  for(int i = 0; i < 100; i++)
    CHECK(!list.quiescent());

  // Once it returns, the owner sees it, while the others keep calling
  blocking.leave = true;
  CHECK(eventually([&] { return list.quiescent(); }));
  CHECK(!blocking.inside.load());
  run = false;
  for(auto& t : callers)
    t.join();
  stuck.join();
  CHECK(blocking.calls == 1);
  CHECK(counting.calls.load() >= 1000);
}

TEST_CASE(
    "Listeners connected, disconnected and destroyed while threads call them are "
    "never called once disconnecting has been waited for",
    "[device][listeners][threads]")
{
  List list;
  std::atomic_bool run{true};
  std::atomic_int64_t calls{0};
  std::vector<std::thread> callers;
  for(int i = 0; i < 4; i++)
    callers.emplace_back([&, i] {
      int v = i;
      while(run.load())
      {
        list(v++);
        calls++;
      }
    });

  // A few that stay connected all along, so that the lists are never trivial
  std::vector<std::unique_ptr<Listener>> stable;
  for(int i = 0; i < 3; i++)
  {
    stable.push_back(std::make_unique<Listener>());
    list.connect(List::make<&Listener::on>(*stable.back()));
  }

  int lateCalls = 0;
  for(int k = 0; k < 2000; k++)
  {
    auto l = std::make_unique<Listener>();
    const auto ll = List::make<&Listener::on>(*l);
    list.connect(ll);
    // Let some calls reach it now and then
    if(k % 64 == 0)
    {
      const int64_t c = calls.load();
      eventually([&] { return calls.load() > c + 8; }, 100ms);
    }
    list.disconnect(ll);
    if(k % 2)
      list.synchronize();
    else
      while(!list.quiescent())
        std::this_thread::yield();
    l->retired = true;
    // Calls that start now cannot reach it
    const int64_t c = calls.load();
    eventually([&] { return calls.load() > c + 4; }, 100ms);
    lateCalls += l->lateCalls.load();
  }
  CHECK(lateCalls == 0);

  run = false;
  for(auto& t : callers)
    t.join();
  for(auto& l : stable)
    CHECK(l->calls.load() > 0);
}

TEST_CASE(
    "A call that runs all along does not keep the owner from seeing older calls end",
    "[device][listeners][threads]")
{
  // Threads calling back to back keep one counter or the other busy: the owner
  // must still see the calls that could reach a disconnected listener end
  List list;
  Counting counting;
  list.connect(List::make<&Counting::on>(counting));
  std::atomic_bool run{true};
  std::vector<std::thread> callers;
  for(int i = 0; i < 4; i++)
    callers.emplace_back([&] {
      while(run.load())
        list(0);
    });
  REQUIRE(eventually([&] { return counting.calls.load() > 1000; }));

  for(int k = 0; k < 200; k++)
  {
    Counting other;
    list.connect(List::make<&Counting::on>(other));
    list.disconnect(List::make<&Counting::on>(other));
    const auto t0 = std::chrono::steady_clock::now();
    list.synchronize();
    CHECK(std::chrono::steady_clock::now() - t0 < 1s);
  }
  run = false;
  for(auto& t : callers)
    t.join();
}
