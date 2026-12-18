#include "DropHandler.hpp"

#include <score/application/ApplicationContext.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/tools/FilePath.hpp>
#include <score/tools/ThreadPool.hpp>

#include <QApplication>

#include <atomic>
#include <memory>
#include <QDebug>
#include <QFileInfo>
#include <QLocale>
#include <QEventLoop>
#include <QMessageBox>
#include <QProgressDialog>
#include <QTimer>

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
  ColumnGroups groups;
};

//! The probe of @p file, read on a worker: the window goes on being drawn
//! meanwhile, and says so when it lasts.
std::optional<Probe> probeOnWorker(const Reader& reader, const QString& file, QString& error)
{
  struct Job
  {
    const Reader* reader{};
    QString path;
    std::optional<Probe> probe;
    QString error;
    std::atomic_bool done{};
  };
  auto job = std::make_shared<Job>();
  job->reader = &reader;
  job->path = file;
  score::TaskPool::instance().post([job] {
    job->probe = job->reader->probe(job->path, job->error);
    job->done.store(true, std::memory_order_release);
  });

  std::unique_ptr<QProgressDialog> dialog;
  if(hasGui())
  {
    dialog = std::make_unique<QProgressDialog>(
        QObject::tr("Reading %1...").arg(QFileInfo{file}.fileName()), QString{}, 0, 0);
    dialog->setWindowModality(Qt::ApplicationModal);
    dialog->setCancelButton(nullptr);
    dialog->setMinimumDuration(300);
  }
  QEventLoop loop;
  QTimer poll;
  poll.setInterval(5);
  QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
    if(job->done.load(std::memory_order_acquire))
      loop.quit();
    else if(dialog)
      dialog->setValue(0);
  });
  poll.start();
  if(!job->done.load(std::memory_order_acquire))
    loop.exec(QEventLoop::ExcludeUserInputEvents);
  error = job->error;
  return std::move(job->probe);
}

//! How a dropped file is read: as its probe suggests, or as the user says in
//! the import dialog when the settings ask for it or the probe could not
//! decide. Nothing when it cannot be read or the user cancels.
//! @p askStorage: whether the storage is the drop's to choose.
//! The probe runs on a worker: when the dialog is always shown it opens at
//! once, "Reading...", and shows the file once read.
std::optional<Import> chooseImport(
    const Reader& reader, const QString& file, const score::DocumentContext& ctx,
    bool askStorage)
{
  auto& settings = ctx.app.settings<Settings::Model>();
  const bool embedDefault = askStorage && settings.embedOnDrop();

  const auto fromDialog = [&](ImportDialog& dialog) -> std::optional<Import> {
    if(!askStorage)
      dialog.hideStorage();
    if(dialog.exec() != QDialog::Accepted || !dialog.ready())
      return std::nullopt;
    Import res{dialog.recipe(), askStorage && dialog.embed(), dialog.groups()};
    if(askStorage && dialog.rememberStorage())
      settings.setDropStorage(
          res.embed ? Settings::DropStorages{}.embed : Settings::DropStorages{}.reference);
    return res;
  };

  if(settings.getShowImportDialog() && hasGui())
  {
    ImportDialog dialog{reader, file, embedDefault};
    auto res = fromDialog(dialog);
    if(!res && !dialog.readError().isEmpty())
      qWarning() << "Dataset:" << dialog.readError();
    return res;
  }

  QString error;
  auto probe = probeOnWorker(reader, file, error);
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

  // Without the dialog the columns are not grouped: a group is what the user
  // asks for, in the dialog or in the editor
  Import res{probe->suggested, embedDefault, {}};

  // Which sheet or dataset of the file is a choice only the user can make,
  // and so is the rate of sample indices: no file says it.
  const bool timed = res.recipe.timeColumn >= 0;
  const bool ask = (timed && probe->timeUnitAmbiguous)
                   || (timed && res.recipe.timeUnit == TimeUnit::SampleIndex)
                   || probe->headerAmbiguous || probe->parts.size() > 1;
  if(ask && hasGui())
  {
    ImportDialog dialog{reader, file, std::move(*probe), res.embed};
    return fromDialog(dialog);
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
  auto& [recipe, embed, groups] = *import;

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

  drop.setup = [source = score::relativizeFilePath(file, ctx), recipe, embed,
                groups](Process::ProcessModel& p, score::Dispatcher& disp) {
    auto& proc = static_cast<ProcessModel&>(p);
    // The recipe first: the source starts the read, with it
    disp.submit(new SetRecipe{proc, recipe});
    disp.submit(new SetSource{proc, source});
    if(!groups.empty())
      disp.submit(new SetGroups{proc, groups, score::IDocument::documentContext(proc)});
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
  // The groups taken in the dialog, in the same step, in place of the
  // process's; otherwise those stay, as when the file is chosen in the
  // inspector
  if(!import->groups.empty() && import->groups != proc->groups())
    disp.submit(new SetGroups{*proc, import->groups, ctx});
  disp.commit();
}
}
