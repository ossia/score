// What has a full view opens from its title: with a double click, or from the icon
// that is at the right of it while it is pointed at. The same for all.

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/ExecutionAction.hpp>
#include <Process/FullViewIcon.hpp>
#include <Process/HeaderDelegate.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/NodeStateButton.hpp>
#include <Process/ProcessFactory.hpp>
#include <Process/ProcessList.hpp>
#include <Process/TextEditor.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/SlotHeader.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Audio/Settings/Model.hpp>
#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/LauncherView.hpp>
#include <Clips/Launcher/Operations.hpp>
#include <Clips/Track/TrackLayer.hpp>
#include <Clips/Track/TrackModel.hpp>
#include <Clips/Track/TrackView.hpp>
#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <EffectSequencer/View.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <NoteRack/Commands/NoteRackCommands.hpp>
#include <NoteRack/View.hpp>

#include <score/actions/ActionManager.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/graphics/widgets/QGraphicsPixmapButton.hpp>
#include <score/model/Skin.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/presenter/CoreActions.hpp>

#include <ossia/audio/dummy_protocol.hpp>
#include <ossia/detail/triple_buffer.hpp>
#include <ossia/math/safe_math.hpp>

#include <QAction>
#include <QApplication>
#include <QFontMetricsF>
#include <QGraphicsProxyWidget>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QImage>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Drop.hpp>
#include <score_test/EffectSequencer.hpp>
#include <score_test/Events.hpp>
#include <score_test/Mouse.hpp>
#include <score_test/NoteRack.hpp>
#include <score_test/Process.hpp>
#include <score_test/Recording.hpp>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>

namespace
{
const QString automation_uuid = QStringLiteral("d2a67bd8-5d3f-404e-b6e9-e350cf2a833f");
const QString scenario_uuid = QStringLiteral("de035912-5b03-49a8-bc4d-b2cba68e21d9");
// Without anything under the line, and as wide as high
const QString name = QStringLiteral("HHH");
const QString long_name = QStringLiteral("HHHHHHHHHHHHHHHHHHHHHHHHHHHHHHHHHHHHHHHHHHHHHHHHH");

Scenario::ScenarioDocumentPresenter& presenterOf(score::Document& doc)
{
  auto p = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(doc);
  REQUIRE(p);
  return *p;
}

template <typename T>
T& add(score::Document& doc)
{
  auto p = score::test::add_process(
      doc, score::uuids::toByteArray(Metadata<ConcreteKey_k, T>::get().impl()), {});
  REQUIRE(p);
  return static_cast<T&>(*p);
}

//! A layer alone in a view
struct Layer
{
  QGraphicsScene scene;
  QGraphicsView gv{&scene};
  Process::LayerView* view{};
  Process::LayerPresenter* presenter{};

  Layer(score::Document& doc, Process::ProcessModel& proc, double w, double h)
  {
    const auto& ctx = presenterOf(doc).context();
    auto fact = ctx.app.interfaces<Process::LayerFactoryList>().findDefaultFactory(proc);
    REQUIRE(fact);
    view = fact->makeLayerView(proc, ctx, nullptr);
    scene.addItem(view);
    presenter = fact->makeLayerPresenter(proc, view, ctx, nullptr);
    presenter->setHeight(h);
    presenter->setWidth(w, w);
    presenter->on_zoomRatioChanged(TimeVal::fromMsecs(10.).impl);
    scene.setSceneRect(0., 0., w, h);
    gv.setFrameShape(QFrame::NoFrame);
    gv.setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    gv.setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    gv.viewport()->setMouseTracking(true);
    gv.resize(int(w), int(h));
    gv.show();
    score::test::run_events_for(50);
  }
  ~Layer()
  {
    delete presenter;
    delete view;
  }
};

//! One thing that has a title, in a view. In the coordinates of the scene.
struct Object
{
  QGraphicsView& gv;
  //! On the title, on the left part of its name
  QPointF title;
  //! Elsewhere on the same object, which is then drawn as it is while pointed at
  QPointF body;
  //! What the title and the icon are in
  QRectF line;
  //! The middle of the other icons of the header
  std::optional<double> icons_y{};

  void mouse(QEvent::Type t, QPointF scenePos, bool held = false) const
  {
    const QPointF at = gv.viewportTransform().map(scenePos);
    const bool down
        = t == QEvent::MouseButtonPress || t == QEvent::MouseButtonDblClick;
    QMouseEvent ev{
        t, at, gv.viewport()->mapToGlobal(at),
        t == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
        down || held ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier};
    QApplication::sendEvent(gv.viewport(), &ev);
  }
  void point(QPointF pos) const
  {
    mouse(QEvent::MouseMove, pos);
    score::test::run_events_for(30);
  }
  void click(QPointF pos) const
  {
    point(pos);
    mouse(QEvent::MouseButtonPress, pos);
    mouse(QEvent::MouseButtonRelease, pos);
  }
  void doubleClick(QPointF pos) const
  {
    click(pos);
    mouse(QEvent::MouseButtonDblClick, pos);
    mouse(QEvent::MouseButtonRelease, pos);
    score::test::run_events_for(200);
  }

  [[nodiscard]] std::vector<QGraphicsItem*> icons() const
  {
    std::vector<QGraphicsItem*> res;
    for(auto* item : gv.scene()->items())
      if(auto b = dynamic_cast<score::QGraphicsPixmapButton*>(item);
         b && b->isVisible() && b->toolTip().startsWith("Full view"))
        res.push_back(b);
    return res;
  }

  [[nodiscard]] QImage draw(double scale) const
  {
    QImage img{(line.size() * scale).toSize(), QImage::Format_RGB32};
    img.setDevicePixelRatio(scale);
    QPainter p{&img};
    gv.scene()->render(&p, QRectF{{}, line.size()}, line);
    return img;
  }
};

//! What differs, in the coordinates of what is drawn
QRectF differing(const QImage& a, auto isOther)
{
  QRect r;
  for(int y = 0; y < a.height(); y++)
    for(int x = 0; x < a.width(); x++)
      if(isOther(x, y))
        r |= QRect{x, y, 1, 1};
  const double s = a.devicePixelRatio();
  return {r.x() / s, r.y() / s, r.width() / s, r.height() / s};
}

int distance(QRgb a, QRgb b)
{
  return std::abs(qRed(a) - qRed(b)) + std::abs(qGreen(a) - qGreen(b))
         + std::abs(qBlue(a) - qBlue(b));
}

//! The icon is there only on the title, at the same place after all of them, and
//! nothing else is drawn in another way.
void checkIcon(Object o, const QString& what)
{
  // On the pixels of the screen, as what is drawn there is
  {
    const double ratio = o.gv.devicePixelRatioF();
    const auto toPixels
        = o.gv.viewportTransform() * QTransform::fromScale(ratio, ratio);
    const auto at = toPixels.map(o.line.topLeft());
    o.line.moveTopLeft(toPixels.inverted().map(QPointF{at.toPoint()}));
  }
  o.point(o.body);
  CHECK(o.icons().empty());
  // As on the screen: the names are painted in advance for it
  const double scale = o.gv.devicePixelRatioF();
  const auto off = o.draw(scale);
  o.point(o.title);
  const auto icons = o.icons();
  REQUIRE(icons.size() == 1);
  const auto where = icons[0]->sceneBoundingRect().translated(-o.line.topLeft());
  const auto on = o.draw(scale);
  const auto icon = differing(off, [&](int x, int y) {
    return distance(off.pixel(x, y), on.pixel(x, y)) > 60;
  });
  CAPTURE(scale, where, icon.x(), icon.y(), icon.width(), icon.height());
  CHECK(where.adjusted(-0.1, -0.1, 0.1, 0.1).contains(icon));
  CHECK(std::abs(icon.width() - 10.) <= 0.5);
  CHECK(std::abs(icon.height() - 10.) <= 0.5);

  // From the left of the name to the icon
  const auto ground = off.pixel(int((icon.x() - 1.) * scale), int(icon.center().y() * scale));
  const double from = o.title.x() - o.line.x() - 4.;
  const auto text = differing(off, [&](int x, int y) {
    return x >= from * scale && x < icon.x() * scale && y >= (icon.y() - 1.) * scale
           && y < (icon.bottom() + 1.) * scale && distance(off.pixel(x, y), ground) > 90;
  });
  CAPTURE(text.x(), text.y(), text.width(), text.height());
  // To the pixel: half of one is left where one of the two has an odd height
  const double pixel = 1. / scale;
  CHECK(
      std::abs(text.center().y() - icon.center().y())
      <= (o.icons_y ? 1. : pixel / 2.));
  CHECK(std::abs(icon.left() - text.right() - 5.) <= pixel / 2.);
  // On the line of the other icons, where there are some
  if(o.icons_y)
  {
    CAPTURE(*o.icons_y);
    CHECK(std::abs(icon.center().y() + o.line.y() - *o.icons_y) <= pixel / 2.);
  }
  if(qEnvironmentVariableIsSet("SCORE_TEST_PICTURES"))
  {
    const auto dir = qEnvironmentVariable("SCORE_TEST_PICTURES");
    on.scaled(on.size() * 8, Qt::IgnoreAspectRatio, Qt::FastTransformation)
        .save(QStringLiteral("%1/%2-%3.png").arg(dir, what).arg(int(scale * 100)));
    std::printf(
        "%-20s %3d %%: text %.1f..%.1f (%.1f), icon %.1f..%.1f (%.1f), off by %.2f, gap %.1f\n",
        qPrintable(what), int(scale * 100), text.top(), text.bottom(), text.height(),
        icon.top(), icon.bottom(), icon.height(), icon.center().y() - text.center().y(),
        icon.left() - text.right());
  }
  o.point(o.body);
  CHECK(o.icons().empty());
}

Clips::TrackClip&
clipIn(score::Document& doc, Clips::Track::Model& track, double start, double length)
{
  Clips::EditBuilder edit{doc.context()};
  const auto id
      = edit.create(track, TimeVal::fromMsecs(start), TimeVal::fromMsecs(length));
  CommandDispatcher<>{doc.context().commandStack}.submit(
      new Clips::Command::AddClips{edit.finish()});
  auto& res = track.clips.at(id);
  res.metadata().setName(name);
  return res;
}

//! Shown alone since, whatever it is
bool shows(score::Document& doc, const QObject& what)
{
  auto& p = presenterOf(doc);
  const auto shown = p.displayedProcess();
  const auto host = shown ? shown->asHost() : nullptr;
  return shown == &what || &p.displayedInterval() == &what
         || (host && host->shownChild() == &what);
}

void show(score::Document& doc)
{
  presenterOf(doc).setDisplayedInterval(&score::test::base_interval(doc));
  score::test::run_events_for(100);
}

//! `make`: what is opened, and how to get to it
struct Kind
{
  const char* text;
  std::function<void(score::Document&, std::function<void(Object, const QObject&)>)> with;
};

double stateMiddle(const QGraphicsItem& header)
{
  for(auto* c : header.childItems())
    if(dynamic_cast<Process::NodeStateItem*>(c))
      return c->sceneBoundingRect().center().y();
  FAIL("no state");
  return 0.;
}

std::vector<Kind> kinds()
{
  using Test = std::function<void(Object, const QObject&)>;
  std::vector<Kind> res;
  res.push_back({"layer", [](score::Document& doc, const Test& test) {
    auto& scenar = score::test::base_scenario(doc);
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
    auto [t, e, st] = m.createDot(scenar, {TimeVal::fromMsecs(100), 0.2});
    auto& itv = m.createIntervalAfter(scenar, st.id(), {TimeVal::fromMsecs(5000), 0.2});
    Process::ProcessData data;
    data.key = UuidKey<Process::ProcessModel>::fromString(scenario_uuid);
    auto* proc = m.createProcessInNewSlot(itv, data);
    m.showRack(itv);
    m.commit();
    REQUIRE(proc);
    proc->metadata().setName(name);
    score::test::run_events_for(200);
    auto& gv = presenterOf(doc).view().view();
    for(auto* item : gv.scene()->items())
      if(auto h = dynamic_cast<Process::HeaderDelegate*>(item); h && &h->model() == proc)
      {
        gv.ensureVisible(h);
        score::test::run_events_for(50);
        const auto r = h->sceneBoundingRect();
        // After its button and its port
        const QPointF title{r.x() + 60., r.y() + 8.};
        return test(
            {gv, title, title + QPointF{0., 60.}, {r.topLeft(), QSizeF{160., 15.}},
             stateMiddle(*h)},
            *proc);
      }
    FAIL("no header");
  }});
  res.push_back({"node", [](score::Document& doc, const Test& test) {
    auto* proc = score::test::add_process(doc, automation_uuid, {});
    REQUIRE(proc);
    proc->metadata().setName(name);
    auto& pres = presenterOf(doc);
    pres.setNodalMode(true);
    score::test::run_events_for(300);
    auto& gv = pres.view().view();
    for(auto* item : gv.scene()->items())
      if(auto n = dynamic_cast<Process::NodeItem*>(item); n && &n->model() == proc)
      {
        const auto r = n->mapRectToScene(n->nameRect());
        const QPointF title{r.x() + 5., r.center().y()};
        return test(
            {gv, title, title + QPointF{0., 40.}, r.adjusted(0., 1., -3., -2.),
             stateMiddle(*n)},
            *proc);
      }
    FAIL("no node");
  }});
  res.push_back({"clip of a track", [](score::Document& doc, const Test& test) {
    auto& track = add<Clips::Track::Model>(doc);
    auto& clip = clipIn(doc, track, 500, 2500);
    Layer l{doc, track, 900., 100.};
    const auto r = static_cast<Clips::Track::View&>(*l.view).rect(clip);
    test(
        {l.gv, {r.x() + 35., r.y() + 7.}, {r.center().x() - 40., r.bottom() - 12.},
         {r.x() + 30., r.y(), 120., 13.}},
        clip.content());
  }});
  res.push_back({"clip of a launcher", [](score::Document& doc, const Test& test) {
    auto& launcher = add<Clips::Launcher::Model>(doc);
    Scenario::Command::Macro m{new Clips::Command::EditLauncher, doc.context()};
    Clips::Launcher::Grid g{m, launcher};
    const auto [lane, scene] = g.cell({0, 0});
    const auto id = g.edit.create(launcher, lane, scene, TimeVal::fromMsecs(2000.));
    m.submit(new Clips::Command::AddClips{g.edit.finish()});
    m.commit();
    auto& clip = launcher.clips.at(id);
    clip.metadata().setName(name);
    Layer l{doc, launcher, 900., 300.};
    auto& view = static_cast<Clips::Launcher::View&>(*l.view);
    const auto r = view.rect(Clips::Launcher::CellIndex{0, 0});
    test(
        {l.gv, {r.x() + 11., r.y() + 20.}, {r.center().x(), r.bottom() - 9.},
         {r.x() + 5., r.y() + 13., 80., 15.}},
        clip.content());
  }});
  res.push_back({"lane", [](score::Document& doc, const Test& test) {
    using namespace EffectSequencer;
    auto& m = score::test::effects::make(doc);
    addLane(m, -1, score::test::rack::js_key, {}, doc.context());
    auto lanes = m.lanes();
    lanes[0].name = name;
    m.setLanes(lanes);
    Layer l{doc, m, 900., 300.};
    auto& view = static_cast<View&>(*l.view);
    const auto r = view.rect({View::Part::Name, 0});
    const auto graph = m.graph(m.lanes()[0]);
    REQUIRE(graph);
    test(
        {l.gv, {r.x() + 5., r.center().y()}, {view.width() - 50., r.center().y()},
         {r.x(), r.center().y() - 9., 60., 18.}},
        *graph);
  }});
  for(const double height : {800., 100.})
    res.push_back({height > 200. ? "pad" : "small pad", [=](score::Document& doc, const Test& test) {
      using namespace NoteRack;
      auto& m = score::test::rack::make_rack(doc);
      const auto id = addPad(m, -1, 36, score::test::rack::js_key, {}, doc.context());
      auto pads = m.pads();
      for(auto& p : pads)
        if(p.id == id)
          p.name = name;
      m.setPads(pads);
      Layer l{doc, m, 900., height};
      auto& view = static_cast<View&>(*l.view);
      const auto r = view.rect({View::Part::Pad, 36, id});
      const bool tall = r.height() >= 32.;
      REQUIRE(tall == (height > 200.));
      const double y = tall ? r.y() + 9. : r.center().y();
      const auto graph = m.graph(*m.pad(id));
      REQUIRE(graph);
      test(
          {l.gv, {r.x() + 11., y},
           tall ? QPointF{r.center().x(), r.bottom() - 25.} : QPointF{r.right() + 40., y},
           {r.x() + 7., y - 7., 60., 14.}},
          *graph);
    }});
  return res;
}
}

TEST_CASE("The place of the icon after a title", "[unit][fullview]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    using namespace Process;
    QFont font;
    font.setPixelSize(12);
    const QFontMetricsF m{font};
    const QString text = "Harmonizer";
    QPainterPath letters;
    letters.addText(0., 0., font, text);
    const double drawn = letters.boundingRect().right();
    for(const double ratio : {1., 1.5, 2.})
      for(const double y : {12., 12.3, 12.7})
      {
        CAPTURE(ratio, y);
        const auto toPixels = QTransform::fromScale(ratio, ratio);
        const TitleLine line{
            .corner = {10., y - m.ascent()},
            .font = &font,
            .text = text,
            .right = 400.};
        const auto icon = placeTitleIcon(line, toPixels);
        REQUIRE(icon);
        CHECK(!icon->text);
        const double row = icon->pos.y() * ratio;
        CHECK(std::abs(row - std::round(row)) < 1e-6);
        // Its drawing is 10 wide, in the middle of 16
        CHECK(std::abs(icon->pos.x() + 3. - 5. - 10. - drawn) <= 2. / ratio);
        const double off = icon->pos.y() + 8. - (y - m.capHeight() / 2.);
        CHECK(std::abs(off) <= 1.25 / ratio);

        // The other icons of the line give the height
        for(const double middle : {y - 6., y - 4., y - 2.})
        {
          auto among = line;
          among.icons = middle;
          const auto at = placeTitleIcon(among, toPixels);
          REQUIRE(at);
          CHECK(at->pos.x() == icon->pos.x());
          CHECK(
              std::abs(at->pos.y() * ratio - std::round((middle - 8.) * ratio)) < 1e-6);
        }

        // The text gives its place
        auto narrow = line;
        for(const double less : {1., 2., 10.})
        {
          CAPTURE(less);
          narrow.right = 10. + std::floor(drawn) + 15. - less;
          const auto at = placeTitleIcon(narrow, toPixels);
          REQUIRE(at);
          REQUIRE(at->text);
          CHECK(*at->text == narrow.right - 25.);
          CHECK(at->pos.x() + 13. <= narrow.right);
          CHECK(at->pos.x() + 13. > narrow.right - 1.);
        }
        // Nothing of it would be left
        narrow.right = 40.;
        CHECK(!placeTitleIcon(narrow, toPixels));
        // All of a short one is there
        narrow.text = "H";
        CHECK(placeTitleIcon(narrow, toPixels));
      }
  });
}

TEST_CASE("The full view icon is beside the title that is pointed at", "[integration][gui][fullview]")
{
  const auto kind = kinds()[GENERATE(range(0, 7))];
  INFO(kind.text);
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    kind.with(*doc, [&](Object o, const QObject&) { checkIcon(o, kind.text); });
  });
}

TEST_CASE("The full view icon is not over the name that is typed", "[integration][gui][fullview]")
{
  const auto kind = kinds()[GENERATE(range(0, 7))];
  INFO(kind.text);
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    kind.with(*doc, [&](Object o, const QObject&) {
      o.point(o.title);
      const auto icons = o.icons();
      REQUIRE(icons.size() == 1);
      auto over = icons[0]->parentItem();
      REQUIRE(over);
      auto line = o.line;
      line.setWidth(120.);
      const auto editor = Process::editText(
          *over, over->mapRectFromScene(line), name, [](const QString&) {});
      o.draw(1.);
      score::test::run_events_for(50);
      CHECK(o.icons().empty());
      QKeyEvent escape{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
      o.gv.scene()->sendEvent(editor, &escape);
      score::test::run_events_for(50);
      o.draw(1.);
      score::test::run_events_for(50);
      CHECK(o.icons().size() == 1);
    });
  });
}

TEST_CASE("The title opens, and the body does not", "[integration][gui][fullview]")
{
  const auto kind = kinds()[GENERATE(range(0, 7))];
  enum How
  {
    Title,
    Icon,
    Body
  };
  const auto how = GENERATE(Title, Icon, Body);
  INFO(kind.text);
  CAPTURE(int(how));
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    kind.with(*doc, [&](Object o, const QObject& opened) {
      const auto steps = doc->commandStack().size();
      REQUIRE(!shows(*doc, opened));
      const auto& selection = doc->context().selectionStack;
      score::SelectionDispatcher{doc->context().selectionStack}.select(
          score::test::base_interval(*doc));
      if(how == Icon)
      {
        o.point(o.title);
        const auto icons = o.icons();
        REQUIRE(icons.size() == 1);
        const auto at = icons[0]->sceneBoundingRect().center();
        // It stays while the mouse goes to it
        o.point(at);
        REQUIRE(o.icons().size() == 1);
        o.click(at);
        score::test::run_events_for(200);
      }
      else
        o.doubleClick(how == Title ? o.title : o.body);
      CHECK(shows(*doc, opened) == (how != Body));
      if(how != Body)
      {
        CHECK(doc->commandStack().size() == steps);
        // Its inspector is there at once: for a clip, the one of the clip
        const auto selected = selection.currentSelection();
        REQUIRE(selected.size() == 1);
        const QObject* shown = &opened;
        for(const QObject* o = &opened; o; o = o->parent())
          if(qobject_cast<const Clips::TrackClip*>(o)
             || qobject_cast<const Clips::LauncherClip*>(o))
            shown = o;
        CHECK(selected.at(0).data() == shown);
      }
      show(*doc);
    });
  });
}

TEST_CASE("A drag that begins on the icon does not open", "[integration][gui][fullview]")
{
  const auto kind = kinds()[GENERATE(range(0, 7))];
  INFO(kind.text);
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    kind.with(*doc, [&](Object o, const QObject& opened) {
      o.point(o.title);
      const auto icons = o.icons();
      REQUIRE(icons.size() == 1);
      const auto at = icons[0]->sceneBoundingRect().center();
      o.point(at);
      o.mouse(QEvent::MouseButtonPress, at);
      o.mouse(QEvent::MouseMove, o.body, true);
      o.mouse(QEvent::MouseButtonRelease, o.body);
      score::test::run_events_for(200);
      CHECK(!shows(*doc, opened));
      show(*doc);
    });
  });
}

namespace
{
struct HeardBlock
{
  int64_t frames{};
  float last{};
};

struct GridOutput final : Execution::ExecutionAction
{
  SCORE_CONCRETE("63c690fa-e29a-4389-b4b2-bd833f3f3410")
public:
  ossia::triple_buffer<HeardBlock> latest;
  int64_t frames{};

  void endTick(const ossia::audio_tick_state& t) override
  {
    if(t.frames && t.n_out > 0)
    {
      frames += int64_t(t.frames);
      latest.produce(HeardBlock{frames, t.outputs[0][t.frames - 1]});
    }
  }
};
}

TEST_CASE(
    "Dragging over a playing clip from the open icon and from the cell",
    "[integration][gui][fullview][launcher][iconmove]")
{
  using namespace score::test;
  using namespace Clips;
  constexpr int rate = 48000;
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const auto a = dir.filePath("a.wav"), b = dir.filePath("b.wav");
  write_ramp_wav(a, rate, 2 * rate);
  write_ramp_wav(b, rate, 3 * rate, -1);
  GridOutput output; // borrowed until the document closes
  REQUIRE(qEnvironmentVariable("SCORE_AUDIO_BACKEND", "dummy") == "dummy");
  run_in_gui_app([&](const score::GUIApplicationContext& app) {
    auto& audio = app.settings<Audio::Settings::Model>();
    audio.setRate(rate);
    audio.setBufferSize(512);
    audio.setDefaultOut(2);
    audio.changed();
    auto* doc = new_document(app);
    REQUIRE(doc);
    auto& ctx = doc->context();
    auto& root = base_interval(*doc);
    root.duration.setDefaultDuration(TimeVal::fromMsecs(30000.));
    CommandDispatcher<>{ctx.commandStack}.submit(new Scenario::Command::SetSceneSettings{
        root, 0., std::chrono::milliseconds{0}});
    auto& launcher = add<Launcher::Model>(*doc);
    auto& presenter = presenterOf(*doc);
    auto& gv = presenter.view().view();
    gv.setMinimumSize(500, 300);
    REQUIRE(showAndActivate(*gv.window()));
    presenter.setDisplayedProcess(&launcher);
    settle();
    CAPTURE(gv.devicePixelRatioF());
    QPointer<Launcher::View> grid;
    for(auto* item : gv.scene()->items())
      if(auto* v = dynamic_cast<Launcher::View*>(item);
         v && v->isVisible() && &v->launcher() == &launcher)
        grid = v;
    REQUIRE(grid);
    constexpr Launcher::CellIndex target{0, 0}, source{1, 0};
    const auto center = [&](Launcher::CellIndex i) {
      const auto pos = grid->mapToScene(grid->rect(i).center());
      REQUIRE(gv.viewport()->rect().contains(gv.mapFromScene(pos)));
      return pos;
    };
    const auto place = [&](Launcher::CellIndex i, const QString& file) {
      const auto drop = dragFiles(gv, center(i), {file});
      REQUIRE(drop.accepted);
      REQUIRE(drop.dropped);
      settle();
      REQUIRE(grid);
      auto* clip = grid->cells().at(i);
      REQUIRE(clip);
      auto p = clip->placement();
      p.settings.end = EndMode::Loop;
      p.launch.quantization = 0.;
      EditBuilder edit{ctx};
      edit.place(*clip, p);
      CommandDispatcher<>{ctx.commandStack}.submit(
          new Clips::Command::EditClips{edit.finish()});
      return clip->id();
    };
    const auto first = place(target, a);
    const auto mover = place(source, b);
    REQUIRE(first != mover);
    const QPointer<LauncherClip> moving{grid->cells().at(source)};
    REQUIRE(moving);
    REQUIRE(launcher.lanes().size() == 2);
    const auto lane = launcher.lanes()[0].id, other = launcher.lanes()[1].id;
    auto& stack = doc->commandStack();
    const int depth = stack.currentIndex();
    auto& plug = ctx.plugin<Execution::DocumentPlugin>();
    plug.registerAction(output);
    auto& exec = app.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    const Scenario::IntervalModel* started{};
    int starts = 0;
    QObject listener;
    QObject::connect(&exec, &Execution::ExecutionController::aboutToPlay, &listener,
                     [&](const Scenario::IntervalModel& itv, TimeVal) {
      started = &itv;
      ++starts;
    });
    const auto& engine = app.guiApplicationPlugin<Audio::ApplicationPlugin>().audio;
    REQUIRE(dynamic_cast<ossia::dummy_engine*>(engine.get()));
    REQUIRE(engine->effective_sample_rate == rate);
    REQUIRE(engine->effective_buffer_size == 512);
    REQUIRE(engine->effective_outputs == 2);
    REQUIRE_FALSE(plug.isPlaying());
    const auto launch = grid->rect(Launcher::Spot::LaunchClip, target).center();
    REQUIRE(grid->hit(launch).spot == Launcher::Spot::LaunchClip);
    // Starting transport can replace the GL viewport synchronously on press.
    // Deliver both halves to the current viewport, at the same screen point.
    {
      struct Click : QObject
      {
        QByteArray order;
        QPoint press, release;
        bool eventFilter(QObject*, QEvent* e) override
        {
          if(e->type() == QEvent::MouseButtonPress)
          {
            order += 'P';
            press = static_cast<QMouseEvent*>(e)->globalPosition().toPoint();
          }
          if(e->type() == QEvent::MouseButtonRelease)
          {
            order += 'R';
            release = static_cast<QMouseEvent*>(e)->globalPosition().toPoint();
          }
          return false;
        }
      } click;
      const QPointer<QWidget> before{gv.viewport()};
      REQUIRE(before);
      before->installEventFilter(&click);
      QObject::connect(before, &QObject::destroyed, &click, [&] { click.order += 'D'; });
      const auto scene = grid->mapToScene(launch);
      const auto at = gv.mapFromScene(scene);
      REQUIRE(before->rect().contains(at));
      const QPoint global = before->mapToGlobal(at);
      const Object sender{gv, scene, scene, {}};
      sender.mouse(QEvent::MouseButtonPress, gv.mapToScene(at));
      const QPointer<QWidget> after{gv.viewport()};
      const bool destroyed = before.isNull();
      const int startsDuringPress = starts;
      CAPTURE(destroyed, startsDuringPress);
      REQUIRE(after);
      REQUIRE(grid);
      REQUIRE(after->rect().contains(after->mapFromGlobal(global)));
      const auto pos = after->mapFromGlobal(global);
      REQUIRE(gv.mapFromScene(scene) == pos);
      REQUIRE(grid->hit(grid->mapFromScene(gv.mapToScene(pos))).spot
              == Launcher::Spot::LaunchClip);
      after->installEventFilter(&click);
      sender.mouse(QEvent::MouseButtonRelease, gv.mapToScene(pos));
      CAPTURE(click.order.toStdString());
      REQUIRE(click.order == (destroyed ? "PDR" : "PR"));
      REQUIRE(click.press == global);
      REQUIRE(click.release == global);
      QApplication::processEvents();
    }

    HeardBlock block;
    REQUIRE(wait_until([&] {
      return output.latest.consume(block) && block.last > 0.f;
    }, 3000));
    REQUIRE(block.frames < rate);
    const auto decoded = [&] {
      REQUIRE(ossia::safe_isfinite(block.last));
      REQUIRE(std::abs(block.last) <= 1.f);
      return qRound(block.last * 1e6);
    };
    const auto zero = block.frames - decoded();
    REQUIRE(zero >= 0);
    // Wait for a frame number, never for a favourable sample or GUI status.
    const auto hear = [&](int ms, bool moved) {
      const auto mark = zero + ms * (rate / 1000);
      CAPTURE(ms, moved, zero);
      REQUIRE(wait_until([&] {
        return output.latest.consume(block) && block.frames >= mark;
      }, 4000));
      CAPTURE(block.frames, block.last);
      REQUIRE(block.frames < mark + rate / 4);
      const auto elapsed = block.frames - zero - 1;
      // B takes A's second pass, not elapsed time since launch. Replay keeps
      // each sound's own origin even after the other sound has wrapped.
      const auto expected = moved ? -((elapsed - 2 * rate) % (3 * rate) + 1)
                                  : elapsed % (2 * rate) + 1;
      const int heard = decoded();
      CHECK(heard == expected);
      REQUIRE(plug.isPlaying());
      REQUIRE(starts == 1);
      REQUIRE(started == &root);
      REQUIRE(presenter.displayedProcess() == &launcher);
      REQUIRE(grid);
      REQUIRE(launcher.clips.size() == (moved ? 1 : 2));
      REQUIRE(moving);
      CHECK(grid->cells().at(moved ? target : source) == moving.data());
      const auto* playing = grid->cells().at(target);
      REQUIRE(playing);
      CHECK(playing->id() == (moved ? mover : first));
      CHECK(playing->lane() == lane);
      CHECK(launcher.status(lane).playing == playing->id());
      const auto* back = grid->cells().at(source);
      if(moved)
        CHECK_FALSE(back);
      else
      {
        REQUIRE(back);
        CHECK(back->id() == mover);
        CHECK(back->lane() == other);
      }
      CHECK_FALSE(launcher.status(other).playing);
      CHECK_FALSE(launcher.status(other).waiting);
      REQUIRE(stack.currentIndex() == depth + int(moved));
    };
    hear(500, false);
    const Object o{
        gv, grid->mapToScene(grid->nameRect(source).center()), center(source), {}};
    o.point(o.title);
    const auto icons = o.icons();
    REQUIRE(icons.size() == 1);
    REQUIRE(icons.front()->parentItem() == grid.data());
    const QPointer<score::QGraphicsPixmapButton> button{
        dynamic_cast<score::QGraphicsPixmapButton*>(icons.front())};
    REQUIRE(button);
    const auto icon = button->sceneBoundingRect().center();
    const auto drag = [&](QPointF from, QGraphicsItem* grabber, bool move) {
      const auto to = center(target);
      o.point(from);
      REQUIRE(grid);
      if(!move)
        REQUIRE(button);
      o.mouse(QEvent::MouseButtonPress, from);
      CHECK(gv.scene()->mouseGrabberItem() == grabber);
      o.mouse(QEvent::MouseMove, (from + to) / 2., true);
      o.mouse(QEvent::MouseMove, to, true);
      REQUIRE(grid);
      if(move)
        CHECK(grid->ghosts() == std::vector<Launcher::CellIndex>{target});
      CHECK(stack.currentIndex() == depth);
      o.mouse(QEvent::MouseButtonRelease, to);
      settle();
      REQUIRE(presenter.displayedProcess() == &launcher);
      REQUIRE(grid);
    };
    // The icon owns the press: releasing outside cancels opening. Only a
    // separate cell press is the start of an in-grid move.
    drag(icon, icons.front(), false);
    hear(2400, false);
    drag(o.body, grid.data(), true);
    hear(3700, true);
    hear(5300, true);
    auto* undo = app.actions.action<Actions::Undo>().action();
    REQUIRE(undo->isEnabled());
    undo->trigger();
    hear(6600, false);
    CHECK(stack.size() == depth + 1);
    auto* redo = app.actions.action<Actions::Redo>().action();
    REQUIRE(redo->isEnabled());
    redo->trigger();
    hear(7950, true);
    hear(8300, true);
    CHECK(stack.size() == depth + 1);
    exec.request_stop();
    REQUIRE(wait_until([&] { return !plug.isPlaying(); }, 2000));
    CHECK(stack.currentIndex() == depth + 1);
  });
}

TEST_CASE("What has no full view has no icon", "[integration][gui][fullview]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    // Value filter
    auto* proc = score::test::add_process(
        *doc, QStringLiteral("ae84e8b6-74ff-4259-aeeb-305d95cdfcab"), {});
    if(!proc)
      SKIP("not built");
    auto& pres = presenterOf(*doc);
    pres.setNodalMode(true);
    score::test::run_events_for(300);
    auto& gv = pres.view().view();
    int nodes = 0;
    for(auto* item : gv.scene()->items())
      if(auto n = dynamic_cast<Process::NodeItem*>(item); n && &n->model() == proc)
      {
        const auto at = n->mapToScene(n->nameRect().topLeft() + QPointF{5., 8.});
        const Object o{gv, at, at, {}};
        o.point(at);
        CHECK(o.icons().empty());
        o.doubleClick(at);
        CHECK(!shows(*doc, *proc));
        nodes++;
        break;
      }
    CHECK(nodes == 1);
  });
}

TEST_CASE("A long name gives its place to the icon", "[integration][gui][fullview]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& track = add<Clips::Track::Model>(*doc);
    auto& clip = clipIn(*doc, track, 500, 1200);
    auto& tiny = clipIn(*doc, track, 4000, 300);
    clip.metadata().setName(long_name);
    tiny.metadata().setName(long_name);
    Layer l{*doc, track, 900., 100.};
    auto& view = static_cast<Clips::Track::View&>(*l.view);
    const auto r = view.rect(clip), s = view.rect(tiny);
    const Object o{l.gv, {r.x() + 40., r.y() + 7.}, r.center(), r};
    o.point(o.title);
    REQUIRE(o.icons().size() == 1);
    CHECK(o.icons()[0]->sceneBoundingRect().right() <= r.right());
    CHECK(o.icons()[0]->sceneBoundingRect().left() >= r.x() + 40.);

    // Without room there is none, and it still opens
    const QPointF at{s.center().x(), s.y() + 7.};
    o.point(at);
    CHECK(o.icons().empty());
    o.doubleClick(at);
    CHECK(shows(*doc, tiny.content()));
    show(*doc);
  });
}
