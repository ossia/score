#pragma once
#include <score_lib_process_export.h>

namespace Process
{
class ProcessModel;

/**
 * @brief Whether the processes created from now on propagate their audio.
 *
 * Shared because the two ends live in different plugins: the audio plugin owns
 * the setting, the scenario and nodal plugins create the processes.
 */
SCORE_LIB_PROCESS_EXPORT bool propagateNewProcesses() noexcept;
SCORE_LIB_PROCESS_EXPORT void setPropagateNewProcesses(bool b) noexcept;

//! For a process that was just created. A process that is loaded, pasted or
//! duplicated keeps the propagation it was saved with.
SCORE_LIB_PROCESS_EXPORT void initNewProcessPropagation(ProcessModel& proc);
}
