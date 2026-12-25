// The name that the user gives to a script or a plug-in is still there once its
// document is loaded, though its program has a name too.

#include <Process/LoadedName.hpp>
#include <Process/Process.hpp>

#if defined(SCORE_TEST_LV2_BUNDLE)
#include <LV2/ApplicationPlugin.hpp>
#include <LV2/Context.hpp>
#include <LV2/EffectModel.hpp>
#endif
#if defined(SCORE_VST_UNFLAGGED_INSTRUMENT)
#include <Vst/ApplicationPlugin.hpp>
#include <Vst/EffectModel.hpp>
#endif
#if defined(SCORE_VST3_EDITED_GAIN)
#include <Vst3/ApplicationPlugin.hpp>
#include <Vst3/EffectModel.hpp>

#include <pluginterfaces/vst/ivstaudioprocessor.h>
#endif

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

namespace
{
const QString faust_uuid = QStringLiteral("5354c61a-1649-4f59-b952-5c2f1b79c1bd");
const QString js_uuid = QStringLiteral("846a5de5-47f9-46c5-a898-013cb20951d0");
const QString ysfx_uuid = QStringLiteral("cb6b50d3-82c0-4356-a282-317da8b8022f");

template <typename Model>
QString uuidOf()
{
  return QString::fromUtf8(
      score::uuids::toByteArray(Metadata<ConcreteKey_k, Model>::get().impl()));
}

const Process::ProcessModel& theProcess(score::Document& doc, const QString& uuid)
{
  for(auto& p : score::test::base_interval(doc).processes)
    if(score::uuids::toByteArray(p.concreteKey().impl()) == uuid.toUtf8())
      return p;
  FAIL("the process is not in the document");
  throw;
}

void checkNames(
    const score::GUIApplicationContext& ctx, const QString& uuid, const QString& data)
{
  auto doc = score::test::new_document(ctx);
  REQUIRE(doc);
  auto process = score::test::add_process(*doc, uuid, data);
  if(!process)
    SKIP("not in this build");
  REQUIRE(!process->inlets().empty());

  const auto own = process->metadata().getName();
  for(auto loaded :
      {score::test::reload_via_json(ctx, *doc), score::test::reload_via_bytes(ctx, *doc)})
  {
    REQUIRE(loaded);
    CHECK(theProcess(*loaded, uuid).metadata().getName() == own);
  }

  process->metadata().setName("Kick");
  process->metadata().setLabel("The kick");
  for(auto loaded :
      {score::test::reload_via_json(ctx, *doc), score::test::reload_via_bytes(ctx, *doc)})
  {
    REQUIRE(loaded);
    const auto& meta = theProcess(*loaded, uuid).metadata();
    CHECK(meta.getName() == "Kick");
    CHECK(meta.getLabel() == "The kick");
    CHECK(meta.touchedName());
  }
}
}

TEST_CASE("The label of a process without a name is given back", "[integration]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    score::ModelMetadata meta;
    meta.setLabel("The kick");
    {
      const Process::LoadedName loaded{meta};
      meta.setName("Own");
      meta.setLabel("Own");
    }
    CHECK(meta.getName() == "Own");
    CHECK(meta.getLabel() == "The kick");
  });
}

TEST_CASE("A Faust process keeps its name when it is loaded", "[integration][faust]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    checkNames(ctx, faust_uuid, "declare name \"Own name\";\nprocess = _ * 0.5;");
  });
}

TEST_CASE("A JSFX process keeps its name when it is loaded", "[integration][ysfx]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto path = dir.filePath("half.jsfx");
    score::test::write_file(path, "desc:Own name\n@sample\nspl0 *= 0.5;\n");
    checkNames(ctx, ysfx_uuid, path);
  });
}

TEST_CASE("A script kept in a file keeps its name when it is loaded", "[integration][js]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto path = dir.filePath("ownname.js");
    score::test::write_file(
        path, "import Score 1.0\nScript {\n  ValueInlet { id: in1 }\n"
              "  function onTick(oldtime, time, position, offset) { }\n}\n");
    checkNames(ctx, js_uuid, path);
  });
}

#if defined(SCORE_TEST_LV2_BUNDLE)
TEST_CASE("An LV2 process keeps its name when it is loaded", "[integration][lv2]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& lv2 = ctx.applicationPlugin<LV2::ApplicationPlugin>();
    lv2.lv2_context->loadPlugins();
    LV2::PluginInfo info;
    info.bundle = QStringLiteral(SCORE_TEST_LV2_BUNDLE);
    info.uri = QStringLiteral("urn:score:test:patch");
    info.name = info.uri;
    info.valid = true;
    lv2.setCachedDescriptors({info});
    checkNames(ctx, uuidOf<LV2::Model>(), info.uri);
  });
}
#endif

#if defined(SCORE_VST_UNFLAGGED_INSTRUMENT)
TEST_CASE("A VST 2 process keeps its name when it is loaded", "[integration][vst]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    vst::VSTInfo info;
    info.path = QStringLiteral(SCORE_VST_UNFLAGGED_INSTRUMENT);
    info.prettyName = QStringLiteral("Own name");
    info.displayName = QStringLiteral("Own label");
    info.uniqueID = 1;
    info.isValid = true;
    auto& app = ctx.applicationPlugin<vst::ApplicationPlugin>();
    app.vst_infos = {info};
    app.vst_modules.insert({info.uniqueID, nullptr});
    checkNames(ctx, uuidOf<vst::Model>(), QString::number(info.uniqueID));
  });
}
#endif

#if defined(SCORE_VST3_EDITED_GAIN)
TEST_CASE("A VST 3 process keeps its name when it is loaded", "[integration][vst3]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& app = ctx.applicationPlugin<vst3::ApplicationPlugin>();
    auto mdl = app.getModule(SCORE_VST3_EDITED_GAIN);
    REQUIRE(mdl);
    vst3::AvailablePlugin plug;
    plug.path = QStringLiteral(SCORE_VST3_EDITED_GAIN);
    plug.name = QString::fromStdString(mdl->getName());
    plug.isValid = true;
    QString uid;
    for(const auto& cls : mdl->getFactory().classInfos())
      if(cls.category() == kVstAudioEffectClass)
      {
        plug.classInfo.push_back(cls);
        uid = QString::fromStdString(cls.ID().toString());
      }
    REQUIRE(!uid.isEmpty());
    app.vst_infos = {plug};
    checkNames(ctx, uuidOf<vst3::Model>(), uid);
  });
}
#endif
