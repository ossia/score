#pragma once
#include <Process/Preset.hpp>

#include <score_plugin_nodal_export.h>

namespace Process
{
class ProcessModel;
}
namespace score
{
struct DocumentContext;
}
namespace EffectSequencer
{
//! In a file of the user library, by its name, with the other presets of the kind of
//! `process`, which it is a part of. Asks about its files and tells when it cannot be
//! written, as for the preset of a process.
SCORE_PLUGIN_NODAL_TEST_EXPORT void saveToLibrary(
    Process::Preset preset, const Process::ProcessModel& process,
    const score::DocumentContext& ctx);
}
