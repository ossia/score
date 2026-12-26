// The outlets of a Dataset dropped in the scenario, and a geometry output
// added from its editor, as a user does: in the timeline, in the slot's
// footer; in the nodal view, in the node's content, which shows them itself.
// Each one takes a press of the mouse at its centre, sent through the window,
// and none is under the resize corner that the node puts over the content.
//
// The NOAA Central Park file of the reported case is dropped when
// SCORE_DATASET_SAMPLES points to the samples; a CSV of the same five columns
// always is. With DATASET_SCREEN_DIR set, the window is saved there.

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Dataflow/NodeItemGeometry.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/Drop/ProcessDropHandler.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>

#include <score/document/DocumentInterface.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QDir>
#include <QGraphicsView>
#include <QMimeData>
#include <QPushButton>
#include <QScreen>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QToolTip>
#include <QUrl>
#include <QWindow>

#include <Dataset/Editor.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Settings/Model.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Drop.hpp>
#include <score_test/Events.hpp>
#include <score_test/Mouse.hpp>
#include <score_test/Project.hpp>

#include <vector>

using namespace Dataset;

namespace
{
//! Daily maximum temperatures and their flags, as the NOAA file has them
QByteArray centralParkCsv()
{
  QByteArray csv = "DATE,TMAX_C,DATA_VALUE,M_FLAG,Q_FLAG,S_FLAG\n";
  for(int d = 0; d < 60; d++)
  {
    const int t = 10 + (d * 7) % 23;
    csv += QByteArray("2020-") + (d < 31 ? "01-" : "02-")
           + QByteArray::number(d % 31 + 1).rightJustified(2, '0') + ","
           + QByteArray::number(t) + "," + QByteArray::number(t * 10) + ",0,0,"
           + QByteArray::number(d % 3) + "\n";
  }
  return csv;
}

//! The items of the scene that show @p outlet
std::vector<Dataflow::PortItem*> itemsOf(QGraphicsScene& scene, const Process::Port& outlet)
{
  std::vector<Dataflow::PortItem*> out;
  for(auto* item : scene.items())
    if(auto* p = dynamic_cast<Dataflow::PortItem*>(item);
       p && &p->port() == &outlet && p->isVisible())
      out.push_back(p);
  return out;
}

struct Press
{
  QGraphicsItem* grabber{};
  bool inView{};
};

//! A press of the left button at @p scenePos, through the window, then its
//! release: which item took it
Press pressAt(QGraphicsView& gv, QPointF scenePos)
{
  Press res;
  auto* vp = gv.viewport();
  const QPoint at = gv.mapFromScene(scenePos);
  res.inView = vp->rect().contains(at);
  if(!res.inView)
    return res;
  score::test::mouseEvent(
      *vp, QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::processEvents();
  res.grabber = gv.scene()->mouseGrabberItem();
  score::test::mouseEvent(
      *vp, QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  QApplication::processEvents();
  return res;
}

//! The window, and when @p zoom is set, that part of it three times larger
void save(QWidget& win, const QString& name, QRect zoom = {})
{
  const QByteArray dir = qgetenv("DATASET_SCREEN_DIR");
  if(dir.isEmpty() || !win.windowHandle())
    return;
  QDir{}.mkpath(QString::fromUtf8(dir));
  // Nothing hovered: no port's preview over what is shown
  if(auto* gv = win.findChild<QGraphicsView*>())
    score::test::mouseEvent(
        *gv->viewport(), QEvent::MouseMove, QPoint{4, 4}, Qt::NoButton, Qt::NoButton,
        Qt::NoModifier);
  QToolTip::hideText();
  score::test::run_events_for(300);
  const QPixmap shot = win.windowHandle()->screen()->grabWindow(win.winId());
  shot.save(QString::fromUtf8(dir) + "/" + name + ".png");
  if(!zoom.isEmpty())
    shot.copy(zoom)
        .scaled(zoom.size() * 3, Qt::KeepAspectRatio, Qt::FastTransformation)
        .save(QString::fromUtf8(dir) + "/" + name + "-zoom.png");
}
}

TEST_CASE(
    "Dataset ports: an outlet added from the editor takes the mouse, in the timeline "
    "and in a node",
    "[dataset][gui][ports]")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  std::vector<std::pair<QString, QString>> files;
  {
    const QString csv = score::test::canonical(tmp.path()) + "/central_park.csv";
    score::test::write_file(csv, centralParkCsv());
    files.push_back({csv, QStringLiteral("csv")});
  }
  if(const QByteArray samples = qgetenv("SCORE_DATASET_SAMPLES"); !samples.isEmpty())
    files.push_back(
        {QString::fromUtf8(samples)
             + "/arrow/noaa_ghcnd_central_park_tmax_lz4_dictionary.feather",
         QStringLiteral("noaa")});

  for(const auto& [file, tag] : files)
  {
    INFO(file.toStdString());
    score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
      auto& s = ctx.settings<Settings::Model>();
      s.setShowImportDialog(false);
      s.setDropStorage(Settings::DropStorages{}.reference);
      // Zoomed so that the box the drop makes is about 400 pixels wide, in a
      // timeline long enough to drop it in: a century of data is not wider
      // than the scene can paint
      QMimeData probe;
      probe.setUrls({QUrl::fromLocalFile(file)});
      auto* source = score::test::new_document(ctx);
      REQUIRE(source);
      {
        const auto drops = ctx.interfaces<Process::ProcessDropHandlerList>().getDrop(
            probe, source->context());
        REQUIRE(drops.size() == 1);
        REQUIRE(drops.front().duration);
        const TimeVal d = *drops.front().duration;
        auto& root = score::test::base_interval(*source);
        root.duration.setDefaultDuration(d + TimeVal{d.impl / 2});
        root.duration.setGuiDuration(d + TimeVal{d.impl / 2});
        root.setZoom(double(d.impl) / 400.);
        root.setMidTime(TimeVal{d.impl / 4});
      }
      auto* doc = score::test::reload_via_bytes(ctx, *source);
      REQUIRE(doc);
      // The untouched document it was made from is closed by the load
      auto* presenter
          = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
              *doc);
      REQUIRE(presenter);
      auto& gv = presenter->view().view();
      QWidget* win = gv.window();
      win->resize(1400, 900);
      score::test::showAndActivate(*win);
      score::test::settle();

      // Dropped from a file manager in an empty spot of the scenario
      QMimeData mime;
      score::test::setDolphinFile(mime, file);
      const auto drag = score::test::dragMime(
          gv, gv.mapToScene(QPoint{300, 200}), mime, false,
          score::test::fileManagerActions);
      REQUIRE(drag.dropped);
      ProcessModel* proc{};
      REQUIRE(score::test::wait_until(
          [&] {
        for(auto* p : doc->findChildren<ProcessModel*>())
          if(p->status() == ProcessModel::Status::Ready && p->table())
            proc = p;
        return proc != nullptr;
      },
          30000));
      REQUIRE(proc->outlets().size() == 5);
      score::test::settle();

      // A geometry output added in the editor's GPU outputs, by a click
      Editor editor{*proc, doc->context(), nullptr};
      editor.resize(900, 600);
      score::test::showAndActivate(editor);
      auto* tabs = editor.findChild<QTabWidget*>("tabs");
      REQUIRE(tabs);
      auto* gpuPage = editor.findChild<QWidget*>("gpuPage");
      REQUIRE(gpuPage);
      tabs->setCurrentWidget(gpuPage);
      if(auto* outer = qobject_cast<QTabWidget*>(tabs->parentWidget()))
        outer->setCurrentWidget(tabs);
      QApplication::processEvents();
      auto* addGeometry = editor.findChild<QPushButton*>("gpuAddGeometry");
      REQUIRE(addGeometry);
      const int steps = doc->commandStack().currentIndex();
      score::test::mouseClick(*addGeometry, addGeometry->rect().center());
      CHECK(doc->commandStack().currentIndex() == steps + 1);
      REQUIRE(proc->outlets().size() == 6);
      auto* geometry = proc->outlets().back();
      CHECK(geometry->type() == Process::PortType::Geometry);
      editor.hide();
      score::test::settle();
      score::test::run_events_for(200);

      const auto everyOutletTakesThePress = [&](const char* where) {
        INFO(where);
        for(auto* outlet : proc->outlets())
        {
          INFO(outlet->name().toStdString());
          const auto items = itemsOf(*gv.scene(), *outlet);
          REQUIRE(items.size() == 1);
          auto* port = items.front();
          const auto press = pressAt(gv, port->sceneCenter());
          REQUIRE(press.inView);
          CHECK(press.grabber == port);
        }
      };

      // The timeline: the outlets in the footer of the slot
      everyOutletTakesThePress("timeline");
      save(*win, "ports-" + tag + "-timeline");

      // The box in the nodal view: its content shows the outlets
      auto* box = qobject_cast<Scenario::IntervalModel*>(proc->parent());
      REQUIRE(box);
      presenter->setDisplayedInterval(box);
      score::test::settle();
      presenter->setNodalMode(true);
      score::test::settle();
      score::test::run_events_for(300);
      Process::NodeItem* node{};
      for(auto* item : gv.scene()->items())
        if(auto* n = dynamic_cast<Process::NodeItem*>(item); n && &n->model() == proc)
          node = n;
      REQUIRE(node);
      {
        const QRect r = gv.mapFromScene(node->sceneBoundingRect()).boundingRect();
        save(
            *win, "ports-" + tag + "-node",
            QRect{gv.viewport()->mapTo(win, r.topLeft()), r.size()}.adjusted(-8, -8, 8, 8));
      }
      everyOutletTakesThePress("node");

      // The resize corner is still there, clear of the ports, and still
      // takes its press
      QGraphicsItem* corner{};
      for(auto* c : node->childItems())
        if(c->zValue() >= 1000.
           && c->boundingRect().width() == Process::NodeItemGeometry::ResizeCornerSize)
          corner = c;
      REQUIRE(corner);
      const auto cornerRect = corner->sceneBoundingRect();
      for(auto* outlet : proc->outlets())
        for(auto* port : itemsOf(*gv.scene(), *outlet))
        {
          INFO(outlet->name().toStdString());
          CHECK_FALSE(port->mapToScene(port->shape()).intersects(cornerRect));
        }
      CHECK(pressAt(gv, cornerRect.center()).grabber == corner);

      // Undone: the geometry's outlet is gone from the node
      doc->commandStack().undo();
      score::test::settle();
      CHECK(proc->outlets().size() == 5);

      presenter->setNodalMode(false);
      score::test::settle();
    });
  }
}

TEST_CASE(
    "Dataset ports: many outlets in a node stay apart, each takes the mouse",
    "[dataset][gui][ports]")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  // 9 columns: lanes shorter than score's port spacing in a node of the
  // default size; 64: a column of outlets does not hold them
  for(const int columns : {9, 64})
  {
    INFO(columns << " columns");
    const QString file = score::test::canonical(tmp.path())
                         + QStringLiteral("/wide-%1.csv").arg(columns);
    {
      // Dated rows, as the NOAA file has them: what the probe takes as the
      // time without asking
      QByteArray csv = "DATE";
      for(int c = 0; c < columns; c++)
        csv += ",c" + QByteArray::number(c);
      csv += "\n";
      for(int r = 0; r < 28; r++)
      {
        csv += "2020-01-" + QByteArray::number(r + 1).rightJustified(2, '0');
        for(int c = 0; c < columns; c++)
          csv += "," + QByteArray::number((r * (c + 3)) % 17);
        csv += "\n";
      }
      score::test::write_file(file, csv);
    }
    score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
      auto& s = ctx.settings<Settings::Model>();
      s.setShowImportDialog(false);
      s.setDropStorage(Settings::DropStorages{}.reference);
      auto* doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto* presenter
          = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
              *doc);
      REQUIRE(presenter);
      auto& gv = presenter->view().view();
      QWidget* win = gv.window();
      win->resize(1400, 900);
      score::test::showAndActivate(*win);
      score::test::settle();

      QMimeData mime;
      score::test::setDolphinFile(mime, file);
      const auto drag = score::test::dragMime(
          gv, gv.mapToScene(QPoint{300, 200}), mime, false,
          score::test::fileManagerActions);
      REQUIRE(drag.dropped);
      ProcessModel* proc{};
      REQUIRE(score::test::wait_until(
          [&] {
        for(auto* p : doc->findChildren<ProcessModel*>())
          if(p->status() == ProcessModel::Status::Ready && p->table())
            proc = p;
        return proc != nullptr;
      },
          30000));
      REQUIRE(int(proc->outlets().size()) >= columns);

      auto* box = qobject_cast<Scenario::IntervalModel*>(proc->parent());
      REQUIRE(box);
      presenter->setDisplayedInterval(box);
      score::test::settle();
      presenter->setNodalMode(true);
      score::test::settle();
      score::test::run_events_for(300);
      Process::NodeItem* node{};
      for(auto* item : gv.scene()->items())
        if(auto* n = dynamic_cast<Process::NodeItem*>(item); n && &n->model() == proc)
          node = n;
      REQUIRE(node);
      {
        const QRect r = gv.mapFromScene(node->sceneBoundingRect()).boundingRect();
        save(
            *win, QStringLiteral("ports-many-%1-node").arg(columns),
            QRect{gv.viewport()->mapTo(win, r.topLeft()), r.size()}.adjusted(-8, -8, 8, 8));
      }
      QGraphicsItem* corner{};
      for(auto* c : node->childItems())
        if(c->zValue() >= 1000.
           && c->boundingRect().width() == Process::NodeItemGeometry::ResizeCornerSize)
          corner = c;
      REQUIRE(corner);
      const auto cornerRect = corner->sceneBoundingRect();
      const QRectF nodeRect = node->sceneBoundingRect();

      std::vector<Dataflow::PortItem*> ports;
      for(auto* outlet : proc->outlets())
      {
        const auto items = itemsOf(*gv.scene(), *outlet);
        REQUIRE(items.size() == 1);
        ports.push_back(items.front());
      }
      // None in another's hit circle; score's port spacing apart when the
      // node has the room, as it has for 9
      double closest = 1e9;
      for(std::size_t i = 0; i < ports.size(); i++)
        for(std::size_t j = i + 1; j < ports.size(); j++)
          closest = std::min(
              closest, QLineF{ports[i]->sceneCenter(), ports[j]->sceneCenter()}.length());
      CHECK(closest > 2. * Dataflow::PortItem::hitRadius);
      if(columns == 9)
        CHECK(closest >= Process::NodeItemGeometry::PortSpacing - 0.01);
      for(std::size_t i = 0; i < ports.size(); i++)
      {
        INFO(proc->outlets()[i]->name().toStdString());
        auto* port = ports[i];
        CHECK(nodeRect.contains(port->sceneCenter()));
        CHECK_FALSE(port->mapToScene(port->shape()).intersects(cornerRect));
        const auto press = pressAt(gv, port->sceneCenter());
        REQUIRE(press.inView);
        CHECK(press.grabber == port);
      }
      CHECK(pressAt(gv, cornerRect.center()).grabber == corner);
      presenter->setNodalMode(false);
      score::test::settle();
    });
  }
}
