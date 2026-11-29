// Sync over OSC: cues and transport in the score, QLab and Eos namespaces,
// read from the test fixtures (copies of the user library's files), and the
// position of a timeline, between two OSC devices on this machine.

#include <ossia/network/context.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/protocols/osc/osc_factory.hpp>
#include <ossia/sync/osc_endpoint.hpp>

#include <catch2/catch_all.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>
#include "AllocCounter.hpp"

using namespace ossia::sync;
namespace msg = ossia::sync::msg;

namespace
{
msg::cue go(std::string_view n, std::string_view list = {})
{
  msg::cue c;
  c.number = cue_id{n};
  c.list = cue_id{list};
  return c;
}

std::string read_file(const std::filesystem::path& p)
{
  std::ifstream f{p};
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

//! A namespace file, as score's tests ship it
std::shared_ptr<const osc_commands> load(const char* name)
{
  std::string error;
  auto c = osc_commands::from_json(
      read_file(std::filesystem::path{SCORE_TEST_OSC_ROOT} / (std::string{name} + ".json")),
      &error);
  INFO(name << ": " << error);
  REQUIRE(c);
  return std::make_shared<const osc_commands>(std::move(*c));
}

std::shared_ptr<const osc_commands> score_ns_()
{
  static const auto c = load("score");
  return c;
}
std::shared_ptr<const osc_commands> qlab_()
{
  static const auto c = load("qlab");
  return c;
}
std::shared_ptr<const osc_commands> eos_()
{
  static const auto c = load("eos");
  return c;
}

std::optional<message>
parse(const std::shared_ptr<const osc_commands>& ns, std::string_view a, ossia::value v = ossia::impulse{})
{
  return ns->parse(a, v, frame_rate::fps_25);
}

std::optional<ossia::net::full_parameter_data>
format(const std::shared_ptr<const osc_commands>& ns, const message& m)
{
  return ns->format(m, frame_rate::fps_25);
}

template <typename T>
const T* as(const std::optional<message>& m)
{
  return m ? std::get_if<T>(&*m) : nullptr;
}

std::unique_ptr<ossia::net::generic_device>
osc_device(ossia::net::network_context_ptr ctx, uint16_t in, uint16_t out, std::string name)
{
  using conf = ossia::net::osc_protocol_configuration;
  return std::make_unique<ossia::net::generic_device>(
      ossia::net::make_osc_protocol(
          ctx, {.mode = conf::MIRROR,
                .version = conf::OSC1_1,
                .transport = ossia::net::udp_configuration{
                    {.local = ossia::net::inbound_socket_configuration{
                         .bind = "127.0.0.1", .port = in},
                     .remote = ossia::net::outbound_socket_configuration{
                         .host = "127.0.0.1", .port = out}}}}),
      std::move(name));
}

void run(ossia::net::network_context_ptr& ctx, int ms)
{
  ctx->context.restart();
  ctx->context.run_for(std::chrono::milliseconds(ms));
}
}

TEST_CASE("each OSC namespace reads back what it writes", "[sync][osc]")
{
  const std::vector<message> messages{
      msg::play{}, msg::stop{}, msg::pause{}, msg::resume{}, go("17.5"),
      msg::cue{msg::cue_action::stop, cue_id{"4"}}};
  for(auto ns : {score_ns_(), qlab_()})
    for(const auto& m : messages)
    {
      // QLab has no play: score's start is QLab's GO
      if(ns == qlab_() && std::holds_alternative<msg::play>(m))
      {
        auto d = format(ns, m);
        REQUIRE(d);
        CHECK(d->address == "/go");
        continue;
      }
      auto d = format(ns, m);
      REQUIRE(d);
      INFO(d->address);
      auto back = parse(ns, d->address, d->value());
      REQUIRE(back);
      CHECK(back->index() == m.index());
      if(auto c = std::get_if<msg::cue>(&m))
      {
        auto bc = std::get_if<msg::cue>(&*back);
        REQUIRE(bc);
        CHECK(bc->number == c->number);
        CHECK(bc->action == c->action);
      }
    }

  // score: a locate, as timecode or seconds
  auto d = format(score_ns_(), msg::locate{from_seconds(3601., frame_rate::fps_25)});
  REQUIRE(d);
  CHECK(d->address == "/locate");
  CHECK(ossia::convert<std::string>(d->value()) == "01:00:01:00");
  auto l = as<msg::locate>(parse(score_ns_(), "/locate", ossia::value{90.f}));
  REQUIRE(l);
  CHECK(to_seconds(l->time) == Catch::Approx(90.));
}

TEST_CASE("QLab and Eos addresses", "[sync][osc]")
{
  auto c = as<msg::cue>(parse(qlab_(), "/cue/17.5/start"));
  REQUIRE(c);
  CHECK(c->number.view() == "17.5");
  CHECK(c->action == msg::cue_action::go);
  c = as<msg::cue>(parse(qlab_(), "/go"));
  REQUIRE(c);
  CHECK(c->number.empty());
  CHECK(as<msg::stop>(parse(qlab_(), "/panic")));
  CHECK_FALSE(parse(qlab_(), "/cue/1/start/extra"));
  CHECK_FALSE(parse(qlab_(), "/eos/cue/1/fire"));

  // What Eos sends when its cues fire, and what is sent to it
  c = as<msg::cue>(parse(eos_(), "/eos/out/event/cue/2/17/fire"));
  REQUIRE(c);
  CHECK(c->number.view() == "17");
  CHECK(c->list.view() == "2");
  auto d = format(eos_(), go("5", "3"));
  REQUIRE(d);
  CHECK(d->address == "/eos/cue/3/5/fire");
  d = format(eos_(), go("5"));
  REQUIRE(d);
  CHECK(d->address == "/eos/cue/5/fire");
  d = format(eos_(), msg::play{});
  REQUIRE(d);
  CHECK(d->address == "/eos/key/go_0");
  CHECK_FALSE(format(eos_(), msg::locate{}));
}

TEST_CASE("cues and the transport go from one OSC device to another", "[sync][osc]")
{
  auto ctx = std::make_shared<ossia::net::network_context>();
  auto a = osc_device(ctx, 39771, 39772, "a");
  auto b = osc_device(ctx, 39772, 39771, "b");
  osc_endpoint tx{*a, {.send = true, .commands = true, .command_map = qlab_()}};
  osc_endpoint rx{*b, {.receive = true, .commands = true, .command_map = qlab_()}};

  CHECK(tx.send_command({0x7F, go("12")}));
  const tick_info t{host_now_ns(), 512, 48000.};
  timeline_state at;
  at.running = true;
  tx.transport(t, transport_event::started, at);
  run(ctx, 100);

  std::vector<message> got;
  addressed_message m;
  while(rx.pop_command(m))
    got.push_back(m.msg);
  REQUIRE(got.size() == 2);
  auto c = std::get_if<msg::cue>(&got[0]);
  REQUIRE(c);
  CHECK(c->number.view() == "12");
  // QLab's GO: the next cue
  c = std::get_if<msg::cue>(&got[1]);
  REQUIRE(c);
  CHECK(c->number.empty());

  // Once detached, it hears nothing
  rx.detach();
  CHECK(tx.send_command({0x7F, go("13")}));
  run(ctx, 100);
  CHECK_FALSE(rx.pop_command(m));
}

TEST_CASE("a timeline's position goes over OSC and can be followed", "[sync][osc]")
{
  auto ctx = std::make_shared<ossia::net::network_context>();
  auto a = osc_device(ctx, 39773, 39774, "a");
  auto b = osc_device(ctx, 39774, 39773, "b");
  osc_endpoint tx{
      *a, {.send = true, .position = true, .prefix = "show/", .position_rate = 20., .offset = 3600.}};
  osc_endpoint rx{*b, {.receive = true, .position = true, .prefix = "/show"}};

  // Started at 10 s, then 5 ticks of 10 ms: 20 a second lets one more through
  int64_t now = host_now_ns();
  timeline_state tl;
  tl.running = true;
  tl.seconds = 10.;
  tl.tempo = 90.;
  tx.transport({now, 480, 48000.}, transport_event::started, tl);
  for(int i = 0; i < 6; i++)
  {
    auto before = tl;
    tl.seconds += 0.01;
    now += 10'000'000;
    tx.send({now, 480, 48000.}, before, tl);
  }
  run(ctx, 100);

  const auto s = rx.source();
  REQUIRE(s.valid);
  CHECK(s.running);
  CHECK(s.domain == time_domain::seconds);
  CHECK(s.position == Catch::Approx(3610.05).epsilon(0).margin(1e-3));
  auto smpte = ossia::net::find_node(b->get_root_node(), "/show/smpte");
  CHECK_FALSE(smpte);

  // Stopped: the clock stops where it was
  tl.running = false;
  tx.transport({now, 480, 48000.}, transport_event::stopped, tl);
  run(ctx, 100);
  CHECK_FALSE(rx.source().running);
}

TEST_CASE("the namespace files score's tests use are the user library's", "[sync][osc]")
{
  const char* lib = std::getenv("SCORE_USER_LIBRARY");
  const char* home = std::getenv("HOME");
  if(!(lib && *lib) && !home)
    SKIP("no HOME and no SCORE_USER_LIBRARY");
  const std::filesystem::path root
      = lib && *lib ? std::filesystem::path{lib}
                    : std::filesystem::path{home} / "Documents/ossia/score/packages/default";
  if(!std::filesystem::exists(root / "Sync/OSC"))
    SKIP("no user library at " << root.string() << " (set SCORE_USER_LIBRARY)");
  for(auto name : {"score", "qlab", "eos"})
  {
    INFO(name);
    CHECK(
        read_file(root / "Sync/OSC" / (std::string{name} + ".json"))
        == read_file(std::filesystem::path{SCORE_TEST_OSC_ROOT} / (std::string{name} + ".json")));
  }
}

TEST_CASE("a namespace file that is not one says why", "[sync][osc]")
{
  std::string error;
  CHECK_FALSE(osc_commands::from_json("[]", &error));
  CHECK_FALSE(error.empty());
  CHECK_FALSE(osc_commands::from_json(R"({"commands": [{"message": "dance", "address": "/x"}]})", &error));
  CHECK(error.find("message") != std::string::npos);
  CHECK_FALSE(osc_commands::from_json(R"({"commands": [{"message": "play", "address": "x"}]})", &error));
  CHECK_FALSE(osc_commands::from_json(R"({"commands": [{"message": "play", "address": "/{cue}"}]})", &error));
  CHECK_FALSE(osc_commands::from_json(R"({"commands": [{"message": "locate", "address": "/l"}]})", &error));
  auto ok = osc_commands::from_json(R"({"name": "x", "commands": []})", &error);
  REQUIRE(ok);
  CHECK(ok->name() == "x");
}

TEST_CASE("sending the position and the transport over OSC does not allocate", "[sync][osc][realtime]")
{
  auto ctx = std::make_shared<ossia::net::network_context>();
  auto a = osc_device(ctx, 39793, 39794, "a");
  osc_endpoint tx{
      *a, {.send = true,
           .commands = true,
           .command_map = qlab_(),
           .position = true,
           .prefix = "/show",
           .position_rate = 1000.}};
  int64_t now = host_now_ns();
  timeline_state tl;
  tl.running = true;
  tl.seconds = 3599.5;
  tx.send({now, 480, 48000.}, tl, tl);

  alloc_counter::scope count;
  tx.transport({now, 480, 48000.}, transport_event::started, tl);
  for(int i = 0; i < 100; i++)
  {
    auto before = tl;
    tl.seconds += 0.01;
    now += 10'000'000;
    tx.send({now, 480, 48000.}, before, tl);
  }
  tx.transport({now, 480, 48000.}, transport_event::located, tl);
  tl.running = false;
  tx.transport({now, 480, 48000.}, transport_event::stopped, tl);
  CHECK(count.allocations() == 0);
}
