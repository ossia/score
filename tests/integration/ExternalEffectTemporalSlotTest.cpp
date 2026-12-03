// An LV2 or VST3 process is time-independent, so it goes to the nodal slot when
// added. A score saved before intervals kept a full-view rack gets a temporal
// slot for every process on load, plug-ins included. Closing such a document
// while its interval is shown must not touch a process that was already removed.

#include <Process/ProcessFlags.hpp>
#include <Process/ProcessList.hpp>

#include <Automation/AutomationModel.hpp>
#include <Scenario/Document/BaseScenario/BaseScenario.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>

#include <score/plugins/documentdelegate/DocumentDelegateFactory.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>
#include <core/document/DocumentPresenter.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <QApplication>

#if defined(SCORE_TEST_LV2_BUNDLE)
#include <LV2/ApplicationPlugin.hpp>
#include <LV2/Context.hpp>
#include <LV2/EffectModel.hpp>
#endif
#if defined(SCORE_VST3_EDITED_GAIN)
#include <Vst3/ApplicationPlugin.hpp>
#include <Vst3/EffectModel.hpp>

#include <pluginterfaces/vst/ivstaudioprocessor.h>
#endif

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <catch2/catch_test_macros.hpp>

namespace
{
void dropFullViewRacks(rapidjson::Value& v)
{
  if(v.IsObject())
  {
    v.RemoveMember("FullViewRack");
    for(auto& m : v.GetObject())
      dropFullViewRacks(m.value);
  }
  else if(v.IsArray())
  {
    for(auto& e : v.GetArray())
      dropFullViewRacks(e);
  }
}

QString keyString(const UuidKey<Process::ProcessModel>& k)
{
  return QString::fromLatin1(score::uuids::toByteArray(k.impl()));
}

void closeWithPluginInTemporalSlot(
    const score::GUIApplicationContext& ctx,
    const UuidKey<Process::ProcessModel>& key, const QString& data)
{
  auto* doc = score::test::new_document(ctx);
  REQUIRE(doc);

  // The plug-in first: the interval removes its processes in order, and what
  // goes wrong happens when another process is removed after it.
  auto* plugin = score::test::add_process(*doc, keyString(key), data);
  REQUIRE(plugin);
  REQUIRE(plugin->flags() & Process::ProcessFlags::TimeIndependent);
  const auto pluginId = plugin->id();
  const auto automation
      = keyString(Metadata<ConcreteKey_k, Automation::ProcessModel>::get());
  REQUIRE(score::test::add_process(*doc, automation, {}));
  REQUIRE(score::test::add_process(*doc, automation, {}));

  auto json = readJson(score::test::save_as_json(*doc));
  dropFullViewRacks(json);
  rapidjson::StringBuffer buf;
  rapidjson::Writer<rapidjson::StringBuffer> w{buf};
  json.Accept(w);
  const QByteArray old{buf.GetString(), (int)buf.GetSize()};

  auto& delegates = ctx.interfaces<score::DocumentDelegateList>();
  auto* loaded = ctx.docManager.loadDocument(
      ctx, QStringLiteral("older-score"), old, JSONObject::type(), *delegates.begin());
  REQUIRE(loaded);
  QApplication::processEvents();

  auto& model
      = safe_cast<Scenario::ScenarioDocumentModel&>(loaded->model().modelDelegate());
  auto& itv = model.baseScenario().interval();
  REQUIRE(itv.processes.find(pluginId) != itv.processes.end());

  // The situation this is about: the plug-in in a temporal slot of the full view
  bool temporal = false;
  for(const auto& slot : itv.fullView())
    temporal |= !slot.nodal && slot.process == pluginId;
  REQUIRE(temporal);

  auto* pres = safe_cast<Scenario::ScenarioDocumentPresenter*>(
      loaded->presenter()->presenterDelegate());
  pres->setDisplayedInterval(&itv);
  QApplication::processEvents();

  ctx.docManager.forceCloseDocument(ctx, *loaded);
  ctx.docManager.forceCloseDocument(ctx, *doc);
  QApplication::processEvents();
  SUCCEED();
}
}

#if defined(SCORE_TEST_LV2_BUNDLE)
TEST_CASE(
    "An older score with an LV2 plug-in in a temporal slot closes", "[document][lv2]")
{
  const QString bundle = QString::fromUtf8(SCORE_TEST_LV2_BUNDLE);
  qputenv("LV2_PATH", bundle.toUtf8());
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto& lv2 = ctx.applicationPlugin<LV2::ApplicationPlugin>();
    lv2.lv2_context->loadPlugins();
    LV2::PluginInfo info;
    info.bundle = bundle;
    info.uri = QStringLiteral("urn:score:test:mute");
    info.name = info.uri;
    info.valid = true;
    lv2.setCachedDescriptors({info});

    closeWithPluginInTemporalSlot(
        ctx, Metadata<ConcreteKey_k, LV2::Model>::get(), info.uri);
  });
}
#endif

#if defined(SCORE_VST3_EDITED_GAIN)
TEST_CASE(
    "An older score with a VST3 plug-in in a temporal slot closes", "[document][vst3]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto& plug = ctx.applicationPlugin<vst3::ApplicationPlugin>();
    auto mdl = plug.getModule(SCORE_VST3_EDITED_GAIN);
    REQUIRE(mdl);
    vst3::AvailablePlugin p;
    p.path = QStringLiteral(SCORE_VST3_EDITED_GAIN);
    p.name = QString::fromStdString(mdl->getName());
    QString uid;
    for(const auto& cls : mdl->getFactory().classInfos())
      if(cls.category() == kVstAudioEffectClass)
      {
        p.classInfo.push_back(cls);
        uid = QString::fromStdString(cls.ID().toString());
      }
    p.isValid = true;
    plug.vst_infos = {p};
    REQUIRE(!uid.isEmpty());

    closeWithPluginInTemporalSlot(ctx, Metadata<ConcreteKey_k, vst3::Model>::get(), uid);
  });
}
#endif
