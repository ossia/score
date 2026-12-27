#include "LibraryPreset.hpp"

#include <Process/ApplicationPlugin.hpp>
#include <Process/Process.hpp>

#include <Library/LibrarySettings.hpp>
#include <Library/PresetSaving.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>

namespace EffectSequencer
{
void saveToLibrary(
    Process::Preset preset, const Process::ProcessModel& process,
    const score::DocumentContext& ctx)
{
  if(preset.data.isEmpty())
    return;
  const auto& app = ctx.app;
  const QString folder = app.settings<Library::Settings::Model>().getUserPresetsPath()
                         + "/" + process.prettyShortName();
  const auto roots = score::pathRoots(ctx);
  if(auto saved = Library::saveNewPreset(
         {std::move(preset), folder, Process::presetFiles(process, roots), roots}))
    app.applicationPlugin<Process::ApplicationPlugin>().addPreset(std::move(*saved));
}
}
