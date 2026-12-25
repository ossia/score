// What is removed is removed from the process that holds it, whichever process has
// the focus: an id only means something in its own process.

#include <Process/LayerPresenter.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/CommentBlock/CommentBlockModel.hpp>
#include <Scenario/Document/Interval/FullView/FullViewIntervalPresenter.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessFocusManager.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Curve/CurveModel.hpp>
#include <Curve/Point/CurvePointModel.hpp>
#include <Curve/Segment/CurveSegmentData.hpp>
#include <Curve/Segment/Power/PowerSegment.hpp>

#include <Midi/MidiNote.hpp>
#include <Midi/MidiProcess.hpp>

#include <score/document/DocumentInterface.hpp>
#include <score/model/ObjectEditor.hpp>
#include <score/selection/SelectionStack.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>

namespace
{
void settle()
{
  for(int i = 0; i < 5; i++)
  {
    QApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  }
}

template <typename T>
T& addProcess(score::Document& doc, const char* uuid)
{
  Scenario::Command::Macro m{
      new Scenario::Command::DropProcessInIntervalMacro, doc.context()};
  auto process = m.createProcess(
      score::test::base_interval(doc),
      UuidKey<Process::ProcessModel>::fromString(QString{uuid}), {}, {});
  m.commit();
  settle();
  auto t = qobject_cast<T*>(process);
  REQUIRE(t);
  return *t;
}

void focusOn(score::Document& doc, const Process::ProcessModel& process)
{
  auto pres
      = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(doc);
  REQUIRE(pres);
  auto itv = dynamic_cast<Scenario::FullViewIntervalPresenter*>(
      pres->displayedIntervalPresenter());
  REQUIRE(itv);
  Process::LayerPresenter* layer{};
  for(const auto& slot : itv->getSlots())
    if(auto layers = slot.getLayerSlot())
      for(const auto& l : layers->layers)
        if(&l.model() == &process)
          layer = l.mainPresenter();
  REQUIRE(layer);
  auto focus = Process::ProcessFocusManager::get(doc.context());
  REQUIRE(focus);
  focus->focus(layer);
  settle();
  REQUIRE(focus->focusedModel() == &process);
}

//! As Object > Remove elements
void removeSelected(score::Document& doc)
{
  auto& ctx = doc.context();
  const Selection selection = ctx.selectionStack.currentSelection();
  for(auto& editor : ctx.app.interfaces<score::ObjectEditorList>())
    if(editor.remove(selection, ctx, score::RemovalLinks::Reconnect))
      break;
  settle();
}

Scenario::CommentBlockModel&
comment(Scenario::ProcessModel& scenario, int id, const QString& text)
{
  auto c = new Scenario::CommentBlockModel{
      Id<Scenario::CommentBlockModel>{id}, TimeVal::fromMsecs(1000), 0.5, &scenario};
  scenario.comments.add(c);
  c->setContent(text);
  return *c;
}
}

TEST_CASE("A comment is removed from its own scenario only", "[scenario][comment][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    for(const int idInB : {1, 2})
    {
      INFO("comment of B " << idInB);
      auto doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& stack = doc->commandStack();
      auto& a = score::test::base_scenario(*doc);
      auto& b = addProcess<Scenario::ProcessModel>(
          *doc, "de035912-5b03-49a8-bc4d-b2cba68e21d9");
      REQUIRE(&a != &b);
      auto& inA = comment(a, 1, "of A");
      comment(b, idInB, "of B");

      focusOn(*doc, b);
      doc->context().selectionStack.pushNewSelection({&inA});
      const auto before = stack.currentIndex();
      removeSelected(*doc);
      CHECK(stack.currentIndex() == before);
      REQUIRE(a.comments.size() == 1);
      CHECK(a.comments.begin()->content() == "of A");
      REQUIRE(b.comments.size() == 1);
      CHECK(b.comments.begin()->content() == "of B");

      doc->context().selectionStack.pushNewSelection({&*b.comments.begin()});
      removeSelected(*doc);
      CHECK(stack.currentIndex() == before + 1);
      CHECK(a.comments.size() == 1);
      CHECK(b.comments.empty());
      stack.undo();
      REQUIRE(b.comments.size() == 1);
      CHECK(b.comments.begin()->content() == "of B");
      stack.redo();
      CHECK(b.comments.empty());
      REQUIRE(a.comments.size() == 1);
      CHECK(a.comments.begin()->content() == "of A");
    }
  });
}

TEST_CASE("A point is removed from its own curve only", "[curve][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    constexpr auto automation = "d2a67bd8-5d3f-404e-b6e9-e350cf2a833f";
    auto& a = addProcess<Process::ProcessModel>(*doc, automation);
    auto& b = addProcess<Process::ProcessModel>(*doc, automation);

    // The same segments in both
    const auto fill = [](Process::ProcessModel& p) -> Curve::Model& {
      auto curve = p.findChild<Curve::Model*>(QString{}, Qt::FindDirectChildrenOnly);
      REQUIRE(curve);
      const auto power = Metadata<ConcreteKey_k, Curve::PowerSegment>::get();
      const Id<Curve::SegmentModel> s1{1}, s2{2};
      curve->fromCurveData(
          {{s1, {0., 0.}, {.5, 1.}, {}, s2, power,
            QVariant::fromValue(Curve::PowerSegmentData{})},
           {s2, {.5, 1.}, {1., 0.}, s1, {}, power,
            QVariant::fromValue(Curve::PowerSegmentData{})}});
      REQUIRE(curve->segments().size() == 2);
      return *curve;
    };
    auto& curveA = fill(a);
    auto& curveB = fill(b);
    const auto middle = [](Curve::Model& c) -> Curve::PointModel* {
      for(auto* p : c.points())
        if(p->previous() && p->following())
          return p;
      return nullptr;
    };
    REQUIRE(middle(curveA));

    focusOn(*doc, b);
    doc->context().selectionStack.pushNewSelection({middle(curveA)});
    const auto before = doc->commandStack().currentIndex();
    removeSelected(*doc);
    CHECK(doc->commandStack().currentIndex() == before);
    CHECK(curveA.segments().size() == 2);
    CHECK(curveB.segments().size() == 2);

    doc->context().selectionStack.pushNewSelection({middle(curveB)});
    removeSelected(*doc);
    CHECK(curveA.segments().size() == 2);
    CHECK(curveB.segments().size() == 1);
    doc->commandStack().undo();
    CHECK(curveB.segments().size() == 2);
  });
}

TEST_CASE("Notes are removed from their own process only", "[midi][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    constexpr auto pianoRoll = "c189e507-3afa-4a53-9369-e38860e6bb2d";
    auto& a = addProcess<Midi::ProcessModel>(*doc, pianoRoll);
    auto& b = addProcess<Midi::ProcessModel>(*doc, pianoRoll);
    const auto note = [](Midi::ProcessModel& p, int id, int pitch) -> Midi::Note& {
      auto n = new Midi::Note{
          Id<Midi::Note>{id}, Midi::NoteData{0.1, 0.1, Midi::midi_size_t(pitch), 64}, &p};
      p.notes.add(n);
      return *n;
    };
    auto& a1 = note(a, 1, 60);
    note(a, 2, 61);
    auto& b2 = note(b, 2, 62);

    focusOn(*doc, a);
    doc->context().selectionStack.pushNewSelection({&a1, &b2});
    removeSelected(*doc);
    REQUIRE(a.notes.size() == 1);
    CHECK(a.notes.begin()->pitch() == 61);
    CHECK(b.notes.size() == 1);
    doc->commandStack().undo();
    CHECK(a.notes.size() == 2);
  });
}
