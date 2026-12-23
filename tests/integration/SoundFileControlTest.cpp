// A file chosen in the File control of a sound process brings its tempo and
// loop with it, in one command: undone, the process is as it was.
#include <Process/Dataflow/ControlWidgets.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>

#include <Media/Commands/ChangeAudioFile.hpp>
#include <Media/Sound/SoundModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Recording.hpp>

#include <memory>

TEST_CASE("A file chosen in the File control is undone with its tempo and loop", "[media][sound][file]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString plain = dir.filePath("plain.wav");
    const QString loop = dir.filePath("drum loop 90bpm.wav");
    score::test::write_ramp_wav(plain, 48000, 48000 * 3);
    score::test::write_ramp_wav(loop, 48000, 48000 * 2);

    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = score::test::base_interval(*doc);
    Media::Sound::ProcessModel* sound{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      sound = static_cast<Media::Sound::ProcessModel*>(m.createProcessInNewSlot(
          root, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), plain));
      m.commit();
    }
    REQUIRE(sound);
    REQUIRE(sound->fileInlet);
    const bool loops = sound->loops();
    const auto loopDuration = sound->loopDuration();
    const auto mode = sound->stretchMode();
    const double tempo = sound->nativeTempo();
    REQUIRE(!loops);
    auto& stack = doc->commandStack();
    const int index = stack.currentIndex();

    // Chosen as the control's widgets do
    WidgetFactory::submitFile(doc->context(), *sound->fileInlet, ossia::value{loop.toStdString()});
    CHECK(stack.currentIndex() == index + 1);
    CHECK(sound->loops());
    CHECK(sound->nativeTempo() == 90.);
    CHECK(sound->loopDuration() != loopDuration);

    // Undone: all of it
    stack.undo();
    CHECK(sound->userFilePath() == plain);
    CHECK(sound->loops() == loops);
    CHECK(sound->loopDuration() == loopDuration);
    CHECK(sound->stretchMode() == mode);
    CHECK(sound->nativeTempo() == tempo);

    // And again
    stack.redo();
    CHECK(sound->loops());
    CHECK(sound->nativeTempo() == 90.);
  });
}

TEST_CASE(
    "Choosing the current sound again preserves edits without reloading",
    "[media][sound][file]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto path = dir.filePath("beat 90bpm.wav");
    score::test::write_ramp_wav(path, 48000, 96000);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    auto* sound = static_cast<Media::Sound::ProcessModel*>(m.createProcessInNewSlot(
        score::test::base_interval(*doc),
        Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), path));
    m.commit();
    REQUIRE(sound);
    sound->setNativeTempo(113.);
    sound->setStretchMode(ossia::audio_stretch_mode::None);
    sound->setLoops(false);
    sound->setStartOffset(TimeVal::fromMsecs(75));
    sound->setLoopDuration(TimeVal::fromMsecs(350));
    int publications = 0;
    QObject observer;
    QObject::connect(sound, &Media::Sound::ProcessModel::fileChanged, &observer, [&] {
      ++publications;
    });
    const QString alias = dir.path() + "/./beat 90bpm.wav";
    for(const auto& choice : {path, alias})
    {
      std::unique_ptr<Media::SetSoundFile> cmd{
          Media::SetSoundFile::make(*sound, choice)};
      CHECK_FALSE(cmd);
      WidgetFactory::submitFile(
          doc->context(), *sound->fileInlet, ossia::value{choice.toStdString()});
      CHECK(sound->userFilePath() == path);
      CHECK(sound->nativeTempo() == 113.);
      CHECK(sound->stretchMode() == ossia::audio_stretch_mode::None);
      CHECK_FALSE(sound->loops());
      CHECK(sound->startOffset() == TimeVal::fromMsecs(75));
      CHECK(sound->loopDuration() == TimeVal::fromMsecs(350));
      CHECK(publications == 0);
    }
  });
}

TEST_CASE(
    "Undo restores a sound even when a shared end prevents resizing",
    "[media][sound][file]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto original = dir.filePath("original.wav");
    const auto replacement = dir.filePath("replacement.wav");
    score::test::write_ramp_wav(original, 48000, 48000 * 10);
    score::test::write_ramp_wav(replacement, 48000, 48000 * 5);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenario = score::test::base_scenario(*doc);
    const auto duration = TimeVal::fromMsecs(10000);
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    auto& a = m.createIntervalAfter(
        scenario, scenario.states.begin()->id(), {duration, 0.3});
    auto [sync, event, start] = m.createDot(scenario, {TimeVal::fromMsecs(8000), 0.7});
    auto& end = m.createState(scenario, scenario.state(a.endState()).eventId(), 0.7);
    auto& b = m.createInterval(scenario, start.id(), end.id());
    auto* sound = static_cast<Media::Sound::ProcessModel*>(m.createProcessInNewSlot(
        a, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), original));
    m.commit();
    REQUIRE(sound);
    sound->setNativeTempo(107.);
    sound->setStartOffset(TimeVal::fromMsecs(125));
    const Path<Media::Sound::ProcessModel> clip{*sound};
    auto& stack = doc->commandStack();
    CommandDispatcher<>{doc->context().commandStack}.submit<Media::ChangeAudioFile>(
        *sound, replacement, doc->context());
    for(int pass = 0; pass < 2; ++pass)
    {
      if(pass)
        stack.redo();
      REQUIRE(a.duration.defaultDuration() == duration);
      REQUIRE(b.duration.defaultDuration() == TimeVal::fromMsecs(2000));
      REQUIRE(clip.find(doc->context()).userFilePath() == replacement);
      stack.undo();
      const auto& restored = clip.find(doc->context());
      CHECK(restored.userFilePath() == original);
      CHECK(restored.nativeTempo() == 107.);
      CHECK(restored.startOffset() == TimeVal::fromMsecs(125));
    }
  });
}

TEST_CASE("A sampler loop survives drop, replacement and undo", "[media][sound][wav]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto write = [&](const QString& name, bool oneShot) {
      const auto path = dir.filePath(name);
      score::test::write_ramp_wav(path, 48000, 48000);
      QFile f{path};
      REQUIRE(f.open(QIODevice::ReadWrite));
      REQUIRE(f.seek(f.size()));
      // Two beats at 120, and a sampler region [12000, 35999] (inclusive).
      QDataStream out{&f};
      out.setByteOrder(QDataStream::LittleEndian);
      out.setFloatingPointPrecision(QDataStream::SinglePrecision);
      out.writeRawData("acid", 4);
      out << quint32(24) << quint32(oneShot) << quint32(0) << quint32(0) << quint32(2)
          << quint16(4) << quint16(4) << 120.f;
      out.writeRawData("smpl", 4);
      out << quint32(60);
      for(int i = 0; i < 7; ++i)
        out << quint32(0);
      out << quint32(1) << quint32(0) << quint32(1) << quint32(0) << quint32(12000)
          << quint32(35999) << quint32(0) << quint32(0);
      const auto riffSize = quint32(f.pos() - 8);
      REQUIRE(f.seek(4));
      out << riffSize;
      REQUIRE(out.status() == QDataStream::Ok);
      return path;
    };
    const auto loop = write("region.wav", false);
    const auto once = write("hit 90bpm.wav", true);
    REQUIRE(Media::probe(loop));
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = score::test::base_interval(*doc);
    Media::Sound::ProcessModel* sound{};
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      sound = static_cast<Media::Sound::ProcessModel*>(m.createProcessInNewSlot(
          root, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), QString{}));
      REQUIRE(sound);
      m.submit(new Media::ChangeAudioFile{*sound, loop, doc->context()});
      m.commit();
    }
    CHECK(sound->loops());
    CHECK(sound->nativeTempo() == 120.);
    CHECK(sound->startOffset() == TimeVal::fromMsecs(250.));
    CHECK(sound->loopDuration() == TimeVal::fromMsecs(500.));
    WidgetFactory::submitFile(
        doc->context(), *sound->fileInlet, ossia::value{once.toStdString()});
    CHECK_FALSE(sound->loops());
    CHECK(sound->stretchMode() == ossia::audio_stretch_mode::None);
    CHECK(sound->startOffset() == TimeVal::zero());
    doc->commandStack().undo();
    CHECK(sound->loops());
    CHECK(sound->startOffset() == TimeVal::fromMsecs(250.));
    CHECK(sound->loopDuration() == TimeVal::fromMsecs(500.));
  });
}

TEST_CASE(
    "Only compatible clips inherit the kit tempo across file changes",
    "[media][sound][tempo]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    REQUIRE(QDir(dir.path()).mkdir("Kit 96 BPM"));
    const auto hit = dir.filePath("Kit 96 BPM/Hat.wav");
    const auto beat = dir.filePath("Kit 96 BPM/Beat.wav");
    const auto named = dir.filePath("Kit 96 BPM/Keys 127.5bpm.wav");
    score::test::write_ramp_wav(hit, 48000, 480);
    score::test::write_ramp_wav(beat, 48000, 120000);
    score::test::write_ramp_wav(named, 48000, 180000);

    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = score::test::base_interval(*doc);
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    auto* sound = static_cast<Media::Sound::ProcessModel*>(m.createProcessInNewSlot(
        root, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), hit));
    m.commit();
    REQUIRE(sound);
    REQUIRE_FALSE(sound->loops());
    const auto replace = [&](const QString& path) {
      WidgetFactory::submitFile(
          doc->context(), *sound->fileInlet, ossia::value{path.toStdString()});
    };
    replace(beat);
    CHECK(sound->loops());
    CHECK(sound->nativeTempo() == 96.);
    CHECK(sound->loopDuration() == TimeVal::fromMsecs(2000.));
    replace(named);
    CHECK(sound->nativeTempo() == 127.5);
    CHECK(sound->loopDuration() == TimeVal::fromMsecs(3984.375));
    doc->commandStack().undo();
    CHECK(sound->nativeTempo() == 96.);
    CHECK(sound->loopDuration() == TimeVal::fromMsecs(2000.));
    doc->commandStack().undo();
    CHECK(sound->userFilePath() == hit);
    CHECK_FALSE(sound->loops());
  });
}

TEST_CASE(
    "File publication and undo expose the complete playback snapshot",
    "[media][sound][file]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto stereo = dir.filePath("stereo 90bpm.wav");
    const auto mono = dir.filePath("hit.wav");
    score::test::write_ramp_wav(mono, 44100, 44100);
    drwav_data_format fmt{drwav_container_riff, DR_WAVE_FORMAT_IEEE_FLOAT, 2, 48000, 32};
    drwav writer{};
    REQUIRE(drwav_init_file_write(&writer, stereo.toStdString().c_str(), &fmt, nullptr));
    const std::vector<float> signal(2 * 96000, .25f);
    REQUIRE(drwav_write_pcm_frames(&writer, 96000, signal.data()) == 96000);
    drwav_uninit(&writer);

    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = score::test::base_interval(*doc);
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    auto* sound = static_cast<Media::Sound::ProcessModel*>(m.createProcessInNewSlot(
        root, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), stereo));
    m.commit();
    REQUIRE(sound);
    sound->setNativeTempo(127.5);
    sound->setStartOffset(TimeVal::fromMsecs(25));
    sound->setLoopDuration(TimeVal::fromMsecs(375));
    const auto mode = sound->stretchMode();
    REQUIRE(mode != ossia::audio_stretch_mode::None);
    QObject observer;
    int publications = 0;
    QString installed = stereo;
    QObject::connect(sound, &Media::Sound::ProcessModel::fileChanged, &observer, [&] {
      ++publications;
      installed = sound->userFilePath();
      const bool old = installed == stereo;
      CHECK(sound->nativeTempo() == (old ? 127.5 : 120.));
      CHECK(sound->stretchMode() == (old ? mode : ossia::audio_stretch_mode::None));
      CHECK(sound->loops() == old);
      CHECK(sound->loopDuration() == TimeVal::fromMsecs(old ? 375 : 1000));
      CHECK(sound->startOffset() == TimeVal::fromMsecs(old ? 25 : 0));
    });
    const auto checkInstalled = [&] { CHECK(installed == sound->userFilePath()); };
    QObject::connect(
        sound, &Media::Sound::ProcessModel::stretchModeChanged, &observer,
        checkInstalled);
    QObject::connect(
        sound, &Media::Sound::ProcessModel::nativeTempoChanged, &observer,
        checkInstalled);
    QObject::connect(
        sound, &Process::ProcessModel::loopsChanged, &observer, checkInstalled);
    QObject::connect(
        sound, &Process::ProcessModel::startOffsetChanged, &observer, checkInstalled);
    QObject::connect(
        sound, &Process::ProcessModel::loopDurationChanged, &observer, checkInstalled);
    auto& stack = doc->commandStack();
    WidgetFactory::submitFile(
        doc->context(), *sound->fileInlet, ossia::value{mono.toStdString()});
    CHECK(sound->loopDuration() == TimeVal::fromMsecs(1000));
    stack.undo();
    stack.redo();
    stack.undo();
    CHECK(publications == 4);
    Media::ChangeAudioFile drop{*sound, mono, doc->context()};
    drop.redo(doc->context());
    drop.undo(doc->context());
    CHECK(publications == 6);
  });
}
