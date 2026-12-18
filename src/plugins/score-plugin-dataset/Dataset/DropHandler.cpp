#include "DropHandler.hpp"

#include <score/application/ApplicationContext.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/tools/FilePath.hpp>

#include <QApplication>
#include <QDebug>
#include <QFileInfo>
#include <QLocale>
#include <QMessageBox>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/ImportDialog.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Reader.hpp>
#include <Dataset/Settings/Model.hpp>

namespace Dataset
{
namespace
{
bool hasGui()
{
  return qobject_cast<QApplication*>(qApp) != nullptr;
}

struct Import
{
  Recipe recipe;
  bool embed{};
};

//! How a dropped file is read: as its probe suggests, or as the user says in
//! the import dialog when the settings ask for it or the probe could not
//! decide. Nothing when it cannot be read or the user cancels.
//! @p askStorage: whether the storage is the drop's to choose.
std::optional<Import> chooseImport(
    const Reader& reader, const QString& file, const score::DocumentContext& ctx,
    bool askStorage)
{
  QString error;
  auto probe = reader.probe(file, error);
  if(!probe)
  {
    qWarning() << "Dataset:" << error;
    if(hasGui())
      QMessageBox::warning(
          nullptr, QObject::tr("Import"),
          QObject::tr("Could not import %1.\n\n%2")
              .arg(QFileInfo{file}.fileName(), error));
    return std::nullopt;
  }

  auto& settings = ctx.app.settings<Settings::Model>();
  Import res{probe->suggested, askStorage && settings.embedOnDrop()};

  // Which sheet or dataset of the file is a choice only the user can make,
  // and so is the rate of sample indices: no file says it.
  const bool timed = res.recipe.timeColumn >= 0;
  const bool ask = settings.getShowImportDialog()
                   || (timed && probe->timeUnitAmbiguous)
                   || (timed && res.recipe.timeUnit == TimeUnit::SampleIndex)
                   || probe->headerAmbiguous || probe->parts.size() > 1;
  if(ask && hasGui())
  {
    ImportDialog dialog{reader, file, std::move(*probe), res.embed};
    if(!askStorage)
      dialog.hideStorage();
    if(dialog.exec() != QDialog::Accepted)
      return std::nullopt;
    res.recipe = dialog.recipe();
    res.embed = askStorage && dialog.embed();
    if(askStorage && dialog.rememberStorage())
      settings.setDropStorage(
          res.embed ? Settings::DropStorages{}.embed : Settings::DropStorages{}.reference);
  }
  return res;
}
}

QSet<QString> DropHandler::fileExtensions() const noexcept
{
  QSet<QString> ext;
  for(const auto& r : score::AppContext().interfaces<ReaderList>())
    ext.unite(r.extensions());
  return ext;
}

void DropHandler::dropPath(
    std::vector<ProcessDrop>& vec, const score::FilePath& filename,
    const score::DocumentContext& ctx) const noexcept
{
  const QString& file = filename.absolute;
  const auto& readers = ctx.app.interfaces<ReaderList>();
  const Reader* reader = readers.forPath(file);
  if(!reader)
    return;

  auto import = chooseImport(*reader, file, ctx, true);
  if(!import)
    return;
  auto& [recipe, embed] = *import;

  // Too large for the document: linked, and played from the file
  if(embed)
  {
    const int64_t budget = ctx.app.settings<Settings::Model>().memoryBudgetBytes();
    if(const int64_t size = reader->memoryEstimate(file, recipe); size > budget)
    {
      embed = false;
      const QLocale loc;
      qWarning().noquote() << QObject::tr(
                                  "Data import: %1 (%2) is larger than the memory "
                                  "budget (%3, Settings > Data). It is linked, not "
                                  "embedded: the document needs the file.")
                                  .arg(
                                      QFileInfo{file}.fileName(),
                                      loc.formattedDataSize(size),
                                      loc.formattedDataSize(budget));
    }
  }

  ProcessDrop drop;
  drop.creation.key = Metadata<ConcreteKey_k, ProcessModel>::get();
  drop.creation.prettyName = filename.basename;
  // Real times: the box lasts as long as the data. Rows at a rate have no
  // duration of their own.
  if(auto span = reader->timeSpan(file, recipe); span && *span > 0)
    drop.duration = TimeVal::fromMsecs(double(*span) / 1e6);

  drop.setup = [source = score::relativizeFilePath(file, ctx), recipe,
                embed](Process::ProcessModel& p, score::Dispatcher& disp) {
    auto& proc = static_cast<ProcessModel&>(p);
    // The recipe first: the source starts the read, with it
    disp.submit(new SetRecipe{proc, recipe});
    disp.submit(new SetSource{proc, source});
    // Keeps the read in flight: the table it gives is the one embedded
    if(embed)
      disp.submit(new SetStorage{proc, StorageMode::Embedded});
  };
  vec.push_back(std::move(drop));
}

bool NodeDropHandler::accepts(
    const Process::ProcessModel& proc, const QString& path) const noexcept
{
  return qobject_cast<const ProcessModel*>(&proc)
         && score::AppContext().interfaces<ReaderList>().forPath(path);
}

void NodeDropHandler::drop(
    const Process::ProcessModel& p, const score::FilePath& path,
    const score::DocumentContext& ctx) const
{
  auto* proc = qobject_cast<const ProcessModel*>(&p);
  const Reader* reader = ctx.app.interfaces<ReaderList>().forPath(path.absolute);
  if(!proc || !reader)
    return;
  auto import = chooseImport(*reader, path.absolute, ctx, false);
  if(!import)
    return;

  // As the inspector changes the file: referenced. Embedding it would take
  // the table being read, which is not there until the read ends.
  MacroCommandDispatcher<ChangeFile> disp{ctx.commandStack};
  disp.submit(new SetRecipe{*proc, import->recipe});
  if(proc->storage() == StorageMode::Embedded)
    disp.submit(new SetStorage{*proc, StorageMode::Reference});
  disp.submit(new SetSource{*proc, path.relative});
  disp.commit();
}
}
