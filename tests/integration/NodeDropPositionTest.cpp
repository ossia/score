// What is dropped in the node view, or on one of its cables, lands where it was
// dropped, or in the closest free place when nodes are in the way: presets,
// snippets, layers, addresses, copied nodes.
#include <Device/Node/DeviceNode.hpp>
#include <Device/Node/NodeListMimeSerialization.hpp>
#include <Device/Protocol/DeviceSettings.hpp>

#include <Process/Dataflow/CableItem.hpp>
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/DocumentPlugin.hpp>
#include <Process/Preset.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Effect/EffectLayer.hpp>
#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <Scenario/Application/Menus/ScenarioCopy.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/InsertContentInInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Library/Snippets.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/command/CommandData.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/graphics/widgets/QGraphicsSelectablePixmapToggle.hpp>
#include <score/model/ObjectEditor.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QLineF>
#include <QMimeData>
#include <QTemporaryDir>
#include <QUrl>

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>

using Catch::Approx;

namespace
{
const UuidKey<Process::ProcessModel> lfoKey{"0b1b1816-c33e-4796-a16d-5aab27fe600f"};

QRectF rect(const Process::ProcessModel& p)
{
  return {p.position(), Scenario::nodeFootprint(p)};
}

struct Fixture
{
  score::Document* doc{};
  Scenario::IntervalModel* root{};
  //! The node in the way
  Process::ProcessModel* target{};
  std::vector<Id<Process::ProcessModel>> before;
  int index{};

  explicit Fixture(const score::GUIApplicationContext& ctx)
  {
    doc = score::test::new_document(ctx);
    REQUIRE(doc);
    root = &score::test::base_interval(*doc);
    target = lfo({1000., 1000.});
  }

  Process::ProcessModel* lfo(QPointF pos)
  {
    Scenario::Command::Macro m{
        new Scenario::Command::DropProcessInIntervalMacro, doc->context()};
    auto* proc = m.createProcessInNewSlot(*root, lfoKey, {}, pos);
    m.commit();
    REQUIRE(proc);
    return proc;
  }

  //! On the node in the way, near its top: the closest free place is below it
  QPointF overTop() const { return target->position() + QPointF{0., 5.}; }

  void remember()
  {
    before.clear();
    for(const Process::ProcessModel& p : root->processes)
      before.push_back(p.id());
    index = doc->commandStack().currentIndex();
  }

  void drop(QPointF at, const QMimeData& mime)
  {
    remember();
    REQUIRE(doc->context().app.interfaces<Scenario::IntervalDropHandlerList>().drop(
        doc->context(), *root, at, mime));
  }

  std::vector<const Process::ProcessModel*> added() const
  {
    std::vector<const Process::ProcessModel*> res;
    for(const Process::ProcessModel& p : root->processes)
      if(!ossia::contains(before, p.id()))
        res.push_back(&p);
    return res;
  }

  QRectF addedRect() const
  {
    QRectF r;
    for(const auto* p : added())
      r |= rect(*p);
    return r;
  }

  //! None of the new nodes on another node, one step to undo
  void checkClear()
  {
    for(const auto* p : added())
      for(const Process::ProcessModel& other : root->processes)
        if(&other != p)
          CHECK_FALSE(rect(*p).intersects(rect(other)));
    CHECK(doc->commandStack().currentIndex() == index + 1);
    const auto places = [this] {
      std::vector<std::pair<int32_t, QPointF>> res;
      for(const auto* p : added())
        res.emplace_back(p->id().val(), p->position());
      std::ranges::sort(res, {}, &std::pair<int32_t, QPointF>::first);
      return res;
    };
    const auto dropped = places();
    CHECK(!dropped.empty());
    doc->commandStack().undo();
    CHECK(root->processes.size() == before.size());
    doc->commandStack().redo();
    CHECK(places() == dropped);
  }

  //! What was dropped with overTop() is right below the node in the way
  void checkBelow()
  {
    const QRectF r = addedRect();
    CHECK(r.left() == Approx(overTop().x()));
    CHECK(r.top() == Approx(rect(*target).bottom() + Scenario::nodeVerticalMargin));
    checkClear();
  }
};

void spin()
{
  score::test::settle(20);
}
}

TEST_CASE("A preset dropped in the node view", "[integration][drop][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    QMimeData mime;
    const auto preset = f.target->savePreset().toJson();

    SECTION("from the library")
    {
      mime.setData(score::mime::processpreset(), preset);
      f.drop(f.overTop(), mime);
      REQUIRE(f.added().size() == 1);
      f.checkBelow();

      const QPointF free{-900., -900.};
      f.drop(free, mime);
      REQUIRE(f.added().size() == 1);
      CHECK(f.added().front()->position() == free);
    }

    SECTION("as files, one beside the other")
    {
      QTemporaryDir dir;
      REQUIRE(dir.isValid());
      QList<QUrl> urls;
      for(const char* name : {"a.scp", "b.scp"})
      {
        QFile file{dir.filePath(name)};
        REQUIRE(file.open(QIODevice::WriteOnly));
        file.write(preset);
        urls.push_back(QUrl::fromLocalFile(file.fileName()));
      }
      mime.setUrls(urls);
      f.drop(f.overTop(), mime);
      REQUIRE(f.added().size() == 2);
      f.checkClear();
    }
  });
}

TEST_CASE("A preset dropped on the timeline", "[integration][drop][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    const auto preset = f.target->savePreset().toJson();
    QMimeData mime;
    QTemporaryDir dir;
    REQUIRE(dir.isValid());

    SECTION("from the library")
    {
      mime.setData(score::mime::processpreset(), preset);
    }
    SECTION("as a file")
    {
      QFile file{dir.filePath("a.scp")};
      REQUIRE(file.open(QIODevice::WriteOnly));
      file.write(preset);
      mime.setUrls({QUrl::fromLocalFile(file.fileName())});
    }

    // There is no position in the node view: the node goes where new ones do
    const QPointF automatic = Scenario::newProcessPosition(*f.root);
    f.drop({}, mime);
    REQUIRE(f.added().size() == 1);
    CHECK(f.added().front()->position() == automatic);
    f.checkClear();
  });
}

TEST_CASE("A process dropped on the timeline", "[integration][drop][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    QMimeData mime;
    Process::ProcessData data;
    data.key = lfoKey;
    Mime<Process::ProcessData>::Serializer{mime}.serialize(data);

    // Each one goes where new nodes do, clear of those before it
    for(int i = 0; i < 2; i++)
    {
      const QPointF automatic = Scenario::newProcessPosition(*f.root);
      f.drop({}, mime);
      REQUIRE(f.added().size() == 1);
      CHECK(f.added().front()->position() == automatic);
      f.checkClear();
    }
  });
}

TEST_CASE("A snippet dropped in the node view", "[integration][drop][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto* a = f.lfo({3000., 3000.});
    auto* b = f.lfo({3400., 3100.});
    const QPointF layout = b->position() - a->position();
    JSONReader r;
    r.stream.StartObject();
    Process::copyProcesses(r, {a, b}, f.doc->context());
    r.stream.EndObject();
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto file = Scenario::writeSnippet(r.toByteArray(), dir.path(), "Pair", nullptr);
    REQUIRE(file);

    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(*file)});
    f.drop(f.overTop(), mime);
    const auto nodes = f.added();
    REQUIRE(nodes.size() == 2);

    // Its nodes keep their layout
    const QPointF between = nodes[1]->position() - nodes[0]->position();
    CHECK(std::abs(between.x()) == Approx(std::abs(layout.x())));
    CHECK(std::abs(between.y()) == Approx(std::abs(layout.y())));
    f.checkBelow();
  });
}

TEST_CASE("A layer dropped in the node view", "[integration][drop][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};

    SECTION("moved from another box")
    {
      auto& scenar = score::test::base_scenario(*f.doc);
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, f.doc->context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.4);
      auto& box
          = m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(4000), 0.4});
      const auto* proc = m.createProcessInNewSlot(box, lfoKey, {}, QPointF{7., 7.});
      m.commit();
      REQUIRE(proc);

      // What the header of its slot drags
      JSONReader r;
      r.stream.StartObject();
      Process::copyProcess(r, *proc);
      r.obj["Path"] = score::IDocument::path(*proc);
      r.obj["SlotIndex"] = 0;
      r.obj["View"] = QStringLiteral("Full");
      r.stream.EndObject();
      QMimeData mime;
      mime.setData(score::mime::layerdata(), r.toByteArray());

      f.drop(f.overTop(), mime);
      REQUIRE(f.added().size() == 1);
      f.checkBelow();
    }

    SECTION("copied by the preset button of a node")
    {
      auto* other = f.lfo({3000., 3000.});
      QObject owner;
      auto* button = Process::makePresetButton(*other, f.doc->context(), &owner, nullptr);
      REQUIRE(button);
      QMimeData mime;
      button->createDrag(mime);
      delete button;

      f.drop(f.target->position() + QPointF{20., 5.}, mime);
      REQUIRE(f.added().size() == 1);
      f.checkClear();
    }
  });
}

TEST_CASE("Addresses dropped in the node view", "[integration][drop][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};

    Device::DeviceSettings dev;
    dev.name = "dev";
    Device::Node device{dev, nullptr};
    for(const char* name : {"foo", "bar"})
    {
      Device::AddressSettings s;
      s.name = name;
      s.value = 0.5f;
      s.ioType = ossia::access_mode::BI;
      device.emplace_back(s, &device);
    }
    const Device::NodeList nodes{&device.childAt(0), &device.childAt(1)};
    QMimeData mime;
    Mime<Device::NodeList>::Serializer{mime}.serialize(nodes);

    const QPointF free{-900., -900.};
    f.drop(free, mime);
    const auto added = f.added();
    REQUIRE(added.size() == 2);
    // The first one there, the other against it
    CHECK(ossia::any_of(added, [&](auto* p) { return p->position() == free; }));
    CHECK(f.addedRect().width() < 1000.);
    CHECK(f.addedRect().height() < 1000.);
    f.checkClear();

    f.drop(f.overTop(), mime);
    REQUIRE(f.added().size() == 2);
    f.checkClear();
  });
}

TEST_CASE("A large device dropped in the node view", "[integration][drop][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};

    Device::DeviceSettings dev;
    dev.name = "dev";
    Device::Node device{dev, nullptr};
    constexpr int count = 200;
    for(int i = 0; i < count; i++)
    {
      Device::AddressSettings s;
      s.name = QStringLiteral("a%1").arg(i);
      s.value = 0.5f;
      s.ioType = ossia::access_mode::BI;
      device.emplace_back(s, &device);
    }
    Device::NodeList nodes;
    for(int i = 0; i < count; i++)
      nodes.push_back(&device.childAt(i));
    QMimeData mime;
    Mime<Device::NodeList>::Serializer{mime}.serialize(nodes);

    f.drop(f.overTop(), mime);
    CHECK(f.added().size() == count);
    // All around the drop
    CHECK(f.addedRect().width() < 6000.);
    CHECK(f.addedRect().height() < 6000.);
    f.checkClear();
  });
}

TEST_CASE(
    "An interval paste replays both nodes and their cable as one edit",
    "[integration][drop][nodal][gui][paste]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto& dctx = f.doc->context();
    auto& stack = f.doc->commandStack();
    auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*f.doc);
    auto* sink = f.lfo({2000., 1000.});
    Scenario::Command::Macro wire{new Scenario::Command::DropProcessInIntervalMacro, dctx};
    const auto original = wire.createCable(
        sm, *f.target->outlets()[0], *sink->inlets()[0],
        Process::CableType::ImmediateGlutton).id();
    wire.commit();
    const auto cables = sm.cables.size();
    score::SelectionDispatcher select{dctx.selectionStack};
    select.select(Selection{f.target, sink});
    QMimeData mime;
    SECTION("Paste in the selected interval")
    {
      JSONReader r;
      REQUIRE(Scenario::copySelectedProcesses(r, dctx));
      mime.setData("text/plain", r.toByteArray());
      select.select(*f.root);
      f.remember();
      bool pasted = false;
      for(auto& editor : ctx.interfaces<score::ObjectEditorList>())
        if((pasted = editor.paste({}, nullptr, mime, dctx)))
          break;
      REQUIRE(pasted);
    }
    SECTION("Drag the selection by its preset button")
    {
      QObject owner;
      auto* button = Process::makePresetButton(*f.target, dctx, &owner, nullptr);
      REQUIRE(button);
      button->createDrag(mime);
      delete button;
      REQUIRE(mime.hasFormat(score::mime::processpreset()));
      REQUIRE(mime.hasFormat(score::mime::layerdata()));
      f.drop({3500., 1200.}, mime);
    }

    REQUIRE(stack.currentIndex() == f.index + 1);
    const auto* step = stack.command(f.index);
    REQUIRE(step);
    const auto idsOf = [](const score::Command& step) {
      const auto* macro = dynamic_cast<const Scenario::Command::PasteProcessesMacro*>(&step);
      REQUIRE(macro);
      REQUIRE_FALSE(macro->commands().empty());
      const auto* paste = dynamic_cast<const Scenario::Command::PasteProcessesInInterval*>(
          macro->commands().front());
      REQUIRE(paste);
      return paste->processIds();
    };
    const auto ids = idsOf(*step);
    REQUIRE(ids.size() == 2);
    CHECK(ids[0] != ids[1]);
    for(const auto& id : ids)
      CHECK_FALSE(ossia::contains(f.before, id));
    const auto checkOriginal = [&] {
      const auto& cable = sm.cables.at(original);
      CHECK(&cable.source().find(dctx) == f.target->outlets()[0]);
      CHECK(&cable.sink().find(dctx) == sink->inlets()[0]);
    };
    const auto pastedCable = [&] {
      checkOriginal();
      REQUIRE(f.added().size() == 2);
      REQUIRE(sm.cables.size() == cables + 1);
      const auto& a = f.root->processes.at(ids[0]);
      const auto& b = f.root->processes.at(ids[1]);
      REQUIRE(a.outlets()[0]->cables().size() == 1);
      REQUIRE(b.inlets()[0]->cables().size() == 1);
      const auto& cable = a.outlets()[0]->cables().front().find(dctx);
      CHECK(&cable.source().find(dctx) == a.outlets()[0]);
      CHECK(&cable.sink().find(dctx) == b.inlets()[0]);
      CHECK(&b.inlets()[0]->cables().front().find(dctx) == &cable);
      return cable.id();
    };
    const auto copied = pastedCable();
    CHECK(copied != original);
    const score::CommandData bytes{*step};
    stack.undo();
    CHECK(stack.currentIndex() == f.index);
    CHECK(f.added().empty());
    CHECK(sm.cables.size() == cables);
    checkOriginal();
    std::unique_ptr<score::Command> replay{ctx.components.instantiateUndoCommand(bytes)};
    REQUIRE(replay);
    CHECK(idsOf(*replay) == ids);
    replay->redo(dctx);
    CHECK(pastedCable() == copied);
    replay->undo(dctx);
    CHECK(f.added().empty());
    CHECK(sm.cables.size() == cables);
    checkOriginal();
    stack.redo();
    CHECK(stack.currentIndex() == f.index + 1);
    CHECK(pastedCable() == copied);
  });
}

TEST_CASE("A copy of a folded node dropped in the node view", "[integration][drop][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto* other = f.lfo({3000., 3000.});
    // Large once unfolded: that room is not needed
    other->setSize({900., 700.});
    other->setFoldMode(Process::FoldMode::Folded);
    QObject owner;
    auto* button = Process::makePresetButton(*other, f.doc->context(), &owner, nullptr);
    REQUIRE(button);
    QMimeData mime;
    button->createDrag(mime);
    delete button;

    const QRectF target = rect(*f.target);
    const QPointF at{target.right() + 150., target.center().y()};
    f.drop(at, mime);
    REQUIRE(f.added().size() == 1);
    // Around the size it is drawn at, which the copy gets once it is shown
    const QRectF node{f.added().front()->position(), Scenario::nodeFootprint(*other)};
    CHECK(node.width() < 900.);
    CHECK(QLineF{node.center(), at}.length() < 1.);
    f.checkClear();
  });
}

TEST_CASE(
    "A copy of a wide folded node dropped in a narrow gap",
    "[integration][drop][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto* other = f.lfo({3000., 3000.});
    other->setSize({900., 700.});
    other->setFoldMode(Process::FoldMode::Folded);
    // As a node item with a long title does
    const QSizeF drawn{300., 60.};
    other->setFoldedSize(drawn);
    QObject owner;
    auto* button = Process::makePresetButton(*other, f.doc->context(), &owner, nullptr);
    REQUIRE(button);
    QMimeData mime;
    button->createDrag(mime);
    delete button;

    // Room before the node in the way for the smallest node, not for this one
    const QRectF target = rect(*f.target);
    const QPointF at{target.left() - 60., target.center().y()};
    f.drop(at, mime);
    REQUIRE(f.added().size() == 1);
    const auto* added = f.added().front();
    const QRectF node{added->position(), drawn};
    for(const Process::ProcessModel& p : f.root->processes)
      if(&p != added)
        CHECK_FALSE(node.intersects(rect(p)));
    // Pushed aside, no further than needed
    CHECK(QLineF{node.center(), at}.length() < drawn.width());
    f.checkClear();
  });
}

TEST_CASE("Dropped on the timeline, a node in the way of new ones", "[integration][drop][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    // Room for the smallest node before it, not for a whole one
    f.lfo({150., 50.});
    QMimeData mime;
    SECTION("a process")
    {
      Mime<Process::ProcessData>::Serializer{mime}.serialize(
          Process::ProcessData{lfoKey, {}, {}});
    }
    SECTION("a preset")
    {
      mime.setData(score::mime::processpreset(), f.target->savePreset().toJson());
    }
    f.drop({}, mime);
    REQUIRE(f.added().size() == 1);
    f.checkClear();
  });
}

TEST_CASE("Dropped on a cable of the node view", "[integration][drop][nodal][cable][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto* sink = f.lfo({2000., 1000.});
    auto* presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *f.doc);
    REQUIRE(presenter);
    presenter->setNodalMode(true);
    spin();

    auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*f.doc);
    Process::Cable* cable{};
    {
      Scenario::Command::Macro m{
          new Scenario::Command::DropProcessInIntervalMacro, f.doc->context()};
      cable = &m.createCable(
          sm, *f.target->outlets()[0], *sink->inlets()[0],
          Process::CableType::ImmediateGlutton);
      m.commit();
    }
    spin();
    auto& cables = presenter->context().dataflow.cables();
    const auto it = cables.find(cable);
    REQUIRE(it != cables.end());
    auto* item = it->second;
    REQUIRE(item);

    // Between the two nodes, away from both: a place that is neither beside the
    // source nor the default one
    const QPointF at{1500., 1400.};
    const QGraphicsItem* node = item->source();
    while(node && node->type() != Process::NodeItem::Type)
      node = node->parentItem();
    REQUIRE(node);
    REQUIRE(node->parentItem());
    const QPointF onCable = item->mapFromScene(node->parentItem()->mapToScene(at));

    QMimeData mime;
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    SECTION("a process")
    {
      MimeReader<Process::ProcessData>{mime}.serialize(
          Process::ProcessData{lfoKey, {}, {}});
    }
    SECTION("a preset")
    {
      mime.setData(score::mime::processpreset(), f.target->savePreset().toJson());
    }
    SECTION("a copy of a node")
    {
      QObject owner;
      auto* button = Process::makePresetButton(*sink, f.doc->context(), &owner, nullptr);
      REQUIRE(button);
      button->createDrag(mime);
      delete button;
    }
    SECTION("a snippet")
    {
      JSONReader r;
      r.stream.StartObject();
      Process::copyProcesses(r, {sink}, f.doc->context());
      r.stream.EndObject();
      const auto file
          = Scenario::writeSnippet(r.toByteArray(), dir.path(), "One", nullptr);
      REQUIRE(file);
      mime.setUrls({QUrl::fromLocalFile(*file)});
    }

    f.remember();
    item->dropReceived(onCable, mime);
    spin();

    REQUIRE(f.added().size() == 1);
    const auto* added = f.added().front();
    CHECK(added->position().x() == Approx(at.x()));
    CHECK(added->position().y() == Approx(at.y()));
    // In the cable: from the old source to the node, from the node to the old sink
    REQUIRE(f.target->outlets()[0]->cables().size() == 1);
    REQUIRE(sink->inlets()[0]->cables().size() == 1);
    auto& cableCtx = f.doc->context();
    const auto& in = f.target->outlets()[0]->cables().front().find(cableCtx);
    CHECK(&in.source().find(cableCtx) == f.target->outlets()[0]);
    CHECK(&in.sink().find(cableCtx) == added->inlets()[0]);
    const auto& out = sink->inlets()[0]->cables().front().find(cableCtx);
    CHECK(&out.source().find(cableCtx) == added->outlets()[0]);
    CHECK(&out.sink().find(cableCtx) == sink->inlets()[0]);
    f.checkClear();
  });
}
