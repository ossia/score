// The sounds in a track, a launcher, a rack, an effect sequencer, and in one pad or
// lane of them: copied with the preset or named where they are, and found from another
// project. See PresetFilesTest for what is common to all presets.

#include <Process/ApplicationPlugin.hpp>
#include <Process/Preset.hpp>
#include <Process/PresetFiles.hpp>
#include <Process/PresetTree.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Track/TrackModel.hpp>
#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <EffectSequencer/LibraryPreset.hpp>
#include <EffectSequencer/Model.hpp>
#include <JS/Qml/EditContext.hpp>
#include <Library/LibrarySettings.hpp>
#include <Library/PresetItemModel.hpp>
#include <Library/PresetSaving.hpp>
#include <NoteRack/Commands/NoteRackCommands.hpp>
#include <NoteRack/Process.hpp>

#include <core/document/Document.hpp>

#include <QJSEngine>
#include <QMimeData>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>
#include <score_test/Project.hpp>

namespace
{
template <typename T>
QString uuid_of()
{
  return QString::fromUtf8(
      score::uuids::toByteArray(Metadata<ConcreteKey_k, T>::get().impl()));
}

template <typename T>
T& make(score::Document& doc)
{
  auto* const p
      = qobject_cast<T*>(score::test::add_process(doc, uuid_of<T>(), {}));
  REQUIRE(p);
  return *p;
}

struct Setup
{
  const score::GUIApplicationContext& ctx;
  QTemporaryDir tmp;
  QString root{score::test::canonical(tmp.path())};
  Library::Settings::Model& settings{ctx.settings<Library::Settings::Model>()};
  QString previous{settings.getRootPath()};
  //! In the project, and elsewhere
  QString inside{root + "/first/kick.wav"};
  QString outside{root + "/sounds/kick.wav"};
  score::Document* first{};
  score::Document* second{};
  Library::PresetItemModel model{ctx, nullptr};

  explicit Setup(const score::GUIApplicationContext& c)
      : ctx{c}
  {
    REQUIRE(tmp.isValid());
    settings.setRootPath(root + "/library");
    ctx.applicationPlugin<Process::ApplicationPlugin>().clearPresets();
    score::test::write_wav(inside, 0.05, 0x11);
    score::test::write_wav(outside, 0.05, 0x22);
    // Not the one to be found
    score::test::write_wav(root + "/second/kick.wav", 0.05, 0x33);
    second = score::test::project_document(ctx, root + "/second");
    first = score::test::project_document(ctx, root + "/first");
  }
  ~Setup()
  {
    settings.setPresetFiles("Ask");
    settings.setRootPath(previous);
  }

  Process::Preset read() const
  {
    const auto& presets = ctx.applicationPlugin<Process::ApplicationPlugin>().presets;
    REQUIRE(presets.size() == 1);
    INFO(presets[0].path.toStdString());
    QFile f{presets[0].path};
    REQUIRE(f.open(QIODevice::ReadOnly));
    const auto written = f.readAll();
    CHECK(written.contains("<PRESET>:"));
    CHECK_FALSE(written.contains("<PROJECT>:"));
    CHECK_FALSE(written.contains(root.toUtf8()));
    auto p = Process::Preset::fromFile(
        ctx.interfaces<Process::ProcessFactoryList>(), presets[0].path);
    REQUIRE(p);
    return *p;
  }

  static QStringList files(const Process::ProcessModel& proc, score::Document& doc)
  {
    QStringList res;
    for(auto& f : Process::presetFiles(proc, score::pathRoots(doc.context())))
      res.push_back(f.path);
    res.sort();
    return res;
  }

  //! What a preset of the two sounds has to give, wherever it is loaded
  QStringList expected(const Process::Preset& p, bool copied) const
  {
    QStringList res{inside, outside};
    if(copied)
      res = {
          p.path.chopped(4) + "/kick (1).wav", QString{p.path.chopped(4) + "/kick.wav"}};
    for(auto& f : res)
      CHECK(QFileInfo::exists(f));
    res.sort();
    return res;
  }

  void script(const QString& code) const
  {
    QJSEngine engine;
    engine.globalObject().setProperty("Score", engine.newQObject(new JS::EditJsContext));
    engine.globalObject().setProperty("inside", inside);
    engine.globalObject().setProperty("outside", outside);
    const auto res = engine.evaluate(code);
    INFO(res.toString().toStdString());
    REQUIRE(!res.isError());
  }
};

template <typename F>
void both_ways(F&& f)
{
  const bool copied = GENERATE(false, true);
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    INFO("copied: " << copied);
    Setup s{ctx};
    s.settings.setPresetFiles(copied ? "Copy" : "Keep");
    f(s, copied);
  });
}

template <typename T>
void whole(Setup& s, const T& from, bool copied)
{
  CHECK(Setup::files(from, *s.first) == QStringList{s.inside, s.outside});
  REQUIRE(s.model.savePreset(from));
  const auto p = s.read();
  auto& to = make<T>(*s.second);
  REQUIRE(Process::loadPreset(to, p, s.second->context()));
  CHECK(Setup::files(to, *s.second) == s.expected(p, copied));
  // In its own project, a file of the project
  auto& again = make<T>(*s.first);
  REQUIRE(Process::loadPreset(again, p, s.first->context()));
  CHECK(Setup::files(again, *s.first) == s.expected(p, copied));
  const Process::ProcessModel& base = again;
  CHECK(base.savePreset().data.contains("<PROJECT>:kick.wav") == !copied);
  // Where it was made, they are the same files still
  CHECK(Setup::files(from, *s.first) == QStringList{s.inside, s.outside});
}

NoteRack::Model& rack(Setup& s)
{
  auto& r = make<NoteRack::Model>(*s.first);
  const auto key
      = UuidKey<Process::ProcessModel>::fromString(score::test::sound_process_uuid);
  REQUIRE(NoteRack::addPad(r, -1, 36, key, "<PROJECT>:kick.wav", s.first->context()));
  REQUIRE(NoteRack::addPad(r, -1, 38, key, s.outside, s.first->context()));
  return r;
}

EffectSequencer::Model& sequencer(Setup& s)
{
  auto& m = make<EffectSequencer::Model>(*s.first);
  const auto key
      = UuidKey<Process::ProcessModel>::fromString(score::test::sound_process_uuid);
  REQUIRE(EffectSequencer::addLane(m, -1, key, "<PROJECT>:kick.wav", s.first->context()));
  REQUIRE(EffectSequencer::addLane(m, -1, key, s.outside, s.first->context()));
  return m;
}

template <typename T>
const T& made_in(score::Document& doc)
{
  for(auto& p : score::test::base_interval(doc).processes)
    if(auto* const t = qobject_cast<const T*>(&p))
      return *t;
  FAIL("not made");
  std::abort();
}
}

TEST_CASE("The sounds of a track's preset", "[presets][files][clips]")
{
  both_ways([](Setup& s, bool copied) {
    s.script(R"JS(
var t = Score.createTrack(Score.rootInterval());
Score.addFile(t, 0, inside);
Score.addFile(t, 5000, outside);
)JS");
    whole(s, made_in<Clips::Track::Model>(*s.first), copied);
  });
}

TEST_CASE("The sounds of a launcher's preset", "[presets][files][clips]")
{
  both_ways([](Setup& s, bool copied) {
    s.script(R"JS(
var l = Score.createLauncher(Score.rootInterval());
Score.addLane(l, 'Drums');
Score.addScene(Score.rootInterval(), 'Verse');
Score.addScene(Score.rootInterval(), 'Chorus');
Score.addFile(l, 0, 0, inside);
Score.addFile(l, 0, 1, outside);
)JS");
    whole(s, made_in<Clips::Launcher::Model>(*s.first), copied);
  });
}

TEST_CASE("The sounds of a rack's preset", "[presets][files][noterack]")
{
  both_ways([](Setup& s, bool copied) { whole(s, rack(s), copied); });
}

TEST_CASE("The sounds of an effect sequencer's preset", "[presets][files][effects]")
{
  both_ways([](Setup& s, bool copied) { whole(s, sequencer(s), copied); });
}

TEST_CASE("The sound of a pad saved in the library", "[presets][files][noterack]")
{
  both_ways([](Setup& s, bool copied) {
    auto& from = rack(s);
    const auto& dc = s.first->context();
    const auto pad = NoteRack::savePad(from, from.pads()[0].id, dc);

    SECTION("from its menu")
    {
      EffectSequencer::saveToLibrary(pad, from, dc);
    }
    SECTION("dragged there")
    {
      s.ctx.docManager.setCurrentDocument(s.ctx, s.first);
      QMimeData mime;
      mime.setData(score::mime::processpreset(), pad.toJson());
      mime.setData(
          Library::PresetItemModel::newPresetMime, Library::newPresetData(from));
      REQUIRE(s.model.dropMimeData(&mime, Qt::CopyAction, -1, -1, {}));
    }

    const auto p = s.read();
    // Only its own
    const QString sound = copied ? QString{p.path.chopped(4) + "/kick.wav"} : s.inside;
    CHECK_FALSE(QFileInfo::exists(p.path.chopped(4) + "/kick (1).wav"));

    auto& to = make<NoteRack::Model>(*s.second);
    Scenario::Command::Macro m{
        new NoteRack::PastePadsMacro, s.second->context()};
    REQUIRE(NoteRack::loadPad(m, to, 0, 40, p));
    m.commit();
    CHECK(Setup::files(to, *s.second) == QStringList{sound});

    Scenario::Command::Macro own{new NoteRack::PastePadsMacro, dc};
    const auto again = NoteRack::loadPad(own, from, 0, 41, p);
    REQUIRE(again);
    own.commit();
    CHECK(
        NoteRack::savePad(from, again, dc).data.contains("<PROJECT>:kick.wav")
        == !copied);
  });
}

TEST_CASE("The sound of an effect lane saved in the library", "[presets][files][effects]")
{
  both_ways([](Setup& s, bool copied) {
    auto& from = sequencer(s);
    const auto& dc = s.first->context();
    EffectSequencer::saveToLibrary(
        EffectSequencer::saveLane(from, from.lanes()[0].id, dc), from, dc);

    const auto p = s.read();
    const QString sound = copied ? QString{p.path.chopped(4) + "/kick.wav"} : s.inside;
    auto& to = make<EffectSequencer::Model>(*s.second);
    REQUIRE(EffectSequencer::loadLane(to, -1, p, s.second->context()));
    CHECK(Setup::files(to, *s.second) == QStringList{sound});

    const auto again = EffectSequencer::loadLane(from, -1, p, dc);
    REQUIRE(again);
    CHECK(
        EffectSequencer::saveLane(from, again, dc).data.contains("<PROJECT>:kick.wav")
        == !copied);
  });
}

TEST_CASE("A pad and a lane named as no file can be", "[presets][files]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Setup s{ctx};
    const auto& dc = s.first->context();
    auto& from = rack(s);
    auto pad = from.pads()[0];
    pad.name = "../Kick/Snare";
    NoteRack::setPad(from, pad, dc);
    EffectSequencer::saveToLibrary(NoteRack::savePad(from, pad.id, dc), from, dc);

    const auto p = s.read();
    CHECK(p.name == "../Kick/Snare");
    CHECK(QFileInfo{p.path}.fileName() == "_._Kick_Snare.scp");
    CHECK(
        QFileInfo{p.path}.absolutePath()
        == s.settings.getUserPresetsPath() + "/" + static_cast<const Process::ProcessModel&>(from).prettyShortName());
  });
}
