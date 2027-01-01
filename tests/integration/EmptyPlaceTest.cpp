// What an interval or a host without processes shows: a place, which says
// whether what is dragged can go there, and what is said is what the drop does.

#include <Process/ProcessMimeSerialization.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/AddLayerZone.hpp>
#include <Scenario/Document/Interval/EmptyPlace.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/IntervalPresenter.hpp>
#include <Scenario/Document/Interval/IntervalView.hpp>
#include <Scenario/Document/Interval/SlotHeader.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Library/ProcessPicker.hpp>
#include <Midi/MidiProcess.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <score/document/DocumentInterface.hpp>
#include <score/selection/SelectionStack.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QApplication>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QMimeData>
#include <QMouseEvent>
#include <QTemporaryDir>
#include <QUrl>
#include <QWidget>

#include <algorithm>
#include <cmath>
#include <functional>

#include <score_test/PlayedBy.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Platform.hpp>
#include <score_test/Process.hpp>

namespace
{
using score::test::settle;
using Process::Place;

struct Canvas
{
  score::Document& doc;
  Scenario::ScenarioDocumentPresenter& presenter;
  Scenario::ProcessGraphicsView& view{presenter.view().view()};

  //! While what is dragged would land there, then once it has left
  std::function<void(bool)> onLands;

  explicit Canvas(score::Document& d)
      : doc{d}
      , presenter{*score::IDocument::try_presenterDelegate<
            Scenario::ScenarioDocumentPresenter>(d)}
  {
    view.window()->resize(1400, 900);
  }

  Scenario::EmptyPlace* place() const
  {
    settle();
    for(auto* item : view.scene()->items())
      if(auto* p = dynamic_cast<Scenario::EmptyPlace*>(item); p && p->isVisible())
        return p;
    return nullptr;
  }

  QPoint middle() const
  {
    auto* p = place();
    REQUIRE(p);
    return view.mapFromScene(p->mapToScene(p->boundingRect().center()));
  }

  //! Once the layout of the window is done with the view
  QPoint settledMiddle() const
  {
    view.viewport()->grab();
    auto at = middle();
    for(int same = 0, tries = 0; same < 5 && tries < 100; tries++)
    {
      score::test::run_events_for(50);
      const auto now = middle();
      same = now == at ? same + 1 : 0;
      at = now;
    }
    return at;
  }

  template <typename Event>
  void drag(QPoint at, const QMimeData& mime) const
  {
    Event e{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
    QApplication::sendEvent(view.viewport(), &e);
  }
  void leave() const
  {
    QDragLeaveEvent e;
    QApplication::sendEvent(view.viewport(), &e);
  }
  void move(QPoint at) const
  {
    QMouseEvent e{QEvent::MouseMove, QPointF(at), view.viewport()->mapToGlobal(QPointF(at)),
                  Qt::NoButton, Qt::NoButton, Qt::NoModifier};
    QApplication::sendEvent(view.viewport(), &e);
  }

  void click(QPoint at) const
  {
    for(auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease})
    {
      QMouseEvent e{
          type, QPointF(at), view.viewport()->mapToGlobal(QPointF(at)), Qt::LeftButton,
          type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
          Qt::NoModifier};
      QApplication::sendEvent(view.viewport(), &e);
    }
    settle();
  }

  void shot(const char* name) const
  {
    settle();
    if(const auto dir = qEnvironmentVariable("SCORE_EMPTY_PLACE_SHOTS"); !dir.isEmpty())
      view.viewport()->grab().save(QDir{dir}.filePath(QLatin1String(name) + ".png"));
  }

  //! At rest, under the mouse, with what does not go there and what does, then
  //! dropped and undone
  template <typename Count>
  void check(const char* name, const QMimeData& fits, Count count) const
  {
    const auto at = settledMiddle();
    CHECK(place()->place() == Place::Rest);
    // For what is under it, it is not there
    CHECK(view.itemAt(at) != place());
    CHECK(view.scene()->items(view.mapToScene(at)).indexOf(place()) == -1);

    // All that is seen of the canvas, down to the bottom
    const auto area
        = view.mapFromScene(place()->mapRectToScene(place()->boundingRect()))
              .boundingRect();
    CHECK(area.bottom() + 20 >= view.viewport()->height());
    CHECK(area.top() < 120);
    CHECK(area.width() > 200);

    // A click asks for a process, once, and changes nothing
    if(score::test::popups_open_on_synthesized_input())
    {
      const int steps = doc.commandStack().currentIndex();
      for(const auto pos : {at, area.topLeft() + QPoint{80, 60}})
      {
        click(pos);
        auto picker
            = dynamic_cast<Library::ProcessPicker*>(QApplication::activePopupWidget());
        CHECK(picker);
        if(picker)
          picker->close();
        settle();
        CHECK(!QApplication::activePopupWidget());
      }
      CHECK(doc.commandStack().currentIndex() == steps);
    }

    move(at);
    CHECK(place()->place() == Place::Hovered);
    QEvent out{QEvent::Leave};
    QApplication::sendEvent(view.viewport(), &out);
    CHECK(place()->place() == Place::Rest);
    shot(name);
    const auto still = middle();
    CAPTURE(at.x(), at.y(), still.x(), still.y());
    REQUIRE(still == at);

    QMimeData other;
    other.setData("application/x-nothing-for-a-score", "1");
    drag<QDragEnterEvent>(at, other);
    drag<QDragMoveEvent>(at, other);
    CHECK(place()->place() == Place::Rest);
    leave();

    drag<QDragEnterEvent>(QPoint{at.x(), 0}, fits);
    CHECK(place()->place() != Place::Rest);
    drag<QDragMoveEvent>(at, fits);
    CHECK(place()->place() == Place::Lands);
    shot((std::string(name) + "-lands").c_str());
    if(onLands)
      onLands(true);
    leave();
    if(onLands)
      onLands(false);
    CHECK(place()->place() == Place::Rest);

    drag<QDragEnterEvent>(at, fits);
    drag<QDragMoveEvent>(at, fits);
    drag<QDropEvent>(at, fits);
    settle();
    CHECK(count() == 1);
    CHECK_FALSE(place());
    doc.commandStack().undo();
    settle();
    CHECK(count() == 0);
    REQUIRE(place());
    CHECK(place()->place() == Place::Rest);
  }
};

void processMime(QMimeData& mime)
{
  Process::ProcessData data;
  data.key = Metadata<ConcreteKey_k, Midi::ProcessModel>::get();
  Mime<Process::ProcessData>::Serializer{mime}.serialize(data);
}

Scenario::IntervalModel& emptyBox(score::Document& doc)
{
  auto& scenar = score::test::base_scenario(doc);
  Scenario::Command::Macro m{
      new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
  auto& from = m.createState(scenar, scenar.startEvent().id(), 0.2);
  auto& box = m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(8000), 0.2});
  m.commit();
  settle();
  return box;
}
}

TEST_CASE("The empty place of an interval, on the timeline and as nodes", "[empty][drop][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& box = emptyBox(*doc);
    Canvas c{*doc};
    // The base interval has its scenario
    CHECK_FALSE(c.place());

    c.presenter.setDisplayedInterval(&box);
    QMimeData mime;
    processMime(mime);
    const auto count = [&] { return box.processes.size(); };
    c.onLands = [&](bool lands) {
      const auto& line = *c.presenter.displayedIntervalPresenter()->view();
      const auto& skin = Process::Style::instance();
      CHECK((&line.intervalColor(skin) == &skin.IntervalDropTarget()) == lands);
    };
    c.check("interval", mime, count);
    c.view.setViewport(new QWidget);
    c.check("interval-viewport", mime, count);
    c.onLands = {};

    c.presenter.setNodalMode(true);
    c.check("nodes", mime, count);
  });
}

TEST_CASE("The empty place of a process which has others", "[empty][drop][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    const UuidKey<Process::ProcessModel> nodal{"f5678806-c431-45c5-ae3a-fae5183380fb"};
    if(!ctx.interfaces<Process::ProcessFactoryList>().get(nodal))
      SKIP("Nodal not built");
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Scenario::Command::Macro m{
        new Scenario::Command::DropProcessInIntervalMacro, doc->context()};
    auto* host = m.createProcessInNewSlot(
        score::test::base_interval(*doc), nodal, {}, QPointF{});
    m.commit();
    REQUIRE(host);
    REQUIRE(host->asHost());
    Canvas c{*doc};
    c.presenter.setDisplayedProcess(host);
    QMimeData mime;
    processMime(mime);
    c.check("host", mime, [&] {
      return std::size_t(score::test::added_in(
          const_cast<Process::ProcessHost*>(host->asHost())->childProcesses()));
    });
  });
}

TEST_CASE("What an interval says it takes is what it takes", "[empty][drop][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& box = emptyBox(*doc);
    const auto& drops = ctx.interfaces<Scenario::IntervalDropHandlerList>();
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto file = [&](const QString& name) {
      const auto path = dir.filePath(name);
      QFile f{path};
      REQUIRE(f.open(QIODevice::WriteOnly));
      return path;
    };
    const auto check = [&](const QMimeData& mime, bool taken) {
      const int before = doc->commandStack().currentIndex();
      CHECK(drops.canDrop(doc->context(), box, mime) == taken);
      CHECK(doc->commandStack().currentIndex() == before);
      CHECK(drops.drop(doc->context(), box, {}, mime) == taken);
      while(doc->commandStack().currentIndex() > before)
        doc->commandStack().undo();
    };

    QMimeData process;
    processMime(process);
    check(process, true);

    // No process, nor a score, a preset or a snippet: a file is not enough
    QMimeData unknown;
    unknown.setUrls({QUrl::fromLocalFile(file("a.notathing"))});
    check(unknown, false);
    QMimeData missing;
    missing.setUrls({QUrl::fromLocalFile(dir.filePath("missing.mid"))});
    check(missing, false);

    QMimeData text;
    text.setData("text/plain", "hello");
    check(text, false);

    // Files are known by their names, without a drop
    for(const auto name : {"a.mid", "a.score", "a.scp", "a.layer"})
    {
      INFO(name);
      QMimeData mime;
      mime.setUrls({QUrl::fromLocalFile(file(name))});
      CHECK(drops.canDrop(doc->context(), box, mime));
    }

    // Not dropped: it would be downloaded
    if(ctx.interfaces<Process::ProcessFactoryList>().get(
           UuidKey<Process::ProcessModel>{"74ca45ff-92c9-44a0-8f1a-754dea05ee1b"}))
    {
      QMimeData page;
      page.setUrls({QUrl{"https://www.shadertoy.com/view/abcdef"}});
      CHECK(drops.canDrop(doc->context(), box, page));
    }
  });
}

TEST_CASE("Under the last layer, a click or a drop adds one more", "[empty][drop][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& box = emptyBox(*doc);
    const auto add = [&] {
      Scenario::Command::Macro m{
          new Scenario::Command::DropProcessInIntervalMacro, doc->context()};
      REQUIRE(m.createProcessInNewSlot(
          box, Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {}));
      m.showRack(box);
      m.commit();
      settle();
    };
    Canvas c{*doc};
    QMimeData mime;
    processMime(mime);

    const auto zone = [&]() -> Scenario::AddLayerZone* {
      settle();
      for(auto* item : c.view.scene()->items())
        if(auto* z = dynamic_cast<Scenario::AddLayerZone*>(item); z && z->isVisible())
          if(const auto* itv = dynamic_cast<Scenario::IntervalView*>(z->parentItem());
             itv && &itv->presenter().model() == &box)
            return z;
      return nullptr;
    };
    const auto check = [&] {
      auto* z = zone();
      REQUIRE(z);
      CHECK(z->place() == Place::Rest);
      const auto r = z->mapRectToScene(z->boundingRect());
      REQUIRE(r.width() > 100.);
      c.view.ensureVisible(r);
      settle();
      const auto at = c.view.mapFromScene(r.center());
      c.shot("under");

      // Right under the last line of the last layer, and over nothing else
      const auto above = c.view.scene()->items(QPointF{r.center().x(), r.top() - 2.});
      CHECK(ossia::any_of(above, [](auto* i) {
        return i->type() == Scenario::SlotFooter::Type;
      }));
      CHECK(!ossia::any_of(c.view.scene()->items(r.center()), [](auto* i) {
        return i->type() == Scenario::SlotFooter::Type;
      }));

      const auto count = box.processes.size();
      if(score::test::popups_open_on_synthesized_input())
      {
        c.click(at);
        auto picker
            = dynamic_cast<Library::ProcessPicker*>(QApplication::activePopupWidget());
        CHECK(picker);
        if(picker)
          picker->close();
        settle();
        CHECK(box.processes.size() == count);
        REQUIRE(zone() == z);
      }

      QMimeData other;
      other.setData("application/x-nothing-for-a-score", "1");
      c.drag<QDragEnterEvent>(at, other);
      c.drag<QDragMoveEvent>(at, other);
      CHECK(z->place() != Place::Lands);
      c.leave();

      c.drag<QDragEnterEvent>(at, mime);
      c.drag<QDragMoveEvent>(at, mime);
      CHECK(z->place() == Place::Lands);
      c.leave();
      CHECK(z->place() == Place::Rest);
      c.drag<QDragEnterEvent>(at, mime);
      c.drag<QDragMoveEvent>(at, mime);
      c.drag<QDropEvent>(at, mime);
      settle();
      CHECK(box.processes.size() == count + 1);
      // What was dropped is selected, and not the box anymore
      doc->context().selectionStack.pushNewSelection({&box});
      auto* after = zone();
      REQUIRE(after);
      CHECK(after->mapRectToScene(after->boundingRect()).top() > r.top() + 20.);
      doc->commandStack().undo();
      settle();
      CHECK(box.processes.size() == count);
      doc->context().selectionStack.pushNewSelection({&box});
      REQUIRE(zone());
    };

    SECTION("In a box of the timeline, while it is selected")
    {
      add();
      doc->context().selectionStack.clear();
      CHECK(!zone());
      doc->context().selectionStack.pushNewSelection({&box});
      {
        // The picture of a snippet is that of the selected box, without this
        auto* z = zone();
        REQUIRE(z);
        const auto r = z->mapRectToScene(z->boundingRect().adjusted(8., 3., -8., -3.));
        const auto draw = [&](bool shown) {
          z->setVisible(shown);
          QImage img{r.size().toSize(), QImage::Format_RGB32};
          img.fill(Qt::black);
          QPainter p{&img};
          c.view.scene()->render(&p, QRectF{img.rect()}, r);
          return img;
        };
        CHECK(draw(false) == draw(true));
      }
      check();
      doc->context().selectionStack.clear();
      CHECK(!zone());
    }
    SECTION("In its full view")
    {
      c.presenter.setDisplayedInterval(&box);
      // The large place of an empty one
      CHECK(!zone());
      REQUIRE(c.place());
      add();
      CHECK_FALSE(c.place());
      check();

      // As wide as what is shown of the interval, as soon as its length changes
      c.presenter.setZoomRatio(c.presenter.zoomRatio() * 2.);
      box.duration.setGuiDuration(box.duration.defaultDuration());
      settle();
      auto* z = zone();
      REQUIRE(z);
      for(const double part : {1.02, 1.07, 1.04})
      {
        CAPTURE(part);
        box.duration.setGuiDuration(box.duration.defaultDuration() * part);
        const auto* view = z->parentItem();
        const double end = view->boundingRect().right();
        const double shown = view->mapRectFromScene(
            c.view.mapToScene(c.view.viewport()->rect()).boundingRect()).right();
        CHECK(end < shown);
        CHECK(std::abs(z->mapRectToParent(z->boundingRect()).right() - end) <= 5.);
      }
    }
  });
}
