#include "DropHandler.hpp"

#include <score/application/ApplicationContext.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/tools/FilePath.hpp>
#include <score/tools/ThreadPool.hpp>

#include <QApplication>

#include <algorithm>
#include <atomic>
#include <memory>
#include <numeric>
#include <QDebug>
#include <QFileInfo>
#include <QLocale>
#include <QEventLoop>
#include <QMessageBox>
#include <QPointer>
#include <QProgressDialog>
#include <QTimer>

#include <Automation/AutomationModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/ConvertToAutomations.hpp>
#include <Dataset/Playback.hpp>
#include <Dataset/ImportDialog.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Reader.hpp>
#include <Dataset/Settings/Model.hpp>
#include <Dataset/Stream.hpp>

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
  //! The import dialog asked the order and the storage
  bool dialog{};
  //! How long the data lasts in score, and so the box's length, and how the
  //! rows play between them: what the dialog said; without it, as they are
  std::optional<TimeScale> scale;
  std::optional<Interpolation> interpolation;
  //! Where the data starts, for a scale on the calendar: from the dialog
  std::optional<int64_t> first;
  //! What the rows imported last in the data's time, as the dialog showed
  //! it: the box's length when the file does not say its span (rows at a
  //! rate, formats read whole to know it)
  std::optional<int64_t> span;
  //! The dialog read the rows for it, rather than estimating it
  bool spanRead{};
  //! The rows imported: the process's range
  RowRange range;
  //! Automations, one per numeric column, rather than a Dataset
  bool automations{};
  //! Where the automations go in the box
  AutomationSlots slots{};
};

//! Who chooses the storage of a dropped file
enum class StorageChoice
{
  //! A new Dataset: the dialog's choice, which may become the default
  Drop,
  //! A Dataset that embeds its table: embedded too or linked, for this file
  EmbeddedProcess,
  //! A linked Dataset: linked
  Linked
};

//! What @p f returns, run on a worker: @p file is read meanwhile. The window
//! goes on being drawn, without user input, and says so when it lasts.
//! Nothing when @p f throws, and @p failed says why.
template <typename F>
auto onWorker(const QString& file, F f, QString& failed) -> std::optional<decltype(f())>
{
  using R = decltype(f());
  struct Job
  {
    explicit Job(F f)
        : f{std::move(f)}
    {
    }
    F f;
    std::optional<R> result;
    std::exception_ptr error;
    std::atomic_bool done{};
  };
  auto job = std::make_shared<Job>(std::move(f));
  score::TaskPool::instance().post([job, readerJob = ReaderJob{}] {
    const auto ending = readerJob.scope();
    try
    {
      job->result.emplace(job->f());
    }
    catch(...)
    {
      job->error = std::current_exception();
    }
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
  if(job->error)
  {
    failed = exceptionText(job->error);
    return std::nullopt;
  }
  return std::move(job->result);
}

//! @p file could not be read: @p why, shown
void readFailed(const QString& file, const QString& why)
{
  qWarning().noquote() << "Dataset:" << file << why;
  if(hasGui())
    QMessageBox::warning(
        nullptr, QObject::tr("Import"),
        QObject::tr("Could not read %1.\n\n%2").arg(QFileInfo{file}.fileName(), why));
}

//! The probe of @p file, read on a worker.
std::optional<Probe> probeOnWorker(const Reader& reader, const QString& file, QString& error)
{
  auto res = onWorker(file, [r = &reader, file] {
    QString e;
    auto p = r->probe(file, e);
    return std::pair{std::move(p), std::move(e)};
  }, error);
  if(!res)
    return std::nullopt;
  error = std::move(res->second);
  return std::move(res->first);
}

//! How a dropped file is read: as its probe suggests, or as the user says in
//! the import dialog when the settings ask for it or the probe could not
//! decide. Nothing when it cannot be read or the user cancels.
//! The probe runs on a worker: when the dialog is always shown it opens at
//! once, "Reading...", and shows the file once read.
//! The dialog asks the order of the rows, the time scale and, for a new
//! Dataset or one that embeds its table, the storage. Without it, the rows
//! are by time at 1:1, and the storage for an embedded Dataset is left to
//! the caller (askEmbedNewFile).
//! @p current: the process that gets the file, whose scale and interpolation
//! the dialog shows to start with.
std::optional<Import> chooseImport(
    const Reader& reader, const QString& file, const score::DocumentContext& ctx,
    StorageChoice storage, const ProcessModel* current = nullptr)
{
  auto& settings = ctx.app.settings<Settings::Model>();
  const bool embedDefault = storage == StorageChoice::EmbeddedProcess
                            || (storage == StorageChoice::Drop && settings.embedOnDrop());

  const auto fromDialog = [&](ImportDialog& dialog) -> std::optional<Import> {
    if(storage == StorageChoice::Linked)
      dialog.hideStorage();
    else if(storage == StorageChoice::EmbeddedProcess)
      dialog.hideRemember();
    // A file for a Dataset that is there: its source
    if(storage != StorageChoice::Drop)
      dialog.hideImportAs();
    if(current)
      dialog.presetProcess(current->timeScale(), current->interpolation());
    if(dialog.exec() != QDialog::Accepted || !dialog.ready())
      return std::nullopt;
    Import res{
        dialog.recipe(), storage != StorageChoice::Linked && dialog.embed(), dialog.groups(),
        true, dialog.timeScale(), dialog.interpolation(), dialog.firstTime(),
        dialog.importedSpan(), !dialog.summary().secondsEstimated, dialog.rowRange(),
        dialog.importAsAutomations(), dialog.automationSlots()};
    if(storage == StorageChoice::Drop && dialog.rememberStorage())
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

namespace
{
//! @p file as automations: its table read here, on a worker, each numeric
//! column an automation as Convert to automations makes it, all in the box
//! of the drop, as long as the rows imported, in a slot each or all in one
//! as chosen. Nothing when it cannot be read.
void dropAutomations(
    std::vector<Process::ProcessDropHandler::ProcessDrop>& vec, const Reader& reader,
    const score::FilePath& filename, const Import& import)
{
  const QString& file = filename.absolute;
  const auto refuse = [&](const QString& error) {
    qWarning().noquote() << "Dataset:" << error;
    if(hasGui())
      QMessageBox::warning(
          nullptr, QObject::tr("Import"),
          QObject::tr("Could not import %1.\n\n%2").arg(filename.filename, error));
  };
  // The dialog can be accepted before it knows the size of the file
  const int64_t budget
      = score::AppContext().settings<Settings::Model>().memoryBudgetBytes();
  QString failed;
  auto read = onWorker(file, [r = &reader, file, budget, recipe = import.recipe] {
    Progress progress;
    QString e;
    const Recipe read = readRecipe(recipe);
    if(const int64_t size = r->memoryEstimate(file, read); size > budget)
    {
      const QLocale loc;
      return std::pair{
          TablePtr{}, QObject::tr("It exceeds the memory budget (%1, budget %2): import it "
                                  "as a Dataset")
                          .arg(loc.formattedDataSize(size), loc.formattedDataSize(budget))};
    }
    auto t = r->read(file, read, progress, e);
    return std::pair{std::move(t), std::move(e)};
  }, failed);
  if(!read)
    return refuse(failed);
  auto& [table, error] = *read;
  if(!table)
    return refuse(error);

  const TimeScale scale = import.scale.value_or(TimeScale{});
  AutomationSource src;
  src.table = table;
  src.columns.resize(table->columns.size());
  std::iota(src.columns.begin(), src.columns.end(), 0);
  src.range = import.range;
  src.interpolation = import.interpolation.value_or(Interpolation::Step);
  src.calendar = calendarOf(scale, timesAreDates(import.recipe));
  src.timeScale = scale.ratio();

  // As long as the rows imported at the scale: the table says it exactly
  Rows rows{*table};
  const auto span = Playback::computeSpan(rows, import.range);
  std::optional<TimeVal> duration;
  if(!span.empty() && span.dataNs > 0)
    duration = scoreDuration(rows.time.empty() ? 0 : rows.time[span.first], span.dataNs,
                             src.calendar, scale);
  // Following the box: stretched over it
  src.timing = Timing::FollowsParent;
  src.duration = duration.value_or(TimeVal::fromMsecs(10000.));

  auto made = onWorker(file, [&src] { return automationCurves(src); }, failed);
  if(!made)
    return refuse(failed);
  auto& curves = *made;
  if(curves.curves.empty())
    return refuse(QObject::tr("It has no numeric column to automate"));
  const auto key = Metadata<ConcreteKey_k, Automation::ProcessModel>::get();
  // The slot the automations share, set by the first one placed
  auto shared = std::make_shared<std::optional<int>>();
  for(auto& c : curves.curves)
  {
    Process::ProcessDropHandler::ProcessDrop drop;
    drop.creation = Process::ProcessData{key, c.name, {}};
    drop.duration = duration;
    drop.setup = [c = std::move(c), slots = import.slots,
                  shared](Process::ProcessModel& p, score::Dispatcher& disp) {
      // The scenario's drop puts an automation in the first slot there is.
      // Not in a box, as a node: where the drop puts it.
      if(auto* box = qobject_cast<Scenario::IntervalModel*>(p.parent()))
        placeAutomation(*box, p, slots, *shared, disp);
      // The box's length when the rows say none
      setupAutomation(p, c, p.duration(), disp);
    };
    vec.push_back(std::move(drop));
  }
}
}

QSet<QString> DropHandler::fileExtensions() const noexcept
{
  QSet<QString> ext;
  for(const auto& r : score::AppContext().interfaces<ReaderList>())
    ext.unite(r.extensions());
  return ext;
}

UuidKey<Process::ProcessModel> DropHandler::processKey() const noexcept
{
  return Metadata<ConcreteKey_k, ProcessModel>::get();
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

  auto import = chooseImport(*reader, file, ctx, StorageChoice::Drop);
  if(!import)
    return;
  [[maybe_unused]] auto& [recipe, embed, groups, dialog, chosenScale, interpolation, first,
                          shownSpan, spanRead, range, automations, slots]
      = *import;
  const TimeScale scale = chosenScale.value_or(TimeScale{});
  if(automations)
  {
    dropAutomations(vec, *reader, filename, *import);
    return;
  }

  // What the file holds, read on a worker: whether it is too large to
  // embed, and how long the box lasts
  struct Measures
  {
    int64_t size{};
    std::optional<int64_t> span;
    //! Where the rows of the range start and how long they last
    std::optional<int64_t> first, rangeSpan;
    //! What the outlets are made of, with the command that sets the file
    std::optional<ColumnList> columns;
  };
  const int64_t budget = ctx.app.settings<Settings::Model>().memoryBudgetBytes();
  // Some rows, which the dialog did not read: their times are, for the box
  const bool measured = range != RowRange{} && !spanRead;
  QString failed;
  const auto measures = onWorker(
      file, [reader, file, recipe = recipe, sized = embed, measured, range = range, budget] {
    Measures m;
    const Recipe read = readRecipe(recipe);
    if(sized)
      m.size = reader->memoryEstimate(file, read);
    m.span = reader->timeSpan(file, read);
    m.columns = readColumns(*reader, file, recipe);
    if(measured)
    {
      // One column, besides the times
      Recipe one = recipe;
      one.columns = {one.timeColumn == 0 ? 1 : 0};
      one = readRecipe(one);
      Progress progress;
      QString error;
      TablePtr table;
      StreamPtr stream;
      if(reader->memoryEstimate(file, one) <= budget)
        table = reader->read(file, one, progress, error);
      else
        stream = reader->openStream(file, one, progress, error);
      if(table || stream)
      {
        const Rows rows = table ? Rows{*table} : stream->rows(nullptr, 0);
        if(const auto s = Playback::computeSpan(rows, range); !s.empty())
        {
          m.rangeSpan = s.dataNs;
          if(!rows.time.empty())
            m.first = rows.time[s.first];
        }
      }
    }
    return m;
  }, failed);
  if(!measures)
    return readFailed(file, failed);
  const Measures& m = *measures;

  // Too large for the document: linked, and played from the file
  if(embed)
  {
    if(m.size > budget)
    {
      embed = false;
      warnLinkedNotEmbedded(file, m.size, budget);
    }
  }

  ProcessDrop drop;
  drop.creation.key = Metadata<ConcreteKey_k, ProcessModel>::get();
  drop.creation.prettyName = filename.basename;
  // The box lasts as long as the data at the scale chosen: the span of its
  // times, or of its rows at the rate, as the dialog showed it when the file
  // does not say it. Without either, the default length. Past about 13
  // years the box stops there (scoreDuration) and the data is stretched over
  // it, as it follows the box.
  // The span the dialog read from the rows is the one it showed, and exact:
  // the file's own can be its first and last rows only, as for a CSV file
  // not in time order. Some rows only: those the dialog showed.
  if(m.first)
    first = m.first;
  const auto span = m.rangeSpan ? m.rangeSpan
                    : (shownSpan && spanRead) || range != RowRange{} || !(m.span && *m.span > 0)
                        ? shownSpan
                        : m.span;
  if(span && *span > 0)
  {
    // Months or years on the calendar: as long as those from its first date
    const Calendar cal = first ? calendarOf(scale, timesAreDates(recipe)) : Calendar::None;
    drop.duration = scoreDuration(first.value_or(0), *span, cal, scale);
  }

  drop.setup = [source = score::relativizeFilePath(file, ctx), recipe, embed, groups,
                scale, interpolation, range,
                columns = m.columns](Process::ProcessModel& p, score::Dispatcher& disp) {
    auto& proc = static_cast<ProcessModel&>(p);
    if(scale != proc.timeScale())
      disp.submit(new SetTimeScale{proc, scale});
    if(range != proc.range())
      disp.submit(new SetRange{proc, range});
    if(interpolation && *interpolation != proc.interpolation())
      disp.submit(new SetInterpolation{proc, *interpolation});
    // The recipe first: the source starts the read, with it
    disp.submit(new SetRecipe{proc, recipe});
    disp.submit(new SetSource{proc, source, columns});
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
  QPointer<const ProcessModel> proc = qobject_cast<const ProcessModel*>(&p);
  const Reader* reader = ctx.app.interfaces<ReaderList>().forPath(path.absolute);
  if(!proc || !reader)
    return;
  const bool embedded = proc->storage() == StorageMode::Embedded;
  auto import = chooseImport(
      *reader, path.absolute, ctx,
      embedded ? StorageChoice::EmbeddedProcess : StorageChoice::Linked, proc.data());
  // The probe and the dialog turn the event loop: the process may be gone
  if(!import || !proc)
    return;

  // An embedded process: the new file embedded too, or linked, as asked in
  // the dialog or, without it, here. Too large for the document, linked.
  bool embed = false;
  if(embedded)
  {
    if(import->dialog)
    {
      embed = import->embed;
    }
    else
    {
      auto answer = askEmbedNewFile(path.absolute);
      if(!answer || !proc)
        return;
      embed = *answer;
    }
    if(embed)
    {
      QString failed;
      const auto size
          = onWorker(path.absolute, [reader, file = path.absolute, r = import->recipe] {
        return reader->memoryEstimate(file, r);
      }, failed);
      const int64_t budget = ctx.app.settings<Settings::Model>().memoryBudgetBytes();
      if(!size)
        return readFailed(path.absolute, failed);
      if(!proc)
        return;
      if(*size > budget)
      {
        embed = false;
        warnLinkedNotEmbedded(path.absolute, *size, budget);
      }
    }
  }
  // What the outlets are made of, with the command
  QString failed;
  auto columns
      = onWorker(path.absolute, [reader, file = path.absolute, r = import->recipe] {
    return readColumns(*reader, file, r);
  }, failed);
  if(!columns)
    return readFailed(path.absolute, failed);
  if(!proc)
    return;
  // The groups, scale, interpolation and rows taken in the dialog, in the
  // same step, in place of the process's; otherwise those stay, as when the
  // file is chosen in the editor
  changeFile(
      *proc, ctx, path.relative, import->recipe, embed,
      import->groups.empty() ? nullptr : &import->groups,
      import->scale ? &*import->scale : nullptr,
      import->interpolation ? &*import->interpolation : nullptr,
      import->dialog ? &import->range : nullptr, columnsRead(*columns));
}
}
