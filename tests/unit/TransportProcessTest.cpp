// The Transport process gives the time of its interval; Timecode Format
// converts between seconds and timecode.

#include <AvndProcesses/TimecodeFormat.hpp>
#include <AvndProcesses/Transport.hpp>

#include <catch2/catch_all.hpp>

TEST_CASE("the Transport process tells where its interval is", "[transport]")
{
  ao::Transport t;
  t.prepare({.input_channels = 0, .output_channels = 0, .frames = 480, .rate = 48000.});
  t.inputs.rate.value = ao::TimecodeRate::F25;
  t.inputs.offset.value = 3600.f;

  constexpr int64_t flicks = 705'600'000;
  halp::tick_flicks tk{};
  tk.frames = 480;
  tk.tempo = 120.;
  tk.signature = {3, 4};
  // 10.4 s, 20.8 quarters: bar 7 (6 bars of 3 quarters before), 2.8 quarters in
  tk.start_in_flicks = int64_t(10.4 * flicks);
  tk.end_in_flicks = tk.start_in_flicks + flicks / 100 * 2;
  tk.start_position_in_quarters = 20.8;
  tk.bar_at_start = 18.;
  tk.bar_index = 6;
  t(tk);
  CHECK(t.outputs.position.value == Catch::Approx(10.4));
  CHECK(t.outputs.timecode.value == "01:00:10:10");
  CHECK(t.outputs.bar.value == 7);
  CHECK(t.outputs.beat.value == 3);
  CHECK(t.outputs.subdivision.value == 4);
  CHECK(t.outputs.tempo.value == 120.);
  CHECK(t.outputs.speed.value == Catch::Approx(2.));
  CHECK(t.outputs.playing.value);

  tk.end_in_flicks = tk.start_in_flicks;
  t(tk);
  CHECK_FALSE(t.outputs.playing.value);
  CHECK(t.outputs.speed.value == 0.);
}

TEST_CASE("Timecode Format converts both ways", "[transport]")
{
  ao::TimecodeFormat f;
  f.inputs.rate.value = ao::TimecodeRate::F29_97DF;
  f.inputs.seconds.value = 600.;
  f();
  REQUIRE(f.outputs.text.value);
  CHECK(*f.outputs.text.value == "00:10:00;00");
  REQUIRE(f.outputs.frames.value);
  CHECK(*f.outputs.frames.value == 17982);

  f.inputs.seconds.value = std::nullopt;
  f.inputs.text.value = "00:10:00;00";
  f.outputs.seconds.value = std::nullopt;
  f();
  REQUIRE(f.outputs.seconds.value);
  CHECK(*f.outputs.seconds.value == Catch::Approx(600.).epsilon(0).margin(1e-3));

  f.inputs.text.value = "not a timecode";
  f.outputs.seconds.value = std::nullopt;
  f();
  CHECK_FALSE(f.outputs.seconds.value);
}
