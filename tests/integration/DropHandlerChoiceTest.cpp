// What a dropped file becomes when several drop handlers take its extension:
// the ones that do not accept its content are not asked, the ones another
// supersedes neither, and the user chooses among the rest, once per extension,
// in a menu at the drop. Without a chooser (recordings, scripts) every one
// that remains makes its processes, as before there was a choice.
//
// Through ProcessDropHandlerList with handlers of the test's own, through the
// real registry with every plug-in of the build, and through the scenario view
// with real drop, mouse and key events.

#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>

#include <Patternist/PatternModel.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Document/Interval/FullView/NodalIntervalView.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Process/ScenarioPresenter.hpp>
#include <Scenario/Process/ScenarioView.hpp>
#include <Scenario/Document/State/StatePresenter.hpp>
#include <Scenario/Document/State/StateView.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>
#include <core/document/DocumentPresenter.hpp>

#include <ossia/detail/flat_map.hpp>
#include <ossia/detail/flat_set.hpp>

#include <QApplication>
#include <QFile>
#include <QGraphicsScene>
#include <QGraphicsSceneDragDropEvent>
#include <QGraphicsView>
#include <QMenu>
#include <QMimeData>
#include <QPointer>
#include <QScreen>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>

#include <qpa/qwindowsysteminterface.h>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/DropChooser.hpp>
#include <score_test/Events.hpp>

#include <cstdio>
#include <typeinfo>

using namespace score::test;
namespace
{
using Handler = Process::ProcessDropHandler;
using Key = Handler::ConcreteKey;

QString write_file(const QString& path, const QByteArray& data)
{
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  REQUIRE(f.write(data) == data.size());
  return path;
}

QMimeData& with_files(QMimeData& mime, const QStringList& files)
{
  QList<QUrl> urls;
  for(const auto& f : files)
    urls.push_back(QUrl::fromLocalFile(f));
  mime.setUrls(urls);
  return mime;
}

//! A handler of the test: takes `extensions`, accepts what `accept` says,
//! supersedes `superseded`, and makes one drop per file named after itself.
//! With `custom`, it reads the drop as a whole and records the URLs it got.
class Fake : public Handler
{
public:
  QString tag;
  QSet<QString> extensions;
  std::function<bool(const score::FilePath&)> accept;
  std::vector<Key> superseded;
  UuidKey<Process::ProcessModel> made
      = Metadata<ConcreteKey_k, Scenario::ProcessModel>::get();
  bool custom{};
  mutable std::vector<QList<QUrl>> customSeen;

  QSet<QString> fileExtensions() const noexcept override { return extensions; }
  bool accepts(const score::FilePath& p) const noexcept override
  {
    return accept ? accept(p) : true;
  }
  std::vector<Key> supersedes() const noexcept override { return superseded; }
  UuidKey<Process::ProcessModel> processKey() const noexcept override { return made; }

private:
  void make(std::vector<ProcessDrop>& drops, const QString& name) const
  {
    ProcessDrop d;
    d.creation.key = made;
    d.creation.prettyName = tag + ":" + name;
    drops.push_back(std::move(d));
  }

  void dropCustom(
      std::vector<ProcessDrop>& drops, const QMimeData& mime,
      const score::DocumentContext&) const override
  {
    if(!custom)
      return;
    customSeen.push_back(mime.urls());
    for(const auto& u : mime.urls())
      make(drops, QFileInfo{u.toLocalFile()}.fileName());
  }

  void dropPath(
      std::vector<ProcessDrop>& drops, const score::FilePath& path,
      const score::DocumentContext&) const noexcept override
  {
    make(drops, path.filename);
  }
};

#define FAKE(Name, Uuid)        \
  class Name final : public Fake \
  {                              \
    SCORE_CONCRETE(Uuid)         \
  };
FAKE(FakeA, "3f0c7a52-1d4e-4c0a-9a35-6c2b51f0a001")
FAKE(FakeB, "3f0c7a52-1d4e-4c0a-9a35-6c2b51f0a002")
FAKE(FakeC, "3f0c7a52-1d4e-4c0a-9a35-6c2b51f0a003")
FAKE(FakeD, "3f0c7a52-1d4e-4c0a-9a35-6c2b51f0a004")
#undef FAKE

template <typename T>
T& add(Process::ProcessDropHandlerList& list, QString tag, QSet<QString> ext)
{
  auto h = std::make_unique<T>();
  auto& ref = *h;
  ref.tag = std::move(tag);
  ref.extensions = std::move(ext);
  list.insert(std::move(h));
  return ref;
}

QStringList names(const std::vector<Handler::ProcessDrop>& drops)
{
  QStringList res;
  for(auto& d : drops)
    res.push_back(d.creation.prettyName);
  res.sort();
  return res;
}

QSet<QString> as_qset(const QStringList& l)
{
  return {l.begin(), l.end()};
}

using HandlerSet = ossia::flat_set<const Handler*>;
HandlerSet as_set(const std::vector<const Handler*>& v)
{
  return {v.begin(), v.end()};
}

//! The names of the drops, in the order they come
QStringList ordered_names(const std::vector<Handler::ProcessDrop>& drops)
{
  QStringList res;
  for(auto& d : drops)
    res.push_back(d.creation.prettyName);
  return res;
}

score::FilePath file_path(const QString& f)
{
  const QFileInfo i{f};
  return {.absolute = f, .relative = f, .filename = i.fileName(), .basename = i.baseName()};
}

Scenario::ScenarioPresenter& rootScenarioPresenter(
    const score::GUIApplicationContext& ctx, score::Document& doc,
    const Scenario::ProcessModel& scenario)
{
  QApplication::processEvents();
  static_cast<Scenario::ScenarioDocumentPresenter&>(*doc.presenter()->presenterDelegate())
      .focusFrontProcess();
  auto* pres = ctx.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>()
                   .focusedPresenter();
  REQUIRE(pres);
  REQUIRE(&pres->model() == &scenario);
  return *pres;
}

void sendDrop(Scenario::ScenarioPresenter& pres, QPointF pos, QMimeData& mime)
{
  auto& view = pres.view();
  QGraphicsSceneDragDropEvent ev{QEvent::GraphicsSceneDrop};
  ev.setPos(pos);
  ev.setMimeData(&mime);
  ev.setPossibleActions(Qt::CopyAction);
  ev.setProposedAction(Qt::CopyAction);
  view.scene()->sendEvent(&view, &ev);
  score::test::settle();
}

std::vector<Process::ProcessModel*>
newProcesses(const Scenario::ProcessModel& sc, int intervalsBefore)
{
  std::vector<Process::ProcessModel*> res;
  if(int(sc.intervals.size()) <= intervalsBefore)
    return res;
  for(auto& itv : sc.intervals)
    for(auto& p : itv.processes)
      res.push_back(&p);
  return res;
}
}

TEST_CASE("Drop handlers: who is asked for a file", "[drop][choice]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString a = write_file(dir.filePath("a.zzq"), "a");
    const QString b = write_file(dir.filePath("b.zzq"), "b");
    const QString c = write_file(dir.filePath("c.zzq"), "c");
    const QString r = write_file(dir.filePath("r.zzr"), "r");
    const QString u = write_file(dir.filePath("u.ZZQ"), "u");

    Process::ProcessDropHandlerList list;

    SECTION("A handler that does not accept the content is not asked")
    {
      auto& ha = add<FakeA>(list, "A", {"zzq"});
      auto& hb = add<FakeB>(list, "B", {"zzq"});
      hb.accept = [](const score::FilePath&) { return false; };
      CHECK(list.candidates(file_path(a)) == std::vector<const Handler*>{&ha});

      int asked = 0;
      QMimeData mime;
      const auto drops = list.getDrop(
          with_files(mime, {a}), doc->context(), [&](const Process::DropQuestion&) {
            asked++;
            return nullptr;
          });
      CHECK(asked == 0);
      CHECK(names(drops) == QStringList{"A:a.zzq"});
    }

    SECTION("Extensions are matched without case")
    {
      auto& ha = add<FakeA>(list, "A", {"zzq"});
      CHECK(list.candidates(file_path(u)) == std::vector<const Handler*>{&ha});
    }

    SECTION("A superseded handler is not offered")
    {
      auto& ha = add<FakeA>(list, "A", {"zzq"});
      auto& hb = add<FakeB>(list, "B", {"zzq"});
      hb.superseded = {FakeA::static_concreteKey()};
      CHECK(list.candidates(file_path(a)) == std::vector<const Handler*>{&hb});

      // Only where the superseding handler accepts the file
      hb.accept = [](const score::FilePath&) { return false; };
      CHECK(list.candidates(file_path(a)) == std::vector<const Handler*>{&ha});
    }

    SECTION("Supersession follows a chain of handlers that accept the file")
    {
      add<FakeA>(list, "A", {"zzq"});
      auto& hb = add<FakeB>(list, "B", {"zzq"});
      auto& hc = add<FakeC>(list, "C", {"zzq"});
      hc.superseded = {FakeB::static_concreteKey()};
      hb.superseded = {FakeA::static_concreteKey()};
      CHECK(list.candidates(file_path(a)) == std::vector<const Handler*>{&hc});

      // B refusing the file, A is not superseded: the user chooses A or C
      hb.accept = [](const score::FilePath&) { return false; };
      CHECK(as_set(list.candidates(file_path(a))).size() == 2);
      CHECK(as_set(list.candidates(file_path(a))).count(&hc) == 1);
    }

    SECTION("Handlers that supersede each other are all offered")
    {
      auto& ha = add<FakeA>(list, "A", {"zzq"});
      auto& hb = add<FakeB>(list, "B", {"zzq"});
      ha.superseded = {FakeB::static_concreteKey()};
      hb.superseded = {FakeA::static_concreteKey()};
      CHECK(as_set(list.candidates(file_path(a))) == HandlerSet{&ha, &hb});
    }

    SECTION("One question per extension, whatever the number of files")
    {
      auto& ha = add<FakeA>(list, "A", {"zzq", "zzr"});
      auto& hb = add<FakeB>(list, "B", {"zzq", "zzr"});

      std::vector<Process::DropQuestion> asked;
      QMimeData mime;
      const auto drops = list.getDrop(
          with_files(mime, {a, r, b, c}), doc->context(),
          [&](const Process::DropQuestion& q) -> const Handler* {
            asked.push_back(q);
            return q.extension == "zzq" ? static_cast<const Handler*>(&hb) : &ha;
          });
      REQUIRE(asked.size() == 2);
      CHECK(asked[0].extension == "zzq");
      CHECK(asked[0].files == 3);
      CHECK(as_set(asked[0].candidates) == HandlerSet{&ha, &hb});
      CHECK(asked[1].extension == "zzr");
      CHECK(asked[1].files == 1);
      CHECK(names(drops) == QStringList{"A:r.zzr", "B:a.zzq", "B:b.zzq", "B:c.zzq"});
    }

    SECTION("Cancelling cancels the whole drop")
    {
      add<FakeA>(list, "A", {"zzq", "zzr"});
      add<FakeB>(list, "B", {"zzq"});
      add<FakeC>(list, "C", {"zzr"});

      int asked = 0;
      QMimeData mime;
      const auto drops = list.getDrop(
          with_files(mime, {r, a}), doc->context(),
          [&](const Process::DropQuestion&) -> const Handler* {
            asked++;
            return nullptr;
          });
      CHECK(asked == 1);
      CHECK(drops.empty());
    }

    SECTION("Without a chooser, every handler that remains makes its processes")
    {
      add<FakeA>(list, "A", {"zzq"});
      add<FakeB>(list, "B", {"zzq"});
      auto& hc = add<FakeC>(list, "C", {"zzq"});
      hc.superseded = {FakeA::static_concreteKey()};
      QMimeData mime;
      const auto drops = list.getDrop(with_files(mime, {a, b}), doc->context());
      CHECK(names(drops) == QStringList{"B:a.zzq", "B:b.zzq", "C:a.zzq", "C:b.zzq"});
    }

    SECTION("The processes come in the order of the files")
    {
      // Two handlers that each make every file where it is
      add<FakeA>(list, "A", {"zzq"});
      add<FakeB>(list, "B", {"zzr"});
      QMimeData mime;
      const auto drops = list.getDrop(with_files(mime, {a, r, b}), doc->context());
      INFO(ordered_names(drops).join(", ").toStdString());
      CHECK(ordered_names(drops) == QStringList{"A:a.zzq", "B:r.zzr", "A:b.zzq"});
    }

    SECTION("One that reads the drop as a whole comes where its first file is")
    {
      auto& ha = add<FakeA>(list, "A", {"zzq"});
      ha.custom = true;
      add<FakeB>(list, "B", {"zzr"});
      QMimeData mime;
      const auto drops = list.getDrop(with_files(mime, {r, a, b}), doc->context());
      INFO(ordered_names(drops).join(", ").toStdString());
      CHECK(ordered_names(drops) == QStringList{"B:r.zzr", "A:a.zzq", "A:b.zzq"});
    }

    SECTION("A cancelled chooser says so; files nobody takes do not")
    {
      add<FakeA>(list, "A", {"zzq"});
      add<FakeB>(list, "B", {"zzq"});
      QMimeData mime;
      bool cancelled = false;
      auto drops = list.getDrop(
          with_files(mime, {a}), doc->context(),
          [](const Process::DropQuestion&) -> const Handler* { return nullptr; },
          &cancelled);
      CHECK(drops.empty());
      CHECK(cancelled);

      const QString none = write_file(dir.filePath("n.zzn"), "n");
      QMimeData other;
      drops = list.getDrop(
          with_files(other, {none}), doc->context(),
          [](const Process::DropQuestion&) -> const Handler* { return nullptr; },
          &cancelled);
      CHECK(drops.empty());
      CHECK_FALSE(cancelled);
    }

    SECTION("A handler that reads the drop as a whole sees only its own files")
    {
      auto& ha = add<FakeA>(list, "A", {"zzq", "zzr"});
      ha.custom = true;
      auto& hb = add<FakeB>(list, "B", {"zzr"});
      hb.superseded = {FakeA::static_concreteKey()};

      QMimeData mime;
      with_files(mime, {a, r, b});
      mime.setData("application/x-score-test", "kept");
      const auto drops = list.getDrop(mime, doc->context());
      REQUIRE(ha.customSeen.size() == 1);
      CHECK(
          ha.customSeen[0]
          == QList<QUrl>{QUrl::fromLocalFile(a), QUrl::fromLocalFile(b)});
      CHECK(names(drops) == QStringList{"A:a.zzq", "A:b.zzq", "B:r.zzr"});
    }
  });
}

TEST_CASE(
    "Drop handlers: the registry's shared extensions are decided",
    "[drop][choice][audit]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    const auto& handlers = ctx.interfaces<Process::ProcessDropHandlerList>();
    const auto& factories = ctx.interfaces<Process::ProcessFactoryList>();

    // Sorted by key: the table of the report comes in order
    ossia::flat_map<QString, std::vector<const Handler*>> byExt;
    ossia::flat_map<QString, std::vector<const Handler*>> byMime;
    for(const auto& h : handlers)
    {
      for(const auto& m : h.mimeTypes())
        byMime[m.toLower()].push_back(&h);
      for(const auto& e : h.fileExtensions())
      {
        auto& v = byExt[e.toLower()];
        if(!ossia::contains(v, &h))
          v.push_back(&h);
      }
      for(const auto& k : h.supersedes())
      {
        INFO(typeid(h).name());
        CHECK(handlers.get(k) != nullptr);
        CHECK(k != h.concreteKey());
        if(auto* other = handlers.get(k))
          CHECK_FALSE(ossia::contains(other->supersedes(), h.concreteKey()));
      }
    }

    // A MIME type goes to one handler: a second one would never be asked
    for(const auto& [mime, hs] : byMime)
    {
      INFO(mime.toStdString());
      CHECK(hs.size() == 1);
    }

    // The table of the report: every extension of more than one handler
    for(const auto& [ext, hs] : byExt)
    {
      if(hs.size() < 2)
        continue;
      std::fprintf(stderr, "shared .%s:", ext.toUtf8().constData());
      for(auto* h : hs)
      {
        auto* f = factories.get(h->processKey());
        std::fprintf(
            stderr, " [%s -> %s, supersedes %d]", typeid(*h).name(),
            f ? f->prettyName().toUtf8().constData() : "?", int(h->supersedes().size()));
        // What the user would choose from is named
        INFO("." << ext.toStdString() << " " << typeid(*h).name());
        CHECK(f != nullptr);
      }
      std::fprintf(stderr, "\n");
    }
  });
}


TEST_CASE(
    "Drop handlers: dropping a file several processes take asks which, in a menu",
    "[drop][choice][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root
        = static_cast<Scenario::ScenarioDocumentModel&>(doc->model().modelDelegate())
              .baseInterval();
    auto& scenario = static_cast<Scenario::ProcessModel&>(*root.processes.begin());
    auto& pres = rootScenarioPresenter(ctx, *doc, scenario);
    auto& stack = doc->commandStack();

    // Two handlers of one extension: one makes scenarios, one patterns
    const auto scenarioKey = Metadata<ConcreteKey_k, Scenario::ProcessModel>::get();
    const auto patternKey = Metadata<ConcreteKey_k, Patternist::ProcessModel>::get();
    auto& handlers = const_cast<Process::ProcessDropHandlerList&>(
        ctx.interfaces<Process::ProcessDropHandlerList>());
    add<FakeC>(handlers, "C", {"zzq"}).made = scenarioKey;
    auto& fd = add<FakeD>(handlers, "D", {"zzq"});
    fd.made = patternKey;
    // Not the files that start with "x"
    fd.accept = [](const score::FilePath& p) { return !p.filename.startsWith('x'); };

    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString one = write_file(dir.filePath("one.zzq"), "1");
    const QString two = write_file(dir.filePath("two.zzq"), "2");
    const QString other = write_file(dir.filePath("x.zzq"), "x");

    const auto& factories = ctx.interfaces<Process::ProcessFactoryList>();
    const QString patternName = factories.get(patternKey)->prettyName();
    const QString scenarioName = factories.get(scenarioKey)->prettyName();
    const int intervals = int(scenario.intervals.size());
    const int index = stack.currentIndex();
    const QPointF pos{300., 60.};

    SECTION("Escape: nothing")
    {
      MenuDriver menus;
      menus.answer = [](QMenu& m) { press_escape(m); };
      QMimeData mime;
      sendDrop(pres, pos, with_files(mime, {one}));
      CHECK(menus.shown == 1);
      CHECK(menus.title == "Import the .zzq file as");
      CHECK(as_qset(menus.items) == QSet<QString>{patternName, scenarioName});
      CHECK(std::ranges::all_of(menus.icons, [](bool b) { return b; }));
      CHECK(int(scenario.intervals.size()) == intervals);
      CHECK(stack.currentIndex() == index);
    }

    SECTION("An item clicked: its process, in one box, in one undo step")
    {
      MenuDriver menus;
      menus.answer = [&](QMenu& m) { click(m, patternName); };
      QMimeData mime;
      sendDrop(pres, pos, with_files(mime, {one}));
      CHECK(menus.shown == 1);
      const auto made = newProcesses(scenario, intervals);
      REQUIRE(made.size() == 1);
      CHECK(made.front()->concreteKey() == patternKey);
      CHECK(stack.currentIndex() == index + 1);

      stack.undo();
      score::test::settle();
      CHECK(int(scenario.intervals.size()) == intervals);
    }

    SECTION("Files of the extension: asked once, all made as chosen")
    {
      MenuDriver menus;
      menus.answer = [&](QMenu& m) { click(m, scenarioName); };
      QMimeData mime;
      sendDrop(pres, pos, with_files(mime, {one, two}));
      CHECK(menus.shown == 1);
      CHECK(menus.title == "Import 2 .zzq files as");
      const auto made = newProcesses(scenario, intervals);
      REQUIRE(made.size() == 2);
      for(auto* p : made)
        CHECK(p->concreteKey() == scenarioKey);
      CHECK(stack.currentIndex() == index + 1);
    }

    // The modifiers of the drop place the processes, not those still held
    // when an item of the menu is clicked
    SECTION("Shift at the drop, released in the menu: one box after the other")
    {
      // As a key of the window system: the application tracks its modifiers
      QWindow* main = QGuiApplication::focusWindow();
      QWindowSystemInterface::handleKeyEvent(
          main, QEvent::KeyPress, Qt::Key_Shift, Qt::ShiftModifier);
      QWindowSystemInterface::flushWindowSystemEvents();
      REQUIRE(QGuiApplication::keyboardModifiers() == Qt::ShiftModifier);

      MenuDriver menus;
      menus.answer = [&](QMenu& m) {
        QWindowSystemInterface::handleKeyEvent(
            m.windowHandle(), QEvent::KeyRelease, Qt::Key_Shift, Qt::NoModifier);
        click(m, scenarioName);
      };
      QMimeData mime;
      sendDrop(pres, pos, with_files(mime, {one, two}));
      QWindowSystemInterface::handleKeyEvent(
          main, QEvent::KeyRelease, Qt::Key_Shift, Qt::NoModifier);
      QWindowSystemInterface::flushWindowSystemEvents();

      CHECK(menus.shown == 1);
      CHECK(int(scenario.intervals.size()) == intervals + 2);
      CHECK(newProcesses(scenario, intervals).size() == 2);
      CHECK(stack.currentIndex() == index + 1);
    }

    SECTION("Shift at a drop on a state, released in the menu: one box after the other")
    {
      // As a key of the window system: the application tracks its modifiers
      QWindow* main = QGuiApplication::focusWindow();
      QWindowSystemInterface::handleKeyEvent(
          main, QEvent::KeyPress, Qt::Key_Shift, Qt::ShiftModifier);
      QWindowSystemInterface::flushWindowSystemEvents();
      REQUIRE(QGuiApplication::keyboardModifiers() == Qt::ShiftModifier);

      MenuDriver menus;
      menus.answer = [&](QMenu& m) {
        QWindowSystemInterface::handleKeyEvent(
            m.windowHandle(), QEvent::KeyRelease, Qt::Key_Shift, Qt::NoModifier);
        click(m, scenarioName);
      };
      REQUIRE(!scenario.startEvent().states().empty());
      auto* state = pres.state(scenario.startEvent().states().front()).view();
      REQUIRE(state);
      QMimeData mime;
      with_files(mime, {one, two});
      QGraphicsSceneDragDropEvent ev{QEvent::GraphicsSceneDrop};
      ev.setMimeData(&mime);
      ev.setPossibleActions(Qt::CopyAction);
      ev.setProposedAction(Qt::CopyAction);
      state->scene()->sendEvent(state, &ev);
      score::test::settle();
      QWindowSystemInterface::handleKeyEvent(
          main, QEvent::KeyRelease, Qt::Key_Shift, Qt::NoModifier);
      QWindowSystemInterface::flushWindowSystemEvents();

      CHECK(menus.shown == 1);
      CHECK(int(scenario.intervals.size()) == intervals + 2);
      CHECK(stack.currentIndex() == index + 1);
    }

    SECTION("Escape in the nodal view of an interval: asked once, nothing")
    {
      // The full view's nodal canvas falls back to a process drop of its own
      // when the interval's drop handlers did not take the drop
      Scenario::NodalIntervalView nodal{
          Scenario::NodalIntervalView::AllItems, root, pres.context().context, nullptr};
      const auto processes = root.processes.size();

      MenuDriver menus;
      menus.answer = [](QMenu& m) { press_escape(m); };
      QMimeData mime;
      nodal.on_drop({10., 10.}, &with_files(mime, {one}));
      score::test::settle();
      CHECK(menus.shown == 1);
      CHECK(root.processes.size() == processes);
      CHECK(stack.currentIndex() == index);
    }

    SECTION("A file only one handler accepts: no question")
    {
      MenuDriver menus;
      QMimeData mime;
      sendDrop(pres, pos, with_files(mime, {other}));
      CHECK(menus.shown == 0);
      const auto made = newProcesses(scenario, intervals);
      REQUIRE(made.size() == 1);
      CHECK(made.front()->concreteKey() == scenarioKey);
    }
  });
}
