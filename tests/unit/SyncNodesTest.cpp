// What a sync endpoint carries, as nodes of its device: every command one way
// and back, commands received set their node, a written node sends its
// command, and a received clock shows where it is.

#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/protocol.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/value/value_conversion.hpp>
#include <ossia/sync/nodes.hpp>

#include <catch2/catch_all.hpp>

#include <vector>

using namespace ossia::sync;

namespace
{
struct fake_endpoint final : endpoint
{
  std::vector<addressed_message> sent;
  bool send_command(const addressed_message& m) noexcept override
  {
    sent.push_back(m);
    return true;
  }
  void receive(const message& m, uint8_t device = 3) { push_command({device, m}); }
  void set(const source_sample& s) { publish(s); }
};

std::vector<message> every_command()
{
  smpte_time t{1, 2, 3, 4, 0, frame_rate::fps_25};
  std::vector<message> m{
      msg::play{},          msg::stop{},         msg::pause{},       msg::resume{},
      msg::deferred_play{}, msg::fast_forward{}, msg::rewind{},      msg::record_start{},
      msg::record_stop{},   msg::record_pause{}, msg::eject{},       msg::chase{false},
      msg::reset{},         msg::locate{t},      msg::locate_quarters{12.5},
      msg::shuttle{-2.},    msg::step{-3},       msg::set{7, 300, 1.5},
      msg::macro{12},       msg::show_load{4},   msg::key{'G'},      msg::soft_key{9}};
  for(int a = 0; a < 7; a++)
  {
    msg::cue c;
    c.action = msg::cue_action(a);
    c.number = cue_id{"17.5"};
    c.list = cue_id{"A"};
    c.path = cue_id{"p"};
    c.time = a == int(msg::cue_action::timed_go) ? 2.5 : 0.;
    m.push_back(c);
  }
  for(int a = 0; a < 11; a++)
    m.push_back(msg::show{msg::show_action(a), cue_id{"3"}});
  for(int a = 0; a < 6; a++)
    m.push_back(msg::clock{msg::clock_action(a), a == 3 ? t : smpte_time{}, cue_id{"2"}});
  return m;
}

bool same(const message& a, const message& b)
{
  if(a.index() != b.index())
    return false;
  auto x = to_node(a);
  auto y = to_node(b);
  return x && y && x->first == y->first && x->second == y->second;
}
}

TEST_CASE("every command is a node and back", "[sync][nodes]")
{
  for(const auto& m : every_command())
  {
    const auto n = to_node(m);
    REQUIRE(n);
    CAPTURE(n->first);
    const auto back = from_node(n->first, n->second, frame_rate::fps_25);
    REQUIRE(back);
    CHECK(same(*back, m));
  }
}

TEST_CASE("an endpoint's commands are nodes of its device, both ways", "[sync][nodes]")
{
  ossia::net::generic_device dev{"midi"};
  auto ep = std::make_shared<fake_endpoint>();
  {
    endpoint_nodes nodes{
        dev.get_root_node(), ep,
        {.name = "mmc", .commands = {.transport = true}, .send = true, .receive = true}};
    auto& root = dev.get_root_node();
    REQUIRE(ossia::net::find_node(root, "/mmc/play"));
    REQUIRE(ossia::net::find_node(root, "/mmc/locate"));
    CHECK_FALSE(ossia::net::find_node(root, "/mmc/cue/go"));

    // Received: the node, and the device it came from; not sent back
    ep->receive(msg::locate{smpte_time{0, 0, 10, 0, 0, frame_rate::fps_25}}, 5);
    nodes.poll();
    auto locate = ossia::net::find_node(root, "/mmc/locate")->get_parameter();
    CHECK(ossia::convert<std::string>(locate->value()) == "00:00:10:00");
    CHECK(ossia::convert<int>(
              ossia::net::find_node(root, "/mmc/device")->get_parameter()->value())
          == 5);
    CHECK(ep->sent.empty());

    // Written: sent
    ossia::net::find_node(root, "/mmc/play")->get_parameter()->push_value(ossia::impulse{});
    locate->push_value(std::string{"01:00:00:00"});
    REQUIRE(ep->sent.size() == 2);
    CHECK(std::holds_alternative<msg::play>(ep->sent[0].msg));
    REQUIRE(std::holds_alternative<msg::locate>(ep->sent[1].msg));
    CHECK(std::get<msg::locate>(ep->sent[1].msg).time.hours == 1);
  }
  // Gone with it
  CHECK_FALSE(ossia::net::find_node(dev.get_root_node(), "/mmc"));
}

TEST_CASE("a received clock shows where it is, as text and as a number", "[sync][nodes]")
{
  ossia::net::generic_device dev{"midi"};
  auto ep = std::make_shared<fake_endpoint>();
  endpoint_nodes nodes{dev.get_root_node(), ep, {.name = "mtc", .clock = true, .receive = true}};
  auto& root = dev.get_root_node();
  auto value = [&](const char* p) { return ossia::net::find_node(root, p)->get_parameter()->value(); };

  source_sample s;
  s.valid = true;
  s.running = false;
  s.rate = frame_rate::fps_25;
  s.position = 3600. + 2. + 12. / 25.;
  s.host_ns = host_now_ns();
  ep->set(s);
  nodes.poll();
  CHECK(ossia::convert<std::string>(value("/mtc")) == "01:00:02:12");
  CHECK(ossia::convert<float>(value("/mtc/position")) == Catch::Approx(3602.48));
  CHECK(ossia::convert<std::string>(value("/mtc/rate")) == "25");
  CHECK_FALSE(ossia::convert<bool>(value("/mtc/running")));

  // Gone silent: not running
  s.running = true;
  ep->set(s);
  nodes.poll();
  CHECK(ossia::convert<bool>(value("/mtc/running")));
  ep->set(source_sample{});
  nodes.poll();
  CHECK_FALSE(ossia::convert<bool>(value("/mtc/running")));
}

namespace
{
//! A device's own protocol: what reaches it
struct recording_protocol final : ossia::net::protocol_base
{
  int pushes{};
  recording_protocol()
      : protocol_base{flags{}}
  {
  }
  bool pull(ossia::net::parameter_base&) override { return false; }
  bool push(const ossia::net::parameter_base&, const ossia::value&) override
  {
    pushes++;
    return true;
  }
  bool push_raw(const ossia::net::full_parameter_data&) override
  {
    pushes++;
    return true;
  }
  bool observe(ossia::net::parameter_base&, bool) override { return false; }
  bool update(ossia::net::node_base&) override { return false; }
};
}

TEST_CASE("a device's sync nodes never go through the device's own protocol", "[sync][nodes]")
{
  auto proto = std::make_unique<recording_protocol>();
  auto& rec = *proto;
  ossia::net::generic_device dev{std::move(proto), "osc"};
  auto ep = std::make_shared<fake_endpoint>();
  endpoint_nodes nodes{
      dev.get_root_node(), ep,
      {.name = "commands",
       .commands = {.transport = true, .cues = true},
       .clock = true,
       .send = true,
       .receive = true}};

  // Written: to the endpoint, not as an OSC message of that address
  ossia::net::find_node(dev.get_root_node(), "/commands/play")
      ->get_parameter()
      ->push_value(ossia::impulse{});
  CHECK(ep->sent.size() == 1);

  // Received, and a clock: set for the listeners, not sent out either
  int heard = 0;
  ossia::net::find_node(dev.get_root_node(), "/commands/cue/go")
      ->get_parameter()
      ->add_callback([&](const ossia::value&) { heard++; });
  ep->receive(msg::cue{msg::cue_action::go, cue_id{"3"}, {}, {}, 0.});
  source_sample s;
  s.valid = true;
  s.host_ns = host_now_ns();
  ep->set(s);
  nodes.poll();
  CHECK(heard == 1);
  CHECK(ep->sent.size() == 1);
  CHECK(rec.pushes == 0);
}
TEST_CASE("a clock that went quiet shows as stopped where it stopped", "[sync][nodes]")
{
  ossia::net::generic_device dev{"midi"};
  auto ep = std::make_shared<fake_endpoint>();
  endpoint_nodes nodes{dev.get_root_node(), ep, {.name = "mtc", .clock = true, .receive = true}};
  auto& root = dev.get_root_node();
  source_sample s;
  s.valid = true;
  s.running = true;
  s.position = 100.;
  s.host_ns = host_now_ns();
  ep->set(s);
  nodes.poll();
  CHECK(ossia::convert<bool>(ossia::net::find_node(root, "/mtc/running")->get_parameter()->value()));

  s.host_ns = host_now_ns() - int64_t(2e9);
  ep->set(s);
  nodes.poll();
  CHECK_FALSE(ossia::convert<bool>(ossia::net::find_node(root, "/mtc/running")->get_parameter()->value()));
  CHECK(ossia::convert<float>(ossia::net::find_node(root, "/mtc/position")->get_parameter()->value())
        == Catch::Approx(100.f));
}

