#pragma once
#include <score_plugin_audio_export.h>

#include <memory>

namespace ossia
{
class audio_bridge;
}
namespace ossia::net
{
class node_base;
}

namespace Audio
{
/**
 * Gives an address whose audio crosses a bridge (a second sound card, NDI,
 * GStreamer, libav, Ableton Link...) the nodes status/latency (ms),
 * status/drift (ppm), status/underruns and status/overruns. The device that
 * makes the address calls it; the status is refreshed until the node goes.
 * GUI thread.
 */
SCORE_PLUGIN_AUDIO_EXPORT void
addBridgeStatus(ossia::net::node_base& node, std::shared_ptr<ossia::audio_bridge> bridge);

//! Refreshes every status, and logs running out at most once every 5 s per address
SCORE_PLUGIN_AUDIO_EXPORT void updateBridgeStatus();
}
