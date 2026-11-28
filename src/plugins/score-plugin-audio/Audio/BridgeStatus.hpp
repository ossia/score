#pragma once
#include <score_plugin_audio_export.h>

namespace ossia::net
{
class node_base;
}

namespace Audio
{
/**
 * Gives every audio parameter of a tree that crosses an audio bridge (NDI,
 * GStreamer, libav, Ableton Link...) the nodes status/latency (ms),
 * status/drift (ppm), status/underruns and status/overruns, and refreshes
 * them. GUI thread.
 */
SCORE_PLUGIN_AUDIO_EXPORT void updateBridgeStatus(ossia::net::node_base& root);
}
