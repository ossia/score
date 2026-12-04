// A node dragged onto a cable goes in it only if it has no cable yet: one
// already wired would have to be cut from its chain, or sit in two at once.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <Process/Dataflow/CableItem.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/DocumentPlugin.hpp>
#include <Effect/EffectLayer.hpp>
#include <Scenario/Application/Drops/DropOnCable.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>

#include <score/graphics/widgets/QGraphicsSelectablePixmapToggle.hpp>

#include <QApplication>
#include <QMimeData>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/ProcessContext.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <score/document/DocumentInterface.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <catch2/catch_test_macros.hpp>

namespace
{
const QString lfo_uuid = QStringLiteral("0b1b1816-c33e-4796-a16d-5aab27fe600f");

Process::Cable& connect(
    score::Document& doc, const Process::Port& src, const Process::Port& snk)
{
  auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc);
  Scenario::Command::Macro m{
      new Scenario::Command::DropProcessInIntervalMacro, doc.context()};
  auto& c = m.createCable(sm, src, snk, Process::CableType::ImmediateGlutton);
  m.commit();
  return c;
}
}

TEST_CASE("only a node with no cable may be dropped on a cable", "[integration][nodal][cable]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* a = score::test::add_process(*doc, lfo_uuid, {});
    if(!a)
      SKIP("LFO not built");
    auto* b = score::test::add_process(*doc, lfo_uuid, {});
    auto* c = score::test::add_process(*doc, lfo_uuid, {});
    REQUIRE(b);
    REQUIRE(c);

    Process::DataflowManager dfm;
    FocusDispatcher fd;
    Process::Context pctx{doc->context(), dfm, fd};

    auto& ab = connect(*doc, *a->outlets()[0], *b->inlets()[0]);
    CHECK(Scenario::canInsertProcessInCable(pctx, *c, ab));

    // C is wired to B already: it stays where it is.
    connect(*doc, *c->outlets()[0], *b->inlets()[1]);
    CHECK_FALSE(Scenario::canInsertProcessInCable(pctx, *c, ab));
  });
}

TEST_CASE(
    "a process dragged by its preset button onto a cable is copied into it",
    "[integration][nodal][cable]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* a = score::test::add_process(*doc, lfo_uuid, {});
    if(!a)
      SKIP("LFO not built");
    auto* b = score::test::add_process(*doc, lfo_uuid, {});
    auto* c = score::test::add_process(*doc, lfo_uuid, {});
    REQUIRE(b);
    REQUIRE(c);
    auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    auto* presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter);
    presenter->setNodalMode(true);
    const auto spin = [] {
      for(int i = 0; i < 20; i++)
        QApplication::processEvents();
    };
    spin();

    // Something to tell the copy from a new process
    auto* ctl = qobject_cast<Process::ControlInlet*>(c->inlets()[0]);
    REQUIRE(ctl);
    const ossia::value before = ctl->value();
    ctl->setValue(ossia::convert(3.25f, before.get_type()));
    const ossia::value set = ctl->value();
    REQUIRE(set != before);

    auto& ab = connect(*doc, *a->outlets()[0], *b->inlets()[0]);
    const auto ab_id = ab.id();
    spin();
    auto& pctx = presenter->context();
    auto it = pctx.dataflow.cables().find(&ab);
    REQUIRE(it != pctx.dataflow.cables().end());
    REQUIRE(it->second);

    // What the preset button of C drags
    QObject owner;
    auto* button = Process::makePresetButton(*c, doc->context(), &owner, nullptr);
    REQUIRE(button);
    QMimeData mime;
    button->createDrag(mime);
    delete button;

    const auto count = [&] {
      auto& itv = static_cast<Scenario::IntervalModel&>(*c->parent());
      return itv.processes.size();
    };
    const auto n = count();
    {
      auto* drop = new Scenario::DropOnCable{*it->second, sm, pctx};
      drop->drop({}, mime);
      spin();
      drop->deleteLater();
    }
    spin();

    // A fourth process, with what C holds, between A and B
    REQUIRE(count() == n + 1);
    const Process::ProcessModel* d{};
    for(auto& p : static_cast<Scenario::IntervalModel&>(*c->parent()).processes)
      if(&p != a && &p != b && &p != c && p.concreteKey() == c->concreteKey())
        d = &p;
    REQUIRE(d);
    auto* dctl = qobject_cast<Process::ControlInlet*>(d->inlets()[0]);
    REQUIRE(dctl);
    CHECK(dctl->value() == set);
    CHECK(a->outlets()[0]->cables().size() == 1);
    CHECK(b->inlets()[0]->cables().size() == 1);
    bool from_a{}, to_b{};
    for(auto& cable : sm.cables)
    {
      from_a |= cable.source().try_find(doc->context()) == a->outlets()[0]
                && cable.sink().try_find(doc->context())->parent() == d;
      to_b |= cable.sink().try_find(doc->context()) == b->inlets()[0]
              && cable.source().try_find(doc->context())->parent() == d;
    }
    CHECK(from_a);
    CHECK(to_b);
    // Nothing goes straight from A to B any more
    for(auto& cable : sm.cables)
      CHECK_FALSE(
          (cable.source().try_find(doc->context()) == a->outlets()[0]
           && cable.sink().try_find(doc->context()) == b->inlets()[0]));
    // C itself stays where it was, unwired
    for(auto* port : c->inlets())
      CHECK(port->cables().empty());

    // One undo takes it all back
    doc->commandStack().undo();
    CHECK(count() == n);
    auto back = sm.cables.find(ab_id);
    REQUIRE(back != sm.cables.end());
    CHECK(back->source().try_find(doc->context()) == a->outlets()[0]);
    CHECK(back->sink().try_find(doc->context()) == b->inlets()[0]);
  });
}
