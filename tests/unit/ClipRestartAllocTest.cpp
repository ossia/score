// A row of 32 clips launched in one buffer over another one that plays, each
// started again twice in it: nothing is allocated on the audio thread.
#include <Dataflow/ClipSession.hpp>

#include <ossia/detail/lockfree_queue.hpp>

#include "AllocCounter.hpp"

#include <atomic>
#include <chrono>
#include <iostream>
#include <thread>

using namespace clip_session;

#if defined(__GLIBC__) && !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
#if defined(__has_feature)
#if !__has_feature(address_sanitizer) && !__has_feature(thread_sanitizer)
#define COUNT_POSIX_MEMALIGN 1
#endif
#else
#define COUNT_POSIX_MEMALIGN 1
#endif
#endif
#if defined(COUNT_POSIX_MEMALIGN)
// What RubberBand allocates its buffers with.
extern "C" void* __libc_memalign(std::size_t, std::size_t);
extern "C" int posix_memalign(void** p, std::size_t al, std::size_t n) noexcept
{
  alloc_counter::detail::note(n);
  *p = __libc_memalign(al, n);
  return *p ? 0 : 12;
}
#endif

namespace
{
constexpr int row = 32;

std::shared_ptr<nodes::midi> make_midi_node()
{
  auto midi = std::make_shared<nodes::midi>(16);
  nodes::midi::note_set notes;
  for(int i = 0; i < 16; i++)
    notes.insert({samples(i * 50), samples(i % 2 ? 20 : 4000), uint8_t(40 + i), 100});
  midi->set_notes(std::move(notes));
  return midi;
}

struct rows
{
  std::unique_ptr<session> s = std::make_unique<session>();
  std::vector<time_interval*> clips[2];
  std::vector<std::shared_ptr<audio_sink>> audio;
  std::vector<std::shared_ptr<midi_sink>> midi;

  explicit rows(std::initializer_list<audio_stretch_mode> modes, bool with_midi)
  {
    const auto sound = make_sound(rate);
    s->sc->set_execution_mode(scenario_execution_mode::exclusive_groups);
    for(auto& clip_row : clips)
      for(int i = 0; i < row; i++)
      {
        time_interval* itv{};
        if(with_midi && i % 2)
        {
          itv = &s->add_interval();
          midi.push_back(s->add_midi(*itv, make_midi_node()));
          midi.back()->out.reserve(100000);
        }
        else
        {
          const auto mode = modes.begin()[(i / 2) % modes.size()];
          const auto c = s->add_clip(make_sound_node(sound, mode, 97.));
          audio.push_back(c.sink);
          audio.back()->out.reserve(100000);
          itv = c.itv;
        }
        itv->exclusive_group = i;
        clip_row.push_back(itv);
      }
  }

  void launch(int r, int64_t date)
  {
    for(auto* itv : clips[r])
      s->sc->request_start_interval_at(*itv, samples(date));
  }

  void restart(int r)
  {
    const auto t = s->now;
    launch(r, t + 100);
    launch(r, t + 230);
    launch(r, t + 390);
  }
};
}

TEST_CASE("A row of 32 clips restarted twice allocates nothing", "[restart][realtime]")
{
  rows r{{audio_stretch_mode::None, audio_stretch_mode::Repitch}, true};
  auto& s = *r.s;
  s.start();
  // The audio buffers get their size as the clips play, and go from a node to
  // another.
  for(int i = 0; i < 24; i++)
  {
    r.restart(i % 2);
    s.tick();
    s.tick();
  }

  for(int i : {0, 1, 1, 0})
  {
    int allocations{}, frees{};
    {
      alloc_counter::scope scope;
      r.restart(i);
      s.tick();
      s.tick();
      allocations = scope.allocations();
      frees = scope.frees();
    }
    CHECK(allocations == 0);
    CHECK(frees == 0);
    for(auto* itv : r.clips[i])
    {
      CHECK(itv->running());
      // From 390 in the first buffer.
      CHECK(itv->get_date() == samples(2 * frames - 390));
    }
    for(auto* itv : r.clips[1 - i])
      CHECK_FALSE(itv->running());
  }
  s.sc->stop();
}

TEST_CASE("Gates of a row of 32 clips in one buffer allocate nothing", "[restart][realtime]")
{
  rows r{{audio_stretch_mode::None}, true};
  auto& s = *r.s;
  s.start();
  for(int i = 0; i < 24; i++)
  {
    r.restart(i % 2);
    s.tick();
  }
  int allocations{};
  {
    alloc_counter::scope scope;
    const auto t = s.now;
    for(int k = 0; k < 3; k++)
    {
      r.launch(0, t + 100 + 120 * k);
      for(auto* itv : r.clips[0])
        s.sc->request_stop_interval_at(*itv, samples(t + 160 + 120 * k));
    }
    s.tick();
    allocations = scope.allocations();
  }
  CHECK(allocations == 0);
  for(auto* itv : r.clips[0])
  {
    CHECK_FALSE(itv->running());
    CHECK_FALSE(s.sc->stop_pending(*itv));
  }
  s.sc->stop();
}

#if defined(OSSIA_ENABLE_RUBBERBAND)
namespace
{
struct spare_row
{
  std::unique_ptr<session> s = std::make_unique<session>();
  std::vector<std::shared_ptr<nodes::sound_ref>> sounds;
  std::vector<session::clip> clips;

  spare_row(const audio_array& sound, audio_stretch_mode mode, int count, bool prepare)
  {
    spare_queue::reset();
    for(int i = 0; i < count; i++)
    {
      auto n = make_sound_node(sound, mode, 97.);
      n->m_resampler.make_restartable(&spare_queue::post, rate);
      if(prepare)
        n->prepare_start(120., {&s->e});
      clips.push_back(s->add_clip(n));
      clips.back().sink->out.reserve(200 * frames);
      sounds.push_back(std::move(n));
    }
  }
  void launch(int64_t date)
  {
    for(auto& c : clips)
      s->sc->request_start_interval_at(*c.itv, samples(date));
  }
  uint32_t taken() const
  {
    uint32_t n{};
    for(auto& snd : sounds)
      n += snd->m_resampler.spare()->taken;
    return n;
  }
  uint32_t missed() const
  {
    uint32_t n{};
    for(auto& snd : sounds)
      n += snd->m_resampler.spare()->missed;
    return n;
  }
};

//! What a new clip launched at `from` plays. The finer engine depends on how
//! much is read at once, thus on where in a buffer it starts.
std::vector<double>
new_clip(const audio_array& sound, audio_stretch_mode mode, int64_t length, int64_t from)
{
  auto s = std::make_unique<session>();
  const auto c = s->add_clip(make_sound_node(sound, mode, 97.));
  s->start();
  s->launch(*c.itv, from);
  s->tick_to(length);
  s->sc->stop();
  return {c.sink->out.begin() + from, c.sink->out.end()};
}

constexpr audio_stretch_mode stretched[]{
    audio_stretch_mode::RubberBandStandard, audio_stretch_mode::RubberBandStandardHQ};
}

TEST_CASE("A row of 32 stretched clips restarts on stretchers made ready", "[restart][realtime]")
{
  const auto sound = make_sound(4 * rate);
  for(auto mode : stretched)
  {
    INFO("mode " << int(mode));
    const auto expected = new_clip(sound, mode, 20 * frames, 123);
    spare_row r{sound, mode, row, true};
    auto& s = *r.s;
    spare_queue::run();
    s.start();
    s.tick();
    r.launch(s.now + 10);
    s.tick();
    s.tick();
    CHECK(r.missed() == 0);
    CHECK(r.taken() == 0);
    // Everything in the graph gets its size.
    s.tick_to(30 * frames);

    for(int k = 0; k < 3; k++)
    {
      s.tick_to(s.now + 5 * frames);
      spare_queue::run();
      const auto at = s.now + 123;
      int allocations{}, frees{};
      {
        alloc_counter::scope scope;
        r.launch(at);
        s.tick();
        allocations = scope.allocations();
        frees = scope.frees();
      }
      CHECK(allocations == 0);
      CHECK(frees == 0);
      CHECK(r.taken() == uint32_t(row * (k + 1)));
      CHECK(r.missed() == 0);

      s.tick_to(s.now + 10 * frames);
      int64_t differs = -1;
      for(auto& c : r.clips)
        for(std::size_t i = at; i < c.sink->out.size() && differs < 0; i++)
          if(c.sink->out[i] != expected[i - at])
            differs = int64_t(i - at);
      CHECK(differs == -1);
    }
    s.sc->stop();
  }
}

TEST_CASE("Without a stretcher ready, a restart still sounds, and is counted", "[restart]")
{
  const auto sound = make_sound(4 * rate);
  const auto mode = audio_stretch_mode::RubberBandStandard;
  const auto check = [&](session::clip& c, int64_t from, int64_t to) {
    const auto expected = new_clip(sound, mode, 12 * frames, from % frames);
    int64_t differs = -1;
    for(int64_t i = from; i < to && differs < 0; i++)
      if(c.sink->out[i] != expected[i - from])
        differs = i - from;
    CHECK(differs == -1);
  };

  spare_row r{sound, mode, 1, false};
  auto& s = *r.s;
  s.start();
  s.launch(*r.clips[0].itv, 0);
  s.tick_to(5 * frames);
  CHECK(r.missed() == 1);
  spare_queue::run();

  // Three in a buffer: one was ready.
  for(int at : {100, 230, 390})
    s.launch(*r.clips[0].itv, 5 * frames + at);
  s.tick();
  CHECK(r.taken() == 1);
  CHECK(r.missed() == 3);
  CHECK(spare_queue::queue.size() == 1);
  spare_queue::run();
  s.tick_to(10 * frames);
  check(r.clips[0], 5 * frames + 390, 10 * frames);

  // The queue is full at the restart: it is asked for again later.
  spare_queue::full = true;
  s.launch(*r.clips[0].itv, 10 * frames + 50);
  s.tick_to(12 * frames);
  CHECK(r.taken() == 2);
  CHECK(spare_queue::queue.empty());
  spare_queue::full = false;
  s.tick_to(60 * frames);
  CHECK(spare_queue::queue.size() == 1);
  spare_queue::run();
  s.launch(*r.clips[0].itv, 60 * frames + 50);
  s.tick_to(70 * frames);
  CHECK(r.taken() == 3);
  CHECK(r.missed() == 3);
  check(r.clips[0], 60 * frames + 50, 70 * frames);
  s.sc->stop();
}

TEST_CASE("After a change of tempo the stretcher is made ready again", "[restart]")
{
  const auto sound = make_sound(8 * rate);
  for(auto mode : stretched)
    for(double speed : {0.6, 1.6})
    {
      INFO("mode " << int(mode) << " speed " << speed);
      const auto render = [&](bool spare) {
        spare_queue::reset();
        auto s = std::make_unique<session>();
        auto n = make_sound_node(sound, mode, 97.);
        if(spare)
          n->m_resampler.make_restartable(&spare_queue::post, rate);
        const auto c = s->add_clip(n);
        const auto fresh = s->add_clip(make_sound_node(sound, mode, 97.));
        fresh.itv->set_speed(speed);
        s->start();
        s->launch(*c.itv, 0);
        s->tick_to(4 * frames);
        spare_queue::run();
        c.itv->set_speed(speed);
        s->tick_to(60 * frames);
        spare_queue::run();
        auto& out = spare ? c.sink->out : fresh.sink->out;
        s->launch(spare ? *c.itv : *fresh.itv, 60 * frames + 77);
        s->tick_to(80 * frames);
        if(spare)
        {
          CHECK(n->m_resampler.spare()->taken == 1);
          CHECK(n->m_resampler.spare()->missed == 1);
        }
        s->sc->stop();
        return std::vector<double>(out.begin() + 60 * frames + 77, out.end());
      };
      CHECK(first_difference(render(true), render(false)) == -1);
    }
}

TEST_CASE("A trimmed sound which loops keeps two stretchers ready", "[restart]")
{
  const auto sound = make_sound(8 * rate);
  spare_queue::reset();
  auto s = std::make_unique<session>();
  auto n = make_sound_node(sound, stretched[0], 97.);
  n->m_resampler.make_restartable(&spare_queue::post, rate);
  const auto from = samples(9000);
  n->prepare_start(120., {&s->e}, from);
  spare_queue::run();
  const auto c = s->add_clip(n);
  auto& spare = *n->m_resampler.spare();
  s->start();
  c.itv->set_offset(from);
  s->launch(*c.itv, 100);
  s->tick();
  CHECK(spare.missed == 0);
  c.sink->out.reserve(200 * frames);
  uint32_t starts = spare.taken;
  for(int i = 0; i < 6; i++)
  {
    spare_queue::run();
    alloc_counter::scope scope;
    c.itv->transport(i % 2 ? from : 0_tv);
    s->tick();
    CHECK(scope.allocations() == 0);
    CHECK(spare.taken == ++starts);
    CHECK(spare.missed == 0);
  }
  s->sc->stop();
}

TEST_CASE("The stretchers go back and forth between two threads", "[restart][threads]")
{
  static ossia::spsc_queue<std::shared_ptr<stretcher_spare>, 64> queue;
  std::atomic_bool running{true};
  std::thread worker{[&] {
    std::shared_ptr<stretcher_spare> s;
    while(running)
    {
      if(queue.try_dequeue(s))
        s->run();
      else
        std::this_thread::yield();
      s.reset();
    }
  }};

  const auto sound = make_sound(4 * rate);
  auto s = std::make_unique<session>();
  std::vector<std::shared_ptr<nodes::sound_ref>> sounds;
  std::vector<session::clip> clips;
  for(int i = 0; i < 4; i++)
  {
    auto n = make_sound_node(sound, stretched[i % 2], 97.);
    n->m_resampler.make_restartable(
        [](const std::shared_ptr<stretcher_spare>& p) noexcept {
      return queue.try_enqueue(p);
    }, rate);
    n->prepare_start(120., {&s->e});
    clips.push_back(s->add_clip(n));
    sounds.push_back(std::move(n));
  }
  s->start();
  constexpr int restarts = 60;
  for(int i = 0; i < restarts; i++)
  {
    for(auto& c : clips)
      s->launch(*c.itv, s->now + 100);
    for(int k = 0; k < 1 + i % 7; k++)
      s->tick();
  }
  s->sc->stop();
  running = false;
  worker.join();
  uint32_t taken{}, missed{};
  for(auto& n : sounds)
  {
    taken += n->m_resampler.spare()->taken;
    missed += n->m_resampler.spare()->missed;
  }
  // The first start of each uses what prepare_start() made.
  CHECK(taken + missed == 4 * (restarts - 1));
  CHECK(taken > 0);
}
#endif

TEST_CASE("The first buffer with many tokens does not allocate", "[restart][realtime]")
{
  auto n = std::make_shared<audio_sink>();
  const auto request_many = [&] {
    alloc_counter::scope scope;
    for(int i = 0; i < int(graph_node::split_requests); i++)
      n->request(token_request{});
    return scope.allocations();
  };
  SECTION("reserved when the node is created")
  {
    n->reserve_requests(graph_node::split_requests);
    CHECK(request_many() == 0);
  }
  SECTION("given while the node plays")
  {
    token_request tk;
    tk.date = samples(3);
    n->request(tk);
    n->request(tk);
    token_request_vec room;
    room.reserve(64);
    {
      alloc_counter::scope scope;
      n->swap_requests_room(room);
      CHECK(scope.allocations() + scope.frees() == 0);
    }
    REQUIRE(n->requested_tokens.size() == 2);
    CHECK(n->requested_tokens.back().date == samples(3));
    CHECK(n->requested_tokens.capacity() >= 64);
    CHECK(request_many() == 0);
    token_request_vec smaller;
    smaller.reserve(16);
    n->swap_requests_room(smaller);
    CHECK(n->requested_tokens.capacity() >= 64);
  }
}

TEST_CASE("Cost of restarting a clip", "[.][benchmark]")
{
  using clock = std::chrono::steady_clock;
  for(auto [name, mode] :
      {std::pair{"raw", audio_stretch_mode::None},
       {"repitch", audio_stretch_mode::Repitch},
       {"rubberband", audio_stretch_mode::RubberBandStandard},
       {"rubberband hq", audio_stretch_mode::RubberBandStandardHQ}})
  {
    rows r{{mode}, false};
    auto& s = *r.s;
    s.start();
    for(int i : {0, 1, 0, 1})
    {
      r.launch(i, s.now);
      s.tick();
      s.tick();
    }
    double worst[2]{}, sum[2]{};
    int allocations[2]{};
    for(int i = 0; i < 200; i++)
    {
      const int kind = i % 4 == 0;
      if(kind)
        r.restart(1);
      alloc_counter::scope scope;
      const auto t0 = clock::now();
      s.tick();
      const double us
          = std::chrono::duration<double, std::micro>(clock::now() - t0).count();
      allocations[kind] = std::max(allocations[kind], scope.allocations());
      worst[kind] = std::max(worst[kind], us);
      sum[kind] += us;
    }
    std::cout << name << ", 32 clips, buffer of 512: plays " << sum[0] / 150 << " us (max "
              << worst[0] << ", " << allocations[0] << " allocations), three launches "
              << sum[1] / 50 << " us (max " << worst[1] << ", " << allocations[1]
              << " allocations)" << std::endl;
    s.sc->stop();
  }
}
