// The first right-click on a layer opens its menu, whichever layer had the focus.

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/FullView/FullViewIntervalPresenter.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessFocusManager.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/document/DocumentInterface.hpp>
#include <score/selection/SelectionStack.hpp>

#include <core/document/Document.hpp>

#include <QApplication>
#include <QContextMenuEvent>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QMenu>
#include <QMouseEvent>
#include <QTimer>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <score_test/Platform.hpp>
#include <score_test/Process.hpp>

#include <catch2/catch_test_macros.hpp>

#include <functional>
#include <vector>

namespace
{
struct TestedProcess
{
  const char* uuid;
  //! An action that only the menu of its layer has
  const char* action;
  bool layerInNode;
};
constexpr TestedProcess processes[]{
    {"de035912-5b03-49a8-bc4d-b2cba68e21d9", "Add a Comment Block", true}, // Scenario
    {"d2a67bd8-5d3f-404e-b6e9-e350cf2a833f", "Lock between points", true},  // Automation
    {"12a5d9b8-823e-4303-99f8-34db37c448b4", "Lock between points", true},  // Mapping
    {"c189e507-3afa-4a53-9369-e38860e6bb2d", "Rescale midi", true},         // Piano roll
    {"49047204-5c1e-4b54-9f43-2b583f664b2e", "Randomize lane", true}, // Pattern sequencer
    {"c953fa55-65f0-4b93-8bfc-54780250d2b8", "Randomize", false},     // Step sequencer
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
