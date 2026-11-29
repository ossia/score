// Audio that crosses a bridge: its status nodes, and a warning in the
// messages when it runs out, not more than once every few seconds.

#include <Audio/BridgeStatus.hpp>

#include <ossia/audio/bridged_audio_parameter.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/generic/generic_device.hpp>

#include <QString>
#include <QStringList>
#include <QtGlobal>

#include <catch2/catch_all.hpp>

#include <vector>

namespace
{
QStringList g_warnings;
void capture(QtMsgType t, const QMessageLogContext&, const QString& msg)
{
  if(t == QtWarningMsg)
    g_warnings.push_back(msg);
}
}

TEST_CASE("a bridged input reports its state, and running out once", "[audio][status]")
{
  ossia::net::generic_device dev{"card"};
  auto& node = ossia::net::create_node(dev.get_root_node(), "in");
  auto bridge = std::make_shared<ossia::audio_bridge>();
  bridge->prepare(
      1, 48000., 48000., 128, 256, {.mode = ossia::audio_bridge_mode::back_pressure});
  node.set_parameter(std::make_unique<ossia::bridged_audio_input_parameter>(node, bridge, 256));
  auto& in = static_cast<ossia::bridged_audio_input_parameter&>(*node.get_parameter());
  Audio::addBridgeStatus(node, bridge);

  auto prev = qInstallMessageHandler(capture);
  Audio::updateBridgeStatus();
  for(auto n : {"/in/status/latency", "/in/status/drift", "/in/status/underruns",
                "/in/status/overruns"})
    CHECK(ossia::net::find_node(dev.get_root_node(), n));
  CHECK(g_warnings.empty());

  // 128 frames for 256 asked: it ran out
  std::vector<float> data(128, 0.5f);
  const float* ch[1]{data.data()};
  bridge->write(std::span<const float* const>(ch, 1), 128);
  in.pre_tick(256);
  Audio::updateBridgeStatus();
  REQUIRE(g_warnings.size() == 1);
  CHECK(g_warnings[0].contains("/in"));
  auto underruns = ossia::net::find_node(dev.get_root_node(), "/in/status/underruns");
  CHECK(ossia::convert<int>(underruns->get_parameter()->value()) == 1);

  // Again at once: counted, not logged again
  in.pre_tick(256);
  Audio::updateBridgeStatus();
  CHECK(g_warnings.size() == 1);
  CHECK(ossia::convert<int>(underruns->get_parameter()->value()) == 2);
  qInstallMessageHandler(prev);
}

TEST_CASE("an address's status is no longer refreshed once its node is gone", "[audio][status]")
{
  auto bridge = std::make_shared<ossia::audio_bridge>();
  bridge->prepare(
      1, 48000., 48000., 128, 256, {.mode = ossia::audio_bridge_mode::back_pressure});
  {
    ossia::net::generic_device dev{"card"};
    auto& node = ossia::net::create_node(dev.get_root_node(), "in");
    node.set_parameter(
        std::make_unique<ossia::bridged_audio_input_parameter>(node, bridge, 256));
    Audio::addBridgeStatus(node, bridge);
    Audio::updateBridgeStatus();
  }
  // The device and its nodes are gone: refreshing touches nothing of them
  Audio::updateBridgeStatus();
  CHECK(bridge.use_count() == 1);
}
