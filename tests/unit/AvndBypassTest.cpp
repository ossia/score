// A processor may say which input comes out of which output when it is
// bypassed, or that none does, with a plain member: score follows it, and picks
// the ports itself for a processor that says nothing.

#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>

#include <Avnd/Factories.hpp>
#include <Crousti/Executor.hpp>
#include <Crousti/ProcessModel.hpp>

#include <core/document/Document.hpp>

#include <halp/audio.hpp>
#include <halp/bypass.hpp>
#include <halp/controls.hpp>
#include <halp/meta.hpp>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>

namespace
{
struct audio_ports
{
  struct
  {
    halp::knob_f32<"Gain"> gain;
    halp::dynamic_audio_bus<"Side", double> side;
    halp::dynamic_audio_bus<"In", double> audio;
  } inputs;
  struct
  {
    halp::dynamic_audio_bus<"Meter", double> meter;
    halp::dynamic_audio_bus<"Out", double> audio;
  } outputs;
};

struct Unspecified : audio_ports
{
  halp_meta(name, "Unspecified bypass")
  halp_meta(c_name, "test_bypass_unspecified")
  halp_meta(category, "Test")
  halp_meta(uuid, "3f0d3b5b-0f3a-4a0c-9d1f-8f1d4a3c5e01")
  void operator()(int) { }
};

struct WithHelper : audio_ports
{
  halp_meta(name, "Bypass with the helper")
  halp_meta(c_name, "test_bypass_helper")
  halp_meta(category, "Test")
  halp_meta(uuid, "3f0d3b5b-0f3a-4a0c-9d1f-8f1d4a3c5e02")
  halp_bypass(&decltype(inputs)::audio, &decltype(outputs)::audio)
  void operator()(int) { }
};

struct Plain : audio_ports
{
  static consteval auto name() { return "Plain bypass"; }
  static consteval auto c_name() { return "test_bypass_plain"; }
  static consteval auto category() { return "Test"; }
  static consteval auto uuid() { return "3f0d3b5b-0f3a-4a0c-9d1f-8f1d4a3c5e03"; }
  static constexpr auto bypass_routes()
  {
    return std::pair{&decltype(inputs)::audio, &decltype(outputs)::audio};
  }
  void operator()(int) { }
};

struct Several
{
  halp_meta(name, "Several bypass routes")
  halp_meta(c_name, "test_bypass_several")
  halp_meta(category, "Test")
  halp_meta(uuid, "3f0d3b5b-0f3a-4a0c-9d1f-8f1d4a3c5e05")
  struct ins
  {
    halp::dynamic_audio_bus<"In", double> audio;
    halp::val_port<"Value", float> value;
  } inputs;
  struct outs
  {
    halp::val_port<"Value", float> value;
    halp::dynamic_audio_bus<"Out", double> audio;
  } outputs;
  halp_bypass(
      std::tuple{&ins::audio, &outs::audio}, std::tuple{&ins::value, &outs::value})
  void operator()(int) { }
};

struct None : audio_ports
{
  halp_meta(name, "No bypass")
  halp_meta(c_name, "test_bypass_none")
  halp_meta(category, "Test")
  halp_meta(uuid, "3f0d3b5b-0f3a-4a0c-9d1f-8f1d4a3c5e04")
  enum
  {
    no_bypass
  };
  void operator()(int) { }
};

template <typename T>
void check(score::Document& doc, int in, int out)
{
  oscr::ProcessModel<T> proc{
      TimeVal::fromMsecs(1000), Id<Process::ProcessModel>{1}, doc.context(),
      &doc.model()};
  const auto ports = proc.bypassPorts();
  CAPTURE(in, out);
  REQUIRE(ports.has_value() == (in >= 0));
  if(!ports)
    return;
  CHECK(ports->inlet == proc.inlets()[in]);
  CHECK(ports->outlet == proc.outlets()[out]);

  const auto others = proc.otherBypassPorts();
  if constexpr(std::is_same_v<T, Several>)
    CHECK(
        others
        == std::vector{Process::BypassPorts{proc.inlets()[1], proc.outlets()[0]}});
  else
    CHECK(others.empty());
}
}

TEST_CASE("A processor names its bypass ports", "[avnd][bypass]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    check<Unspecified>(*doc, 1, 0);
    check<WithHelper>(*doc, 2, 1);
    check<Plain>(*doc, 2, 1);
    check<Several>(*doc, 0, 1);
    check<None>(*doc, -1, -1);
  });
}
