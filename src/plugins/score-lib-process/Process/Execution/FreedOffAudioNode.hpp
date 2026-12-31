#pragma once
#include <score_lib_process_export.h>

namespace ossia
{
class graph_node;
}

namespace Execution
{
/**
 * @brief A node whose ports are freed with it, off the audio thread.
 *
 * Removing a process takes its node out of the graph and of the execution
 * state on the audio thread, then calls graph_node::clear() there, which
 * deletes the ports an owning node holds; some nodes need that, e.g. one whose
 * clear() frees a script engine on the thread it ran on. A node that also
 * derives from this class is never cleared: the node and its ports are freed
 * together when the GC queue releases it, on the UI thread.
 */
class SCORE_LIB_PROCESS_EXPORT FreedOffAudioNode
{
public:
  virtual ~FreedOffAudioNode();
};

//! Whether removing @p node clears it on the audio thread. On the UI thread.
SCORE_LIB_PROCESS_EXPORT
bool clearedOnAudio(const ossia::graph_node& node) noexcept;
}
