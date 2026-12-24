// The expression of the Expression processes in their node: its editor takes
// the width of the node's column rather than its own 180 pixels, and keeps it
// while the expression is edited. SCORE_TEST_SCREENSHOT_DIR saves the nodes.

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/DocumentPlugin.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessContext.hpp>

#include <score/graphics/widgets/QGraphicsLineEdit.hpp>
#include <score/model/ModelMetadata.hpp>

#include <core/document/Document.hpp>

#include <QApplication>
#include <QElapsedTimer>
#include <QFontMetricsF>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QImage>
#include <QPainter>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

namespace
{
void settle()
{
  QElapsedTimer t;
  t.start();
  while(t.elapsed() < 300)
    QApplication::processEvents(QEventLoop::AllEvents, 10);
}

void save(QGraphicsScene& scene, QRectF rect, const QString& name)
{
  const auto dir = qEnvironmentVariable("SCORE_TEST_SCREENSHOT_DIR");
  if(dir.isEmpty())
    return;
  rect.adjust(-20, -20, 20, 20);
  QImage img(rect.size().toSize() * 2, QImage::Format_ARGB32);
  img.fill(QColor("#1e1e1e"));
  QPainter p{&img};
  p.setRenderHint(QPainter::Antialiasing);
  p.setRenderHint(QPainter::TextAntialiasing);
  scene.render(&p, QRectF{}, rect);
  img.save(dir + "/" + name + ".png");
}

score::QGraphicsLineEdit* editorOf(QGraphicsItem& root)
{
  for(auto* it : root.childItems())
  {
    if(auto e = qgraphicsitem_cast<score::QGraphicsLineEdit*>(it))
      return e;
    if(auto e = editorOf(*it))
      return e;
  }
  return nullptr;
}

//! The item of the node's column that holds `item`
QGraphicsItem* rowOf(QGraphicsItem& item, const QGraphicsItem& column)
{
  auto* it = &item;
  while(it && it->parentItem() != &column)
    it = it->parentItem();
  return it;
}
}

TEST_CASE("An expression editor takes the width of its node", "[ui][nodal]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    // Expression Value Generator, Value Filter, Audio Filter, Audio Generator
    for(const char* uuid :
        {"d757bd0d-c0a1-4aec-bf72-945b722ab85b", "ae84e8b6-74ff-4259-aeeb-305d95cdfcab",
         "13e1f4b0-1c2c-40e6-93ad-dfc91aac5335", "eae294b3-afeb-4fba-bbe4-337998d3748a"})
    {
      auto* const doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto* const proc = score::test::add_process(*doc, QString::fromLatin1(uuid), {});
      REQUIRE(proc);
      INFO(proc->prettyName().toStdString());

      Process::DataflowManager dfm;
      FocusDispatcher fd;
      Process::Context pctx{doc->context(), dfm, fd};
      QGraphicsScene scene;
      auto* const root = new QGraphicsRectItem{QRectF{0., 0., 10., 10.}};
      root->setPen(Qt::NoPen);
      scene.addItem(root);
      auto* const node = new Process::NodeItem{*proc, pctx, TimeVal::fromMsecs(1000.), root};
      settle();
      save(scene, node->sceneBoundingRect(), proc->prettyName());

      auto* const edit = editorOf(*node);
      REQUIRE(edit);
      // The column of the node: the controls a, b, c above the expression
      const auto* column = rowOf(*edit, *node);
      REQUIRE(column);
      const auto* expressionRow = rowOf(*edit, *column);
      REQUIRE(expressionRow);
      const QGraphicsItem* controls{};
      for(auto* it : column->childItems())
        if(it != expressionRow)
          controls = it;
      REQUIRE(controls);

      // To the right edge of the column, which the node may make wider than
      // its widest row
      const auto check = [&] {
        const auto e = edit->sceneBoundingRect();
        CHECK(e.width() > 180.);
        CHECK(e.right() >= controls->sceneBoundingRect().right());
        CHECK(e.right() == Catch::Approx(column->sceneBoundingRect().right()).margin(0.5));
        CHECK(node->sceneBoundingRect().contains(e));
      };
      check();

      // Typed into: still as wide, and the node as tall as what it now shows
      QGraphicsView view{&scene};
      view.resize(800, 800);
      view.show();
      view.centerOn(node);
      settle();
      const auto height = edit->boundingRect().height();
      const QPoint at = view.mapFromScene(edit->sceneBoundingRect().bottomRight() - QPointF{4., 4.});
      for(auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease})
      {
        QMouseEvent ev{type, at, view.viewport()->mapToGlobal(at), Qt::LeftButton,
                       type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
                       Qt::NoModifier};
        QApplication::sendEvent(view.viewport(), &ev);
      }
      settle();
      REQUIRE(edit->hasFocus());
      // More than a line, whatever the font: the text of the audio generator
      // ends with an empty line, which holds as much without growing.
      const QFontMetricsF metrics{edit->font()};
      QString typed;
      while(metrics.horizontalAdvance(typed) < 1.5 * edit->textWidth())
        typed += " + a * b * c * sin(t) * cos(t)";
      for(const QChar c : typed)
      {
        QKeyEvent press{QEvent::KeyPress, 0, Qt::NoModifier, QString{c}};
        QApplication::sendEvent(view.viewport(), &press);
        QKeyEvent release{QEvent::KeyRelease, 0, Qt::NoModifier, QString{c}};
        QApplication::sendEvent(view.viewport(), &release);
      }
      settle();
      CHECK(edit->toPlainText().endsWith(typed));
      CHECK(edit->boundingRect().height() > height);
      check();
      save(scene, node->sceneBoundingRect(), proc->prettyName() + " typed");

      // Renamed: a title wider than the controls makes the node wider, and
      // the editor with it
      const auto before = edit->sceneBoundingRect().width();
      proc->metadata().setName("Running_virtual_vinyl_to_speed_aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
      settle();
      save(scene, node->sceneBoundingRect(), proc->prettyName() + " renamed");
      const auto content = node->mapRectToScene(node->contentRect());
      INFO("content " << content.left() << " " << content.right());
      CHECK(edit->sceneBoundingRect().width() > before + 100.);
      CHECK(edit->sceneBoundingRect().right() <= content.right());
      CHECK(edit->sceneBoundingRect().right() >= content.right() - 12.);
      check();

      delete node;
      scene.removeItem(root);
      delete root;
    }
  });
}
