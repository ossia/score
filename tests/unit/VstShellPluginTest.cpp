// The plug-ins of a VST 2 shell, several in one file (lsp-plugins.so,
// WaveShell): each one is listed, created and saved on its own. The shell's
// entry point asks the host which one to create (audioMasterCurrentId, before
// there is any effect); a process is saved with the ID of its plug-in, which
// creates it again when the document is opened.
//
// The fixture (tests/unit/vst-fixtures/ShellPlugin.cpp) holds "Shell One", an
// effect with 1 parameter at 0.25, and "Shell Two", an instrument taking MIDI
// with 3 parameters at 0.5.

#include <Process/Dataflow/Port.hpp>

#include <Media/AudioPluginCache.hpp>
#include <Vst/ApplicationPlugin.hpp>
#include <Vst/Control.hpp>
#include <Vst/EffectModel.hpp>

#include <score/model/EntitySerialization.hpp>
#include <score/plugins/SerializableHelpers.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <QCoreApplication>
#include <QDataStream>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>

#include <memory>

namespace
{
constexpr int32_t one_id = "sSh1"_4c;
constexpr int32_t two_id = "sSh2"_4c;

//! A reply of the scan puppet for the fixture
QJsonObject shellReply()
{
  auto plugin = [](int32_t id, const char* name, int controls, bool synth) {
    return QJsonObject{
        {"UniqueID", id},       {"ShellName", name}, {"Controls", controls},
        {"Author", "score tests"}, {"PrettyName", name}, {"Version", "0"},
        {"Synth", synth}};
  };
  return QJsonObject{
      {"UniqueID", 0},
      {"Shell",
       QJsonArray{plugin(one_id, "Shell One", 1, false),
                  plugin(two_id, "Shell Two", 3, true)}},
      {"Path", "/claimed/path.so"},
      {"Request", 1},
      {"Token", "tok"}};
}

void install(const score::GUIApplicationContext& ctx)
{
  auto& app = ctx.applicationPlugin<vst::ApplicationPlugin>();
  app.vst_infos = vst::parseVstReplies(QStringLiteral(SCORE_VST_SHELL), shellReply());
  REQUIRE(app.vst_infos.size() == 2);
}

using ModelPtr = std::unique_ptr<vst::Model>;

ModelPtr make(int32_t id)
{
  auto m = std::make_unique<vst::Model>(
      TimeVal::fromMsecs(1000), QString::number(id), Id<Process::ProcessModel>{1},
      nullptr);
  REQUIRE(m->fx);
  return m;
}

QByteArray to_json(const vst::Model& m)
{
  return score::marshall<JSONObject>(static_cast<const Process::ProcessModel&>(m))
      .toByteArray();
}

ModelPtr from_json(const QByteArray& json)
{
  const auto doc = readJson(json);
  JSONObject::Deserializer des{doc};
  return std::make_unique<vst::Model>(des, nullptr);
}

int controls(const vst::Model& m)
{
  int n = 0;
  for(auto* p : m.inlets())
    if(qobject_cast<vst::ControlInlet*>(p))
      n++;
  return n;
}
}

TEST_CASE("VST 2: a shell's scan reply lists each of its plug-ins", "[vst][shell]")
{
  const auto infos = vst::parseVstReplies("/usr/lib/vst/shell.so", shellReply());
  REQUIRE(infos.size() == 2);
  for(const auto& i : infos)
  {
    CHECK(i.isValid);
    CHECK(i.inShell);
    // The scanned file, not the one the reply claims
    CHECK(i.path == "/usr/lib/vst/shell.so");
  }
  CHECK(infos[0].uniqueID == one_id);
  CHECK(infos[0].prettyName == "Shell One");
  CHECK(infos[0].controls == 1);
  CHECK(!infos[0].isSynth);
  CHECK(infos[1].uniqueID == two_id);
  CHECK(infos[1].prettyName == "Shell Two");
  CHECK(infos[1].controls == 3);
  CHECK(infos[1].isSynth);

  // A plain plug-in is one entry, named after its file
  const auto plain = vst::parseVstReplies(
      "/usr/lib/vst/plain.so",
      QJsonDocument::fromJson(R"({"UniqueID": 12, "PrettyName": "Plain"})").object());
  REQUIRE(plain.size() == 1);
  CHECK(!plain[0].inShell);
  CHECK(plain[0].prettyName == "plain");

  // A shell none of whose plug-ins could be created
  CHECK(vst::parseVstReplies(
            "/usr/lib/vst/shell.so",
            QJsonDocument::fromJson(R"({"UniqueID": 0, "Shell": []})").object())
            .empty());
}

TEST_CASE("VST 2: each plug-in of a shell is created as itself", "[vst][shell]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    install(ctx);

    auto two = make(two_id);
    CHECK(two->fx->fx->uniqueID == two_id);
    CHECK(two->fx->fx->numParams == 3);
    CHECK(two->takesMidi());
    CHECK(controls(*two) == 3);
    CHECK(two->fx->getParameter(2) == 0.5f);
    CHECK(two->metadata().getLabel() == "Shell Two");
    CHECK(two->effect() == QString::number(two_id));

    // Another one of the same file, at the same time
    auto one = make(one_id);
    CHECK(one->fx->fx->uniqueID == one_id);
    CHECK(one->fx->fx->numParams == 1);
    CHECK(!one->takesMidi());
    CHECK(controls(*one) == 1);
    CHECK(one->fx->getParameter(0) == 0.25f);
    CHECK(one->metadata().getLabel() == "Shell One");

    // The plug-in asks the host which one it is, as a shell's plug-ins do
    CHECK(two->dispatch(effGetPlugCategory) == kPlugCategSynth);
    CHECK(vst::vst_host_callback(two->fx->fx, audioMasterCurrentId, 0, 0, nullptr, 0.f)
          == two_id);

    two.reset();
    one.reset();
    QCoreApplication::processEvents();
  });
}

TEST_CASE(
    "VST 2: a plug-in of a shell saved in a document opens as the same one",
    "[vst][shell]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    install(ctx);

    auto two = make(two_id);
    two->fx->setParameter(1, 0.875f);
    const auto json = to_json(*two);
    two.reset();
    QCoreApplication::processEvents();

    // Its identity in the document is its own ID, not the shell's
    const auto doc = readJson(json);
    REQUIRE(doc.HasMember("EffectId"));
    CHECK(doc["EffectId"].GetInt() == two_id);

    auto again = from_json(json);
    REQUIRE(again->fx);
    CHECK(again->fx->fx->uniqueID == two_id);
    CHECK(again->fx->fx->numParams == 3);
    CHECK(again->fx->getParameter(1) == 0.875f);
    CHECK(again->fx->getParameter(0) == 0.5f);
    CHECK(again->metadata().getLabel() == "Shell Two");

    // Its presets are its own
    const auto preset
        = static_cast<const Process::ProcessModel&>(*again).savePreset();
    CHECK(preset.key.effect == QString::number(two_id));
    again.reset();
    QCoreApplication::processEvents();

    // Without the shell installed, the process keeps what it was saved with
    ctx.applicationPlugin<vst::ApplicationPlugin>().vst_infos.clear();
    auto dead = from_json(json);
    CHECK(!dead->fx);
    const auto resaved = readJson(to_json(*dead));
    CHECK(resaved["EffectId"].GetInt() == two_id);
    REQUIRE(resaved.HasMember("Params"));
    CHECK(resaved["Params"].GetArray()[1].GetDouble() == 0.875);
  });
}

TEST_CASE("VST 2: the scan cache keeps the plug-ins of a shell", "[vst][shell]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    {
      auto infos = vst::parseVstReplies("/usr/lib/vst/shell.so", shellReply());
      vst::saveVstCache(infos);
      const auto loaded = vst::loadVstCache();
      REQUIRE(loaded.size() == 2);
      CHECK(loaded[0].inShell);
      CHECK(loaded[1].inShell);
      CHECK(loaded[1].uniqueID == two_id);
      CHECK(loaded[1].prettyName == "Shell Two");
    }

    // Format 1, as earlier versions saved it: a plug-in they scanned, and a
    // shell they could not, which is to be scanned again
    QByteArray data;
    {
      QDataStream str{&data, QIODevice::WriteOnly};
      str << Media::pluginCacheMagic << quint32(1) << quint32(2);
      auto entry = [&](QString path, QString name, int32_t id, bool valid) {
        QByteArray blob;
        {
          DataStreamReader r{&blob};
          r.stream() << path << name << QString{} << QString{} << id << int32_t(1)
                     << false << valid;
        }
        str << blob;
      };
      entry("/usr/lib/vst/plain.so", "plain", 12, true);
      entry("/usr/lib/vst/shell.so", "invalid", -1, false);
    }
    QSettings{}.setValue("Effect/KnownVST2Cache", data);

    const auto loaded = vst::loadVstCache();
    REQUIRE(loaded.size() == 1);
    CHECK(loaded[0].path == "/usr/lib/vst/plain.so");
    CHECK(loaded[0].prettyName == "plain");
    CHECK(loaded[0].uniqueID == 12);
    CHECK(loaded[0].isValid);
    CHECK(!loaded[0].inShell);

    QSettings{}.remove("Effect/KnownVST2Cache");
  });
}

// The plug-ins known from an earlier scan are kept when the paths are scanned
// again: only the first entry of a file was, so all but one of a shell's
// plug-ins were lost at the next start, and documents using them did not
// open them.
TEST_CASE("VST 2: the plug-ins of a shell stay known when scanning again", "[vst][shell]")
{
#if defined(__APPLE__)
  SKIP("the fixture is a bundle on macOS, which this test does not copy");
#endif
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString name = QFileInfo{QStringLiteral(SCORE_VST_SHELL)}.fileName();
    const QString copy = dir.filePath(name);
    REQUIRE(QFile::copy(QStringLiteral(SCORE_VST_SHELL), copy));
    const QString path = QFileInfo{copy}.canonicalFilePath();

    auto& app = ctx.applicationPlugin<vst::ApplicationPlugin>();
    app.vst_infos = vst::parseVstReplies(path, shellReply());
    REQUIRE(app.vst_infos.size() == 2);

    app.rescanVSTs({dir.path()});
    REQUIRE(app.vst_infos.size() == 2);
    CHECK(app.vst_infos[0].uniqueID == one_id);
    CHECK(app.vst_infos[1].uniqueID == two_id);

    // A file no longer in the paths is forgotten, all its plug-ins with it
    app.rescanVSTs({});
    CHECK(app.vst_infos.empty());
  });
}
