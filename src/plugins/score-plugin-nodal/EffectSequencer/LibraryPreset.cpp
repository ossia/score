#include "LibraryPreset.hpp"

#include <Process/ApplicationPlugin.hpp>
#include <Process/Process.hpp>

#include <Library/LibrarySettings.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/tools/FilePath.hpp>
#include <score/widgets/MessageBox.hpp>

#include <QApplication>
#include <QDir>
#include <QSaveFile>

namespace EffectSequencer
{
void saveToLibrary(
    Process::Preset preset, const Process::ProcessModel& process, const QString& title,
    const score::DocumentContext& ctx)
{
  if(preset.data.isEmpty())
    return;
  const auto& app = ctx.app;
  const QString folder = app.settings<Library::Settings::Model>().getUserPresetsPath()
                         + "/" + process.prettyShortName();
  QString name = preset.name;
  name.replace('/', '-');
  name.replace('\\', '-');
  QDir{}.mkpath(folder);
  preset.path = score::addUniqueSuffix(folder + "/" + name + ".scp");
  QSaveFile f{preset.path};
  if(f.open(QIODevice::WriteOnly) && f.write(preset.toJson()) >= 0 && f.commit())
    app.applicationPlugin<Process::ApplicationPlugin>().addPreset(std::move(preset));
  else
    score::warning(
        qApp->activeWindow(), title,
        QObject::tr("%1 cannot be written: %2").arg(preset.path, f.errorString()));
}
}
