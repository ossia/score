// A document can reference a VST that is not installed on this machine: the
// process loads with its saved control ports and no plug-in behind them. Its
// controls still get a slider, which shows the saved value. The
// factory returned no item there, which PortFactory::makeFullItem treats as a
// bug (SCORE_SOFT_ASSERT): a debug build stopped on every such score
// (score-corpus 2026/piranesi).
//
// The slider does not edit it: the state the plug-in was saved with is written
// back as it is, and replaces the controls once the plug-in is installed.

#include <State/Address.hpp>

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/PortListWidget.hpp>
#include <Process/Preset.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Inspector/InspectorLayout.hpp>

#include <score/plugins/SerializableHelpers.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/widgets/DoubleSlider.hpp>

#include <Automation/AutomationModel.hpp>
#include <Dataflow/Commands/EditConnection.hpp>
#include <Inspector/InspectorLayout.hpp>
#include <Vst/Commands.hpp>
#include <Vst/Control.hpp>
#include <Vst/EffectModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/plugins/SerializableHelpers.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/widgets/DoubleSlider.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <QApplication>
#include <QComboBox>
#include <QImage>
#include <QLineEdit>
#include <QPainter>
#include <QStyleOptionGraphicsItem>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Events.hpp>

#include <memory>
#include <vector>

namespace
{
// A VST process as a document saves it, from score-corpus 2026/piranesi.score
// without its plug-in state, and with an effect id no plug-in has.
constexpr const char* k_saved_vst = R"_({"uuid": "be8e6bd3-75f2-4102-8895-8a4eb4ea545a", "ObjectName": "vst", "id": 24, "Metadata": {"ScriptingName": "Glitch2", "Comment": "", "Color": "Transparent1", "Label": "Glitch2", "Touched": true}, "Duration": 10584000000, "Height": 300.0, "StartOffset": 0, "LoopDuration": 10584000000, "Loops": false, "Inlets": [{"uuid": "a1574bb0-cbd4-4c7d-9417-0c25cfd1187b", "ObjectName": "Inlet", "id": 0, "Hidden": false, "Custom": "Audio In", "Exposed": "audio in"}, {"uuid": "e523bc44-8599-4a04-94c1-04ce0d1a692a", "ObjectName": "Inlet", "id": 1, "Hidden": true, "Custom": "MST:Mix", "Exposed": "mst:mix", "FxNum": 1, "Value": 0.25}], "Outlets": [{"uuid": "a1d97535-18ac-444a-8417-0cbc1692d897", "ObjectName": "Outlet", "id": 0, "Hidden": false, "Custom": "Audio Out", "Exposed": "audio out", "GainInlet": {"uuid": "9a13fb32-269a-47bf-99a9-930188c1f19c", "ObjectName": "Inlet", "id": 10000, "Hidden": false, "Custom": "Gain", "Exposed": "gain", "Value": {}, "Init": {}, "Domain": {"Float": {"Min": 0.0, "Max": 1.0}}}, "PanInlet": {"uuid": "9a13fb32-269a-47bf-99a9-930188c1f19c", "ObjectName": "Inlet", "id": 10001, "Hidden": false, "Custom": "Pan", "Exposed": "pan", "Value": {}, "Init": {}, "Domain": {}}, "Gain": 1.0, "Pan": [1.0, 1.0], "Propagate": false}], "EffectId": 1})_";

std::unique_ptr<Process::ProcessModel>
loadMissingVst(const score::GUIApplicationContext& ctx, score::Document& doc)
{
  const auto json = readJson(QByteArray{k_saved_vst});
  JSONObject::Deserializer des{json};
  std::unique_ptr<Process::ProcessModel> proc{deserialize_interface(
      ctx.interfaces<Process::ProcessFactoryList>(), des, doc.context(), &doc.model())};
  REQUIRE(proc != nullptr);
  return proc;
}

Process::ControlInlet* controlOf(const Process::ProcessModel& proc)
{
  for(auto* inlet : proc.inlets())
    if(auto* c = qobject_cast<Process::ControlInlet*>(inlet))
      return c;
  return nullptr;
}
}

TEST_CASE("a control of a VST that is not installed gets a slider", "[vst][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto& dctx = doc->context();

    const auto proc = loadMissingVst(ctx, *doc);
    auto* control = controlOf(*proc);
    REQUIRE(control != nullptr);

    auto* factory = ctx.interfaces<Process::PortFactoryList>().get(control->concreteKey());
    REQUIRE(factory != nullptr);

    QObject context;
    std::unique_ptr<QGraphicsItem> item{
        factory->makeControlItem(*control, dctx, nullptr, &context)};
    REQUIRE(item != nullptr);

    // It draws something: the saved value, with no plug-in to format it.
    const QRectF r = item->boundingRect();
    REQUIRE(r.width() > 0);
    REQUIRE(r.height() > 0);
    QImage img{r.size().toSize(), QImage::Format_ARGB32};
    img.fill(Qt::transparent);
    {
      QPainter p{&img};
      p.translate(-r.topLeft());
      QStyleOptionGraphicsItem opt;
      item->paint(&p, &opt, nullptr);
    }
    bool drawn = false;
    for(int y = 0; y < img.height() && !drawn; y++)
      for(int x = 0; x < img.width() && !drawn; x++)
        drawn = qAlpha(img.pixel(x, y)) != 0;
    CHECK(drawn);
    CHECK_FALSE(item->isEnabled());
  });
}

TEST_CASE(
    "the inspector shows the controls of a VST that is not installed",
    "[vst][inspector][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    const auto proc = loadMissingVst(ctx, *doc);
    auto* control = controlOf(*proc);
    REQUIRE(control != nullptr);

    QWidget window;
    auto lay = new Inspector::Layout{&window};
    Process::PortWidgetSetup::setupInInspector(*control, doc->context(), *lay, &window);

    const auto slider = window.findChild<score::DoubleSlider*>();
    REQUIRE(slider != nullptr);
    CHECK(slider->value() == 0.25);
    CHECK_FALSE(slider->isEnabled());
    control->setValue(0.75f);
    CHECK(slider->value() == 0.75);
  });
}

TEST_CASE(
    "a control of a VST that is not installed is removed and put back",
    "[vst][undo]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto& dctx = doc->context();
    auto& root = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    auto& interval = root.baseInterval();

    auto* vst = qobject_cast<vst::Model*>(loadMissingVst(ctx, *doc).release());
    REQUIRE(vst != nullptr);
    vst->setParent(&interval);
    interval.processes.add(vst);

    const CommandDispatcher<> disp{dctx.commandStack};
    auto* automation = static_cast<Automation::ProcessModel*>(score::test::add_process(
        *doc,
        QString::fromLatin1(score::uuids::toByteArray(
            Metadata<ConcreteKey_k, Automation::ProcessModel>::get().impl())),
        {}));
    REQUIRE(automation != nullptr);
    disp.submit<Dataflow::CreateCable>(
        root, Id<Process::Cable>{1}, Process::CableType::ImmediateGlutton,
        *automation->outlet, *controlOf(*vst));

    const auto saved = [&] {
      return score::marshall<JSONObject>(static_cast<const Process::ProcessModel&>(*vst))
          .toByteArray();
    };
    const auto before = saved();
    const auto id = controlOf(*vst)->id();

    const auto check = [&] {
      auto* control = controlOf(*vst);
      REQUIRE(control != nullptr);
      CHECK(control->id() == id);
      REQUIRE(root.cables.size() == 1);
      CHECK(root.cables.begin()->sink().try_find(dctx) == control);
      CHECK(control->cables().size() == 1);
      CHECK(saved() == before);
    };
    check();

    disp.submit<vst::RemoveControl>(*vst, id);
    for(int i = 0; i < 2; i++)
    {
      CHECK(controlOf(*vst) == nullptr);
      CHECK(root.cables.empty());
      doc->commandStack().undo();
      check();

      // Its slider, a remote control, the end of the execution
      auto* control = controlOf(*vst);
      control->setValue(0.75f);
      CHECK(ossia::convert<float>(control->value()) == 0.75f);
      control->setValue(0.25f);
      vst->resetExecution();
      if(i == 0)
        doc->commandStack().redo();
    }

    // As made while the editor of the plug-in was open, before a crash
    disp.submit<vst::CreateControl>(*vst, 7, 0.5f);
    CHECK(vst->inlets().size() == 3);
    doc->commandStack().undo();
    check();
  });
}

TEST_CASE(
    "the control made before its VST was missing can be undone", "[vst][undo]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto proc = loadMissingVst(ctx, *doc);
    auto* vst = qobject_cast<vst::Model*>(proc.get());
    REQUIRE(vst != nullptr);

    // CreateControl::undo
    vst->removeControl(1);
    CHECK(controlOf(*vst) == nullptr);
  });
}

TEST_CASE(
    "the state of a VST that is not installed is saved back as it was", "[vst][save]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);

    for(const char* state :
        {R"_(, "Program": 5, "Data": "AQIDBAU="})_",
         R"_(, "Program": 5, "Params": [0.125, 0.5, 0.75]})_"})
    {
      INFO(state);
      QByteArray json{k_saved_vst};
      json.chop(1);
      json += state;
      const auto parsed = readJson(json);

      const auto check = [&](const Process::ProcessModel& p) {
        const auto again = readJson(score::marshall<JSONObject>(p).toByteArray());
        for(const char* key : {"Program", "Data", "Params", "EffectId"})
        {
          INFO(key);
          REQUIRE(parsed.HasMember(key) == again.HasMember(key));
          if(parsed.HasMember(key))
            CHECK(parsed[key] == again[key]);
        }
        CHECK(p.inlets().size() == 2);
      };

      auto& factories = ctx.interfaces<Process::ProcessFactoryList>();
      JSONObject::Deserializer des{parsed};
      std::unique_ptr<Process::ProcessModel> proc{
          deserialize_interface(factories, des, doc->context(), &doc->model())};
      REQUIRE(proc != nullptr);
      check(*proc);

      proc->loadPreset(proc->savePreset());
      check(*proc);

      DataStream::Deserializer bytes{score::marshall<DataStream>(*proc)};
      std::unique_ptr<Process::ProcessModel> copy{
          deserialize_interface(factories, bytes, doc->context(), &doc->model())};
      REQUIRE(copy != nullptr);
      check(*copy);
    }
  });
}

TEST_CASE(
    "a VST made again from its command after a crash, without its plug-in, takes no "
    "control",
    "[vst][undo]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto* vst = qobject_cast<vst::Model*>(score::test::add_process(
        *doc,
        QString::fromLatin1(
            score::uuids::toByteArray(Metadata<ConcreteKey_k, vst::Model>::get().impl())),
        "1"));
    REQUIRE(vst != nullptr);
    REQUIRE(vst->inlets().empty());

    const auto size = doc->commandStack().size();
    CommandDispatcher<>{doc->context().commandStack}.submit<vst::CreateControl>(
        *vst, 7, 0.5f);
    CHECK(vst->inlets().empty());
    CHECK(doc->commandStack().size() == size + 1);
    doc->commandStack().undo();
    CHECK(vst->inlets().empty());
    doc->commandStack().redo();
    CHECK(vst->inlets().empty());
  });
}

TEST_CASE("a VST control put back takes its place", "[vst][undo]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto proc = loadMissingVst(ctx, *doc);
    auto* vst = qobject_cast<vst::Model*>(proc.release());
    REQUIRE(vst != nullptr);
    auto& interval
        = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc).baseInterval();
    vst->setParent(&interval);
    interval.processes.add(vst);

    vst->on_addControl(7, 0.5f);
    vst->on_addControl(9, 0.75f);
    const auto order = [&] {
      std::vector<int> res;
      for(auto* in : vst->inlets())
        res.push_back(in->id().val());
      return res;
    };
    const auto before = order();
    REQUIRE(before.size() == 4);

    const CommandDispatcher<> disp{doc->context().commandStack};
    for(std::size_t i = 1; i < before.size(); i++)
    {
      disp.submit<vst::RemoveControl>(*vst, Id<Process::Port>{before[i]});
      CHECK(vst->inlets().size() == 3);
      doc->commandStack().undo();
      CHECK(order() == before);
    }
  });
}

namespace
{
constexpr const char* k_saved_vst3 = R"_({"uuid": "4cc30435-3237-4e94-a79e-1c2bd6b724a1", "ObjectName": "vst3", "id": 25, "Metadata": {"ScriptingName": "Gone", "Comment": "", "Color": "Transparent1", "Label": "Gone", "Touched": true}, "Duration": 10584000000, "Height": 300.0, "StartOffset": 0, "LoopDuration": 10584000000, "Loops": false, "Inlets": [{"uuid": "82b24dd8-fbc0-43a6-adfa-7bb29ca48660", "ObjectName": "Inlet", "id": 1, "Hidden": true, "Custom": "Mix", "Exposed": "mix", "FxNum": 1, "Value": 0.25}], "Outlets": [], "VstPath": "/nowhere/gone.vst3", "ClassName": "Gone", "State": "", "UIState": ""})_";

void checkInspector(
    const score::GUIApplicationContext& ctx, score::Document& doc, const QByteArray& saved)
{
  auto& dctx = doc.context();
  const auto json = readJson(saved);
  JSONObject::Deserializer des{json};
  const std::unique_ptr<Process::ProcessModel> proc{deserialize_interface(
      ctx.interfaces<Process::ProcessFactoryList>(), des, dctx, &doc.model())};
  if(!proc)
    SKIP("this kind of plug-in is not built");
  Process::ControlInlet* control{};
  for(auto* inlet : proc->inlets())
    if(auto* c = qobject_cast<Process::ControlInlet*>(inlet))
      control = c;
  REQUIRE(control);

  QWidget window;
  auto lay = new Inspector::Layout{&window};
  Process::PortWidgetSetup::setupInInspector(*control, dctx, *lay, &window);
  window.resize(500, 200);
  window.show();
  QApplication::processEvents();

  CHECK(window.findChild<score::DoubleSlider*>());
  const auto from = window.findChild<QComboBox*>("From");
  REQUIRE(from);
  CHECK_FALSE(from->isVisibleTo(&window));
  control->setAddress(State::AddressAccessor{State::Address{"dev", {"mix"}}});
  score::test::run_events_for(50);
  CHECK(from->isVisibleTo(&window));
  CHECK(from->currentText() == "dev:/mix");
  CHECK(window.findChild<QLineEdit*>("ScriptName"));
}
}

TEST_CASE("The parameters of plug-ins say where they come from", "[vst][vst3][gui][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    SECTION("VST 2") { checkInspector(ctx, *doc, k_saved_vst); }
    SECTION("VST 3") { checkInspector(ctx, *doc, k_saved_vst3); }
  });
}
