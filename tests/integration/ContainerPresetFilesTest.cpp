// The sounds in a track, a launcher, a rack, an effect sequencer, and in one pad or
// lane of them: copied with the preset or named where they are, and found from another
// project. See PresetFilesTest for what is common to all presets.

#include <Effect/EffectLayer.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/ApplicationPlugin.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Preset.hpp>
#include <Process/PresetFiles.hpp>
#include <Process/PresetTree.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Scenario/Application/Drops/DropLayerInInterval.hpp>
#include <Scenario/Application/Drops/DroppedProcesses.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Library/SlotLibraryHandler.hpp>

#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/Operations.hpp>
#include <Clips/Track/Drop.hpp>
#include <Clips/Track/TrackModel.hpp>
#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <EffectSequencer/LaneDrop.hpp>
#include <EffectSequencer/LibraryPreset.hpp>
#include <EffectSequencer/Model.hpp>
#include <JS/Qml/EditContext.hpp>
#include <Library/LibrarySettings.hpp>
#include <Library/PresetItemModel.hpp>
#include <Library/PresetSaving.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Nodal/Process.hpp>
#include <NoteRack/Commands/NoteRackCommands.hpp>
#include <NoteRack/PadDrop.hpp>
#include <NoteRack/Process.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QFile>
#include <QJSEngine>
#include <QMimeData>
#include <QTemporaryDir>
#include <QUrl>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>
#include <score_test/Box.hpp>
#include <score_test/Events.hpp>
#include <score_test/Project.hpp>
#include <score_test/SoundFiles.hpp>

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

TEST_CASE(
    "A layer dropped into a container finds its moved sound", "[files][layer][drop]")
{
  const bool save = GENERATE(false, true);
  CAPTURE(save);
  score::test::run_in_app([save](const score::GUIApplicationContext& ctx) {
    Setup s{ctx};
    const auto* source = score::test::add_process(
        *s.first, score::test::sound_process_uuid, "<PROJECT>:kick.wav");
    REQUIRE(source);
    const auto drag = score::test::process_drag(*source, true);
    const auto read = [](const QString& path) {
      QFile file{path};
      REQUIRE(file.open(QIODevice::ReadOnly));
      return file.readAll();
    };
    const auto bytes = read(s.inside);
    REQUIRE(!bytes.isEmpty());
    const QDir kit{s.root + "/kit"};
    REQUIRE(QDir{}.mkpath(kit.path()));
    if(save)
    {
      REQUIRE(ctx.docManager.currentDocument() == s.first);
      s.settings.setPresetFiles("Copy");
      const auto& handlers = ctx.interfaces<Library::LibraryInterfaceList>();
      auto* handler = handlers.get(Scenario::SlotLibraryHandler::static_concreteKey());
      REQUIRE(handler);
      REQUIRE(handler->onDrop(*drag, -1, -1, kit));
    }
    else
    {
      // Exercise reading a copied kit independently of the library writer.
      auto json = readJson(drag->data(score::mime::layerdata()));
      json.RemoveMember("PID");
      auto layer = jsonToByteArray(json);
      REQUIRE(layer.contains("<PROJECT>:kick.wav"));
      layer.replace("<PROJECT>:kick.wav", "<PRESET>:Drum/kick.wav");
      score::test::write_file(kit.filePath("Drum.layer"), layer);
      score::test::write_file(kit.filePath("Drum/kick.wav"), bytes);
    }
    const auto files = kit.entryList(QDir::Files);
    REQUIRE(files.size() == 1);
    const QFileInfo layer{kit.filePath(files.front())};
    REQUIRE(layer.suffix() == "layer");
    const QString relative = layer.completeBaseName() + "/kick.wav";
    const auto stored = read(layer.filePath());
    const QByteArray token = "<PRESET>:" + relative.toUtf8();
    REQUIRE(stored.contains(token));
    REQUIRE_FALSE(stored.contains("<PROJECT>:kick.wav"));
    const QString moved = s.root + "/moved";
    REQUIRE(QDir{}.rename(kit.path(), moved));
    REQUIRE(score::test::remove_played_file(*s.first, s.inside));
    const QString expected = moved + "/" + relative;
    REQUIRE(read(expected) == bytes);

    // Both the original and the bundled relative path exist in the receiver.
    const QString second = s.root + "/second/";
    score::test::write_wav(second + relative, 0.05, 0x44);
    REQUIRE(read(second + "kick.wav") != bytes);
    REQUIRE(read(second + relative) != bytes);
    ctx.docManager.setCurrentDocument(ctx, s.second);
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(moved + "/" + files.front())});
    const auto& dc = s.second->context();
    auto& stack = s.second->commandStack();
    const auto& cables = dc.model<Scenario::ScenarioDocumentModel>().cables;
    const auto exercise = [&](const auto& items, auto drop, auto check) {
      const auto before = stack.currentIndex();
      const auto connections = cables.size();
      REQUIRE(items.empty());
      drop();
      const auto verify = [&] {
        REQUIRE(stack.currentIndex() == before + 1);
        REQUIRE(items.size() == 1);
        check(*items.begin());
      };
      verify();
      stack.undo();
      REQUIRE(stack.currentIndex() == before);
      CHECK(items.empty());
      CHECK(cables.size() == connections);
      stack.redo();
      verify();
    };
    const auto sound = [&](const QObject& owner) {
      const auto sounds = owner.findChildren<Media::Sound::ProcessModel*>();
      REQUIRE(sounds.size() == 1);
      const auto* p = sounds.front();
      REQUIRE(p->outlet);
      REQUIRE(p->file());
      const auto path = p->file()->absoluteFileName();
      INFO(path.toStdString());
      INFO(expected.toStdString());
      CHECK(path == expected);
      QFile loaded{path};
      const bool correct
          = loaded.open(QIODevice::ReadOnly) && loaded.readAll() == bytes;
      CHECK(correct);
      // Probe the inserted decoder too: a correct filename alone can name empty audio.
      const auto& file = *p->file();
      const bool ready = score::test::wait_until([&] { return file.finishedDecoding(); });
      CHECK(ready);
      if(ready)
      {
        const auto pcm = file.getAudioArray();
        CHECK(pcm.size() == 1);
        if(pcm.size() == 1)
        {
          const auto& samples = pcm.front();
          CHECK_FALSE(samples.empty());
          if(!samples.empty())
            CHECK(
                samples[samples.size() / 2]
                == Catch::Approx(0x1111 / 32768.).margin(0.001));
        }
      }
      return p;
    };
    const auto graph = [&](const Process::ProcessModel* process) {
      const auto* node = qobject_cast<const Nodal::Model*>(process);
      REQUIRE(node);
      const auto& out = *sound(*node)->outlet;
      REQUIRE(out.cables().size() == 1);
      const auto* cable = out.cables().front().try_find(dc);
      REQUIRE(cable);
      CHECK(cable->enabled());
      CHECK(cable->source().try_find(dc) == &out);
      const auto* sink = cable->sink().try_find(dc);
      REQUIRE(sink);
      CHECK(sink->type() == Process::PortType::Audio);
      CHECK(sink->parent() == node->portsNode(false));
    };
    const auto clip = [&](const auto& item) {
      const auto* p = sound(item.content());
      CHECK_FALSE(p->outlet->propagate());
      CHECK(Process::isCabledToOutputs(*p->outlet));
    };

    SECTION("note rack pad")
    {
      auto& rack = make<NoteRack::Model>(*s.second);
      exercise(rack.pads(), [&] {
        NoteRack::dropOnPads(rack, {}, mime, dc);
      }, [&](const auto& pad) { graph(rack.graph(pad)); });
    }
    SECTION("effect sequencer lane")
    {
      auto& seq = make<EffectSequencer::Model>(*s.second);
      exercise(seq.lanes(), [&] {
        EffectSequencer::dropEffects(seq, {}, mime, dc);
      }, [&](const auto& lane) { graph(seq.graph(lane)); });
    }
    SECTION("track")
    {
      auto& track = make<Clips::Track::Model>(*s.second);
      exercise(
          track.clips,
          [&] { REQUIRE(Clips::Track::drop(track, TimeVal::zero(), mime).size() == 1); },
          clip);
    }
    SECTION("launcher cell")
    {
      auto& launcher = make<Clips::Launcher::Model>(*s.second);
      const auto drop = [&] {
        Scenario::Command::Macro m{new Clips::Command::DropInLauncher, dc};
        REQUIRE(Clips::Launcher::drop(m, launcher, {0, 0}, mime).size() == 1);
        m.commit();
      };
      exercise(launcher.clips, drop, clip);
    }
  });
}

TEST_CASE("Each dropped layer has its own folder, but a live drag has none", "[files][layer][drop]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Setup s{ctx};
    const auto& dc = s.first->context();
    const auto* source = score::test::add_process(
        *s.first, score::test::sound_process_uuid, "<PROJECT>:kick.wav");
    REQUIRE(source);
    const QByteArray layer = R"({"Path":[],"Cables":[],"File":"<PRESET>:kick.wav"})";
    score::test::write_file(s.root + "/first/kit.layer", layer);
    score::test::write_file(s.root + "/sounds/kit.layer", layer);
    score::test::write_file(s.root + "/bad.layer", "{");
    score::test::write_file(s.root + "/other.layer", R"({"Path":[]})");
    const auto preset = source->savePreset();
    const QString scp = s.root + "/sound.scp";
    score::test::write_file(scp, preset.toJson());

    QMimeData mime;
    mime.setUrls({
        QUrl::fromLocalFile(s.root + "/sounds/kit.layer"),
        QUrl::fromLocalFile(s.root + "/bad.layer"),
        QUrl::fromLocalFile(scp),
        QUrl::fromLocalFile(s.root + "/missing.layer"),
        QUrl::fromLocalFile(s.root + "/other.layer"),
        QUrl::fromLocalFile(s.root + "/first/kit.layer"),
    });
    const auto files = Scenario::droppedProcesses(mime, dc, {});
    REQUIRE(files.size() == 3);
    REQUIRE(files[0].layer);
    CHECK(JsonValue{(*files[0].layer)["File"]}.toString() == s.outside);
    REQUIRE(files[1].preset);
    CHECK(files[1].preset->path == scp);
    REQUIRE(files[2].layer);
    CHECK(JsonValue{(*files[2].layer)["File"]}.toString() == "<PROJECT>:kick.wav");

    const auto drag = score::test::process_drag(*source, true);
    drag->setUrls(mime.urls());
    const auto live = Scenario::droppedProcesses(*drag, dc, {});
    REQUIRE(live.size() == 1);
    REQUIRE(live.front().layer);
    CHECK(Scenario::draggedFromHere(*live.front().layer, dc) == source);
    drag->setData(score::mime::processpreset(), preset.toMimeData());
    const auto direct = Scenario::droppedProcesses(*drag, dc, {});
    REQUIRE(direct.size() == 1);
    REQUIRE(direct.front().preset);
    CHECK(direct.front().preset->path.isEmpty());
  });
}
