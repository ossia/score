// The Timecode Synchronizer process is a shell over
// ossia::sync::timecode_synchronizer: on the same inputs it gives exactly the
// outputs of the process as it was before.

#include "reference/TimecodeSynchronizerReference.hpp"

#include <AvndProcesses/TimecodeSynchronizer.hpp>

#include <catch2/catch_all.hpp>

#include <random>

namespace
{
template <typename P>
void configure(P& p, int mode, int nosync, int in_fmt, int out_fmt, std::mt19937& rng)
{
  std::uniform_real_distribution<float> u{0.f, 1.f};
  p.inputs.syncMode.value = decltype(p.inputs.syncMode.value)(mode);
  p.inputs.noSyncBehaviour.value = decltype(p.inputs.noSyncBehaviour.value)(nosync);
  p.inputs.inputFormat.value = decltype(p.inputs.inputFormat.value)(in_fmt);
  p.inputs.outputFormat.value = decltype(p.inputs.outputFormat.value)(out_fmt);
  p.inputs.positionJumpThreshold.value = 0.05f + u(rng);
  p.inputs.maxSpeedCorrection.value = 0.2f * u(rng);
  p.inputs.correctionTimeConstant.value = 0.1f + 2.f * u(rng);
  p.inputs.speedSmoothingFactor.value = u(rng);
  p.inputs.deadReckoningTimeout.value = 0.5f * u(rng);
  p.inputs.speedEstimationWindow.value = 0.01f + 0.5f * u(rng);
  p.inputs.speedFilterStrength.value = u(rng);
}

double scale(int fmt)
{
  switch(fmt)
  {
    case 1:
      return 1e3;
    case 2:
      return 1e6;
    case 3:
      return 1e9;
    case 4:
      return 705'600'000.0;
    default:
      return 1.;
  }
}
}

TEST_CASE("the Timecode Synchronizer gives the outputs it gave before", "[sync][synchronizer]")
{
  const int mode = GENERATE(0, 1, 2);
  const int nosync = GENERATE(0, 1, 2);
  const int in_fmt = GENERATE(0, 1, 4);
  const int out_fmt = GENERATE(0, 3);
  const unsigned seed = GENERATE(1u, 2u, 3u);
  CAPTURE(mode, nosync, in_fmt, out_fmt, seed);

  std::mt19937 cfg{seed};
  reference::TimecodeSynchronizer ref;
  ao::TimecodeSynchronizer now;
  {
    auto c1 = cfg;
    configure(ref, mode, nosync, in_fmt, out_fmt, c1);
    configure(now, mode, nosync, in_fmt, out_fmt, cfg);
  }
  const halp::setup setup{.input_channels = 0, .output_channels = 0, .frames = 512, .rate = 48000.};
  ref.prepare(setup);
  now.prepare(setup);

  std::mt19937 rng{seed * 7919u};
  std::uniform_int_distribution<int> frames_d{16, 1024};
  std::uniform_real_distribution<double> u{0., 1.};
  double source = 10. + 100. * u(rng);
  double speed = 1.;
  bool valid = false;
  int compared = 0, jumps = 0;
  for(int k = 0; k < 6000; k++)
  {
    const int frames = frames_d(rng);
    const double dt = frames / 48000.;
    const double r = u(rng);
    if(r < 0.002)
      source += (u(rng) - 0.5) * 40.;
    else if(r < 0.006)
      speed = (u(rng) - 0.3) * 3.;
    else if(r < 0.008)
      speed = 20. * (u(rng) - 0.5);
    if(u(rng) < 0.01)
      valid = !valid;
    source += speed * dt;
    const double jitter = (u(rng) - 0.5) * 0.004;

    for(auto* in : {&ref.inputs.estimatedTimecode.value, &now.inputs.estimatedTimecode.value})
      *in = (source + jitter) * scale(in_fmt);
    ref.inputs.estimatedSpeed.value = now.inputs.estimatedSpeed.value = speed;
    ref.inputs.validInput.value = now.inputs.validInput.value = valid;

    ref.outputs.timecode.value.reset();
    now.outputs.timecode.value.reset();
    halp::tick_flicks tk{};
    tk.frames = frames;
    ref(tk);
    now(tk);

    REQUIRE(now.outputs.speed.value == ref.outputs.speed.value);
    REQUIRE(now.outputs.tempo.value == ref.outputs.tempo.value);
    REQUIRE(now.outputs.estimatedSpeed.value == ref.outputs.estimatedSpeed.value);
    REQUIRE(now.outputs.timecode.value.has_value() == ref.outputs.timecode.value.has_value());
    if(ref.outputs.timecode.value)
    {
      REQUIRE(*now.outputs.timecode.value == *ref.outputs.timecode.value);
      jumps++;
    }
    compared++;
  }
  CHECK(compared == 6000);
  CHECK(jumps > 0);
}
