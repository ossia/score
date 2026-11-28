// The timecode video frames carry: read from captured frames, and stamped on
// the frames sent where the leading timeline is.

#include <ossia/sync/frame_timecode_endpoint.hpp>

#include <catch2/catch_all.hpp>

using namespace ossia::sync;

TEST_CASE("captured frame labels make a clock", "[sync][video]")
{
  frame_timecode_endpoint ep;
  const int64_t t0 = 5'000'000'000;
  const int64_t frame_ns = 40'000'000;
  ep.received({1, 0, 0, 10, 0, frame_rate::fps_25}, t0);
  CHECK(ep.source().valid);
  CHECK_FALSE(ep.source().running);

  ep.received({1, 0, 0, 11, 0, frame_rate::fps_25}, t0 + frame_ns);
  auto s = ep.source();
  CHECK(s.running);
  CHECK(s.rate == frame_rate::fps_25);
  // Received once complete: where the next one starts
  CHECK(s.position == Catch::Approx(3600. + 12. / 25.).epsilon(0).margin(1e-9));
  CHECK(s.position_at(t0 + 2 * frame_ns) == Catch::Approx(3600. + 13. / 25.).epsilon(0).margin(1e-9));

  // The same label again, or a jump: not running
  ep.received({1, 0, 0, 11, 0, frame_rate::fps_25}, t0 + 2 * frame_ns);
  CHECK_FALSE(ep.source().running);
  ep.received({2, 0, 0, 0, 0, frame_rate::fps_25}, t0 + 3 * frame_ns);
  CHECK_FALSE(ep.source().running);
}

TEST_CASE("frames sent are labelled where the leading timeline is", "[sync][video]")
{
  frame_timecode_endpoint ep;
  CHECK_FALSE(ep.label_at(0, frame_rate::fps_25));

  // A tick of 480 frames at 48 kHz ending at 10 s, starting at host 1 s
  const tick_info tick{1'000'000'000, 480, 48000.};
  timeline_state tl;
  tl.running = true;
  tl.seconds = 10.;
  ep.transport(tick, transport_event::started, tl);
  const int64_t end = 1'010'000'000;
  auto l = ep.label_at(end, frame_rate::fps_25);
  REQUIRE(l);
  CHECK(to_frame_count(*l) == 250);
  l = ep.label_at(end + 39'000'000, frame_rate::fps_25);
  CHECK(to_frame_count(*l) == 250);
  l = ep.label_at(end + 40'000'000, frame_rate::fps_25);
  CHECK(to_frame_count(*l) == 251);

  // With the project's start, and in drop-frame across a minute
  ep.set_offset(3600.);
  l = ep.label_at(end, frame_rate::fps_25);
  CHECK(l->hours == 1);
  CHECK(l->seconds == 10);
  ep.set_offset(0.);
  tl.seconds = 60.1;
  ep.send(tick, tl, tl);
  l = ep.label_at(end, frame_rate::fps_29_97df);
  REQUIRE(l);
  CHECK(to_frame_count(*l) == 1801);
  CHECK(l->minutes == 1);
  CHECK(l->seconds == 0);
  CHECK(l->frames == 3);

  ep.transport(tick, transport_event::stopped, tl);
  CHECK_FALSE(ep.label_at(end, frame_rate::fps_25));
}

TEST_CASE("SMPTE 12M words carry the time address", "[sync][video]")
{
  // 12:34:56:23 at 25: BCD fields as SMPTE 12M packs them
  const smpte_time t{12, 34, 56, 23, 0, frame_rate::fps_25};
  const auto w = to_smpte12m(t);
  CHECK(w.lo == ((3u) | (2u << 8) | (6u << 16) | (5u << 24)));
  CHECK(w.hi == ((4u) | (3u << 8) | (2u << 16) | (1u << 24)));
  CHECK(from_smpte12m(w, frame_rate::fps_25) == t);

  // Drop-frame: bit 10 of the low word, both ways
  const smpte_time df{1, 1, 0, 2, 0, frame_rate::fps_29_97df};
  const auto wdf = to_smpte12m(df);
  CHECK(((wdf.lo >> 10) & 1) == 1);
  CHECK(from_smpte12m(wdf, frame_rate::fps_29_97) == df);
  auto nd = wdf;
  nd.lo &= ~(1u << 10);
  CHECK(from_smpte12m(nd, frame_rate::fps_29_97df).rate == frame_rate::fps_29_97);

  // Every label of a day at 30 and 24 comes back
  for(auto r : {frame_rate::fps_30, frame_rate::fps_24, frame_rate::fps_29_97df})
    for(int64_t f = 0; f < 86400 * 24; f += 997)
    {
      const auto l = from_frame_count(f, r);
      REQUIRE(from_smpte12m(to_smpte12m(l), r) == l);
    }

  // Above 30 a second, frame pairs
  const smpte_time hfr{0, 0, 1, 42, 0, frame_rate::fps_50};
  const auto wh = to_smpte12m(hfr);
  CHECK((wh.lo & 0xF) + 10 * ((wh.lo >> 8) & 3) == 21);
  CHECK(from_smpte12m(wh, frame_rate::fps_50) == hfr);
}
