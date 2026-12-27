// What sets an inlet: its cables, its address, its scenes. Each one is turned on
// and off by a command, also while it plays; the most recent value wins.

#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/InletSources.hpp>
#include <Process/Dataflow/PortListWidget.hpp>
#include <Process/Execution/SourcesWatch.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <LocalTree/ScriptableProcessComponent.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/plugins/SerializableHelpers.hpp>
#include <score/plugins/documentdelegate/DocumentDelegateFactory.hpp>
#include <score/tools/IdentifierGeneration.hpp>
#include <score/widgets/Layout.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <ossia/detail/flat_map.hpp>
#include <QComboBox>
#include <QThread>
#include <QWidget>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Stepper.hpp>

#include <cmath>

using score::test::control_named;
using score::test::process_events;
using score::test::Stepper;

namespace
{
const QString lfo_uuid = QStringLiteral("0b1b1816-c33e-4796-a16d-5aab27fe600f");
constexpr float by_hand = 0.0625f;
const QString math_uuid = QStringLiteral("ae84e8b6-74ff-4259-aeeb-305d95cdfcab");

struct Piece
{
  const score::GUIApplicationContext& app;
  score::Document* doc{};
  Process::ProcessModel *a{}, *b{}, *knob{}, *sink{};

  explicit Piece(const score::GUIApplicationContext& ctx)
      : app{ctx}
      , doc{score::test::new_document(ctx)}
  {
    // They output what they receive
    for(auto p : {&a, &b})
    {
      REQUIRE((*p = score::test::add_process(*doc, math_uuid, {})));
      control_named(**p, "Expression (ExprTK)").setValue(std::string{"x"});
    }
    // They output their offset
    for(auto p : {&knob, &sink})
      REQUIRE((*p = score::test::add_process(*doc, lfo_uuid, {})));
    control_named(*sink, "Ampl.").setValue(0.f);
    in().setValue(by_hand);
    submit<Process::SetProcessScriptable>(*knob, true);
  }

  const score::DocumentContext& ctx() const { return doc->context(); }
  Scenario::IntervalModel& root() const { return score::test::base_interval(*doc); }
  Scenario::ScenarioDocumentModel& model() const
  {
    return score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
  }
  Process::ControlInlet& in() const { return control_named(*sink, "Offset"); }
  QByteArray json() const { return score::test::save_as_json(*doc); }

  template <typename T, typename... Args>
  void submit(Args&&... args)
  {
    CommandDispatcher<>{ctx().commandStack}.submit(new T{std::forward<Args>(args)...});
    process_events();
  }
  void undo()
  {
    doc->commandStack().undo();
    process_events();
  }
  void redo()
  {
    doc->commandStack().redo();
    process_events();
  }

  Process::Cable& cable(Process::ProcessModel& from)
  {
    const auto id = getStrongId(model().cables);
    submit<Dataflow::CreateCable>(
        model(), id, Process::CableType::ImmediateGlutton, *from.outlets()[0], in());
    return model().cables.at(id);
  }
  void address()
  {
    submit<Process::ChangePortAddress>(
        in(), State::AddressAccessor{
                  LocalTree::scriptableAddress(control_named(*knob, "Offset"))});
    REQUIRE(in().address().isSet());
  }
};

//! What the node of the inlet has after each buffer: it outputs it
struct Player
{
  Piece& p;
  Stepper play{*p.doc};
  ossia::flat_map<Process::ProcessModel*, float> sent;

  explicit Player(Piece& p)
      : p{p}
  {
    play.between = [this] {
      for(auto& [proc, v] : sent)
        play.port(*proc->inlets()[0]).write_value(v, 10);
      sent.clear();
    };
    tick();
    tick();
  }

  void push(float v)
  {
    score::test::published(
        p.ctx(), LocalTree::scriptableAddress(control_named(*p.knob, "Offset")))
        .push_value(v);
  }
  float tick()
  {
    play.tick();
    play.gui();
    auto& out = *play.plug.context().setup.outlets.at(p.sink->outlets()[0]).second;
    const auto& data = static_cast<ossia::value_outlet&>(out).data.get_data();
    return data.empty() ? NAN : ossia::convert<float>(data.back().value);
  }
};

using Process::AddressUse;

template <typename F>
void run(F f)
{
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    f(p);
  });
}
}

TEST_CASE("Each source of an inlet alone, turned off and on", "[integration][inlet_sources]")
{
  run([](Piece& p) {
    SECTION("a cable")
    {
      auto& c = p.cable(*p.a);
      Player play{p};
      play.sent = {{p.a, 0.25f}};
      CHECK(play.tick() == 0.25f);
      p.submit<Process::SetCableEnabled>(c, false);
      play.sent = {{p.a, 0.5f}};
      CHECK(play.tick() == 0.25f);
      p.undo();
      play.sent = {{p.a, 0.75f}};
      CHECK(play.tick() == 0.75f);
    }
    SECTION("an address")
    {
      p.address();
      Player play{p};
      play.push(0.25f);
      CHECK(play.tick() == 0.25f);
      p.submit<Process::SetAddressEnabled>(p.in(), false);
      play.tick();
      play.push(0.5f);
      CHECK(play.tick() == 0.25f);
      p.undo();
      play.tick();
      play.push(0.75f);
      CHECK(play.tick() == 0.75f);
    }
  });
}

TEST_CASE("Two sources of an inlet: the most recent value wins", "[integration][inlet_sources]")
{
  run([](Piece& p) {
    SECTION("cables: on the same sample, the higher one")
    {
      auto& low = p.cable(*p.a);
      auto& high = p.cable(*p.b);
      high.setOrder(1);
      Player play{p};
      play.sent = {{p.a, 0.25f}, {p.b, 0.5f}};
      CHECK(play.tick() == 0.5f);
      play.sent = {{p.a, 0.75f}};
      CHECK(play.tick() == 0.75f);
      p.submit<Process::SetCableEnabled>(high, false);
      play.sent = {{p.a, 0.25f}, {p.b, 0.5f}};
      CHECK(play.tick() == 0.25f);
      p.submit<Process::SetCableEnabled>(low, false);
      p.submit<Process::SetCableEnabled>(high, true);
      play.sent = {{p.a, 0.25f}, {p.b, 0.5f}};
      CHECK(play.tick() == 0.5f);
    }
    SECTION("cables: one that is turned back on keeps its place")
    {
      auto& low = p.cable(*p.a);
      p.cable(*p.b);
      Player play{p};
      p.submit<Process::SetCableEnabled>(low, false);
      play.sent = {{p.a, 0.25f}, {p.b, 0.5f}};
      CHECK(play.tick() == 0.5f);
      p.undo();
      play.sent = {{p.a, 0.25f}, {p.b, 0.75f}};
      CHECK(play.tick() == 0.75f);
    }
    SECTION("a cable and an address")
    {
      auto& c = p.cable(*p.a);
      p.address();
      CHECK(p.in().addressUse() == AddressUse::On);
      Player play{p};
      play.push(0.25f);
      CHECK(play.tick() == 0.25f);
      play.sent = {{p.a, 0.5f}};
      CHECK(play.tick() == 0.5f);
      // The address does not come again in each buffer
      CHECK(play.tick() == 0.5f);
      play.push(0.75f);
      CHECK(play.tick() == 0.75f);

      p.submit<Process::SetAddressEnabled>(p.in(), false);
      play.push(0.25f);
      CHECK(play.tick() == 0.75f);
      p.undo();
      play.tick();
      p.submit<Process::SetCableEnabled>(c, false);
      play.push(0.125f);
      CHECK(play.tick() == 0.125f);
    }
  });
}

TEST_CASE("The inspector shows no value once the process has stopped", "[integration][inlet_sources][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    p.cable(*p.a);
    Player play{p};

    QWidget window;
    auto lay = new Inspector::Layout{&window};
    Process::PortWidgetSetup::setupInInspector(p.in(), p.ctx(), *lay, &window);
    window.show();
    process_events();
    auto from = window.findChild<QComboBox*>("From");
    REQUIRE(from);
    from->showPopup();
    auto mark = window.findChild<QWidget*>("SourceMark");
    REQUIRE(mark);

    // As wide as its text
    const auto shown = [&] { return mark->sizeHint().width() > 2; };
    const auto marked = [&](bool b) {
      for(int i = 0; i < 200 && shown() != b; i++)
      {
        play.sent = {{p.a, 0.5f}};
        play.tick();
        QThread::msleep(5);
        process_events();
      }
      return shown() == b;
    };
    p.sink->setExecuting(true);
    CHECK(marked(true));
    p.sink->setExecuting(false);
    CHECK(marked(false));
  });
}

TEST_CASE("A score saved before the choice plays as it did", "[integration][inlet_sources]")
{
  run([](Piece& p) {
    p.cable(*p.a);
    p.address();
    auto json = p.json();
    const QByteArray key = "\"AddressEnabled\":true,";
    REQUIRE(json.count(key) == 1);
    json.replace(key, "");
    auto& delegate = *p.app.interfaces<score::DocumentDelegateList>().begin();
    auto old = p.app.docManager.loadDocument(
        p.app, QStringLiteral("old"), json, JSONObject::type(), delegate);
    REQUIRE(old);

    Piece q{p};
    q.doc = old;
    const auto found = [&](Process::ProcessModel* proc) {
      return &q.root().processes.at(proc->id());
    };
    q.a = found(p.a);
    q.b = found(p.b);
    q.knob = found(p.knob);
    q.sink = found(p.sink);
    process_events();
    REQUIRE(q.in().addressUse() == AddressUse::WhenIdle);
    REQUIRE(q.in().address().isSet());
    // As old when saved again
    CHECK(!q.json().contains("AddressEnabled"));

    SECTION("the address waits for the source of the cable to stop")
    {
      Player play{q};
      const float before = play.tick();
      REQUIRE(before != 0.25f);
      play.push(0.25f);
      CHECK(play.tick() == before);
      play.sent = {{q.a, 0.5f}};
      CHECK(play.tick() == 0.5f);
      play.push(0.75f);
      play.sent = {{q.a, 0.125f}};
      CHECK(play.tick() == 0.125f);

      // The choice is made by using the check boxes, and undone
      q.submit<Process::SetAddressEnabled>(q.in(), false);
      q.submit<Process::SetAddressEnabled>(q.in(), true);
      play.tick();
      play.push(0.25f);
      CHECK(play.tick() == 0.25f);
      q.undo();
      q.undo();
      CHECK(q.in().addressUse() == AddressUse::WhenIdle);
      play.tick();
      play.push(0.75f);
      CHECK(play.tick() == 0.25f);
    }
    SECTION("it is read when the cable is off")
    {
      q.submit<Process::SetCableEnabled>(*q.model().cables.begin(), false);
      Player play{q};
      play.push(0.25f);
      CHECK(play.tick() == 0.25f);
      // In each buffer, as an address alone
      CHECK(play.tick() == 0.25f);
    }
    SECTION("the commands that change the address give the old way back")
    {
      const auto address = q.in().address();
      q.submit<Process::ChangePortAddress>(q.in(), State::AddressAccessor{});
      q.submit<Process::ChangePortAddress>(q.in(), address);
      CHECK(q.in().addressUse() == AddressUse::On);
      q.undo();
      q.undo();
      CHECK(q.in().address() == address);
      CHECK(q.in().addressUse() == AddressUse::WhenIdle);
    }
  });
}
