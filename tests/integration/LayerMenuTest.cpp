// The first right-click on a layer opens its menu, whichever layer had the focus.

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/ProcessList.hpp>

#include <Curve/CurveModel.hpp>
#include <Curve/CurvePresenter.hpp>
#include <Curve/Segment/CurveSegmentData.hpp>
#include <Curve/Segment/CurveSegmentView.hpp>
#include <Curve/Segment/Power/PowerSegment.hpp>

#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/FullView/FullViewIntervalPresenter.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/IntervalPresenter.hpp>
#include <Scenario/Document/Interval/IntervalView.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessFocusManager.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/document/DocumentInterface.hpp>
#include <score/selection/SelectionStack.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QContextMenuEvent>
#include <QGraphicsScene>
#include <QGraphicsSceneContextMenuEvent>
#include <QGraphicsView>
#include <QMenu>
#include <QMouseEvent>
#include <QTimer>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <score_test/Platform.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

#include <catch2/catch_test_macros.hpp>

#include <functional>
#include <vector>

namespace
{
struct TestedProcess
{
  const char* uuid;
  //! An action that only the menu of its layer has, if one is always there
  const char* action;
  bool layerInNode;
};
constexpr TestedProcess processes[]{
    {"de035912-5b03-49a8-bc4d-b2cba68e21d9", "Add a Comment Block", true}, // Scenario
    {"d2a67bd8-5d3f-404e-b6e9-e350cf2a833f", "Lock between points", true},  // Automation
    {"12a5d9b8-823e-4303-99f8-34db37c448b4", "Lock between points", true},  // Mapping
    {"c189e507-3afa-4a53-9369-e38860e6bb2d", "Rescale midi", true},         // Piano roll
    {"49047204-5c1e-4b54-9f43-2b583f664b2e", "Random steps", true}, // Pattern sequencer
    {"c953fa55-65f0-4b93-8bfc-54780250d2b8", "Randomize", false},     // Step sequencer
    {"6c1f2a0e-93f4-4d0b-8a57-51f0c7de8e2b", nullptr, true},          // Messages
    {"9d3e5b1c-7a42-4c0f-8e6b-2f1a6c94d7e5", nullptr, true},          // Effect sequencer
    {"7a2b4c36-5a0e-4a8b-9f3e-3a1d9f0c6b55", nullptr, true},          // Note rack
    {"6b1f0f3a-6a0b-4b0e-9d53-3e1b7f0a4c58", nullptr, true},          // Clip launcher
    {"2c0f8d7e-6d0b-4a3c-9a49-1b5c3e6f70d2", nullptr, true},          // Clip track
};

void settle()
{
  for(int i = 0; i < 5; i++)
  {
    QApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  }
}

const Scenario::LayerData*
layerOf(const Scenario::FullViewIntervalPresenter& itv, const Process::ProcessModel& p)
{
  for(const auto& slot : itv.getSlots())
    if(auto layers = slot.getLayerSlot())
      for(const auto& layer : layers->layers)
        if(&layer.model() == &p)
          return &layer;
  return nullptr;
}

QStringList actionsOf(const QMenu& menu)
{
  QStringList res;
  for(const auto* action : menu.actions())
    res.push_back(action->text());
  return res;
}

//! The actions of each menu that a right-click opens, closed as soon as it is there.
std::vector<QStringList> menusOf(
    QGraphicsView& view, QPoint pos, const std::function<void(QMenu&)>& use = {})
{
  std::vector<QStringList> menus;
  QTimer closer;
  QObject::connect(&closer, &QTimer::timeout, &view, [&] {
    if(auto menu = qobject_cast<QMenu*>(QApplication::activePopupWidget()))
    {
      menus.push_back(actionsOf(*menu));
      if(use)
        use(*menu);
      menu->close();
    }
  });
  closer.start(1);

  auto& target = *view.viewport();
  const auto global = target.mapToGlobal(pos);
  QMouseEvent press{QEvent::MouseButtonPress, QPointF(pos),    QPointF(global),
                    Qt::RightButton,          Qt::RightButton, Qt::NoModifier};
  QApplication::sendEvent(&target, &press);
  QContextMenuEvent menu{QContextMenuEvent::Mouse, pos, global};
  QApplication::sendEvent(&target, &menu);
  QMouseEvent release{QEvent::MouseButtonRelease, QPointF(pos), QPointF(global),
                      Qt::RightButton,            Qt::NoButton, Qt::NoModifier};
  QApplication::sendEvent(&target, &release);
  settle();
  return menus;
}

//! For each process that this build has, once it is in the first interval of a score.
template <typename F>
void withEach(const score::GUIApplicationContext& ctx, bool nodal, F f)
{
  for(const auto& tested : processes)
  {
    const auto key = UuidKey<Process::ProcessModel>::fromString(QString{tested.uuid});
    if(!ctx.interfaces<Process::ProcessFactoryList>().get(key))
      continue;
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto pres
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(pres);
    pres->setNodalMode(nodal);

    auto& base
        = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc).baseInterval();
    Scenario::Command::Macro m{
        new Scenario::Command::DropProcessInIntervalMacro, doc->context()};
    auto process = m.createProcess(base, key, {}, {});
    m.commit();
    REQUIRE(process);
    settle();
    INFO(process->prettyShortName().toStdString());
    f(*doc, *pres, *process, tested);
  }
}

void checkMenu(const std::vector<QStringList>& menus, const TestedProcess& tested)
{
  REQUIRE(menus.size() == 1);
  INFO(menus[0].join(", ").toStdString());
  if(tested.action)
    CHECK(menus[0].contains(QString{tested.action}));
}

QPoint shown(QGraphicsView& gv, const QGraphicsItem& layer)
{
  const auto at
      = layer.mapToScene(QPointF{20., layer.boundingRect().height() - 5.});
  gv.centerOn(at);
  settle();
  const auto pos = gv.mapFromScene(at);
  REQUIRE(gv.viewport()->rect().contains(pos));
  return pos;
}
}

TEST_CASE(
    "The first right-click on a layer opens its menu", "[integration][scenario][menus][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    if(!score::test::popups_open_on_synthesized_input())
      SKIP("this platform opens no popup for synthesized input");
    int tried = 0;
    withEach(ctx, false, [&](score::Document& doc, auto& pres, auto& process, auto& tested) {
      // Shown as a node only
      if(process.flags() & Process::ProcessFlags::TimeIndependent)
        return;
      auto itv = dynamic_cast<Scenario::FullViewIntervalPresenter*>(
          pres.displayedIntervalPresenter());
      REQUIRE(itv);
      auto layer = layerOf(*itv, process);
      REQUIRE(layer);
      REQUIRE(layer->mainView());
      auto& gv = pres.view().view();
      const auto pos = shown(gv, *layer->mainView());

      auto focus = Process::ProcessFocusManager::get(doc.context());
      REQUIRE(focus);
      focus->focusNothing();
      REQUIRE(!layer->mainPresenter()->focused());
      checkMenu(menusOf(gv, pos), tested);
      CHECK(layer->mainPresenter()->focused());
      checkMenu(menusOf(gv, pos), tested);
      tried++;
    });
    CHECK(tried >= 1);
  });
}

TEST_CASE(
    "A right-click on a layer in a node opens one menu", "[integration][scenario][menus][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    if(!score::test::popups_open_on_synthesized_input())
      SKIP("this platform opens no popup for synthesized input");
    int tried = 0;
    withEach(ctx, true, [&](score::Document&, auto& pres, auto& process, auto& tested) {
      bool found = false;
      auto& gv = pres.view().view();
      for(auto item : gv.scene()->items())
      {
        auto layer = dynamic_cast<Process::LayerView*>(item);
        if(!layer)
          continue;
        auto node = dynamic_cast<Process::NodeItem*>(layer->parentItem());
        if(!node || &node->model() != &process)
          continue;
        const auto pos = shown(gv, *layer);
        checkMenu(menusOf(gv, pos), tested);
        checkMenu(menusOf(gv, pos), tested);
        tried++;
        found = true;
        break;
      }
      CHECK(found == tested.layerInNode);
    });
    CHECK(tried >= 1);
  });
}

TEST_CASE(
    "The menu of a layer does not act on the selection of another one",
    "[integration][scenario][menus][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    if(!score::test::popups_open_on_synthesized_input())
      SKIP("this platform opens no popup for synthesized input");
    auto& scenarioProcess = processes[0];
    withEach(ctx, false, [&](score::Document& doc, auto& pres, auto& process, auto& tested) {
      if(&tested != &scenarioProcess)
        return;
      auto& other = score::test::base_scenario(doc);
      REQUIRE(&other != &process);
      auto itv = dynamic_cast<Scenario::FullViewIntervalPresenter*>(
          pres.displayedIntervalPresenter());
      REQUIRE(itv);
      auto from = layerOf(*itv, other);
      auto to = layerOf(*itv, process);
      REQUIRE(from);
      REQUIRE(to);
      auto& stack = doc.context().selectionStack;
      auto focus = Process::ProcessFocusManager::get(doc.context());
      REQUIRE(focus);
      auto& gv = pres.view().view();
      const auto pos = shown(gv, *to->mainView());

      focus->focus(from->mainPresenter());
      settle();
      stack.pushNewSelection({&other.startEvent()});
      checkMenu(menusOf(gv, pos), tested);
      CHECK(to->mainPresenter()->focused());
      CHECK(stack.currentSelection().empty());

      // What the layer shows stays selected
      focus->focus(from->mainPresenter());
      settle();
      auto& own = safe_cast<Scenario::ProcessModel&>(process).startEvent();
      stack.pushNewSelection({&own});
      checkMenu(menusOf(gv, pos), tested);
      CHECK(stack.currentSelection() == Selection{&own});
    });
  });
}

TEST_CASE(
    "The menu of a curve acts on the segment under the mouse",
    "[integration][curve][menus][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    if(!score::test::popups_open_on_synthesized_input())
      SKIP("this platform opens no popup for synthesized input");
    int tried = 0;
    withEach(ctx, false, [&](score::Document& doc, auto& pres, auto& process, auto& tested) {
      if(QString{tested.action} != "Lock between points" || tried)
        return;
      auto itv = dynamic_cast<Scenario::FullViewIntervalPresenter*>(
          pres.displayedIntervalPresenter());
      REQUIRE(itv);
      auto layer = layerOf(*itv, process);
      REQUIRE(layer);
      auto curve = layer->mainPresenter()->template findChild<Curve::Presenter*>();
      REQUIRE(curve);
      auto& model = const_cast<Curve::Model&>(curve->model());
      const auto power = Metadata<ConcreteKey_k, Curve::PowerSegment>::get();
      const auto linear = QVariant::fromValue(Curve::PowerSegmentData{});
      const Id<Curve::SegmentModel> s1{1}, s2{2}, s3{3};
      model.fromCurveData(
          {{s1, {0., .5}, {.1, .5}, {}, s2, power, linear},
           {s2, {.1, .5}, {.2, .5}, s1, s3, power, linear},
           {s3, {.2, .5}, {1., .5}, s2, {}, power, linear}});
      settle();

      auto& gv = pres.view().view();
      const auto on = [&](const Id<Curve::SegmentModel>& id) {
        const auto& view = curve->segments().at(id);
        const auto rect = view.boundingRect();
        const auto at = view.mapToScene(QPointF{rect.width() / 2., rect.height() / 2.});
        gv.centerOn(at);
        settle();
        return gv.mapFromScene(at);
      };
      const auto selected = [&](const Id<Curve::SegmentModel>& id) {
        return model.segments().at(id).selection.get();
      };
      // The segments are made again with their new type: selected while the menu is open
      std::vector<Id<Curve::SegmentModel>> acted;
      const auto choose = [&](const QString& type) {
        return [&, type](QMenu& menu) {
          acted.clear();
          for(const auto& id : {s1, s2, s3})
            if(selected(id))
              acted.push_back(id);
          for(auto* sub : menu.findChildren<QMenu*>())
            for(auto* action : sub->actions())
              if(action->text() == type)
                return action->trigger();
          FAIL_CHECK("no type " << type.toStdString());
        };
      };
      const auto typeOf = [&](const Id<Curve::SegmentModel>& id) {
        return model.segments().at(id).concreteKey();
      };
      const auto& stack = doc.commandStack();
      auto& selection = doc.context().selectionStack;
      auto focus = Process::ProcessFocusManager::get(doc.context());
      REQUIRE(focus);
      focus->focusNothing();
      selection.deselect();

      const auto before = stack.currentIndex();
      menusOf(gv, on(s2), choose("Linear"));
      CHECK(acted == std::vector{s2});
      CHECK(stack.currentIndex() == before + 1);
      const auto linearType = typeOf(s2);
      CHECK(linearType != power);
      CHECK(typeOf(s1) == power);
      CHECK(typeOf(s3) == power);

      // The type it has already
      menusOf(gv, on(s2), choose("Linear"));
      CHECK(stack.currentIndex() == before + 1);

      // One of several selected: all of them
      selection.pushNewSelection(
          {&model.segments().at(s1), &model.segments().at(s2)});
      menusOf(gv, on(s1), choose("Linear"));
      CHECK(acted == std::vector{s1, s2});
      CHECK(typeOf(s1) == linearType);
      CHECK(typeOf(s3) == power);

      // Another one than those selected
      menusOf(gv, on(s3), choose("Linear"));
      CHECK(acted == std::vector{s3});
      CHECK(typeOf(s3) == linearType);
      tried++;
    });
    CHECK(tried == 1);
  });
}

TEST_CASE("Playing from a box of a scenario and from the rulers", "[integration][scenario][menus][play][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    if(!score::test::popups_open_on_synthesized_input())
      SKIP("this platform opens no popup for synthesized input");
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = score::test::base_interval(*doc);
    auto& scenar = score::test::base_scenario(*doc);
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    auto& box = m.createBox(
        scenar, TimeVal::fromMsecs(4000), TimeVal::fromMsecs(14000), 0.3);
    m.commit();
    auto pres
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(pres);
    settle();

    auto& exec
        = ctx.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>().execution();
    QObject::disconnect(&exec, nullptr, nullptr, nullptr);
    std::vector<std::pair<const Scenario::IntervalModel*, TimeVal>> played;
    QObject::connect(
        &exec, &Scenario::ScenarioExecution::playIntervalAtDate, &root,
        [&](Scenario::IntervalModel* itv, const TimeVal& t) { played.emplace_back(itv, t); });
    const auto choose = [](const QString& text) {
      return [text](QMenu& menu) {
        for(auto action : menu.actions())
          if(action->text() == text)
            action->trigger();
      };
    };
    const QString here = "Play from here", score = "Play the score from here";
    const auto check = [&](const Scenario::IntervalModel& itv, double ms) {
      REQUIRE(played.size() == 1);
      CHECK(played[0].first == &itv);
      CHECK(std::abs(played[0].second.msec() - ms) < 200.);
      played.clear();
    };
    auto& gv = pres->view().view();
    const auto at = [&](const Scenario::IntervalModel& itv, double ms, double y) {
      for(auto item : gv.scene()->items())
        if(auto view = dynamic_cast<Scenario::IntervalView*>(item);
           view && &view->presenter().model() == &itv)
          return gv.mapFromScene(view->mapToScene(
              {TimeVal::fromMsecs(ms).toPixels(view->presenter().zoomRatio()), y}));
      FAIL("no view");
      std::abort();
    };

    // On the box
    const auto onBox = at(box, 3000., 1.);
    auto menus = menusOf(gv, onBox, choose(here));
    REQUIRE(menus.size() == 1);
    CHECK(menus[0].count(here) == 1);
    CHECK(menus[0].count(score) == 1);
    check(box, 3000.);
    menusOf(gv, onBox, choose(score));
    check(root, 7000.);

    // Beside it: the score is all there is
    menus = menusOf(gv, onBox - QPoint{0, 25}, choose(here));
    REQUIRE(menus.size() == 1);
    CHECK(!menus[0].contains(score));
    check(root, 7000.);

    // The bar of the signatures, then the ruler
    auto& ruler = pres->view().rulerView();
    const auto bars = [&] {
      menusOf(gv, at(pres->displayedInterval(), 2000., -15.), choose(here));
    };
    bars();
    check(root, 2000.);
    // The ruler of the test window is too low for the mouse
    const auto times = [&](const QString& what) {
      QStringList texts;
      auto& times = pres->view().timeRuler();
      QGraphicsSceneContextMenuEvent ev{QEvent::GraphicsSceneContextMenu};
      ev.setScenePos({double(at(pres->displayedInterval(), 2000., 0.).x()), -40.});
      ruler.scene()->sendEvent(&times, &ev);
      if(auto menu = ruler.findChild<QMenu*>("TimeRulerMenu"))
      {
        texts = actionsOf(*menu);
        choose(what)(*menu);
        delete menu;
      }
      settle();
      return texts;
    };
    CHECK(times(here) == QStringList{here});
    check(root, 2000.);

    pres->setDisplayedInterval(&box);
    settle();
    bars();
    check(box, 2000.);
    CHECK(times(here) == QStringList{here, score});
    check(box, 2000.);
    times(score);
    check(root, 6000.);
  });
}
