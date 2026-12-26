#include <AvndProcesses/MessageRate.hpp>
#include <avnd/binding/ossia/port_run_preprocess.hpp>
#include <avnd/binding/ossia/port_setup.hpp>
#include <avnd/wrappers/controls_storage.hpp>
#include <avnd/wrappers/effect_container.hpp>
#include <catch2/catch_all.hpp>

#include <cmath>

namespace
{
// Runs the input through the ossia binding, so the test sees what score's
// sample-accurate span port hands to the object.
struct MessageRateHost
{
  using processor_type = avnd_tools::MessageRate;
  static constexpr int rate = 48000;
  static constexpr int buffer = 512;

  avnd::effect_container<avnd_tools::MessageRate> container;
  avnd::control_storage<avnd_tools::MessageRate> control_buffers;
  ossia::value_inlet inlet;
  int tick_buffer_size{buffer};

  avnd_tools::MessageRate& object = container.effect;

  MessageRateHost()
  {
    object.inputs.window.value = 1.f;
    object.prepare({.input_channels = 0, .output_channels = 0, .frames = buffer, .rate = rate});
    control_buffers.reserve_space(container, buffer);
  }

  template <typename Field, typename Value, std::size_t Index>
  bool from_ossia_value(
      Field& field, const ossia::value& source, Value& destination,
      avnd::field_index<Index>)
  {
    oscr::from_ossia_value(field, source, destination);
    return true;
  }

  void message(int frame) { inlet.data.write_value(ossia::impulse{}, frame); }

  void tick(int frames = buffer)
  {
    oscr::process_before_run<MessageRateHost, avnd_tools::MessageRate> preprocess{
        *this, object, 0, frames};
    preprocess(object.inputs.input, inlet, avnd::field_index<0>{});
    object(halp::tick{.frames = frames});
    control_buffers.clear_inputs(container);
    inlet.data.get_data().clear();
  }

  // Delivers a message every `period` samples, each at its own frame, for
  // `seconds` of audio.
  void regular(double period, double seconds, double& next)
  {
    const auto ticks = int(std::ceil(seconds * rate / buffer));
    for(int i = 0; i < ticks; i++)
    {
      while(next < (base + buffer))
      {
        message(int(next - base));
        next += period;
      }
      tick();
      base += buffer;
    }
  }

  double base = 0.;
};
}

TEST_CASE("Message rate input is an event port", "[avnd][message_rate]")
{
  ossia::value_port p;
  oscr::setup_value_port::setup_port<avnd_tools::MessageRate::input_port>(p);
  CHECK(p.is_event);
}

TEST_CASE("Message rate counts messages that share a frame", "[avnd][message_rate]")
{
  MessageRateHost host;
  for(int i = 0; i < 5; i++)
    host.message(10);
  host.message(100);
  host.tick();
  CHECK(host.object.outputs.count.value == 6);
}

TEST_CASE("Message rate is exact for a regular stream", "[avnd][message_rate]")
{
  MessageRateHost host;
  double next = 0.;
  // 48000 / 37.5 = 1280 Hz, not a divisor of the buffer size, so the messages
  // fall on every position in the buffer.
  host.regular(37.5, 3., next);
  CHECK_THAT(host.object.outputs.rate.value, Catch::Matchers::WithinRel(1280., 1e-3));
  CHECK_THAT(
      host.object.outputs.interval.value, Catch::Matchers::WithinRel(1000. / 1280., 1e-3));
  // Frames are integers, so the 37.5 sample period alternates 37 / 38.
  CHECK(host.object.outputs.jitter.value < 0.02);
  CHECK(host.object.outputs.count.value > 1270);
}

TEST_CASE("Message rate follows a slow stream", "[avnd][message_rate]")
{
  MessageRateHost host;
  double next = 0.;
  host.regular(48000. / 7., 3., next);
  CHECK_THAT(host.object.outputs.rate.value, Catch::Matchers::WithinRel(7., 1e-3));
}

TEST_CASE("Message rate falls once messages stop", "[avnd][message_rate]")
{
  MessageRateHost host;
  double next = 0.;
  host.regular(480., 2., next);
  const double running = host.object.outputs.rate.value;
  CHECK_THAT(running, Catch::Matchers::WithinRel(100., 1e-3));

  double prev = running;
  for(int i = 0; i < 40; i++)
  {
    host.tick();
    CHECK(host.object.outputs.rate.value <= prev);
    prev = host.object.outputs.rate.value;
  }
  CHECK(prev < running * 0.75);

  for(int i = 0; i < 200; i++)
    host.tick();
  CHECK(host.object.outputs.rate.value == 0.);
  CHECK(host.object.outputs.count.value == 0);
}

TEST_CASE(
    "Message rate is exact for messages stamped at the buffer start",
    "[avnd][message_rate]")
{
  // What a device address delivers: every message received during a buffer
  // arrives at frame 0 of the next one.
  MessageRateHost host;
  for(int i = 0; i < 300; i++)
  {
    for(int k = 0; k < 10; k++)
      host.message(0);
    host.tick();
  }
  const double expected = 10. * MessageRateHost::rate / MessageRateHost::buffer;
  CHECK_THAT(host.object.outputs.rate.value, Catch::Matchers::WithinRel(expected, 1e-3));
  // The bunching is visible as jitter.
  CHECK(host.object.outputs.jitter.value > 1.);
}

TEST_CASE("Message rate reset forgets previous messages", "[avnd][message_rate]")
{
  MessageRateHost host;
  double next = 0.;
  host.regular(480., 1., next);
  CHECK(host.object.outputs.count.value > 0);
  host.object.inputs.reset.value.emplace();
  host.tick();
  CHECK(host.object.outputs.count.value == 0);
  CHECK(host.object.outputs.rate.value == 0.);
}

TEST_CASE("Message rate reports in the chosen unit", "[avnd][message_rate]")
{
  using unit = avnd_tools::MessageRate::rate_unit;
  MessageRateHost host;
  double next = 0.;
  host.regular(480., 2., next);
  CHECK_THAT(host.object.outputs.rate.value, Catch::Matchers::WithinRel(100., 1e-3));

  host.object.inputs.unit.value = unit::per_minute;
  host.regular(480., 0.1, next);
  CHECK_THAT(host.object.outputs.rate.value, Catch::Matchers::WithinRel(6000., 1e-3));

  host.object.inputs.unit.value = unit::per_hour;
  host.regular(480., 0.1, next);
  CHECK_THAT(host.object.outputs.rate.value, Catch::Matchers::WithinRel(360000., 1e-3));
}
