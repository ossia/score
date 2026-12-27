// The icons of the headers of nodes and slots, as they are painted: on one line,
// in the middle of their places, at the same distance, in the same colours.

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/HeaderDelegate.hpp>
#include <Process/NodeStateButton.hpp>
#include <Process/Process.hpp>
#include <Process/Style/Pixmaps.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Document/Interval/SceneButton.hpp>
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
const QString automation_uuid = QStringLiteral("d2a67bd8-5d3f-404e-b6e9-e350cf2a833f");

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

void hover(QGraphicsScene& scene, QGraphicsItem& item, bool in)
{
  QGraphicsSceneHoverEvent ev{
      in ? QEvent::GraphicsSceneHoverEnter : QEvent::GraphicsSceneHoverLeave};
  scene.sendEvent(&item, &ev);
}

//! Pointed at and pressed: the square, behind an icon which stays as it was
void checkTiles(QGraphicsScene& scene, QGraphicsItem& icon, QGraphicsItem& mouse)
{
  const auto rest = paint(icon, 1.);
  const auto on = [&](score::ButtonTile tile) {
    QImage res{rest.size(), rest.format()};
    res.fill(Qt::transparent);
    QPainter p{&res};
    score::paintButtonTile(p, res.rect(), score::Skin::instance().WidgetPalette, tile);
    p.drawImage(0, 0, rest);
    return res;
  };
  const auto near = [](const QImage& a, const QImage& b) {
    for(int y = 0; y < a.height(); y++)
      for(int x = 0; x < a.width(); x++)
        for(int shift : {0, 8, 16, 24})
        {
          const auto of = [&](const QImage& i) {
            return int(qPremultiply(i.pixel(x, y)) >> shift & 0xff);
          };
          if(std::abs(of(a) - of(b)) > 2)
            return false;
        }
    return true;
  };
  hover(scene, icon, true);
  CHECK(paint(icon, 1.) != rest);
  CHECK(near(paint(icon, 1.), on(score::ButtonTile::Hovered)));
  mouse.grabMouse();
  CHECK(near(paint(icon, 1.), on(score::ButtonTile::Pressed)));
  mouse.ungrabMouse();
  hover(scene, icon, false);
  CHECK(paint(icon, 1.) == rest);
}

void loadSkin(const char* name)
{
  QFile f{QStringLiteral(":/skin/%1.json").arg(name)};
  REQUIRE(f.open(QFile::ReadOnly));
  score::Skin::instance().load(QJsonDocument::fromJson(f.readAll()).object());
}

QGraphicsScene& sceneOf(score::Document& doc)
{
  auto* p
      = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(doc);
  REQUIRE(p);
  return p->view().scene();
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

Process::HeaderDelegate&
slot(const score::GUIApplicationContext& ctx, const QString& uuid)
{
  auto* doc = score::test::new_document(ctx);
  REQUIRE(doc);
  auto& scenar = score::test::base_scenario(*doc);
  Scenario::Command::Macro m{
      new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
  auto [t, e, st] = m.createDot(scenar, {TimeVal::fromMsecs(100), 0.2});
  auto& itv = m.createIntervalAfter(scenar, st.id(), {TimeVal::fromMsecs(5000), 0.2});
  Process::ProcessData data;
  data.key = UuidKey<Process::ProcessModel>::fromString(uuid);
  auto* proc = m.createProcessInNewSlot(itv, data);
  m.showRack(itv);
  m.commit();
  REQUIRE(proc);
  score::test::run_events_for(200);
  for(auto* item : sceneOf(*doc).items())
    if(auto* h = dynamic_cast<Process::HeaderDelegate*>(item); h && &h->model() == proc)
      return *h;
  FAIL("no header");
  std::abort();
}

void checkAligned(const std::vector<QGraphicsItem*>& all)
{
  constexpr double half = 0.5;
  for(const double scale : {1., 2.})
  {
    const double line = ink(*all[0], scale).center().y();
    for(std::size_t i = 0; i < all.size(); i++)
    {
      const auto drawn = ink(*all[i], scale);
      const auto cell = all[i]->boundingRect().translated(all[i]->pos());
      CAPTURE(scale, i, drawn.x(), drawn.y(), drawn.width(), drawn.height());
      CHECK(std::abs(drawn.center().y() - line) <= half);
      CHECK(std::abs(drawn.center().x() - cell.center().x()) <= half);
      CHECK(std::abs(drawn.center().y() - cell.center().y()) <= half);
    }
  }
  for(std::size_t i = 2; i < all.size(); i++)
  {
    CAPTURE(i);
    const auto x = [&](int k) { return all[k]->sceneBoundingRect().center().x(); };
    CHECK(x(i) - x(i - 1) == x(1) - x(0));
  }
}
}

TEST_CASE("The buttons of an interval have one style", "[integration][gui][icons][skin]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    loadSkin("DefaultSkin");
    auto& h = slot(ctx, automation_uuid);
    auto* doc = ctx.documents.currentDocument();
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    REQUIRE(scenar.intervals.size() == 1);
    auto& box = *scenar.intervals.begin();
    Scenario::TemporalIntervalHeader* title{};
    for(auto* item : h.scene()->items())
      if(auto* v = dynamic_cast<Scenario::TemporalIntervalView*>(item);
         v && &v->presenter().model() == &box)
        title = static_cast<const Scenario::TemporalIntervalPresenter&>(v->presenter())
                    .header();
    REQUIRE(title);
    hover(*title->scene(), *title, true);

    const auto ground = score::Skin::instance().Emphasis5.color();
    const auto on = Process::iconColor(Process::IconState::On, ground);
    const auto off = Process::iconColor(Process::IconState::Off, ground);
    const auto colours = [&] {
      std::vector<QColor> res;
      for(auto* icon : icons(*title))
        res.push_back(colour(*icon));
      return res;
    };
    // Fold, on / off
    CHECK(colours() == std::vector{on, on});

    // and play, stop, whether it plays or not
    score::test::base_interval(*doc).setExecuting(true);
    hover(*title->scene(), *title, false);
    hover(*title->scene(), *title, true);
    CHECK(colours() == std::vector{on, on, on, on});
    box.executionEvent(Scenario::IntervalExecutionEvent::Playing);
    score::test::run_events_for(20);
    CHECK(colours() == std::vector{on, on, on, on});

    const auto all = icons(*title);
    for(const double scale : {1., 2.})
      for(auto* icon : all)
      {
        CAPTURE(scale, icon->x());
        CHECK(std::abs(ink(*icon, scale).center().y() - ink(*all[0], scale).center().y())
              <= 0.5);
      }
    for(auto* icon : all)
      checkTiles(*title->scene(), *icon, *icon);

    // The scene that plays, among them
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Scenario::Command::AddScene{box, "Verse"});
    Process::SceneStatus status;
    status.running = true;
    status.current = box.scenes()->scenes[0].id;
    box.setSceneStatus(status);
    score::test::run_events_for(50);
    const auto children = title->childItems();
    const auto scenes = ossia::find_if(children, [](auto* i) {
      return dynamic_cast<Scenario::SceneButton*>(i) && i->isVisible();
    });
    REQUIRE(scenes != children.end());
    for(const double scale : {1., 2.})
      CHECK(std::abs(ink(**scenes, scale).center().y() - ink(*all[0], scale).center().y())
            <= 0.5);
    box.executionEvent(Scenario::IntervalExecutionEvent::Stopped);
    score::test::run_events_for(20);
    box.setMuted(true);
    CHECK(colours() == std::vector{on, off, on, on});
    score::test::base_interval(*doc).setExecuting(false);
  });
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
