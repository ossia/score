// ossia::sync: timecode arithmetic and the MTC, MIDI clock, MMC, MSC and
// Art-Net codecs, against the examples their specifications give.

#include <ossia/sync/artnet_sync.hpp>
#include <ossia/sync/midi_clock.hpp>
#include <ossia/sync/midi_clock_engine.hpp>
#include <ossia/sync/mtc.hpp>
#include <ossia/sync/smpte.hpp>
#include <ossia/sync/sysex.hpp>

#include <catch2/catch_all.hpp>

#include <random>
#include <vector>

using namespace ossia::sync;

namespace
{
const frame_rate all_rates[] = {
    frame_rate::fps_23_976, frame_rate::fps_24,      frame_rate::fps_25,
    frame_rate::fps_29_97,  frame_rate::fps_29_97df, frame_rate::fps_30,
    frame_rate::fps_48,     frame_rate::fps_50,      frame_rate::fps_59_94,
    frame_rate::fps_59_94df, frame_rate::fps_60};
const frame_rate mtc_rates[] = {
    frame_rate::fps_24, frame_rate::fps_25, frame_rate::fps_29_97df,
    frame_rate::fps_30};

std::vector<uint8_t> bytes(std::initializer_list<int> l)
{
  std::vector<uint8_t> v;
  for(int i : l)
    v.push_back(uint8_t(i));
  return v;
}
}

TEST_CASE("frame counts and timecodes convert both ways at every rate", "[sync]")
{
  std::mt19937 rng{11};
  for(auto r : all_rates)
  {
    INFO(int(r));
    const int64_t day = int64_t(24) * 3600 * nominal_fps(r)
                        - int64_t(24) * 6 * 9 * dropped_frames(r);
    std::uniform_int_distribution<int64_t> dist{0, day - 1};
    for(int i = 0; i < 2000; i++)
    {
      const auto n = dist(rng);
      const auto t = from_frame_count(n, r);
      REQUIRE(to_frame_count(t) == n);
      REQUIRE(normalized(t) == t);
      REQUIRE(t.frames < nominal_fps(r));
    }
    CHECK(from_frame_count(day, r) == smpte_time{0, 0, 0, 0, 0, r});
  }
}

TEST_CASE("drop-frame timecode follows the MSC specification", "[sync]")
{
  // "to convert the drop-frame number 00:22:00:02 to non-drop-frame, subtract
  //  40 frames, giving 00:21:58:22"
  const smpte_time df{0, 22, 0, 2, 0, frame_rate::fps_29_97df};
  const smpte_time ndf{0, 21, 58, 22, 0, frame_rate::fps_30};
  CHECK(to_frame_count(df) == to_frame_count(ndf));
  CHECK(to_frame_count(smpte_time{0, 22, 0, 2, 0, frame_rate::fps_30}) - 40
        == to_frame_count(df));

  // "a non-existent drop-frame number (e.g. 00:22:00:00) ... the next higher
  //  valid number would have been used (in this case, 00:22:00:02)"
  CHECK(normalized(smpte_time{0, 22, 0, 0, 0, frame_rate::fps_29_97df}) == df);
  CHECK(normalized(smpte_time{0, 20, 0, 0, 0, frame_rate::fps_29_97df}).frames == 0);

  // The frame after 00:00:59;29 is 00:01:00;02, and an hour is an hour
  CHECK(
      from_frame_count(1800, frame_rate::fps_29_97df)
      == smpte_time{0, 1, 0, 2, 0, frame_rate::fps_29_97df});
  CHECK(
      to_seconds(smpte_time{1, 0, 0, 0, 0, frame_rate::fps_29_97df})
      == Catch::Approx(3600.).margin(0.004));
  CHECK(
      from_frame_count(1800 * 2, frame_rate::fps_59_94df)
      == smpte_time{0, 1, 0, 4, 0, frame_rate::fps_59_94df});
}

TEST_CASE("timecodes print, parse and convert to seconds", "[sync]")
{
  CHECK(to_string(smpte_time{1, 2, 3, 4, 0, frame_rate::fps_25}) == "01:02:03:04");
  CHECK(to_string(smpte_time{1, 2, 3, 4, 0, frame_rate::fps_29_97df}) == "01:02:03;04");
  CHECK(
      parse_smpte("10:00:00;12", frame_rate::fps_29_97df)
      == smpte_time{10, 0, 0, 12, 0, frame_rate::fps_29_97df});
  CHECK_FALSE(parse_smpte("10:00:00:30", frame_rate::fps_30));
  CHECK_FALSE(parse_smpte("10:00:00", frame_rate::fps_30));
  CHECK_FALSE(parse_smpte("24:00:00:00", frame_rate::fps_30));

  for(auto r : all_rates)
  {
    for(double s : {0., 0.5, 59.99, 3599.5, 86399.})
    {
      const auto t = from_seconds(s, r);
      CHECK(to_seconds(t) == Catch::Approx(s).margin(0.011 / exact_fps(r) + 1e-6));
    }
  }
}

TEST_CASE("MTC quarter frames decode to the time they were generated for", "[sync]")
{
  for(auto r : mtc_rates)
  {
    INFO(int(r));
    const smpte_time start{1, 59, 58, 0, 0, r};
    const double t0 = to_seconds(start);
    mtc_decoder dec;
    int positions = 0;
    int64_t q = 0;
    generate_mtc(t0, t0 + 5., r, [&](double at, uint8_t data) {
      if(dec.quarter_frame(data))
      {
        positions++;
        // Decoded on the 8th piece of a cycle, which started 7 quarter frames
        // ago; the decoder adds the two frames the cycle took to arrive
        const auto cycle_frame
            = int64_t(std::llround((at * exact_fps(r) * 4. - 7.) / 4.));
        CHECK(dec.position() == from_frame_count(cycle_frame + 2, r));
        CHECK(dec.forward());
      }
      q++;
    });
    CHECK(q == int64_t(std::ceil(5. * exact_fps(r) * 4. - 1e-9)));
    CHECK(positions >= int(q / 8) - 1);
  }
}

TEST_CASE("MTC detects running backwards and full frames", "[sync]")
{
  const smpte_time t{10, 20, 30, 12, 0, frame_rate::fps_25};
  mtc_decoder dec;
  int found = 0;
  for(int rep = 0; rep < 3; rep++)
    for(int piece = 7; piece >= 0; piece--)
      if(dec.quarter_frame(mtc_quarter_frame(t, piece)))
        found++;
  CHECK(found >= 2);
  CHECK_FALSE(dec.forward());

  const auto ff = mtc_full_frame(t);
  CHECK(
      std::vector<uint8_t>(ff.begin(), ff.end())
      == bytes({0xF0, 0x7F, 0x7F, 0x01, 0x01, 0x20 | 10, 20, 30, 12, 0xF7}));
  REQUIRE(dec.full_frame(ff));
  CHECK(dec.position() == t);
  CHECK(dec.from_full_frame());
  CHECK_FALSE(dec.full_frame(bytes({0xF0, 0x7F, 0x7F, 0x06, 0x02, 0xF7})));
}

TEST_CASE("MIDI clock: ticks, tempo and Song Position Pointer", "[sync]")
{
  // Clocks in quarter time, located on a quarter: one there, then every 1/24
  midi_clock::timeline_clock gen;
  CHECK(gen.locate(1.0, 1.0, 60., 1.) == 4);
  std::vector<int64_t> at;
  gen.process(1.0, 47.5 / 24., 4750, 60., 1., 0., [&](int64_t frame) {
    at.push_back(frame);
  });
  REQUIRE(at.size() == 48);
  CHECK(at.front() == 0);
  CHECK(at[1] == 100);
  CHECK(std::abs(at.back() - 4700) <= 1);

  CHECK(song_position_pointer(4.) == std::array<uint8_t, 3>{0xF2, 16, 0});
  CHECK(song_position_pointer(1000.) == std::array<uint8_t, 3>{0xF2, 4000 & 0x7F, 4000 >> 7});
  CHECK(song_position_quarters(4000 & 0x7F, 4000 >> 7) == 1000.);

  midi_clock_decoder dec;
  const uint8_t start[]{0xFA};
  dec.message(start, 1, 0.);
  std::mt19937 rng{5};
  std::uniform_real_distribution<double> jitter{-0.0005, 0.0005};
  const double spq = 60. / 128.;
  for(int k = 0; k <= 24 * 16; k++)
    dec.tick(k * spq / 24. + jitter(rng));
  CHECK(dec.playing());
  CHECK(dec.locked());
  CHECK(dec.tempo() == Catch::Approx(128.).margin(1.));
  CHECK(dec.quarters() == Catch::Approx(16.));

  const uint8_t stop[]{0xFC};
  dec.message(stop, 1, 10.);
  CHECK_FALSE(dec.playing());
  const auto spp = song_position_pointer(32.);
  dec.message(spp.data(), 3, 10.);
  CHECK(dec.quarters() == 32.);
  const uint8_t cont[]{0xFB};
  dec.message(cont, 1, 10.);
  dec.tick(10.);
  dec.tick(10. + spq / 24.);
  CHECK(dec.quarters() == Catch::Approx(32. + 1. / 24.));
}

TEST_CASE("MMC commands round-trip", "[sync]")
{
  const message all[] = {
      msg::stop{},        msg::play{},         msg::deferred_play{},
      msg::fast_forward{}, msg::rewind{},       msg::record_start{},
      msg::record_stop{}, msg::record_pause{}, msg::pause{},
      msg::eject{},       msg::chase{true},    msg::reset{},
      msg::locate{smpte_time{1, 2, 3, 4, 56, frame_rate::fps_25}}};
  for(const auto& m : all)
  {
    INFO(m.index());
    sysex_buffer buf;
    REQUIRE(encode_mmc(m, 0x10, buf));
    int n = 0;
    REQUIRE(decode_mmc(buf.span(), [&](const addressed_message& am) {
      CHECK(am.device == 0x10);
      CHECK(am.msg.index() == m.index());
      if(auto l = std::get_if<msg::locate>(&am.msg))
        CHECK(l->time == std::get<msg::locate>(m).time);
      n++;
    }));
    CHECK(n == 1);
  }

  sysex_buffer buf;
  REQUIRE(encode_mmc(msg::play{}, 0x7F, buf));
  CHECK(
      std::vector<uint8_t>(buf.data, buf.data + buf.size)
      == bytes({0xF0, 0x7F, 0x7F, 0x06, 0x02, 0xF7}));
  REQUIRE(encode_mmc(msg::locate{smpte_time{1, 0, 0, 0, 0, frame_rate::fps_30}}, 1, buf));
  CHECK(
      std::vector<uint8_t>(buf.data, buf.data + buf.size)
      == bytes({0xF0, 0x7F, 0x01, 0x06, 0x44, 0x06, 0x01, 0x61, 0, 0, 0, 0, 0xF7}));
  CHECK_FALSE(encode_mmc(msg::macro{3}, 1, buf));

  // Several commands in one message
  int n = 0;
  decode_mmc(bytes({0xF0, 0x7F, 0x7F, 0x06, 0x01, 0x02, 0xF7}), [&](auto&&) { n++; });
  CHECK(n == 2);
}

TEST_CASE("MSC decodes what consoles send and encodes the same bytes", "[sync]")
{
  // ETC: "F0 7F 01 02 01 01 31 00 31 F7", GO cue 1 in list 1, lighting
  auto etc = decode_msc(bytes({0xF0, 0x7F, 0x01, 0x02, 0x01, 0x01, 0x31, 0x00, 0x31, 0xF7}));
  REQUIRE(etc);
  CHECK(etc->device == 1);
  CHECK(etc->command_format == 1);
  auto& go = std::get<msg::cue>(etc->msg);
  CHECK(go.action == msg::cue_action::go);
  CHECK(go.number.view() == "1");
  CHECK(go.list.view() == "1");
  CHECK(go.path.empty());

  // "cue 17.5 in list 2 is 31 37 2E 35 00 32"
  msc_message m{0x05, 0x10, msg::cue{msg::cue_action::go, cue_id{"17.5"}, cue_id{"2"}, {}, 0.}};
  sysex_buffer buf;
  REQUIRE(encode_msc(m, buf));
  CHECK(
      std::vector<uint8_t>(buf.data, buf.data + buf.size)
      == bytes({0xF0, 0x7F, 0x05, 0x02, 0x10, 0x01, 0x31, 0x37, 0x2E, 0x35, 0x00, 0x32, 0xF7}));

  // A GO with no cue is "the next one"
  REQUIRE(encode_msc({0x7F, 0x7F, msg::cue{}}, buf));
  CHECK(buf.size == 7);
  auto next = decode_msc(buf.span());
  REQUIRE(next);
  CHECK(std::get<msg::cue>(next->msg).number.empty());

  const message all[] = {
      msg::cue{msg::cue_action::stop, cue_id{"3"}, {}, {}, 0.},
      msg::cue{msg::cue_action::resume, cue_id{"3"}, cue_id{"1"}, cue_id{"7"}, 0.},
      msg::cue{msg::cue_action::timed_go, cue_id{"9"}, {}, {}, 2.5},
      msg::cue{msg::cue_action::load, cue_id{"9"}, {}, {}, 0.},
      msg::cue{msg::cue_action::release, cue_id{"9"}, {}, {}, 0.},
      msg::cue{msg::cue_action::go_jam_clock, cue_id{"9"}, {}, {}, 0.},
      msg::set{513, 16000, 0.},
      msg::macro{42},
      msg::show{msg::show_action::all_off, {}},
      msg::show{msg::show_action::restore, {}},
      msg::show{msg::show_action::reset, {}},
      msg::show{msg::show_action::standby_next, cue_id{"4"}},
      msg::show{msg::show_action::sequence_previous, cue_id{"4"}},
      msg::show{msg::show_action::close_list, cue_id{"4"}},
      msg::clock{msg::clock_action::start, {}, cue_id{"2"}},
      msg::clock{msg::clock_action::set, smpte_time{0, 1, 2, 3, 0, frame_rate::fps_30}, cue_id{"2"}},
      msg::clock{msg::clock_action::chase_off, {}, {}},
  };
  for(const auto& msg : all)
  {
    INFO(msg.index());
    REQUIRE(encode_msc({0x03, 0x7F, msg}, buf));
    auto back = decode_msc(buf.span());
    REQUIRE(back);
    CHECK(back->device == 0x03);
    REQUIRE(back->msg.index() == msg.index());
    if(auto c = std::get_if<msg::cue>(&msg))
    {
      auto& r = std::get<msg::cue>(back->msg);
      CHECK(r.action == c->action);
      CHECK(r.number == c->number);
      CHECK(r.list == c->list);
      CHECK(r.path == c->path);
      CHECK(r.time == Catch::Approx(c->time).margin(0.01));
    }
    if(auto s = std::get_if<msg::set>(&msg))
    {
      CHECK(std::get<msg::set>(back->msg).control == s->control);
      CHECK(std::get<msg::set>(back->msg).value == s->value);
    }
    if(auto s = std::get_if<msg::show>(&msg))
    {
      CHECK(std::get<msg::show>(back->msg).action == s->action);
      CHECK(std::get<msg::show>(back->msg).list == s->list);
    }
    if(auto c = std::get_if<msg::clock>(&msg))
    {
      CHECK(std::get<msg::clock>(back->msg).action == c->action);
      CHECK(std::get<msg::clock>(back->msg).list == c->list);
      if(c->action == msg::clock_action::set)
        CHECK(std::get<msg::clock>(back->msg).time == c->time);
    }
  }
  CHECK_FALSE(encode_msc({0x7F, 0x7F, msg::play{}}, buf));
  CHECK_FALSE(decode_msc(bytes({0xF0, 0x7F, 0x7F, 0x02, 0x7F, 0x55, 0xF7})));
}

TEST_CASE("Art-Net timecode and trigger packets", "[sync]")
{
  const smpte_time t{12, 34, 56, 7, 0, frame_rate::fps_29_97df};
  const auto p = encode_artnet_timecode(t, 3);
  CHECK(
      std::vector<uint8_t>(p.begin(), p.end())
      == bytes({'A', 'r', 't', '-', 'N', 'e', 't', 0, 0x00, 0x97, 0, 14, 0, 3, 7, 56, 34, 12, 2}));
  CHECK(decode_artnet_timecode(p) == t);
  CHECK(artnet_opcode(p) == artnet_op_timecode);
  auto bad = p;
  bad[14] = 30;
  CHECK_FALSE(decode_artnet_timecode(bad));

  std::array<uint8_t, artnet_trigger_size> trig{};
  REQUIRE(encode_artnet_trigger(msg::macro{12}, trig));
  CHECK(trig[8] == 0x00);
  CHECK(trig[9] == 0x99);
  CHECK(trig[14] == 0xFF);
  CHECK(trig[15] == 0xFF);
  CHECK(trig[16] == 1);
  CHECK(trig[17] == 12);
  auto d = decode_artnet_trigger(trig);
  REQUIRE(d);
  auto m = trigger_message(*d);
  REQUIRE(m);
  CHECK(std::get<msg::macro>(*m).number == 12);

  for(const message& msg : {message{msg::key{'g'}}, message{msg::soft_key{4}},
                            message{msg::show_load{9}}})
  {
    REQUIRE(encode_artnet_trigger(msg, trig));
    auto back = trigger_message(*decode_artnet_trigger(trig));
    REQUIRE(back);
    CHECK(back->index() == msg.index());
  }
  REQUIRE(encode_artnet_trigger(msg::macro{1}, trig, 0x1234));
  CHECK_FALSE(trigger_message(*decode_artnet_trigger(trig)));
}
