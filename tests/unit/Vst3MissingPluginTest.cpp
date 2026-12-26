// A document can use a VST3 that is not installed: its controls can be moved, and
// its state is saved back. A preset is refused.

#include <Process/Dataflow/Port.hpp>
#include <Process/Preset.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>

#include <Vst3/Commands.hpp>
#include <Vst3/EffectModel.hpp>

#include <score/model/EntitySerialization.hpp>
#include <score/plugins/SerializableHelpers.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/widgets/Notifications.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <ossia/network/value/value_conversion.hpp>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <memory>

namespace
{
constexpr const char* k_saved = R"_({"uuid": "4cc30435-3237-4e94-a79e-1c2bd6b724a1", "ObjectName": "vst3", "id": 3, "Metadata": {"ScriptingName": "Gone", "Comment": "", "Color": "Transparent1", "Label": "Gone", "Touched": true}, "Duration": 10584000000, "Height": 300.0, "StartOffset": 0, "LoopDuration": 10584000000, "Loops": false, "Inlets": [{"uuid": "a1574bb0-cbd4-4c7d-9417-0c25cfd1187b", "ObjectName": "Inlet", "id": 0, "Hidden": false, "Custom": "Audio In", "Exposed": "audio in"}, {"uuid": "82b24dd8-fbc0-43a6-adfa-7bb29ca48660", "ObjectName": "Inlet", "id": 1, "Hidden": true, "Custom": "Mix", "Exposed": "mix", "FxNum": 1, "Value": 0.25}], "Outlets": [], "UID": "00000000000000000000000000000001", "State": "AQIDBAU=", "UIState": "BgcI"})_";
}

TEST_CASE("a VST3 that is not installed keeps its controls and state", "[vst3]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    const auto json = readJson(QByteArray{k_saved});
    JSONObject::Deserializer des{json};
    std::unique_ptr<Process::ProcessModel> proc{deserialize_interface(
        ctx.interfaces<Process::ProcessFactoryList>(), des, doc->context(),
        &doc->model())};
    REQUIRE(proc);
    REQUIRE(proc->inlets().size() == 2);
    auto* control = qobject_cast<Process::ControlInlet*>(proc->inlets()[1]);
    REQUIRE(control);

    const auto check = [&](float value) {
      CHECK(ossia::convert<float>(control->value()) == value);
      const auto again = readJson(score::marshall<JSONObject>(*proc).toByteArray());
      CHECK(json["State"] == again["State"]);
      CHECK(json["UIState"] == again["UIState"]);
    };
    check(0.25f);
    control->setValue(0.75f);
    check(0.75f);

    // The one of another state, whose controls nobody knows
    auto preset = proc->savePreset();
    check(0.75f);
    preset.data = R"_({"Processor": "CQkJ", "Controller": "CAgI"})_";
    auto& notifications = score::Notifications::instance();
    notifications.clear();
    for(int i = 0; i < 2; i++)
      proc->loadPreset(preset);
    check(0.75f);
    REQUIRE(notifications.active().size() == 1);
    CHECK(notifications.active()[0].content.text.contains("Gone"));
    CHECK(notifications.active()[0].content.kind == score::NotificationKind::Warning);
  });
}

TEST_CASE("a control made before its VST3 was missing can be undone", "[vst3][undo]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    // As made again from its command after a crash
    auto* proc = score::test::add_process(
        *doc, "4cc30435-3237-4e94-a79e-1c2bd6b724a1", "00000000000000000000000000000001");
    REQUIRE(proc);
    REQUIRE(proc->inlets().empty());
    // vst3::Model is not exported: no qobject_cast
    const vst3::CreateControl create{static_cast<vst3::Model&>(*proc), 7};
    for(int i = 0; i < 2; i++)
    {
      create.redo(doc->context());
      CHECK(proc->inlets().empty());
      create.undo(doc->context());
      CHECK(proc->inlets().empty());
    }
  });
}
