// A file chosen in the File control of a sound process brings its tempo and
// loop with it, in one command: undone, the process is as it was.
#include <Process/Dataflow/ControlWidgets.hpp>

#include <Media/Sound/SoundModel.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Recording.hpp>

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
