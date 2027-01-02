// A process moved into a box of the scenario: dragged by its slot header in
// the full view of its own box, or from the object list.
#include <Process/Process.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Effect/EffectLayer.hpp>
#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/MoveProcess.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Commands/Interval/Rack/Slot/AddLayerModelToSlot.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Inspector/ObjectTree/ObjectItemModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#if defined(SCORE_TEST_HAS_CLIPS)
#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/Operations.hpp>
#include <Clips/Track/Drop.hpp>
#include <Clips/Track/TrackModel.hpp>
#endif
#include <Midi/MidiProcess.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/model/Skin.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QApplication>
#include <QMimeData>
#include <qpa/qwindowsysteminterface.h>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>

namespace
{
struct Boxes
{
  score::Document* doc{};
  Scenario::IntervalModel* root{};
  Scenario::IntervalModel* box{};
  Midi::ProcessModel* roll{};
};

//! A piano roll in the root, and an empty box of the scenario
Boxes make(const score::GUIApplicationContext& ctx)
{
  Boxes b;
  b.doc = score::test::new_document(ctx);
  REQUIRE(b.doc);
  b.root = &score::test::base_interval(*b.doc);
  auto& scenar = score::test::base_scenario(*b.doc);
  Scenario::Command::Macro m{
      new Scenario::Command::AddProcessInNewBoxMacro, b.doc->context()};
  b.roll = static_cast<Midi::ProcessModel*>(m.createProcessInNewSlot(
      *b.root, Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {}));
  auto& from = m.createState(scenar, scenar.startEvent().id(), 0.4);
  b.box = &m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(4000), 0.4});
  m.commit();
  REQUIRE(b.roll);
  return b;
}

//! What SlotHeader::dragMimeData puts in a drag of a full view's slot
QByteArray slotHeaderDrag(const Scenario::IntervalModel& itv, const Process::ProcessModel& proc)
{
  int slot = -1;
  for(std::size_t i = 0; i < itv.fullView().size(); i++)
    if(itv.fullView()[i].process == proc.id())
      slot = int(i);
  REQUIRE(slot >= 0);
  JSONReader r;
  r.stream.StartObject();
  Process::copyProcess(r, proc);
  r.obj["Path"] = score::IDocument::path(proc);
  r.obj["Duration"] = itv.duration.defaultDuration().msec();
  r.obj["SlotIndex"] = slot;
  r.obj["View"] = QStringLiteral("Full");
  r.stream.EndObject();
  return r.toByteArray();
}

}

TEST_CASE("A process dragged by its slot header in the full view moves into the box it is dropped on", "[drop][process][move]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto b = make(ctx);
    const auto root_before = b.root->processes.size();
    const int index = b.doc->commandStack().currentIndex();

    QMimeData mime;
    mime.setData(score::mime::layerdata(), slotHeaderDrag(*b.root, *b.roll));
    // As the interval of the scenario does on a drop
    REQUIRE(ctx.interfaces<Scenario::IntervalDropHandlerList>().drop(
        b.doc->context(), *b.box, {}, mime));
    score::test::settle();

    // Moved, the same process, in one step
    CHECK(b.root->processes.size() == root_before - 1);
    REQUIRE(b.box->processes.size() == 1);
    CHECK(b.box->processes.begin()->concreteKey() == Metadata<ConcreteKey_k, Midi::ProcessModel>::get());
    CHECK(b.doc->commandStack().currentIndex() == index + 1);
    CHECK(b.box->smallView().size() == 1);

    b.doc->commandStack().undo();
    CHECK(b.root->processes.size() == root_before);
    CHECK(b.box->processes.empty());
  });
}

TEST_CASE("A process moved to another interval has the color of that one only", "[process][move][color]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto b = make(ctx);
    const score::ColorRef here{&score::Skin::Emphasis3}, there{&score::Skin::Warn1},
        next{&score::Skin::Base4};
    const auto color = [&] { return b.roll->metadata().getColor(); };
    b.root->metadata().setColor(here);
    b.box->metadata().setColor(there);

    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, b.doc->context()};
    m.moveProcess(*b.root, *b.box, b.roll->id());
    m.commit();
    CHECK(color() == there);
    b.root->metadata().setColor(next);
    CHECK(color() == there);

    b.doc->commandStack().undo();
    b.root->metadata().setColor(here);
    CHECK(color() == here);
    b.root->metadata().setColor(there);
    CHECK(color() == there);
    b.root->metadata().setColor(here);
    b.box->metadata().setColor(next);
    CHECK(color() == here);
  });
}

TEST_CASE("A process dragged from the object list moves into the box it is dropped on", "[drop][process][move][objects]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto b = make(ctx);
    const auto root_before = b.root->processes.size();

    Scenario::ObjectItemModel model{b.doc->context(), nullptr};
    model.setSelected({b.root});
    // The roll's row, under its interval
    QModelIndex roll_index;
    std::function<void(const QModelIndex&)> find = [&](const QModelIndex& parent) {
      for(int r = 0; r < model.rowCount(parent); r++)
      {
        auto i = model.index(r, 0, parent);
        if(i.internalPointer() == b.roll)
          roll_index = i;
        find(i);
      }
    };
    find({});
    REQUIRE(roll_index.isValid());
    std::unique_ptr<QMimeData> mime{model.mimeData({roll_index})};
    REQUIRE(mime);

    // Dropped on a box of the scenario view
    REQUIRE(ctx.interfaces<Scenario::IntervalDropHandlerList>().drop(
        b.doc->context(), *b.box, {}, *mime));
    score::test::settle();
    CHECK(b.root->processes.size() == root_before - 1);
    REQUIRE(b.box->processes.size() == 1);
    CHECK(b.box->processes.begin()->concreteKey() == Metadata<ConcreteKey_k, Midi::ProcessModel>::get());
    b.doc->commandStack().undo();
    CHECK(b.root->processes.size() == root_before);
    CHECK(b.box->processes.empty());

    // Within the list: dropped onto the box's row
    QModelIndex box_index;
    std::function<void(const QModelIndex&)> find_box = [&](const QModelIndex& parent) {
      for(int r = 0; r < model.rowCount(parent); r++)
      {
        auto i = model.index(r, 0, parent);
        if(i.internalPointer() == b.box)
          box_index = i;
        find_box(i);
      }
    };
    // The list shows the tree of what is selected
    model.setSelected({b.box});
    find_box({});
    REQUIRE(box_index.isValid());
    CHECK(model.canDropMimeData(mime.get(), Qt::MoveAction, -1, -1, box_index));
    REQUIRE(model.dropMimeData(mime.get(), Qt::MoveAction, -1, -1, box_index));
    score::test::settle();
    REQUIRE(b.box->processes.size() == 1);
    CHECK(b.box->processes.begin()->concreteKey() == Metadata<ConcreteKey_k, Midi::ProcessModel>::get());
    CHECK(b.root->processes.size() == root_before - 1);
  });
}

TEST_CASE("A process dropped on what it holds stays where it is", "[drop][process][move]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto b = make(ctx);
    auto& scenar = score::test::base_scenario(*b.doc);
    const auto before = score::test::save_as_json(*b.doc);
    const int index = b.doc->commandStack().currentIndex();

    QMimeData mime;
    mime.setData(score::mime::layerdata(), slotHeaderDrag(*b.root, scenar));
    ctx.interfaces<Scenario::IntervalDropHandlerList>().drop(
        b.doc->context(), *b.box, {}, mime);
    score::test::settle();

    CHECK(b.doc->commandStack().currentIndex() == index);
    CHECK(b.box->processes.empty());
    const bool same = score::test::save_as_json(*b.doc) == before;
    CHECK(same);
  });
}

TEST_CASE("A slot dragged with Alt stays where it is when it is dropped on what it holds", "[drop][process][move]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto b = make(ctx);
    auto& scenar = score::test::base_scenario(*b.doc);
    CommandDispatcher<> disp{b.doc->context().commandStack};
    const auto slotOf = [&](const Process::ProcessModel& p) {
      const auto& slots = b.root->smallView();
      for(int i = 0; i < std::ssize(slots); i++)
        if(ossia::contains(slots[i].processes, p.id()))
          return i;
      return -1;
    };
    const auto alt = [](bool down) {
      QWindowSystemInterface::handleKeyEvent(
          nullptr, down ? QEvent::KeyPress : QEvent::KeyRelease, Qt::Key_Alt,
          down ? Qt::AltModifier : Qt::NoModifier);
      QWindowSystemInterface::flushWindowSystemEvents();
      REQUIRE(bool(qApp->keyboardModifiers() & Qt::ALT) == down);
    };
    const auto drop = [&] {
      auto json = readJson(slotHeaderDrag(*b.root, *b.roll));
      json["View"].SetString("Small");
      json["SlotIndex"].SetInt(slotOf(*b.roll));
      QMimeData mime;
      mime.setData(score::mime::layerdata(), jsonToByteArray(json));
      alt(true);
      ctx.interfaces<Scenario::IntervalDropHandlerList>().drop(
          b.doc->context(), *b.box, {}, mime);
      alt(false);
      score::test::settle();
    };

    REQUIRE(slotOf(*b.roll) >= 0);
    REQUIRE(slotOf(scenar) != slotOf(*b.roll));
    const int apart = b.doc->commandStack().currentIndex();
    drop();
    CHECK(b.box->processes.size() == 1);
    CHECK(b.doc->commandStack().currentIndex() == apart + 1);
    b.doc->commandStack().undo();

    // The scenario of the box is a layer of the slot too
    disp.submit(new Scenario::Command::AddLayerModelToSlot{
        Scenario::SlotPath{*b.root, slotOf(*b.roll)}, scenar.id()});
    const auto before = score::test::save_as_json(*b.doc);
    const int index = b.doc->commandStack().currentIndex();
    drop();
    CHECK(b.doc->commandStack().currentIndex() == index);
    CHECK(b.box->processes.empty());
    const bool same = score::test::save_as_json(*b.doc) == before;
    CHECK(same);
  });
}

#if defined(SCORE_TEST_HAS_CLIPS)
TEST_CASE("A track or a launcher dropped on itself stays where it is", "[drop][process][move][clips]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = score::test::base_interval(*doc);
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    auto& track = m.createProcessInNewSlot<Clips::Track::Model>(root, {});
    auto& launcher = m.createProcessInNewSlot<Clips::Launcher::Model>(root, {});
    m.commit();

    const auto before = score::test::save_as_json(*doc);
    const auto stays = [&] {
      score::test::settle();
      const bool same = score::test::save_as_json(*doc) == before;
      CHECK(same);
    };

    for(const Process::ProcessModel* proc :
        {(const Process::ProcessModel*)&track, (const Process::ProcessModel*)&launcher})
    {
      QMimeData mime;
      mime.setData(score::mime::layerdata(), slotHeaderDrag(root, *proc));
      if(proc == &track)
      {
        Scenario::Command::Macro drop{new Clips::Command::DropInTrack, doc->context()};
        CHECK(Clips::Track::drop(drop, track, TimeVal::zero(), mime).empty());
      }
      else
      {
        Scenario::Command::Macro drop{
            new Clips::Command::DropInLauncher, doc->context()};
        CHECK(Clips::Launcher::drop(drop, launcher, {0, 0}, mime).empty());
      }
      stays();
    }
  });
}

#endif
TEST_CASE("A process with a color of its own keeps it", "[process][move][color]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto b = make(ctx);
    const score::ColorRef own{&score::Skin::Emphasis3}, there{&score::Skin::Warn1};
    b.box->metadata().setColor(there);
    b.roll->metadata().setColor(own);
    const auto id = b.roll->id();
    auto& stack = b.doc->commandStack();
    const auto color = [&](const Scenario::IntervalModel& itv, const auto& proc) {
      return itv.processes.at(proc).metadata().getColor();
    };

    SECTION("when its move is undone")
    {
      const auto moved = [&](auto* cmd) {
        const auto to = cmd->newProcessId();
        CommandDispatcher<>{b.doc->context().commandStack}.submit(cmd);
        CHECK(color(*b.box, to) == there);
        stack.undo();
        CHECK(color(*b.root, id) == own);
      };
      moved(new Scenario::Command::MoveProcess{*b.root, *b.box, id});
      moved(new Scenario::Command::ReparentProcess{*b.roll, *b.box, std::nullopt});
    }
    SECTION("when its removal is undone")
    {
      CommandDispatcher<>{b.doc->context().commandStack}.submit(
          new Scenario::Command::RemoveProcessFromInterval{*b.root, id});
      stack.undo();
      CHECK(color(*b.root, id) == own);
    }
    SECTION("when it is loaded")
    {
      auto other = score::test::reload_via_json(ctx, *b.doc);
      REQUIRE(other);
      CHECK(color(score::test::base_interval(*other), id) == own);
    }
  });
}
