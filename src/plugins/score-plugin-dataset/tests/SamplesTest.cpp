// Every file of a folder of real data files (SCORE_DATASET_SAMPLES, skipped
// when it is unset) through the readers and through the application as a user
// goes: dragged from a file manager onto the timeline with the import dialog
// answered in each way it can be, then played, sought, looped, zoomed from
// far out to the closest, shown in each reading and in the editor, given GPU
// outlets, saved and opened again, undone and redone to the empty document,
// and removed while it plays. The same file dropped on a Dataset box and on
// its node, and chosen in the editor.
//
// Nothing may crash; a step of the GUI may not take more than two seconds;
// the warnings logged are printed with the step. A watchdog aborts when the
// GUI thread stops answering for a minute: run under gdb to see where.
// SCORE_DATASET_SAMPLES_FILTER keeps the files whose path holds it,
// SCORE_DATASET_SAMPLES_EXCLUDE drops them;
// SCORE_DATASET_SAMPLES_QUICK=1 keeps the first configuration of each file,
// SCORE_DATASET_SAMPLES_CONFIG those whose name holds it.

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/LayerView.hpp>

#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <Engine/ApplicationPlugin.hpp>
#include <Execution/ExecutionController.hpp>

#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QGraphicsScene>
#include <QListWidget>
#include <QLoggingCategory>
#include <QMainWindow>
#include <QMessageBox>
#include <QPointer>
#include <QProgressDialog>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>
#include <qpa/qwindowsysteminterface.h>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/Editor.hpp>
#include <Dataset/GpuOutputs.hpp>
#include <Dataset/ImportDialog.hpp>
#include <Dataset/LayerView.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Reader.hpp>
#include <Dataset/Segmented.hpp>
#include <Dataset/Settings/Model.hpp>
#include <Dataset/SettingsTabs.hpp>
#include <Dataset/Table.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Drop.hpp>
#include <score_test/Events.hpp>
#include <score_test/Mouse.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <functional>
#include <memory>
#include <optional>
#include <thread>

using namespace Dataset;

namespace
{
QStringList sampleFiles()
{
  const QString root = qEnvironmentVariable("SCORE_DATASET_SAMPLES");
  QStringList files;
  if(root.isEmpty())
    return files;
  const QString filter = qEnvironmentVariable("SCORE_DATASET_SAMPLES_FILTER");
  const QString exclude = qEnvironmentVariable("SCORE_DATASET_SAMPLES_EXCLUDE");
  QDirIterator it{root, QDir::Files, QDirIterator::Subdirectories};
  while(it.hasNext())
  {
    const QString f = it.next();
    // Not data: the description of the folder. data/: not of the set
    if(f.endsWith(QLatin1String(".md")) || f.mid(root.size()).startsWith(QLatin1String("/data/")))
      continue;
    if(!filter.isEmpty() && !f.contains(filter))
      continue;
    if(!exclude.isEmpty() && f.contains(exclude))
      continue;
    files.push_back(f);
  }
  files.sort();
  return files;
}

bool quick()
{
  return qEnvironmentVariableIntValue("SCORE_DATASET_SAMPLES_QUICK") != 0;
}

bool isBig(const QString& file)
{
  return QFileInfo{file}.size() > 64 * 1024 * 1024;
}

void log(const QString& s)
{
  std::fprintf(stderr, "[samples] %s\n", qPrintable(s));
  std::fflush(stderr);
}

/// The step running, for the warnings; the last time the GUI thread answered
QString g_step;
std::atomic<int64_t> g_beat{};
std::atomic_bool g_watching{};

int64_t nowMs()
{
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
void beat()
{
  g_beat.store(nowMs(), std::memory_order_relaxed);
}

//! Aborts when the GUI thread has not answered for a minute: a hang
struct Watchdog
{
  std::thread thread;
  std::atomic_bool stop{};
  Watchdog()
  {
    beat();
    thread = std::thread{[this] {
      while(!stop)
      {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        if(g_watching && nowMs() - g_beat.load(std::memory_order_relaxed) > 60'000)
        {
          std::fprintf(stderr, "[samples] HANG: the GUI thread does not answer\n");
          std::fflush(stderr);
          std::raise(SIGABRT);
        }
      }
    }};
  }
  ~Watchdog()
  {
    stop = true;
    thread.join();
  }
};

//! The warnings, printed with the step they came in
QtMessageHandler g_previous{};
int g_warnings{};
void onMessage(QtMsgType type, const QMessageLogContext& ctx, const QString& msg)
{
  if(type == QtWarningMsg || type == QtCriticalMsg || type == QtFatalMsg)
  {
    // Not of the data: the platform
    if(msg.contains(QLatin1String("QXcb")) || msg.contains(QLatin1String("xkb"))
       || msg.contains(QLatin1String("propagateSizeHints")))
      return;
    // Not of the data: the ports of the test environment
    if(msg.contains(QLatin1String("listen on")))
      return;
    g_warnings++;
    std::fprintf(
        stderr, "[samples]       warning in '%s': %s\n", qPrintable(g_step),
        qPrintable(msg.left(400)));
    std::fflush(stderr);
  }
  if(g_previous && type == QtFatalMsg)
    g_previous(type, ctx, msg);
}

//! A step of the GUI: logged with its duration, a failure over its budget
template <typename F>
void step(const QString& name, F&& f, bool verbose = true, int budgetMs = 2000)
{
  g_step = name;
  beat();
  QElapsedTimer t;
  t.start();
  f();
  beat();
  const auto ms = t.elapsed();
  if(verbose || ms > budgetMs / 4)
    log(QStringLiteral("    step %1: %2 ms%3")
            .arg(name)
            .arg(ms)
            .arg(ms > budgetMs ? " SLOW" : ""));
  INFO(name.toStdString() << ": " << ms << " ms");
  CHECK(ms < budgetMs);
}

/**
 * Answers the modal dialogs that open while it lives, from their own event
 * loop: the import dialog once it shows the file, changed by `import` then
 * accepted once it has read again what the change asks; the questions with
 * the first of `buttons` they have.
 */
struct Answers
{
  QTimer timer;
  std::function<void(ImportDialog&)> import;
  QStringList buttons;
  QStringList seen;
  QPointer<ImportDialog> changed;

  Answers()
  {
    timer.setInterval(10);
    QObject::connect(&timer, &QTimer::timeout, [this] {
      beat();
      auto* w = QApplication::activeModalWidget();
      if(!w)
        return;
      if(auto* d = qobject_cast<ImportDialog*>(w))
      {
        if(!d->ready() && d->readError().isEmpty())
          return;
        if(d->busy())
          return;
        if(!d->ready())
        {
          seen.push_back(QStringLiteral("import error: ") + d->readError());
          d->reject();
          return;
        }
        if(changed != d)
        {
          seen.push_back(QStringLiteral("import"));
          changed = d;
          if(import)
          {
            import(*d);
            return;
          }
        }
        if(auto* box = d->findChild<QDialogButtonBox*>())
          if(auto* ok = box->button(QDialogButtonBox::Ok); ok && ok->isEnabled())
          {
            ok->click();
            return;
          }
        seen.push_back(
            QStringLiteral("import: Ok disabled: ") + d->summary().text + " / "
            + d->summary().warningText);
        d->reject();
      }
      else if(auto* m = qobject_cast<QMessageBox*>(w))
      {
        seen.push_back(QStringLiteral("message: ") + m->text().left(300).replace('\n', ' '));
        for(const auto& name : buttons)
          if(auto* b = m->findChild<QAbstractButton*>(name))
          {
            b->click();
            return;
          }
        m->close();
      }
      else if(qobject_cast<QProgressDialog*>(w))
      {
      }
      else
      {
        seen.push_back(QString::fromLatin1(w->metaObject()->className()));
        w->close();
      }
    });
    timer.start();
  }
};

template <typename T>
T* child(QWidget& w, const char* name)
{
  return w.findChild<T*>(QString::fromLatin1(name));
}

struct Timeline
{
  const score::GUIApplicationContext& app;
  score::Document* doc{};
  Scenario::ScenarioDocumentPresenter* pr{};

  explicit Timeline(const score::GUIApplicationContext& a)
      : app{a}
  {
    doc = score::test::new_document(app);
    REQUIRE(doc);
    pr = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(pr);
    REQUIRE(app.mainWindow);
    app.mainWindow->resize(1600, 1000);
    score::test::showAndActivate(*app.mainWindow);
    score::test::run_events_for(100);
  }
  ~Timeline()
  {
    exec().request_stop();
    score::test::run_events_for(100);
    app.docManager.forceCloseDocument(app, *doc);
    score::test::settle();
  }

  QGraphicsView& view() const { return pr->view().view(); }
  QGraphicsScene& scene() const { return pr->view().scene(); }
  score::CommandStack& stack() const { return doc->commandStack(); }
  Execution::ExecutionController& exec() const
  {
    return app.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
  }

  //! An empty spot of the scenario of the document
  QPointF emptySpot() const
  {
    for(auto* item : scene().items())
    {
      // The layer of the scenario of the document: in no other layer
      auto* v = dynamic_cast<Process::LayerView*>(item);
      if(!v || !v->isVisible())
        continue;
      bool nested = false;
      for(auto* p = v->parentItem(); p && !nested; p = p->parentItem())
        nested = dynamic_cast<Process::LayerView*>(p);
      if(!nested)
        return v->mapToScene(QPointF{150., 300.});
    }
    FAIL("no scenario view");
    return {};
  }

  //! The widest Dataset layer on the timeline
  Dataset::LayerView* layer() const
  {
    Dataset::LayerView* best{};
    for(auto* item : scene().items())
      if(auto v = dynamic_cast<Dataset::LayerView*>(item); v && !v->inNode() && v->isVisible())
        if(!best || v->width() > best->width())
          best = v;
    return best;
  }

  //! A point of the shown part of the layer where the layer takes drops
  std::optional<QPointF> layerBody() const
  {
    auto* l = layer();
    if(!l)
      return {};
    const QRectF shown = l->sceneBoundingRect().intersected(
        view().mapToScene(view().viewport()->rect()).boundingRect());
    for(qreal y = shown.top() + 30.; y < shown.bottom(); y += 7.)
      for(qreal x = shown.left() + 30.; x < shown.right(); x += 13.)
        for(auto* under : scene().items(QPointF{x, y}))
          if(under->isEnabled() && under->acceptDrops())
          {
            if(under == l)
              return QPointF{x, y};
            break;
          }
    return {};
  }

  //! A point of the node of @p p that takes drops itself
  std::optional<QPointF> nodeBody(const Process::ProcessModel& p) const
  {
    for(auto* item : scene().items())
      if(auto n = dynamic_cast<Process::NodeItem*>(item); n && &n->model() == &p)
      {
        const QRectF r = n->sceneBoundingRect();
        for(qreal y = r.top() + 3.; y < r.bottom(); y += 4.)
          for(qreal x = r.left() + 3.; x < r.right(); x += 4.)
            for(auto* under : scene().items(QPointF{x, y}))
              if(under->isEnabled() && under->acceptDrops())
              {
                if(under == n)
                  return QPointF{x, y};
                break;
              }
      }
    return {};
  }

  std::vector<ProcessModel*> datasets() const
  {
    std::vector<ProcessModel*> res;
    for(auto& itv : score::test::base_scenario(*doc).intervals)
      for(auto& p : itv.processes)
        if(auto d = qobject_cast<ProcessModel*>(&p))
          res.push_back(d);
    return res;
  }

  //! Paints the window now, as a frame of the application does
  void paint() const
  {
    QImage img{app.mainWindow->size(), QImage::Format_ARGB32_Premultiplied};
    app.mainWindow->render(&img);
  }

  //! Ctrl + wheel over @p local, at most @p notches times or until the zoom
  //! stops changing; out, also once the box is a quarter of the view.
  void zoom(QPoint local, bool in, int notches)
  {
    double last = pr->zoomRatio();
    int still = 0;
    int i = 0;
    for(; i < notches && still < 4; i++)
    {
      step(
          QStringLiteral("zoom %1 %2 (ratio %3)").arg(in ? "in" : "out").arg(i).arg(last),
          [&] {
        wheel(local, in ? 120 : -120, Qt::ControlModifier);
        paint();
      },
          false);
      const double r = pr->zoomRatio();
      still = (r == last) ? still + 1 : 0;
      last = r;
      if(!in)
        if(auto* l = layer(); l && l->width() < view().viewport()->width() / 4.)
          still++;
    }
    log(QStringLiteral("    zoomed %1: ratio %2 after %3 notches")
            .arg(in ? "in" : "out")
            .arg(last)
            .arg(i));
  }

  //! A wheel turned over @p local of the viewport
  void wheel(QPoint local, int delta, Qt::KeyboardModifiers mods)
  {
    auto* vp = view().viewport();
    const QPointF w = vp->mapTo(app.mainWindow, local);
    QWindowSystemInterface::handleWheelEvent(
        app.mainWindow->windowHandle(), w, app.mainWindow->mapToGlobal(w), QPoint{},
        QPoint{0, delta}, mods);
    QWindowSystemInterface::flushWindowSystemEvents();
    // The view takes one zoom per 16 ms
    score::test::run_events_for(20);
  }
};

//! Waits for the read of @p p, the event loop turning
bool waitRead(ProcessModel& p, int ms = 600'000)
{
  QPointer<ProcessModel> alive = &p;
  QElapsedTimer t;
  t.start();
  while(alive && p.status() == ProcessModel::Status::Loading && t.elapsed() < ms)
  {
    beat();
    score::test::settle(1);
  }
  return alive && p.status() != ProcessModel::Status::Loading;
}

//! What the process reads, for the log: rows, times, a few cells
QString describe(const ProcessModel& p)
{
  QString s = QStringLiteral("status %1").arg(int(p.status()));
  if(!p.loadError().isEmpty())
    s += QStringLiteral(" error '%1'").arg(p.loadError().left(300));
  const auto& t = p.table();
  if(!t)
    return s + QStringLiteral(" no table");
  s += QStringLiteral(" %1 rows x %2 cols%3")
           .arg(t->rows)
           .arg(t->columns.size())
           .arg(p.stream() ? " streamed" : "");
  if(!t->time.empty() && t->rows > 0)
    s += QStringLiteral(", time %1 .. %2 ns").arg(t->time.front()).arg(t->time.back());
  if(!p.stream() && t->rows > 0)
  {
    for(int64_t row : {int64_t(0), t->rows - 1})
    {
      s += row == 0 ? QStringLiteral("\n      first row:") : QStringLiteral("\n      last row:");
      for(std::size_t c = 0; c < t->columns.size() && c < 6; c++)
        s += QStringLiteral(" %1=%2")
                 .arg(QString::fromStdString(t->columns[c].name))
                 .arg(QString::fromStdString(detail::cellText(*t, c, row)).left(40));
    }
  }
  return s;
}

//! How a file is dropped and answered
struct Config
{
  QString name;
  //! The import dialog, or the probe's suggestion with the questions it asks
  bool dialog{true};
  std::function<void(ImportDialog&)> import;
  QStringList buttons{QStringLiteral("keepRowsAsStored"), QStringLiteral("linkNewFile")};
  //! The whole suite of actions after it, or a few
  bool full{};
};

std::vector<Config> configsOf(const QString& file, const Reader& reader, const Probe& probe)
{
  std::vector<Config> res;
  const bool big = isBig(file);
  const bool timed = probe.suggested.timeColumn >= 0;
  res.push_back({QStringLiteral("dialog, linked, as suggested"), true, {}, {}, true});
  if(quick())
    return res;

  const auto setOrder = [](RowOrder o) {
    return [o](ImportDialog& d) {
      if(auto* c = child<QComboBox>(d, "order"))
        if(const int i = c->findData(int(o)); i >= 0)
          c->setCurrentIndex(i);
    };
  };
  const QStringList keep{QStringLiteral("keepRowsAsStored"), QStringLiteral("linkNewFile")};
  if(!big)
    res.push_back({QStringLiteral("dialog, embedded"), true, [](ImportDialog& d) {
                     if(auto* s = d.findChild<Segmented*>(QStringLiteral("storage")))
                       s->button(1)->click();
                   }, keep});
  if(timed)
  {
    res.push_back({QStringLiteral("dialog, file order"), true, setOrder(RowOrder::AsStored), keep});
    res.push_back(
        {QStringLiteral("dialog, file order at the rate"), true,
         setOrder(RowOrder::RowNumber), keep});
    if(!big)
      res.push_back(
          {QStringLiteral("dialog, sorted by time"), true, setOrder(RowOrder::Sorted), keep});
  }
  res.push_back({QStringLiteral("no dialog, keep file order"), false, {}, keep});
  if(timed && big)
    res.push_back(
        {QStringLiteral("no dialog, sort when asked"), false, {},
         QStringList{QStringLiteral("sortRows")}});
  if(big)
    return res;

  // Each other sheet or dataset
  for(std::size_t i = 1; i < probe.parts.size(); i++)
    res.push_back(
        {QStringLiteral("dialog, part %1 '%2'").arg(i).arg(probe.parts[i]), true,
         [i](ImportDialog& d) {
      if(auto* c = child<QComboBox>(d, "part"))
        c->setCurrentIndex(int(i));
    }, keep});

  // No time column, and each of the first other candidates
  res.push_back({QStringLiteral("dialog, no time column"), true, [](ImportDialog& d) {
                   if(auto* c = child<QComboBox>(d, "timeColumn"))
                     c->setCurrentIndex(0);
                 }, keep});
  for(int k = 1; k <= 3; k++)
    res.push_back(
        {QStringLiteral("dialog, time column item %1").arg(k), true,
         [k](ImportDialog& d) {
      if(auto* c = child<QComboBox>(d, "timeColumn"); c && k < c->count())
        c->setCurrentIndex(k);
    }, keep});

  // The parsing settings, where the format has them
  const auto settings = reader.parseSettings();
  if(settings.header)
    res.push_back({QStringLiteral("dialog, header toggled"), true, [](ImportDialog& d) {
                     if(auto* c = child<QCheckBox>(d, "header"))
                       c->setChecked(!c->isChecked());
                   }, keep});
  if(settings.skipRows)
  {
    // What the files need (README of the samples), and a few more
    int known = 0;
    if(file.contains("co2_mauna_loa"))
      known = 41;
    else if(file.contains("gistemp"))
      known = 1;
    else if(file.contains("exam_stress"))
      known = 2;
    else if(file.contains("eia_mer"))
      known = 10;
    for(int n : {known, 1, 5, 100000})
      if(n > 0)
        res.push_back(
            {QStringLiteral("dialog, skip %1 rows").arg(n), true, [n](ImportDialog& d) {
          if(auto* c = child<QSpinBox>(d, "skipRows"))
            c->setValue(n);
        }, keep});
  }
  if(settings.delimiter)
    res.push_back({QStringLiteral("dialog, another delimiter"), true, [](ImportDialog& d) {
                     if(auto* c = child<QComboBox>(d, "delimiter"); c && c->count() > 1)
                       c->setCurrentIndex((c->currentIndex() + 1) % c->count());
                   }, keep});

  // Half the columns, the first one alone, none; the groups suggested
  res.push_back({QStringLiteral("dialog, every other column"), true, [](ImportDialog& d) {
                   if(auto* l = child<QListWidget>(d, "columns"))
                     for(int i = 0; i < l->count(); i += 2)
                       l->item(i)->setCheckState(Qt::Unchecked);
                 }, keep});
  res.push_back({QStringLiteral("dialog, first column alone"), true, [](ImportDialog& d) {
                   if(auto* l = child<QListWidget>(d, "columns"))
                     for(int i = 1; i < l->count(); i++)
                       l->item(i)->setCheckState(Qt::Unchecked);
                 }, keep});
  res.push_back({QStringLiteral("dialog, no column"), true, [](ImportDialog& d) {
                   if(auto* l = child<QListWidget>(d, "columns"))
                     for(int i = 0; i < l->count(); i++)
                       l->item(i)->setCheckState(Qt::Unchecked);
                 }, keep});
  res.push_back({QStringLiteral("dialog, groups"), true, [](ImportDialog& d) {
                   if(auto* c = child<QCheckBox>(d, "groups"))
                     c->setChecked(true);
                 }, keep});
  return res;
}

//! Runs @p f with the dialogs answered as @p c says; what they were
template <typename F>
QStringList withAnswers(const Config& c, F&& f)
{
  Answers answers;
  answers.import = c.import;
  answers.buttons = c.buttons;
  f();
  score::test::settle();
  return answers.seen;
}

//! The process playing from the start, then from the middle, looped and
//! faster, then stopped
void play(Timeline& t, ProcessModel& p)
{
  auto& exec = t.exec();
  auto* itv = qobject_cast<Scenario::IntervalModel*>(p.parent());
  step("play from the start", [&] {
    exec.request_play_global(true);
    score::test::run_events_for(400);
  });
  if(itv)
    step("play from the middle", [&] {
      exec.request_stop();
      score::test::run_events_for(50);
      exec.request_play_from_here(
          TimeVal{itv->date().impl + itv->duration.defaultDuration().impl / 2});
      score::test::run_events_for(400);
    });
  step("loop and speed", [&] {
    p.loop().setValue(true);
    p.speed().setValue(4.f);
    score::test::run_events_for(300);
    p.speed().setValue(0.25f);
    score::test::run_events_for(200);
    p.loop().setValue(false);
    p.speed().setValue(1.f);
  });
  log(QStringLiteral("    playing: row %1").arg(p.playheadRow()));
  step("stop", [&] {
    exec.request_stop();
    score::test::run_events_for(100);
  });
}

void readings(Timeline& t, ProcessModel& p)
{
  CommandDispatcher<> disp{t.doc->context().commandStack};
  for(auto mode : {ViewMode::Strip, ViewMode::Rows, ViewMode::Curves})
    step(QStringLiteral("reading %1").arg(int(mode)), [&] {
      disp.submit(new SetViewMode{p, mode});
      score::test::settle(2);
      t.paint();
    });
}

void editor(Timeline& t, ProcessModel& p)
{
  std::unique_ptr<Editor> ed;
  step("editor open", [&] {
    ed = std::make_unique<Editor>(p, t.doc->context(), nullptr);
    ed->resize(1200, 800);
    ed->show();
    score::test::settle(4);
    (void)ed->grab();
  });
  auto& tabs = ed->tabs();
  for(int i = 0; i < tabs.count(); i++)
    step(QStringLiteral("editor tab '%1'").arg(tabs.tabText(i)), [&] {
      tabs.setCurrentIndex(i);
      score::test::settle(2);
      (void)ed->grab();
    });
  step("editor narrow", [&] {
    ed->resize(500, 700);
    score::test::settle(2);
    (void)ed->grab();
  });
  step("editor filter", [&] {
    ed->setFilter(QStringLiteral("row > 1"));
    QElapsedTimer w;
    w.start();
    while(ed->filtering() && w.elapsed() < 10000)
      score::test::settle(1);
    (void)ed->grab();
  });
  step("editor close", [&] {
    ed.reset();
    score::test::settle(2);
  });
}

//! A buffer of the first numeric column in each packing and a geometry,
//! played
void gpu(Timeline& t, ProcessModel& p)
{
  const auto& tp = p.table();
  if(!tp)
    return;
  int col = -1;
  for(std::size_t c = 0; c < tp->columns.size(); c++)
    if(tp->columns[c].storage == Storage::Numeric)
    {
      col = int(c);
      break;
    }
  if(col < 0)
    return;
  GpuSource value;
  value.column = tp->columns[col].name;
  value.index = col;
  GpuOutputs outs;
  for(auto packing :
      {GpuPacking::Std430, GpuPacking::Std140, GpuPacking::Tight, GpuPacking::Custom})
  {
    GpuOutput o = newGpuOutput(GpuOutputKind::Buffer, outs);
    o.packing = packing;
    o.stride = packing == GpuPacking::Custom ? 32 : 0;
    GpuField f;
    f.name = "v";
    f.sources = {value};
    f.type = packing == GpuPacking::Tight ? GpuScalar::F16 : GpuScalar::F32;
    o.fields = {f};
    outs.push_back(o);
  }
  {
    GpuOutput g = newGpuOutput(GpuOutputKind::Geometry, outs);
    GpuField f;
    f.name = "position";
    f.semantic = GpuSemantic::Position;
    GpuSource x;
    x.kind = GpuSource::Time;
    f.sources = {x, value};
    g.fields = {f};
    g.extent = GpuExtent::Window;
    outs.push_back(g);
  }
  normalizeGpuOutputs(outs);
  step("gpu outlets", [&] {
    CommandDispatcher<> disp{t.doc->context().commandStack};
    disp.submit(new SetGpuOutputs{p, outs, t.doc->context()});
    score::test::settle(4);
  });
  step("gpu outlets playing", [&] {
    t.exec().request_play_global(true);
    score::test::run_events_for(500);
    t.exec().request_stop();
    score::test::run_events_for(100);
  });
}

//! Saved as a .score and opened again: the same rows
void reload(Timeline& t, ProcessModel& p)
{
  const auto rows = p.table() ? p.table()->rows : -1;
  const auto status = p.status();
  score::Document* again{};
  step("save and open again", [&] { again = score::test::reload_via_json(t.app, *t.doc); },
       true, 10000);
  REQUIRE(again);
  std::vector<ProcessModel*> ds;
  for(auto& itv : score::test::base_scenario(*again).intervals)
    for(auto& q : itv.processes)
      if(auto d = qobject_cast<ProcessModel*>(&q))
        ds.push_back(d);
  CHECK(ds.size() == 1);
  if(!ds.empty())
  {
    waitRead(*ds.front());
    log("    reopened: " + describe(*ds.front()).section('\n', 0, 0));
    CHECK(ds.front()->status() == status);
    if(ds.front()->table())
      CHECK(ds.front()->table()->rows == rows);
  }
  step("close reopened", [&] {
    t.app.docManager.forceCloseDocument(t.app, *again);
    score::test::settle();
  });
  t.app.docManager.setCurrentDocument(t.app, t.doc);
  score::test::settle();
}

void undoRedo(Timeline& t)
{
  auto& s = t.stack();
  int n = 0;
  while(s.canUndo() && n < 300)
    step(QStringLiteral("undo %1").arg(n++), [&] {
      s.undo();
      score::test::settle(2);
      t.paint();
    }, false);
  CHECK(t.datasets().empty());
  int r = 0;
  while(s.canRedo() && r < 300)
    step(QStringLiteral("redo %1").arg(r++), [&] {
      s.redo();
      score::test::settle(2);
      t.paint();
    }, false);
  log(QStringLiteral("    undone %1, redone %2 steps").arg(n).arg(r));
  for(auto* d : t.datasets())
    waitRead(*d);
}

void removeWhilePlaying(Timeline& t)
{
  auto ds = t.datasets();
  if(ds.empty())
    return;
  auto* p = ds.front();
  waitRead(*p);
  auto* itv = qobject_cast<Scenario::IntervalModel*>(p->parent());
  REQUIRE(itv);
  t.exec().request_play_global(true);
  score::test::run_events_for(300);
  step("remove while playing", [&] {
    CommandDispatcher<> disp{t.doc->context().commandStack};
    disp.submit(new Scenario::Command::RemoveProcessFromInterval{*itv, p->id()});
    score::test::run_events_for(300);
  });
  step("undo the removal while playing", [&] {
    t.stack().undo();
    score::test::run_events_for(300);
  });
  t.exec().request_stop();
  score::test::run_events_for(100);
}

void setDialog(const score::GUIApplicationContext& ctx, bool dialog)
{
  ctx.settings<Settings::Model>().setShowImportDialog(dialog);
}
}

TEST_CASE("Dataset samples: every file through its reader", "[dataset][samples]")
{
  const auto files = sampleFiles();
  if(files.empty())
    SKIP("SCORE_DATASET_SAMPLES is not set");

  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    const auto& readers = ctx.interfaces<ReaderList>();
    for(const auto& file : files)
    {
      INFO(file.toStdString());
      const Reader* reader = readers.forPath(file);
      if(!reader)
      {
        log("no reader: " + file);
        continue;
      }
      const bool big = isBig(file);
      QString error;
      log("probe " + file);
      auto probe = reader->probe(file, error);
      if(!probe)
      {
        log("  refused: " + error);
        CHECK(!error.isEmpty());
        continue;
      }
      {
        QStringList names;
        for(std::size_t i = 0; i < probe->names.size() && i < 12; i++)
          names.push_back(QString::fromStdString(probe->names[i]));
        log(QStringLiteral("  %1 columns (%2), time column %3 unit %4%5, %6 rows probed")
                .arg(probe->names.size())
                .arg(names.join(", "))
                .arg(probe->suggested.timeColumn)
                .arg(int(probe->suggested.timeUnit))
                .arg(probe->timeUnitAmbiguous ? " ambiguous" : "")
                .arg(probe->preview.size()));
      }
      std::vector<QString> parts = probe->parts;
      if(parts.empty())
        parts.push_back(probe->suggested.sheetOrDataset);
      for(const auto& part : parts)
      {
        Recipe hint = probe->suggested;
        hint.sheetOrDataset = part;
        error.clear();
        auto p = reader->reprobe(file, hint, error);
        if(!p)
        {
          log("  part refused: " + part + ": " + error);
          CHECK(!error.isEmpty());
          continue;
        }
        for(auto order : {RowOrder::Sorted, RowOrder::AsStored, RowOrder::RowNumber})
        {
          Recipe r = p->suggested;
          r.order = order;
          const Recipe read = readRecipe(r);
          const auto span = reader->timeSpan(file, read);
          const auto est = reader->memoryEstimate(file, read);
          CHECK(est >= 0);
          Progress progress;
          QElapsedTimer rt;
          rt.start();
          TablePtr table;
          error.clear();
          if(!big)
            table = reader->read(file, r, progress, error);
          log(QStringLiteral("  part '%1' order %2: read %3 ms, %4 rows, span %5 s, "
                             "estimate %6, error '%7'")
                  .arg(part)
                  .arg(int(order))
                  .arg(rt.elapsed())
                  .arg(table ? table->rows : -1)
                  .arg(span ? double(*span) / 1e9 : -1.)
                  .arg(est)
                  .arg(error));
          if(table)
          {
            CHECK(table->valid());
            CHECK((table->time.empty() || std::ssize(table->time) == table->rows));
          }

          // Played from the file
          Progress sp;
          QString serr;
          rt.restart();
          auto stream = reader->openStream(file, r, sp, serr);
          log(QStringLiteral("    stream: %1 ms, %2")
                  .arg(rt.elapsed())
                  .arg(stream ? QStringLiteral("rows %1").arg(stream->schema.rows) : serr));
          if(stream && table)
            CHECK(stream->schema.rows == table->rows);
        }
      }
    }
  });
}

TEST_CASE("Dataset samples: every file through the application", "[dataset][samples][gui]")
{
  const auto files = sampleFiles();
  if(files.empty())
    SKIP("SCORE_DATASET_SAMPLES is not set");

  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    // Whatever the logging rules of the environment say: they may silence
    // every warning
    static QLoggingCategory::CategoryFilter previousFilter{};
    previousFilter = QLoggingCategory::installFilter([](QLoggingCategory* c) {
      if(previousFilter)
        previousFilter(c);
      c->setEnabled(QtWarningMsg, true);
      c->setEnabled(QtCriticalMsg, true);
    });
    g_previous = qInstallMessageHandler(onMessage);
    Watchdog dog;
    g_watching = true;
    for(const auto& file : files)
    {
      INFO(file.toStdString());
      const Reader* reader = ctx.interfaces<ReaderList>().forPath(file);
      if(!reader)
      {
        // Not claimed: the drop is refused
        Timeline t{ctx};
        auto res = score::test::dragFromDolphin(t.view(), t.emptySpot(), file, true);
        score::test::settle();
        log("not claimed: " + file + (res.accepted ? " (accepted)" : " (refused)"));
        CHECK(t.datasets().empty());
        continue;
      }
      QString error;
      auto probe = reader->probe(file, error);
      if(!probe)
      {
        // Refused: the drop says why and makes nothing
        Timeline t{ctx};
        setDialog(ctx, true);
        const auto seen = withAnswers({}, [&] {
          step("drop of a refused file", [&] {
            score::test::dragFromDolphin(t.view(), t.emptySpot(), file);
          }, true, 30000);
        });
        log("refused: " + file + ": " + error + "; dialogs: " + seen.join(" | "));
        CHECK(t.datasets().empty());
        CHECK(!seen.empty());
        continue;
      }

      const QString only = qEnvironmentVariable("SCORE_DATASET_SAMPLES_CONFIG");
      for(const auto& c : configsOf(file, *reader, *probe))
      {
        if(!only.isEmpty() && !c.name.contains(only))
          continue;
        INFO(c.name.toStdString());
        log(QStringLiteral("drop %1 [%2]").arg(file, c.name));
        Timeline t{ctx};
        setDialog(ctx, c.dialog);
        auto seen = withAnswers(c, [&] {
          step("drop", [&] {
            auto res = score::test::dragFromDolphin(t.view(), t.emptySpot(), file);
            CHECK(res.accepted);
          }, true, 60000);
        });
        log("    dialogs: " + seen.join(" | "));
        auto ds = t.datasets();
        if(ds.empty())
        {
          log("    nothing dropped");
          continue;
        }
        REQUIRE(ds.size() == 1);
        auto& p = *ds.front();
        QElapsedTimer rt;
        rt.start();
        CHECK(waitRead(p));
        log(QStringLiteral("    read in %1 ms, %2: ")
                .arg(rt.elapsed())
                .arg(p.storage() == StorageMode::Embedded ? "embedded" : "linked")
            + describe(p));
        if(auto* itv = qobject_cast<Scenario::IntervalModel*>(p.parent()))
        {
          log(QStringLiteral("    box %1 s").arg(itv->duration.defaultDuration().sec()));
          CHECK_FALSE(itv->duration.defaultDuration().infinite());
        }
        step("paint", [&] { t.paint(); });
        readings(t, p);
        play(t, p);

        if(!c.full)
        {
          undoRedo(t);
          continue;
        }
        editor(t, p);
        gpu(t, p);

        // Out until the whole box shows, in as far as the view goes over the
        // middle of what shows of it, and out again
        const QPoint center = t.view().viewport()->rect().center();
        t.zoom(center, false, 200);
        QPoint at = center;
        if(auto* l = t.layer())
        {
          const QRectF r = l->sceneBoundingRect().intersected(
              t.view().mapToScene(t.view().viewport()->rect()).boundingRect());
          if(!r.isEmpty())
            at = t.view().mapFromScene(r.center());
        }
        t.zoom(at, true, 300);
        readings(t, p);
        t.zoom(at, false, 60);
        t.pr->setLargeView();
        score::test::run_events_for(100);

        const Config again{QStringLiteral("again"), true};
        // The same file on its own box
        if(auto on = t.layerBody())
        {
          seen = withAnswers(again, [&] {
            step("drop on its box", [&] {
              score::test::dragFromDolphin(t.view(), *on, file);
            }, true, 60000);
          });
          log("    on its box: dialogs " + seen.join(" | "));
          CHECK(t.datasets().size() == 1);
          for(auto* d : t.datasets())
            waitRead(*d);
        }
        else
          log("    no point of the box takes the drop");

        // On its node
        if(auto* itv = qobject_cast<Scenario::IntervalModel*>(p.parent()))
        {
          t.pr->setDisplayedInterval(itv);
          t.pr->setNodalMode(true);
          score::test::run_events_for(200);
          step("paint the nodes", [&] { t.paint(); });
          if(auto on = t.nodeBody(p))
          {
            seen = withAnswers(again, [&] {
              step("drop on its node", [&] {
                score::test::dragFromDolphin(t.view(), *on, file);
              }, true, 60000);
            });
            log("    on its node: dialogs " + seen.join(" | "));
            for(auto* d : t.datasets())
              waitRead(*d);
            step("paint the node", [&] { t.paint(); });
          }
          else
            log("    no point of the node takes the drop");
          t.pr->setNodalMode(false);
          t.pr->setDisplayedInterval(&score::test::base_interval(*t.doc));
          score::test::run_events_for(200);
        }

        // Chosen in the editor, as Browse… does
        seen = withAnswers(again, [&] {
          step("chosen in the editor", [&] {
            Editor ed{p, t.doc->context(), nullptr};
            ed.tabs().setFile(file);
            QElapsedTimer w;
            w.start();
            while(ed.tabs().busy() && w.elapsed() < 60000)
              score::test::settle(1);
          }, true, 60000);
        });
        log("    chosen in the editor: dialogs " + seen.join(" | "));
        for(auto* d : t.datasets())
          waitRead(*d);

        reload(t, p);
        undoRedo(t);
        removeWhilePlaying(t);
      }
    }
    g_watching = false;
    qInstallMessageHandler(g_previous);
    QLoggingCategory::installFilter(previousFilter);
    log(QStringLiteral("warnings: %1").arg(g_warnings));
  });
}
