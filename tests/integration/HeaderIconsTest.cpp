// The icons of the headers of nodes and slots, as they are painted: on one line,
// in the middle of their places, at the same distance, in the same colours.

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/HeaderDelegate.hpp>
#include <Process/NodeStateButton.hpp>
#include <Process/Process.hpp>
#include <Process/Style/Pixmaps.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/SlotHeader.hpp>
#include <Scenario/Document/Interval/Temporal/TemporalIntervalHeader.hpp>
#include <Scenario/Document/Interval/Temporal/TemporalIntervalPresenter.hpp>
#include <Scenario/Document/Interval/Temporal/TemporalIntervalView.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/Skin.hpp>
#include <score/widgets/ApplicationStyle.hpp>

#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QApplication>
#include <QFile>
#include <QGraphicsScene>
#include <QGraphicsSceneHoverEvent>
#include <QGraphicsView>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QStyleOptionGraphicsItem>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>

#include <algorithm>
#include <cmath>
#include <functional>

namespace
{
const QString js_uuid = QStringLiteral("846a5de5-47f9-46c5-a898-013cb20951d0");

QImage paint(QGraphicsItem& item, double scale)
{
  const auto r = item.boundingRect();
  QImage img{(r.size() * scale).toSize(), QImage::Format_ARGB32};
  img.setDevicePixelRatio(scale);
  img.fill(Qt::transparent);
  QPainter p{&img};
  p.translate(-r.topLeft());
  QStyleOptionGraphicsItem opt;
  opt.exposedRect = r;
  item.paint(&p, &opt, nullptr);
  return img;
}

QRectF inkOf(const QImage& img, auto isInk)
{
  QRect r;
  for(int y = 0; y < img.height(); y++)
    for(int x = 0; x < img.width(); x++)
      if(isInk(img.pixel(x, y)))
        r |= QRect{x, y, 1, 1};
  const double s = img.devicePixelRatio();
  return {r.x() / s, r.y() / s, r.width() / s, r.height() / s};
}

//! In what `item` is in
QRectF ink(QGraphicsItem& item, double scale)
{
  return inkOf(paint(item, scale), [](QRgb c) { return qAlpha(c) > 40; })
      .translated(item.boundingRect().topLeft())
      .translated(item.pos());
}

QColor colour(QGraphicsItem& item)
{
  const auto img = paint(item, 1.);
  for(int y = 0; y < img.height(); y++)
    for(int x = 0; x < img.width(); x++)
      if(qAlpha(img.pixel(x, y)) == 255)
        return QColor::fromRgb(img.pixel(x, y));
  return {};
}

bool isAccent(const QColor& c)
{
  const auto& skin = score::Skin::instance();
  return c
         == score::readable(
             score::accent(skin.WidgetPalette), skin.Emphasis5.color(), 3.);
}

//! From the left
std::vector<QGraphicsItem*> icons(const QGraphicsItem& header)
{
  std::vector<QGraphicsItem*> res;
  auto children = header.childItems();
  for(auto* c : header.childItems())
    if(dynamic_cast<Process::TitleZone*>(c))
      children += c->childItems();
  for(auto* c : children)
    if(c->isVisible()
       && (dynamic_cast<Process::NodeStateItem*>(c)
           || dynamic_cast<QGraphicsPixmapItem*>(c)))
      res.push_back(c);
  std::ranges::sort(res, {}, [](auto* i) { return i->x(); });
  return res;
}

void loadSkin(const char* name)
{
  QFile f{QStringLiteral(":/skin/%1.json").arg(name)};
  REQUIRE(f.open(QFile::ReadOnly));
  score::Skin::instance().load(QJsonDocument::fromJson(f.readAll()).object());
}

Process::NodeItem&
node(const score::GUIApplicationContext& ctx, const QString& uuid)
{
  auto* doc = score::test::new_document(ctx);
  REQUIRE(doc);
  auto* proc = score::test::add_process(*doc, uuid, {});
  REQUIRE(proc);
  auto* p
      = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
  REQUIRE(p);
  p->setDisplayedInterval(&score::test::base_interval(*doc));
  p->setNodalMode(true);
  score::test::run_events_for(200);
  for(auto* item : p->view().view().scene()->items())
    if(auto* n = dynamic_cast<Process::NodeItem*>(item); n && &n->model() == proc)
      return *n;
  FAIL("no node");
  std::abort();
}

}

TEST_CASE("An icon stays sharp wherever its header is", "[integration][gui][icons]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto& n = node(ctx, js_uuid);
    for(auto* icon : icons(n))
    {
      const auto drawn = [&](QPointF by) {
        QImage img{24, 24, QImage::Format_ARGB32_Premultiplied};
        img.fill(Qt::transparent);
        QPainter p{&img};
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.translate(by);
        QStyleOptionGraphicsItem opt;
        opt.exposedRect = icon->boundingRect();
        icon->paint(&p, &opt, nullptr);
        return img;
      };
      CAPTURE(icon->x());
      CHECK(drawn({4.4, 3.7}) == drawn({4., 4.}));
      CHECK(drawn({3.5, 3.5}) == drawn({4., 4.}));
    }
  });
}

TEST_CASE("The inspector shows the state of a process as its header does", "[integration][gui][icons][skin]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    loadSkin("DefaultSkin");
    auto& n = node(ctx, js_uuid);
    auto& proc = const_cast<Process::ProcessModel&>(n.model());
    Process::NodeStateWidget w{proc, score::IDocument::documentContext(proc), nullptr};
    for(const char* skin : {"DefaultSkin", "SolarizedLightSkin", "IEEESkin"})
    {
      CAPTURE(skin);
      loadSkin(skin);
      for(auto s :
          {Process::NodeState::On, Process::NodeState::Bypassed, Process::NodeState::Muted})
      {
        CAPTURE(int(s));
        proc.setNodeState(s);
        const auto all = icons(n);
        const auto state = std::ranges::find_if(
            all, [](auto* i) { return dynamic_cast<Process::NodeStateItem*>(i); });
        REQUIRE(state != all.end());
        const auto img = w.icon().pixmap(28, 28).toImage();
        QColor shown;
        for(int y = 0; y < img.height(); y++)
          for(int x = 0; x < img.width(); x++)
            if(qAlpha(img.pixel(x, y)) == 255)
              shown = QColor::fromRgb(img.pixel(x, y));
        const bool on = s == Process::NodeState::On;
        CHECK(!isAccent(colour(**state)));
        if(on)
          CHECK(shown == score::accentInk(QApplication::palette()));
        else
          CHECK(shown == QApplication::palette().color(QPalette::ButtonText));
        CHECK(w.text().isEmpty());
      }
    }
    loadSkin("DefaultSkin");
  });
}
