// A document can use a CLAP plug-in that is not installed: saving it keeps the
// state the plug-in had.

#include <Process/Dataflow/Port.hpp>
#include <Process/Preset.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>

#include <score/model/EntitySerialization.hpp>
#include <score/plugins/SerializableHelpers.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <memory>

namespace
{
constexpr const char* k_saved = R"_({"uuid": "10e8d26d-1d82-4bfc-a9fb-d85ffdf04e5f", "ObjectName": "clap", "id": 3, "Metadata": {"ScriptingName": "Gone", "Comment": "", "Color": "Transparent1", "Label": "Gone", "Touched": true}, "Duration": 10584000000, "Height": 300.0, "StartOffset": 0, "LoopDuration": 10584000000, "Loops": false, "Inlets": [{"uuid": "a1574bb0-cbd4-4c7d-9417-0c25cfd1187b", "ObjectName": "Inlet", "id": 0, "Hidden": false, "Custom": "Audio In", "Exposed": "audio in"}], "Outlets": [], "PluginPath": "/not/installed.clap", "PluginId": "org.ossia.gone", "State": "AQIDBAU="})_";
}

TEST_CASE("the state of a CLAP plug-in that is not installed is saved back", "[clap]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& factories = ctx.interfaces<Process::ProcessFactoryList>();
    const auto json = readJson(QByteArray{k_saved});

    const auto check = [&](const Process::ProcessModel& p) {
      const auto again = readJson(score::marshall<JSONObject>(p).toByteArray());
      for(const char* key : {"State", "PluginPath", "PluginId"})
      {
        INFO(key);
        CHECK(json[key] == again[key]);
      }
      CHECK(p.inlets().size() == 1);
    };

    JSONObject::Deserializer des{json};
    std::unique_ptr<Process::ProcessModel> proc{
        deserialize_interface(factories, des, doc->context(), &doc->model())};
    REQUIRE(proc);
    check(*proc);

    // Undo of its removal, crash recovery
    DataStream::Deserializer bytes{score::marshall<DataStream>(*proc)};
    std::unique_ptr<Process::ProcessModel> copy{
        deserialize_interface(factories, bytes, doc->context(), &doc->model())};
    REQUIRE(copy);
    check(*copy);
  });
}
