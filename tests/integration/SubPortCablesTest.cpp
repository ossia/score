// The gain and the pan of an audio outlet are ports of their own, with their
// cables: what saves, removes or matches again the cables of an outlet or of a
// process does it for them too.

#include <Process/Commands/LoadPresetCommandFactory.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>

#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Dataflow/Commands/CableHelpers.hpp>
#include <Dataflow/Commands/EditConnection.hpp>
#include <JS/Commands/EditScript.hpp>
#include <JS/JSProcessModel.hpp>
#include <Nodal/Process.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

namespace
{
// LFO: a value outlet
const QString lfo_uuid = QStringLiteral("0b1b1816-c33e-4796-a16d-5aab27fe600f");

QString uuid(const UuidKey<Process::ProcessModel>& key)
{
  return QString::fromLatin1(score::uuids::toByteArray(key.impl()));
}

struct Patch
{
  score::Document& doc;
  const score::DocumentContext& ctx{doc.context()};
  Scenario::ScenarioDocumentModel& model{
      score::IDocument::get<Scenario::ScenarioDocumentModel>(doc)};

  void submit(score::Command* cmd) { CommandDispatcher<>{ctx.commandStack}.submit(cmd); }

  template <typename T>
  T& add()
  {
    auto proc = qobject_cast<T*>(
        score::test::add_process(doc, uuid(Metadata<ConcreteKey_k, T>::get()), {}));
    REQUIRE(proc);
    return *proc;
  }

  void connect(int id, const Process::Port& from, const Process::Port& to)
  {
    submit(new Dataflow::CreateCable{
        model, Id<Process::Cable>{id}, Process::CableType::ImmediateGlutton, from, to});
  }

  static Process::AudioOutlet& audioOut(const Process::ProcessModel& proc)
  {
    for(auto outlet : proc.outlets())
      if(auto audio = qobject_cast<Process::AudioOutlet*>(outlet))
        return *audio;
    FAIL("no audio outlet");
    throw;
  }

  //! In the document, and in both of its ends once
  bool connected(int id, const Process::Port& from, const Process::Port& to) const
  {
    const auto it = model.cables.find(Id<Process::Cable>{id});
    if(it == model.cables.end())
      return false;
    const auto lists = [&](const Process::Port& port) {
      return ossia::count_if(port.cables(), [&](const auto& path) {
        return path.try_find(ctx) == &*it;
      });
    };
    return it->source().try_find(ctx) == &from && it->sink().try_find(ctx) == &to
           && lists(from) == 1 && lists(to) == 1;
  }
};

template <typename F>
void inDocument(F&& f)
{
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto lfo = score::test::add_process(*doc, lfo_uuid, {});
    REQUIRE(lfo);
    REQUIRE(lfo->outlets().size() > 0);
    Patch patch{*doc};
    f(ctx, patch, *lfo->outlets()[0]);
  });
}
}

TEST_CASE(
    "What controls the gain and the pan of a graph stays when it gets a preset",
    "[integration][presets][cable][nodal]")
{
  inDocument([](const auto&, Patch& p, Process::Port& lfo) {
    auto& graph = p.add<Nodal::Model>();
    auto& other = p.add<Nodal::Model>();
    p.submit(new Scenario::Command::AddChildProcess{
        other, UuidKey<Process::ProcessModel>::fromString(lfo_uuid), {}, QPointF{}});

    p.connect(100, lfo, *p.audioOut(graph).gainInlet);
    p.connect(101, lfo, *p.audioOut(graph).panInlet);
    const auto connected = [&] {
      auto& out = p.audioOut(graph);
      return p.connected(100, lfo, *out.gainInlet)
             && p.connected(101, lfo, *out.panInlet);
    };
    REQUIRE(connected());

    auto& factories
        = p.ctx.app.template interfaces<Process::LoadPresetCommandFactoryList>();
    p.submit(factories.make(
        &Process::LoadPresetCommandFactory::make, graph,
        static_cast<Process::ProcessModel&>(other).savePreset(), p.ctx));
    CHECK(graph.nodes.size() == 1);
    CHECK(connected());
    for(int i = 0; i < 2; i++)
    {
      p.doc.commandStack().undo();
      CHECK(graph.nodes.size() == 0);
      CHECK(connected());
      p.doc.commandStack().redo();
      CHECK(graph.nodes.size() == 1);
      CHECK(connected());
    }
  });
}

TEST_CASE(
    "What controls the gain of an outlet stays when the script is edited",
    "[integration][js][cable]")
{
  inDocument([](const auto& app, Patch& p, Process::Port& lfo) {
    const QString before = QStringLiteral(
        "import Score\nScript { AudioOutlet { objectName: \"out\" } }\n");
    const QString after = QStringLiteral(
        "import Score\nScript { ValueOutlet { objectName: \"new\" }\n"
        "AudioOutlet { objectName: \"out\" } }\n");
    auto& js = p.add<JS::ProcessModel>();
    p.submit(new JS::EditScript{js, {before, {}}, p.ctx});
    REQUIRE(js.outlets().size() == 1);

    p.connect(100, lfo, *p.audioOut(js).gainInlet);
    p.submit(new JS::EditScript{js, {after, {}}, p.ctx});
    REQUIRE(js.outlets().size() == 2);
    CHECK(p.connected(100, lfo, *p.audioOut(js).gainInlet));

    p.doc.commandStack().undo();
    REQUIRE(js.outlets().size() == 1);
    CHECK(p.connected(100, lfo, *p.audioOut(js).gainInlet));

    p.doc.commandStack().redo();
    CHECK(p.connected(100, lfo, *p.audioOut(js).gainInlet));

    for(auto reload : {&score::test::reload_via_json, &score::test::reload_via_bytes})
    {
      auto copy = reload(app, p.doc, QStringLiteral("copy"));
      REQUIRE(copy);
      auto& cables
          = score::IDocument::get<Scenario::ScenarioDocumentModel>(*copy).cables;
      REQUIRE(cables.size() == 1);
      auto gain = cables.begin()->sink().try_find(copy->context());
      REQUIRE(gain);
      CHECK(gain->cables().size() == 1);
    }
  });
}

TEST_CASE("The cables of an outlet are those of its gain too", "[integration][cable]")
{
  inDocument([](const auto&, Patch& p, Process::Port& lfo) {
    auto& graph = p.add<Nodal::Model>();
    auto& target = p.add<Nodal::Model>();
    auto& out = p.audioOut(graph);
    p.connect(100, lfo, *out.gainInlet);
    p.connect(101, out, *target.inlets()[0]);

    CHECK(Dataflow::saveCables({&out}, p.ctx).size() == 2);
    CHECK(Dataflow::saveCables({&out, out.gainInlet.get(), &lfo}, p.ctx).size() == 2);
    CHECK(Dataflow::saveCables({out.gainInlet.get()}, p.ctx).size() == 1);
    CHECK(Dataflow::saveOwnCables(graph, p.ctx).size() == 2);

    const auto saved = Dataflow::saveCables({&out}, p.ctx);
    Dataflow::removeCables(saved, p.ctx);
    CHECK(p.model.cables.size() == 0);
    CHECK(lfo.cables().empty());
    CHECK(out.gainInlet->cables().empty());
    CHECK(Dataflow::restoreCables(saved, p.ctx).size() == 2);
    CHECK(p.connected(100, lfo, *out.gainInlet));
    CHECK(p.connected(101, out, *target.inlets()[0]));
  });
}
