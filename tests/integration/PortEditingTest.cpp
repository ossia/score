// The ports of a Nodal process are added, named and removed from its inspector,
// and the cables of an inlet put in order there: each is one command, which the
// blocks of these ports in the patch follow.

#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/ReorderCables.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/Dataflow/UserPorts.hpp>

#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <Inspector/InspectorWidgetList.hpp>
#include <Nodal/Ports.hpp>
#include <Nodal/Process.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QCheckBox>
#include <QDir>
#include <QGraphicsScene>
#include <QLineEdit>
#include <QMenu>
#include <QToolButton>
#include <QVBoxLayout>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>

using Process::PortType;

namespace
{
const QString nodal_uuid = QStringLiteral("f5678806-c431-45c5-ae3a-fae5183380fb");
const auto float_key
    = UuidKey<Process::ProcessModel>{"ee3a50c0-a202-4f51-a26d-be57a939997d"};

void shot(QWidget& w, const QString& name)
{
  if(const auto dir = qEnvironmentVariable("SCORE_TEST_SHOT_DIR"); !dir.isEmpty())
  {
    QDir{}.mkpath(dir);
    w.grab().save(dir + "/" + name + ".png");
  }
}

struct Inspected : QWidget
{
  Inspected(const Process::ProcessModel& p, const score::DocumentContext& ctx)
  {
    auto lay = new QVBoxLayout{this};
    for(auto w : ctx.app.interfaces<Inspector::InspectorWidgetList>().make(ctx, {&p}, this))
      lay->addWidget(w);
    resize(360, 700);
    show();
    score::test::settle();
  }

  template <typename T>
  std::vector<T*> shown(const QString& name) const
  {
    std::vector<T*> res;
    for(auto w : findChildren<T*>(name))
      if(w->isVisibleTo(this))
        res.push_back(w);
    return res;
  }
  template <typename T>
  T& only(const QString& name) const
  {
    const auto all = shown<T>(name);
    REQUIRE(all.size() == 1);
    return *all[0];
  }

  void add(const QString& button, const QString& type)
  {
    auto menu = only<QToolButton>(button).menu();
    REQUIRE(menu);
    for(auto action : menu->actions())
      if(action->text() == type)
      {
        action->trigger();
        score::test::settle();
        return;
      }
    FAIL("no such type of port");
  }
};

QGraphicsScene& scene(score::Document& doc)
{
  auto pr = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(doc);
  REQUIRE(pr);
  return pr->view().scene();
}

//! How many ports the block shows in the patch, -1 if it is not there
int ports_shown(score::Document& doc, const Process::ProcessModel* block)
{
  Process::NodeItem* node{};
  int ports = 0;
  for(auto item : scene(doc).items())
  {
    if(auto n = dynamic_cast<Process::NodeItem*>(item); n && &n->model() == block)
      node = n;
    if(auto p = qgraphicsitem_cast<Dataflow::PortItem*>(item);
       p && block && p->port().parent() == block)
      ports++;
  }
  return node ? ports : -1;
}
}

TEST_CASE("Ports are edited in the inspector", "[integration][inspector][nodal]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto proc = score::test::add_process(*doc, nodal_uuid, {});
    REQUIRE(proc);
    auto& nodal = safe_cast<Nodal::Model&>(*proc);
    auto pr = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(pr);
    auto& root = score::test::base_interval(*doc);
    pr->setDisplayedInterval(&root);
    score::test::run_events_for(100);

    Inspected w{nodal, dc};
    const auto before = stack.currentIndex();
    CHECK(w.shown<QLineEdit>("PortName").empty());

    w.add("AddInput", "MIDI");
    CHECK(stack.currentIndex() == before + 1);
    REQUIRE(nodal.inlets().size() == 2);
    CHECK(nodal.inlets()[1]->type() == PortType::Midi);
    REQUIRE(nodal.portsNode(true));

    auto& name = w.only<QLineEdit>("PortName");
    name.setText("keys");
    Q_EMIT name.editingFinished();
    score::test::settle();
    CHECK(stack.currentIndex() == before + 2);
    CHECK(nodal.inlets()[1]->name() == "keys");
    CHECK(nodal.portsNode(true)->outlets()[0]->name() == "keys");

    w.add("AddOutput", "Texture");
    REQUIRE(nodal.outlets().size() == 2);
    CHECK(w.shown<QLineEdit>("PortName").size() == 2);

    SECTION("Propagate")
    {
      const auto texture = nodal.outlets()[1];
      CHECK_FALSE(texture->propagate());
      // That of the texture is in its drawer
      const auto box = w.findChildren<QCheckBox*>("Propagate");
      REQUIRE(!box.empty());
      box.back()->click();
      score::test::settle();
      CHECK(texture->propagate());
      stack.undo();
      CHECK_FALSE(texture->propagate());
      CHECK_FALSE(box.back()->isChecked());
    }

    SECTION("Removal")
    {
      shot(w, "ports");
      w.shown<QToolButton>("RemovePort").front()->click();
      score::test::settle();
      CHECK(nodal.inlets().size() == 1);
      CHECK(!nodal.portsNode(true));
      CHECK(w.shown<QLineEdit>("PortName").size() == 1);
      stack.undo();
      score::test::settle();
      REQUIRE(nodal.inlets().size() == 2);
      CHECK(nodal.inlets()[1]->name() == "keys");
      CHECK(w.shown<QLineEdit>("PortName").size() == 2);
    }

    SECTION("The blocks in the patch follow")
    {
      score::test::run_events_for(100);
      CHECK(ports_shown(*doc, nodal.portsNode(true)) == 1);
      CHECK(ports_shown(*doc, nodal.portsNode(false)) == 1);
      w.add("AddInput", "Audio");
      score::test::run_events_for(100);
      CHECK(ports_shown(*doc, nodal.portsNode(true)) == 2);
      auto cmd = new Scenario::Command::AddChildProcess{
          nodal, float_key, {}, QPointF{150., 20.}};
      CommandDispatcher<>{dc.commandStack}.submit(cmd);
      pr->setDisplayedProcess(&nodal);
      score::test::run_events_for(200);
      CHECK(ports_shown(*doc, nodal.portsNode(true)) == 2);
      shot(*pr->view().getWidget(), "patch");
    }
  });
}

TEST_CASE("The cables of an inlet are put in order in the inspector", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto float_uuid = QStringLiteral("ee3a50c0-a202-4f51-a26d-be57a939997d");
    auto a = score::test::add_process(*doc, float_uuid, {});
    auto b = score::test::add_process(*doc, float_uuid, {});
    auto to = score::test::add_process(*doc, float_uuid, {});
    REQUIRE(a);
    REQUIRE(b);
    REQUIRE(to);
    auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    auto& inlet = *to->inlets()[0];
    auto link = [&](Process::ProcessModel& from) {
      const auto id = getStrongId(model.cables);
      CommandDispatcher<>{dc.commandStack}.submit(new Dataflow::CreateCable{
          model, id, Process::CableType::ImmediateGlutton, *from.outlets()[0], inlet});
      return &model.cables.at(id);
    };
    const Process::Cable* first = link(*a);
    const Process::Cable* second = link(*b);
    using cables = std::vector<const Process::Cable*>;
    const auto order = [&] {
      cables res;
      for(auto c : Process::orderedCables(inlet, dc))
        res.push_back(c);
      return res;
    };
    REQUIRE(order() == cables{first, second});

    Inspected w{*to, dc};
    for(auto b : w.findChildren<QComboBox*>("From"))
      b->showPopup();
    score::test::settle();
    shot(w, "cables");
    const auto before = doc->commandStack().currentIndex();
    // The rows are from top to bottom, as what is drawn
    auto raise = w.shown<QToolButton>("RaiseCable");
    REQUIRE(raise.size() == 2);
    CHECK(!raise.back()->icon().isNull());
    raise.back()->click();
    score::test::settle();
    CHECK(doc->commandStack().currentIndex() == before + 1);
    CHECK(order() == cables{second, first});

    auto lower = w.shown<QToolButton>("LowerCable");
    REQUIRE(lower.size() == 2);
    lower.front()->click();
    score::test::settle();
    CHECK(order() == cables{first, second});
    doc->commandStack().undo();
    CHECK(order() == cables{second, first});
  });
}
