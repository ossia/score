// Port names drawn in a node and in the inspector, with names that are long,
// bracketed, numeric lists or not latin: each label stays on its own row,
// inside its node and clear of its port. SCORE_TEST_SCREENSHOT_DIR saves what
// was drawn there.

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/Dataflow/PortListWidget.hpp>

#include <score/widgets/FormColumns.hpp>
#include <Process/DocumentPlugin.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessContext.hpp>

#include <score/graphics/TextItem.hpp>

#include <core/document/Document.hpp>

#include <QToolTip>
#include <QHelpEvent>
#include <QApplication>
#include <QElapsedTimer>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QImage>
#include <QLabel>
#include <QPainter>

#include <cmath>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

namespace
{
const QString switch_uuid = QStringLiteral("51083c8f-aea0-4617-b026-34fd2793c818");

const std::vector<std::string> names{
    "a",
    "[0.0625, 1]",
    "A rather long case name that keeps going on and on",
    "{\"x\": [1, 2, 3], \"y\": \"z\"}",
    "3.14159265358979323846",
    "日本語のケース ✓ émoji 🎛",
    "",
    "[[0.0625, 1], [0.125, 2], [0.25, 4], [0.5, 8]]",
    "Gain 日本語のゲイン"};

ossia::value rows()
{
  std::vector<ossia::value> result;
  int key = 10000;
  for(const auto& text : names)
    result.emplace_back(std::vector<ossia::value>{key++, text});
  return result;
}

void spin()
{
  for(int i = 0; i < 8; i++)
    QApplication::processEvents();
}

void settle()
{
  QElapsedTimer t;
  t.start();
  while(t.elapsed() < 250)
    QApplication::processEvents(QEventLoop::AllEvents, 10);
}

void save(const QImage& img, const char* name)
{
  const auto dir = qEnvironmentVariable("SCORE_TEST_SCREENSHOT_DIR");
  if(!dir.isEmpty())
    img.save(dir + "/" + name + ".png");
}

QImage render(QGraphicsScene& scene, QRectF rect)
{
  rect.adjust(-20, -20, 20, 20);
  QImage img(rect.size().toSize() * 2, QImage::Format_ARGB32);
  img.fill(QColor("#1e1e1e"));
  QPainter p{&img};
  p.setRenderHint(QPainter::Antialiasing);
  p.setRenderHint(QPainter::TextAntialiasing);
  scene.render(&p, QRectF{}, rect);
  return img;
}

//! The leftmost and rightmost inked columns of a label, painted with room to
//! spare on its right.
std::pair<int, int> ink_extent(score::SimpleTextItem& label)
{
  const auto r = label.boundingRect();
  QImage ink(int(r.width()) + 200, int(r.height()) + 10, QImage::Format_ARGB32);
  ink.fill(Qt::transparent);
  {
    QPainter p{&ink};
    label.paint(&p, nullptr, nullptr);
  }
  int left = ink.width(), right = -1;
  for(int x = 0; x < ink.width(); x++)
    for(int y = 0; y < ink.height(); y++)
      if(qAlpha(ink.pixel(x, y)) > 0)
      {
        left = std::min(left, x);
        right = std::max(right, x);
      }
  return {left, right};
}

Process::ProcessModel* make_switch(score::Document& doc)
{
  auto* sw = score::test::add_process(doc, switch_uuid, {});
  REQUIRE(sw);
  auto* cases = qobject_cast<Process::ControlInlet*>(sw->inlets()[1]);
  REQUIRE(cases);
  cases->setValue(rows());
  REQUIRE(sw->outlets().size() >= names.size());
  return sw;
}

struct LabelInfo
{
  const Process::Port* port{};
  score::SimpleTextItem* label{};
  QRectF rect;
};

std::vector<LabelInfo> outlet_labels(
    const Process::ProcessModel& p, Process::DataflowManager& dfm, QGraphicsItem& root)
{
  std::vector<LabelInfo> res;
  std::function<void(QGraphicsItem*)> walk = [&](QGraphicsItem* it) {
    if(auto* t = dynamic_cast<score::SimpleTextItem*>(it))
    {
      for(auto* out : p.outlets())
      {
        auto found = dfm.ports().find(out);
        if(found == dfm.ports().end() || !found->second)
          continue;
        if(found->second->parentItem() == t->parentItem())
          res.push_back({out, t, t->sceneBoundingRect()});
      }
    }
    for(auto* c : it->childItems())
      walk(c);
  };
  walk(&root);
  return res;
}
}

TEST_CASE("Outlet names in a node keep to their rows and their node", "[ui][ports]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* sw = make_switch(*doc);

    Process::DataflowManager dfm;
    FocusDispatcher fd;
    Process::Context pctx{doc->context(), dfm, fd};

    QGraphicsScene scene;
    auto* root = new QGraphicsRectItem{QRectF{0., 0., 10., 10.}};
    root->setPen(Qt::NoPen);
    scene.addItem(root);
    auto* node = new Process::NodeItem{*sw, pctx, TimeVal::fromMsecs(1000.), root};
    spin();

    const auto node_rect = node->sceneBoundingRect();
    save(render(scene, node_rect), "node");

    const auto labels = outlet_labels(*sw, dfm, *root);
    REQUIRE(labels.size() == sw->outlets().size());
    CHECK(node_rect.width() < 450.);
    const qreal height = labels.front().rect.height();
    for(const auto& l : labels)
    {
      auto port_rect = dfm.ports().at(l.port)->sceneBoundingRect();
      const auto name = l.port->name().isEmpty() ? l.label->text() : l.port->name();
      INFO(name.toStdString());
      CHECK(node_rect.contains(l.rect));
      CHECK(l.rect.width() <= 150.);
      CHECK(l.rect.right() <= port_rect.center().x() - 3.);
      CHECK(l.rect.height() == height);
      CHECK(std::abs(l.rect.center().y() - port_rect.center().y()) <= 2.);
      CHECK(l.label->text() == name);
      if(l.label->elided())
        CHECK(l.label->toolTip().startsWith(name));
    }
    for(std::size_t i = 0; i < labels.size(); i++)
      for(std::size_t j = i + 1; j < labels.size(); j++)
        CHECK(!labels[i].rect.intersects(labels[j].rect));

    for(const auto& l : labels)
    {
      INFO(l.label->text().toStdString());
      const auto [left, right] = ink_extent(*l.label);
      CHECK(left <= 2);
      CHECK(right <= l.label->boundingRect().width() + 1.);
      CHECK(right >= l.label->boundingRect().width() - 4.);
    }

    sw->setFoldMode(Process::FoldMode::Folded);
    spin();
    save(render(scene, node->sceneBoundingRect()), "node-folded");
    for(const auto& l : outlet_labels(*sw, dfm, *root))
    {
      INFO(l.label->text().toStdString());
      CHECK(l.rect.width() <= 150.);
      CHECK(node->sceneBoundingRect().contains(l.rect));
    }

    delete node;
    scene.removeItem(root);
    delete root;
  });
}

TEST_CASE("Outlet names in the inspector", "[ui][ports]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* sw = make_switch(*doc);

    Process::PortListWidget inspector{*sw, doc->context(), nullptr};
    inspector.resize(300, 1200);
    inspector.show();
    spin();
    inspector.adjustSize();
    inspector.resize(300, inspector.height());
    spin();
    save(inspector.grab().toImage(), "inspector");
    CHECK(inspector.width() <= 300);
    int elided = 0;
    for(auto* label : inspector.findChildren<Inspector::RowLabel*>())
    {
      const auto text = label->text();
      if(ossia::none_of(sw->outlets(), [&](auto* p) { return p->name() == text; }))
        continue;
      INFO(text.toStdString());
      CHECK(label->width() <= 150);
      if(label->isElided())
      {
        elided++;
        // The whole name in the tip, before the description
        label->setToolTip("A description");
        QHelpEvent tip{QEvent::ToolTip, {2, 2}, label->mapToGlobal(QPoint{2, 2})};
        QApplication::sendEvent(label, &tip);
        CHECK(QToolTip::text().startsWith(text));
        QToolTip::hideText();
      }
    }
    CHECK(elided >= 2);
  });
}

TEST_CASE("Outlet names edited in a shown node stay clear of their ports", "[ui][ports]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* sw = score::test::add_process(*doc, switch_uuid, {});
    REQUIRE(sw);
    auto* cases = qobject_cast<Process::ControlInlet*>(sw->inlets()[1]);
    REQUIRE(cases);
    const auto set_rows = [&](std::initializer_list<std::string> texts) {
      std::vector<ossia::value> result;
      int key = 10000;
      for(const auto& text : texts)
        result.emplace_back(std::vector<ossia::value>{key++, text});
      cases->setValue(result);
    };
    set_rows({"Sin", "[0.5, 1.0]", ""});

    Process::DataflowManager dfm;
    FocusDispatcher fd;
    Process::Context pctx{doc->context(), dfm, fd};

    QGraphicsScene scene;
    auto* root = new QGraphicsRectItem{QRectF{0., 0., 10., 10.}};
    root->setPen(Qt::NoPen);
    scene.addItem(root);
    auto* node = new Process::NodeItem{*sw, pctx, TimeVal::fromMsecs(1000.), root};
    settle();

    const auto outlets = sw->outlets();
    REQUIRE(outlets.size() == 6);
    set_rows({"Sin", "[0.5, 1.0]", "[0.125, 1.0]"});
    settle();
    REQUIRE(sw->outlets() == outlets);
    CHECK(outlets[5]->name() == "[0.125, 1.0]");
    save(render(scene, node->sceneBoundingRect()), "node-edited");

    const auto check = [&] {
      const auto labels = outlet_labels(*sw, dfm, *root);
      REQUIRE(labels.size() == sw->outlets().size());
      const auto node_rect = node->sceneBoundingRect();
      for(const auto& l : labels)
      {
        const auto center = dfm.ports().at(l.port)->sceneCenter();
        const QRectF circle{center.x() - 3., center.y() - 3., 6., 6.};
        INFO(l.label->text().toStdString());
        CHECK(l.label->text() == Process::displayName(*l.port));
        CHECK(!l.rect.intersects(circle));
        CHECK(node_rect.contains(l.rect));
        CHECK(node_rect.contains(circle));
      }
      for(std::size_t i = 1; i < labels.size(); i++)
      {
        CHECK(
            dfm.ports().at(labels[i - 1].port)->sceneCenter().x()
            == dfm.ports().at(labels[i].port)->sceneCenter().x());
        CHECK(labels[i - 1].rect.right() == labels[i].rect.right());
      }
    };
    check();

    set_rows({"Sin", "[0.5, 1.0]", "A rather long case name that keeps going on and on"});
    settle();
    REQUIRE(sw->outlets() == outlets);
    save(render(scene, node->sceneBoundingRect()), "node-edited-long");
    check();

    set_rows({"Sin", "[0.5, 1.0]", "x"});
    settle();
    REQUIRE(sw->outlets() == outlets);
    check();

    delete node;
    scene.removeItem(root);
    delete root;
  });
}
