#pragma once
#include <Process/Preset.hpp>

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
//! In a file of the user library, by its name, with the other presets of this
//! kind of process. Tells when it cannot be written, under `title`.
void saveToLibrary(
    Process::Preset preset, const Process::ProcessModel& process, const QString& title,
    const score::DocumentContext& ctx);
}
