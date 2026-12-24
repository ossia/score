// An interval's nodal slot goes with its last node, and only then, whatever
// the slot's own list of processes says.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Project.hpp>

#include <Scenario/Application/Menus/ScenarioCopy.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/InsertContentInInterval.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval_State_Event_TimeSync.hpp>
#include <Scenario/Commands/Scenario/Deletions/ClearInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/IntervalPresenter.hpp>
#include <Scenario/Document/Interval/IntervalView.hpp>
#include <Scenario/Document/Interval/LayerData.hpp>
#include <Scenario/Document/Interval/SlotPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/document/DocumentInterface.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QGraphicsScene>
#include <QThread>

#include <algorithm>
#include <optional>

#include <catch2/catch_test_macros.hpp>

namespace
{
const QString lfo_uuid = QStringLiteral("0b1b1816-c33e-4796-a16d-5aab27fe600f");

int nodalSlot(const Scenario::IntervalModel& itv)
{
  const auto& sv = itv.smallView();
  for(int i = 0; i < int(sv.size()); i++)
    if(sv[i].nodal)
      return i;
  return -1;
}

bool hasFullNodalSlot(const Scenario::IntervalModel& itv)
{
  for(const auto& slt : itv.fullView())
    if(slt.nodal)
      return true;
  return false;
}

void remove(score::Document& doc, Scenario::IntervalModel& itv, Process::ProcessModel& p)
{
  CommandDispatcher<>{doc.context().commandStack}.submit(
      new Scenario::Command::RemoveProcessFromInterval{itv, p.id()});
}
}

TEST_CASE(
    "removing the last node removes the interval's nodal slot",
    "[integration][scenario][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& itv = score::test::base_interval(*doc);
    auto* lfo = score::test::add_process(*doc, lfo_uuid, {});
    if(!lfo)
      SKIP("LFO not built");
    const int slot = nodalSlot(itv);
    REQUIRE(slot >= 0);

    // A list that names a process the interval no longer has.
    auto sv = itv.smallView();
    sv[slot].processes.push_back(Id<Process::ProcessModel>{12345});
    itv.replaceSmallView(sv);

    remove(*doc, itv, *lfo);
    CHECK(nodalSlot(itv) == -1);
    CHECK_FALSE(hasFullNodalSlot(itv));

    doc->commandStack().undo();
    CHECK(nodalSlot(itv) >= 0);
  });
}

TEST_CASE(
    "removing a node keeps the nodal slot while others remain",
    "[integration][scenario][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& itv = score::test::base_interval(*doc);
    auto* a = score::test::add_process(*doc, lfo_uuid, {});
    if(!a)
      SKIP("LFO not built");
    auto* b = score::test::add_process(*doc, lfo_uuid, {});
    REQUIRE(b);
    const int slot = nodalSlot(itv);
    REQUIRE(slot >= 0);

    // What undoing a paste does: the slots of before the paste come back first,
    // without the pasted node, which is removed after.
    auto sv = itv.smallView();
    std::erase(sv[slot].processes, b->id());
    itv.replaceSmallView(sv);

    remove(*doc, itv, *b);
    CHECK(nodalSlot(itv) >= 0);
    CHECK(hasFullNodalSlot(itv));

    remove(*doc, itv, *a);
    CHECK(nodalSlot(itv) == -1);
    CHECK_FALSE(hasFullNodalSlot(itv));
  });
}

TEST_CASE(
    "undoing a removal gives the slots and the canvas back as they were",
    "[integration][scenario][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& itv = score::test::base_interval(*doc);
    auto* a = score::test::add_process(*doc, lfo_uuid, {});
    if(!a)
      SKIP("LFO not built");
    auto* b = score::test::add_process(*doc, lfo_uuid, {});
    REQUIRE(b);

    // The slot of the scenario first, the one of the nodes last.
    const auto slots = itv.fullView();
    REQUIRE(slots.size() == 2);
    REQUIRE(slots[1].nodal);
    Process::ProcessModel* scenario{};
    for(auto& p : itv.processes)
      if(p.id() == slots[0].process)
        scenario = &p;
    REQUIRE(scenario);
    // Their undo makes them anew.
    const auto aId = a->id(), bId = b->id(), scenarioId = scenario->id();

    itv.setNodalCenter({123., 456.});
    itv.setNodalScale(0.5);

    // They are run in the order they have in the interval.
    auto* c = score::test::add_process(*doc, lfo_uuid, {});
    REQUIRE(c);
    const auto order = [&] {
      std::vector<Id<Process::ProcessModel>> ids;
      for(auto& p : itv.processes)
        ids.push_back(p.id());
      return ids;
    };
    const auto before = order();
    REQUIRE(before.size() == 4);
    for(const auto& id : before)
    {
      remove(*doc, itv, itv.processes.at(id));
      doc->commandStack().undo();
      CHECK(order() == before);
    }
    {
      // Several at once, in another order than theirs.
      MacroCommandDispatcher<Scenario::Command::RemoveMultipleProcessesFromInterval> m{
          doc->context().commandStack};
      for(int i : {2, 0, 3, 1})
        m.submit(new Scenario::Command::RemoveProcessFromInterval{itv, before[i]});
      m.commit();
    }
    doc->commandStack().undo();
    CHECK(order() == before);
    doc->commandStack().undo();
    REQUIRE(order().size() == 3);

    remove(*doc, itv, itv.processes.at(scenarioId));
    CHECK(itv.fullView() != slots);
    doc->commandStack().undo();
    CHECK(itv.fullView() == slots);

    // All the nodes: their canvas goes too.
    remove(*doc, itv, itv.processes.at(aId));
    remove(*doc, itv, itv.processes.at(bId));
    doc->commandStack().undo();
    doc->commandStack().undo();
    QApplication::processEvents();
    CHECK(itv.fullView() == slots);
    CHECK(itv.nodalCenter() == QPointF(123., 456.));
    CHECK(itv.nodalScale() == 0.5);

    // The same in one command, whose undo adds them all back at once.
    {
      MacroCommandDispatcher<Scenario::Command::RemoveMultipleProcessesFromInterval> m{
          doc->context().commandStack};
      std::vector<Id<Process::ProcessModel>> ids;
      for(auto& p : itv.processes)
        ids.push_back(p.id());
      for(auto& id : ids)
        m.submit(new Scenario::Command::RemoveProcessFromInterval{itv, id});
      m.commit();
    }
    REQUIRE(itv.processes.empty());
    doc->commandStack().undo();
    for(int i = 0; i < 20; i++)
    {
      QApplication::processEvents();
      QThread::msleep(5);
    }
    CHECK(itv.fullView() == slots);
    CHECK(itv.nodalScale() == 0.5);

    // One of them: the canvas stays where it was moved in the meantime.
    for(auto& p : itv.processes)
      if(p.flags() & Process::ProcessFlags::TimeIndependent)
      {
        remove(*doc, itv, p);
        break;
      }
    itv.setNodalCenter({7., 8.});
    doc->commandStack().undo();
    CHECK(itv.nodalCenter() == QPointF(7., 8.));
  });
}

TEST_CASE(
    "undoing removals puts back the slots that went and leaves the others alone",
    "[integration][scenario][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& stack = doc->commandStack();
    auto& itv = score::test::base_interval(*doc);
    const auto scenario_uuid = QStringLiteral("de035912-5b03-49a8-bc4d-b2cba68e21d9");
    REQUIRE(itv.processes.size() == 1);
    const auto firstId = itv.processes.begin()->id();
    const auto add = [&](const QString& uuid) {
      auto* p = score::test::add_process(*doc, uuid, {});
      return p ? std::optional{p->id()} : std::nullopt;
    };

    // The slot of the nodes in the middle.
    const auto a = add(scenario_uuid);
    const auto n1 = add(lfo_uuid);
    if(!n1)
      SKIP("LFO not built");
    const auto n2 = add(lfo_uuid);
    const auto b = add(scenario_uuid);
    const auto c = add(scenario_uuid);
    REQUIRE(a);
    REQUIRE(n2);
    REQUIRE(b);
    REQUIRE(c);
    REQUIRE(itv.fullView().size() == 5);
    REQUIRE(itv.fullView()[2].nodal);

    using Scenario::Slot;
    for(int i = 0; i < 5; i++)
      itv.setSlotHeight({i, Slot::FullView}, 120. + 10. * i);
    // Two slots of several layers, whose front one is not the first.
    itv.addSlot(Slot{{*a, *b, *c}, *b, 170.});
    itv.addSlot(Slot{{*c, firstId}, firstId, 90.});

    // A box to show instead of the interval.
    auto* scenario
        = qobject_cast<Scenario::ProcessModel*>(&itv.processes.at(firstId));
    REQUIRE(scenario);
    auto* create = new Scenario::Command::CreateInterval_State_Event_TimeSync{
        *scenario, scenario->startEvent().states().front(), TimeVal::fromMsecs(2000), 0.5,
        false};
    CommandDispatcher<>{doc->context().commandStack}.submit(create);
    const auto boxId = create->createdInterval();
    auto* presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter);

    struct State
    {
      Scenario::FullRack full;
      std::vector<double> heights;
      Scenario::Rack small;
      bool smallVisible{};
      bool operator==(const State&) const = default;
    };
    const auto state = [&] {
      State s{itv.fullView(), {}, itv.smallView(), itv.smallViewVisible()};
      for(int i = 0; i < std::ssize(s.full); i++)
        s.heights.push_back(itv.getSlotHeight({i, Slot::FullView}));
      return s;
    };

    // All the slots of the full view made again, instead of those that changed.
    int rebuilt = 0;
    QObject::connect(
        &itv, &Scenario::IntervalModel::rackChanged, &itv, [&](Slot::RackView v) {
      rebuilt += v == Slot::FullView;
    });

    const auto check = [&](const std::vector<Id<Process::ProcessModel>>& ids) {
      const auto before = state();
      {
        MacroCommandDispatcher<Scenario::Command::RemoveMultipleProcessesFromInterval> m{
            doc->context().commandStack};
        for(const auto& id : ids)
          m.submit(new Scenario::Command::RemoveProcessFromInterval{itv, id});
        m.commit();
      }
      const auto after = state();
      CHECK_FALSE(after == before);
      rebuilt = 0;
      for(int i = 0; i < 3; i++)
      {
        stack.undo();
        QApplication::processEvents();
        CHECK(state() == before);
        stack.redo();
        QApplication::processEvents();
        CHECK(state() == after);
      }
      stack.undo();
      QApplication::processEvents();
      CHECK(state() == before);
      CHECK(rebuilt == 0);
    };

    for(const bool smallVisible : {true, false})
    {
      itv.setSmallViewVisible(smallVisible);
      for(const bool elsewhere : {false, true})
      {
        CAPTURE(smallVisible, elsewhere);
        auto* shown = &itv;
        if(elsewhere)
          shown = &static_cast<Scenario::ProcessModel&>(itv.processes.at(firstId))
                       .intervals.at(boxId);
        presenter->setDisplayedInterval(shown);
        QApplication::processEvents();
        REQUIRE(&presenter->displayedInterval() == shown);

        check({*a});
        check({*n1});
        check({*c});
        check({*n1, *n2});
        check({*c, *a});
        check({*b, *n2, *a, *n1});
        check({*n2, *c, *n1, *b, *a});
        if(!elsewhere)
          check({firstId, *n2, *c, *n1, *b, *a});

        // Back to the full view of the interval, made from what is there now.
        presenter->setDisplayedInterval(&itv);
        QApplication::processEvents();
      }
    }
  });
}

TEST_CASE(
    "undoing a paste, a move and a clear gives the slots back and leaves the others alone",
    "[integration][scenario][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& stack = doc->commandStack();
    auto& itv = score::test::base_interval(*doc);
    REQUIRE(itv.processes.size() == 1);
    const auto firstId = itv.processes.begin()->id();
    const auto add = [&](const QString& uuid) {
      auto* p = score::test::add_process(*doc, uuid, {});
      return p ? std::optional{p->id()} : std::nullopt;
    };

    // The slot of the nodes in the middle.
    const auto scenario_uuid = QStringLiteral("de035912-5b03-49a8-bc4d-b2cba68e21d9");
    const auto a = add(scenario_uuid);
    const auto n = add(lfo_uuid);
    if(!n)
      SKIP("LFO not built");
    const auto b = add(scenario_uuid);
    REQUIRE(a);
    REQUIRE(b);
    REQUIRE(itv.fullView().size() == 4);
    REQUIRE(itv.fullView()[2].nodal);
    using Scenario::Slot;
    itv.addSlot(Slot{{*a, *b}, *b, 170.});

    for(int i = 0; i < 4; i++)
      itv.setSlotHeight({i, Slot::FullView}, 130. + 20. * i);

    // Another interval to move processes to.
    auto* scenario
        = qobject_cast<Scenario::ProcessModel*>(&itv.processes.at(firstId));
    REQUIRE(scenario);
    auto* create = new Scenario::Command::CreateInterval_State_Event_TimeSync{
        *scenario, scenario->startEvent().states().front(), TimeVal::fromMsecs(2000), 0.5,
        false};
    CommandDispatcher<>{doc->context().commandStack}.submit(create);
    const auto boxId = create->createdInterval();
    const auto box = [&]() -> Scenario::IntervalModel& {
      return static_cast<Scenario::ProcessModel&>(itv.processes.at(firstId))
          .intervals.at(boxId);
    };

    struct State
    {
      Scenario::FullRack full;
      Scenario::Rack small;
      bool smallVisible{};
      std::vector<Id<Process::ProcessModel>> processes;
      std::vector<double> heights;
      bool operator==(const State&) const = default;
    };
    const auto state = [](const Scenario::IntervalModel& i) {
      State s{i.fullView(), i.smallView(), i.smallViewVisible(), {}, {}};
      for(auto& p : i.processes)
        s.processes.push_back(p.id());
      for(int k = 0; k < std::ssize(i.fullView()); k++)
        s.heights.push_back(i.getSlotHeight({k, Slot::FullView}));
      return s;
    };

    // All the slots of the full view made again, instead of those that changed.
    int rebuilt = 0;
    QObject::connect(
        &itv, &Scenario::IntervalModel::rackChanged, &itv, [&](Slot::RackView v) {
      rebuilt += v == Slot::FullView;
    });

    const auto check = [&](const char* what, auto run) {
      CAPTURE(what);
      const auto before = state(itv), boxBefore = state(box());
      run();
      const auto after = state(itv);
      CHECK_FALSE(after == before);
      rebuilt = 0;
      for(int i = 0; i < 2; i++)
      {
        CAPTURE(i);
        stack.undo();
        QApplication::processEvents();
        const auto back = state(itv);
        CHECK(back.full == before.full);
        CHECK(back.small == before.small);
        CHECK(back.smallVisible == before.smallVisible);
        CHECK(back.processes == before.processes);
        CHECK(back.heights == before.heights);
        const auto boxBack = state(box());
        CHECK(boxBack.full == boxBefore.full);
        CHECK(boxBack.small == boxBefore.small);
        CHECK(boxBack.smallVisible == boxBefore.smallVisible);
        CHECK(boxBack.processes == boxBefore.processes);
        CHECK(rebuilt == 0);
        stack.redo();
        QApplication::processEvents();
        CHECK(state(itv) == after);
      }
      stack.undo();
      QApplication::processEvents();
    };

    for(const bool smallVisible : {true, false})
    {
      itv.setSmallViewVisible(smallVisible);
      CAPTURE(smallVisible);
      if(!smallVisible)
      {
        // Slots in another order than the processes
        auto rack = itv.fullView();
        std::swap(rack[0], rack[3]);
        std::swap(rack[1], rack[2]);
        itv.replaceFullView(rack);
        REQUIRE(itv.fullView() == rack);
      }

      for(const auto& id : {*a, *n})
      {
        auto& sctx = doc->context();
        sctx.selectionStack.pushNewSelection(Selection{&itv.processes.at(id)});
        JSONReader r;
        REQUIRE(Scenario::copySelectedProcesses(r, sctx));
        auto json = readJson(r.toByteArray());
        check(id == *n ? "paste a node" : "paste a process", [&] {
          CommandDispatcher<>{sctx.commandStack}.submit(
              new Scenario::Command::PasteProcessesInInterval{
                  json, itv, ExpandMode::GrowShrink, QPointF{}});
        });
      }
      for(const auto& id : {*a, *b, *n})
        check(id == *a ? "move a" : id == *b ? "move b" : "move the node", [&] {
          Scenario::Command::Macro m{
              new Scenario::Command::RemoveMultipleProcessesFromInterval, doc->context()};
          m.moveProcess(itv, box(), id);
          m.commit();
        });
      check("clear", [&] {
        CommandDispatcher<>{doc->context().commandStack}.submit(
            new Scenario::Command::ClearInterval{itv});
      });
    }
  });
}

TEST_CASE(
    "undoing the move of the last node gives the canvas back",
    "[integration][scenario][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& stack = doc->commandStack();
    auto& itv = score::test::base_interval(*doc);
    REQUIRE(itv.processes.size() == 1);
    auto* scenario = qobject_cast<Scenario::ProcessModel*>(&*itv.processes.begin());
    REQUIRE(scenario);
    auto* a = score::test::add_process(*doc, lfo_uuid, {});
    if(!a)
      SKIP("LFO not built");
    const auto aId = a->id();

    auto* create = new Scenario::Command::CreateInterval_State_Event_TimeSync{
        *scenario, scenario->startEvent().states().front(), TimeVal::fromMsecs(2000), 0.5,
        false};
    CommandDispatcher<>{doc->context().commandStack}.submit(create);
    auto& box = scenario->intervals.at(create->createdInterval());

    const auto move = [&](const Id<Process::ProcessModel>& id) {
      Scenario::Command::Macro m{
          new Scenario::Command::RemoveMultipleProcessesFromInterval, doc->context()};
      m.moveProcess(itv, box, id);
      m.commit();
    };

    itv.setNodalCenter({123., 456.});
    itv.setNodalScale(0.5);
    move(aId);
    REQUIRE_FALSE(hasFullNodalSlot(itv));
    for(int i = 0; i < 2; i++)
    {
      stack.undo();
      QApplication::processEvents();
      REQUIRE(hasFullNodalSlot(itv));
      CHECK(itv.nodalCenter() == QPointF(123., 456.));
      CHECK(itv.nodalScale() == 0.5);
      if(i == 0)
        stack.redo();
    }

    // One of two: the canvas stays where it was moved in the meantime.
    REQUIRE(score::test::add_process(*doc, lfo_uuid, {}));
    move(aId);
    itv.setNodalCenter({7., 8.});
    stack.undo();
    CHECK(itv.nodalCenter() == QPointF(7., 8.));
    CHECK(itv.nodalScale() == 0.5);
  });
}

TEST_CASE(
    "a full view that takes other slots keeps those that stay",
    "[integration][scenario][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& itv = score::test::base_interval(*doc);
    for(int i = 0; i < 3; i++)
      REQUIRE(score::test::add_process(
          *doc, QStringLiteral("de035912-5b03-49a8-bc4d-b2cba68e21d9"), {}));
    if(!score::test::add_process(*doc, lfo_uuid, {}))
      SKIP("LFO not built");
    score::test::settle();
    const auto all = itv.fullView();
    REQUIRE(all.size() == 5);
    REQUIRE(all.back().nodal);

    auto* presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(presenter);
    const Scenario::IntervalPresenter* full{};
    for(auto* item : presenter->view().scene().items())
      if(auto* v = dynamic_cast<Scenario::IntervalView*>(item);
         v && &v->presenter().model() == &itv)
        full = &v->presenter();
    REQUIRE(full);

    // What the view shows, from the top.
    const auto shown = [&] {
      Scenario::FullRack ret;
      double y = -1.;
      for(const auto& slot : full->getSlots())
      {
        const Scenario::SlotHeader* header{};
        if(auto* l = ossia::get_if<Scenario::LayerSlotPresenter>(&slot))
        {
          REQUIRE(l->layers.size() == 1);
          header = l->header;
          ret.push_back({l->layers.front().model().id(), false});
        }
        else if(auto* n = ossia::get_if<Scenario::NodalSlotPresenter>(&slot))
        {
          header = n->header;
          ret.push_back(all.back());
        }
        REQUIRE(header);
        CHECK(header->pos().y() > y);
        y = header->pos().y();
      }
      return ret;
    };

    int rebuilt = 0, removed = 0;
    QObject::connect(
        &itv, &Scenario::IntervalModel::rackChanged, &itv,
        [&](Scenario::Slot::RackView v) { rebuilt += v == Scenario::Slot::FullView; });
    QObject::connect(
        &itv, &Scenario::IntervalModel::slotRemoved, &itv,
        [&](const Scenario::SlotId& s) { removed += s.fullView(); });

    // Of the slots that stay, at most againAtMost are taken out and put back.
    const auto show = [&](std::vector<int> slots, int againAtMost) {
      Scenario::FullRack rack;
      for(int i : slots)
        rack.push_back(all[i]);
      const auto before = shown();
      removed = 0;
      itv.replaceFullView(rack);
      QApplication::processEvents();
      REQUIRE(itv.fullView() == rack);
      const auto after = shown();
      REQUIRE(after.size() == rack.size());
      CHECK(after == rack);
      const int gone = std::count_if(before.begin(), before.end(), [&](const auto& s) {
        return !ossia::contains(rack, s);
      });
      CHECK(removed - gone <= againAtMost);
      return removed;
    };

    show({0, 2, 4}, 0);       // two go
    show({0, 1, 2, 3, 4}, 0); // two come back
    show({4, 0, 1, 2, 3}, 1); // the nodes from the end to the start
    show({0, 1, 2, 3, 4}, 1); // and back
    show({3, 1, 4}, 2);       // two go, and another order
    show({0, 1, 2}, 0);       // two come, two go
    show({}, 0);
    show({4, 3, 2, 1, 0}, 0);
    show({0, 1, 2, 3, 4}, 4);
    CHECK(show({0, 1, 2, 3, 4}, 0) == 0);

    std::vector<int> order{0, 1, 2, 3, 4};
    do
    {
      show(order, 4);
      show({0, 1, 2, 3, 4}, 4);
    } while(std::next_permutation(order.begin(), order.end()));
    CHECK(rebuilt == 0);
  });
}
