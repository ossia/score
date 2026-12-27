// A device which gets another name, with what uses its addresses.

#include <State/Expression.hpp>
#include <State/MessageListSerialization.hpp>

#include <Process/Commands/EditPort.hpp>

#include <Explorer/Commands/Update/RenameDevice.hpp>
#include <Explorer/Commands/Update/UpdateDeviceSettings.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Event/SetCondition.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Commands/TimeSync/SetTrigger.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Automation/AutomationModel.hpp>
#if defined(SCORE_TEST_HAS_CLIPS)
#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/Operations.hpp>
#endif
#include <ControlSurface/Commands.hpp>
#include <Messages/MessagesCommands.hpp>
#include <Messages/MessagesEdit.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QRegularExpression>

#include <catch2/catch_all.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Explorer.hpp>
#include <score_test/Process.hpp>

namespace
{
State::AddressAccessor address(const QString& s)
{
  return State::parseAddressAccessor(s).value();
}

State::Expression expression(const QString& s)
{
  return State::parseExpression(s).value();
}

int uses(score::Document& doc, const QString& device)
{
  static const auto count = [](const QString& text, const QRegularExpression& e) {
    int n = 0;
    for(auto it = e.globalMatch(text); it.hasNext(); it.next())
      n++;
    return n;
  };
  return count(
      QString::fromUtf8(score::test::save_as_json(doc)),
      QRegularExpression{QStringLiteral("(?<![a-z])%1:/").arg(device)});
}

struct Renaming
{
  score::Document& doc;
  int asked{};

  bool operator()(const QString& before, const QString& after, bool answer)
  {
    auto& devices = doc.context().plugin<Explorer::DeviceDocumentPlugin>();
    return Explorer::renameDevice(
        doc.context(), before, after,
        [&](const Explorer::DeviceAddresses::Submit& submit) {
      auto settings = devices.list().device(before).settings();
      settings.name = after;
      submit(new Explorer::Command::UpdateDeviceSettings{devices, before, settings});
        },
        [&] {
      asked++;
      return answer;
        });
  }
};
}

TEST_CASE("Everything that uses a device follows its new name", "[explorer][addresses]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto& doc = *score::test::new_document(app);
    const auto& ctx = doc.context();
    score::test::OscExplorer osc{ctx};
    auto& root = score::test::base_interval(doc);
    auto& scenario = score::test::base_scenario(doc);
    CommandDispatcher<> disp{ctx.commandStack};
    Renaming rename{doc};

    CHECK_FALSE(rename("dev", "stage", true));
    CHECK(rename.asked == 0);

    // The name of another device ends with it
    disp.submit(new Scenario::Command::AddMessagesToState{
        score::test::some_state(doc), {{address("mydev:/pad"), 1.f}}});
    CHECK_FALSE(rename("dev", "stage", true));
    CHECK(rename.asked == 0);

    int expected = 0;
    const auto uses_more = [&](const char* what, int n = 1) {
      INFO(what);
      expected += n;
      CHECK(uses(doc, "dev") == expected);
    };

    disp.submit(new Scenario::Command::AddMessagesToState{
        score::test::some_state(doc), {{address("dev:/pad"), 1.f}}});
    CHECK(uses(doc, "dev") >= 0);
    // A state keeps a tree of names, not addresses
    expected = uses(doc, "dev");

    disp.submit(new Scenario::Command::SetCondition{
        *scenario.events.begin(), expression("{ %dev:/on% == true }")});
    uses_more("condition");
    disp.submit(new Scenario::Command::SetTrigger{
        *scenario.timeSyncs.begin(), expression("{ %dev:/pad% > 0.5 }")});
    uses_more("trigger");

    disp.submit(new Scenario::Command::AddScene{root, QStringLiteral("Verse")});
    const auto verse = root.scenes()->scenes[0].id;
    disp.submit(new Scenario::Command::SetSceneTrigger{
        root, verse, expression("{ %dev:/hit% impulse }")});
    uses_more("trigger of a scene");
    disp.submit(new Scenario::Command::SetSceneMessages{
        root, verse, {{address("dev:/count"), 4}}});
    uses_more("message of a scene");

    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, ctx};
      auto proc = m.createProcessInNewSlot(
          root, Metadata<ConcreteKey_k, Messages::ProcessModel>::get(), {});
      m.commit();
      REQUIRE(proc);
      auto& messages = static_cast<Messages::ProcessModel&>(*proc);
      disp.submit(new Messages::EditMessages{
          messages, Messages::addMessages(
                        messages, {{TimeVal::zero(), {address("dev:/pad"), 1.f}, {}}})});
      uses_more("Messages process");
    }
    {
      auto proc = score::test::add_process(
          doc, "3e9672a5-e005-4392-b062-2b0b3b256d54", {});
      REQUIRE(proc);
      disp.submit(new ControlSurface::AddControl{
          ctx, Id<Process::Port>{1}, static_cast<ControlSurface::Model&>(*proc),
          State::Message{address("dev:/pad"), 1.f}});
      uses_more("control surface");
    }
#if defined(SCORE_TEST_HAS_CLIPS)
    {
      auto proc
          = score::test::add_process(doc, "6b1f0f3a-6a0b-4b0e-9d53-3e1b7f0a4c58", {});
      REQUIRE(proc);
      auto& launcher = static_cast<Clips::Launcher::Model&>(*proc);
      Scenario::Command::Macro m{new Clips::Command::EditLauncher, ctx};
      Clips::Launcher::Grid grid{m, launcher};
      const auto [lane, scene] = grid.cell({0, 0});
      const auto id = grid.edit.create(
          launcher, lane, scene, TimeVal::fromMsecs(1000), [&](auto&) {});
      m.submit(new Clips::Command::AddClips{grid.edit.finish()});
      auto& clip = launcher.clips.at(id);
      auto in_clip = m.createProcess(
          clip.content(), Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), {},
          {});
      REQUIRE(in_clip);
      m.submit(new Process::ChangePortAddress{
          *in_clip->outlets()[0], address("dev:/pad")});
      m.commit();
      uses_more("curve in a clip");

      Clips::EditBuilder e{ctx};
      auto p = clip.placement();
      p.launch.trigger = {expression("{ %dev:/1/on/36% impulse }")};
      e.place(clip, p);
      disp.submit(new Clips::Command::SetClipsLaunch{e.finish()});
      uses_more("trigger of a clip");
    }
#endif

    const auto before = score::test::save_as_json(doc);
    const int index = doc.commandStack().currentIndex();

    CHECK_FALSE(rename("dev", "stage", false));
    CHECK(rename.asked == 1);
    CHECK(doc.commandStack().currentIndex() == index);

    CHECK(rename("dev", "stage", true));
    CHECK(doc.commandStack().currentIndex() == index + 1);
    CHECK(uses(doc, "dev") == 0);
    CHECK(uses(doc, "stage") == expected);
    CHECK(osc.devices.list().findDevice("stage"));
    {
      const auto messages = Process::flatten(
          score::test::some_state(doc).messages().rootNode());
      REQUIRE(messages.size() == 2);
      CHECK(ossia::any_of(messages, [](auto& m) {
        return m.address == address("stage:/pad");
      }));
      CHECK(ossia::any_of(messages, [](auto& m) {
        return m.address == address("mydev:/pad");
      }));
    }

    doc.commandStack().undo();
    CHECK((score::test::save_as_json(doc) == before));
    CHECK(osc.devices.list().findDevice("dev"));
  });
}
