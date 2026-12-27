// What several processes, lanes, tracks and pads that have the address of a
// window draw there.

#include "GfxPlayedFixture.hpp"

#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Commands/Interval/SetProcessPosition.hpp>

TEST_CASE("The texture of an effect sequencer goes to the window of its address", "[gfx][effects][window]")
{
  with_document([](Fixture& f) {
    using namespace score::test::effects;
    auto& dc = f.doc.context();
    auto& seq = make(f.doc);
    REQUIRE(addLane(seq, -1, key(isf_filter), QStringLiteral(R"_(/*{ "ISFVSN": "2",
"INPUTS": [ { "NAME": "image", "TYPE": "image" } ] }*/
void main() { gl_FragColor = vec4(IMG_THIS_PIXEL(image).grb, 1.); }
)_"), dc));
    setPattern(seq, dc, pattern(seq, {"1111"}));
    auto& source = f.add(isf_filter, solid("1., 0., 0."));
    f.cable(
        of_type(source.outlets(), PortType::Texture), *seq.inlet(PortType::Texture));

    f.add_window();
    f.to_window(*seq.outlet(PortType::Texture));
    f.start();
    CHECK(f.center() == green);

    f.commands().submit(new Process::SetNodeState{seq, Process::NodeState::Bypassed});
    CHECK(f.center() == red);
    f.doc.commandStack().undo();
    CHECK(f.center() == green);

    f.commands().submit(
        new Process::ChangePortAddress{*seq.outlet(PortType::Texture), {}});
    CHECK(!f.image().valid());
  });
}

#if defined(SCORE_TEST_CLIPS)
TEST_CASE("Lanes that have the address of a window are stacked in their order", "[gfx][clips][window]")
{
  with_document([](Fixture& f) {
    const auto& ctx = f.doc.context();
    auto& stack = f.doc.commandStack();
    f.add_window();
    auto& launcher = static_cast<Clips::Launcher::Model&>(
        f.add("6b1f0f3a-6a0b-4b0e-9d53-3e1b7f0a4c58"));
    std::vector<Id<Clips::LauncherClip>> clips;
    for(auto color : {"1., 0., 0.", "0., 1., 0."})
    {
      Scenario::Command::Macro m{new Clips::Command::EditLauncher, ctx};
      clips.push_back(
          Clips::Launcher::addEmptyClip(m, launcher, {int(clips.size()), 0}).at(0));
      auto& content = launcher.clips.at(clips.back()).content();
      REQUIRE(m.createProcessInNewSlot(content, key(isf_filter), solid(color)));
      Clips::forwardOutlets(m, content);
      m.commit();
    }
    const auto lanes = launcher.lanes();
    for(const auto& lane : lanes)
      f.to_window(*launcher.lanePorts().find(lane.id, PortType::Texture));

    f.start();
    const auto launch = [&] {
      for(const auto& id : clips)
        Clips::Launcher::launch(launcher, {.clip = id, .quantization = 0.});
    };
    launch();
    CHECK(f.center() == green);

    const auto edit = [&](auto f) {
      Clips::EditBuilder edit{ctx};
      f(edit);
      CommandDispatcher<>{ctx.commandStack}.submit(
          new Clips::Command::EditLanes{edit.finish()});
    };
    edit([&](auto& e) { Clips::Launcher::removeLane(e, launcher, lanes[0].id); });
    CHECK(f.center() == green);
    stack.undo();
    launch();
    CHECK(f.center() == green);

    edit([&](auto& e) { Clips::Launcher::moveLane(e, launcher, lanes[1].id, 0); });
    CHECK(f.center() == red);
    stack.undo();
    CHECK(f.center() == green);
  });
}

TEST_CASE("The images of a new lane go where those of the lane before go", "[gfx][clips][window]")
{
  with_document([](Fixture& f) {
    const auto& ctx = f.doc.context();
    auto& stack = f.doc.commandStack();
    f.add_window();
    auto& launcher = static_cast<Clips::Launcher::Model&>(
        f.add("6b1f0f3a-6a0b-4b0e-9d53-3e1b7f0a4c58"));
    const auto add = [&](int lane, const char* color) {
      Scenario::Command::Macro m{new Clips::Command::EditLauncher, ctx};
      const auto id = Clips::Launcher::addEmptyClip(m, launcher, {lane, 0}).at(0);
      auto& content = launcher.clips.at(id).content();
      REQUIRE(m.createProcessInNewSlot(content, key(isf_filter), solid(color)));
      Clips::forwardOutlets(m, content);
      m.commit();
      return id;
    };
    const auto outlet = [&](int lane) {
      return launcher.lanePorts().find(launcher.lanes()[lane].id, PortType::Texture);
    };
    const auto edit = [&](auto f) {
      Clips::EditBuilder edit{ctx};
      f(edit);
      CommandDispatcher<>{ctx.commandStack}.submit(
          new Clips::Command::EditLanes{edit.finish()});
    };

    const auto first = add(0, "1., 0., 0.");
    REQUIRE(outlet(0));
    CHECK(!outlet(0)->address().address.isSet());
    CHECK(outlet(0)->propagate());

    SECTION("nowhere of its own")
    {
      add(1, "0., 1., 0.");
      REQUIRE(outlet(1));
      CHECK(!outlet(1)->address().address.isSet());
      CHECK(outlet(1)->propagate());
    }
    SECTION("the same window")
    {
      f.to_window(*outlet(0));
      // One without images between them
      edit([&](auto& e) { Clips::Launcher::addLane(e, launcher); });
      const auto second = add(2, "0., 1., 0.");
      REQUIRE(outlet(2));
      CHECK(!outlet(1));
      CHECK(outlet(2)->address() == outlet(0)->address());
      CHECK(outlet(2)->propagate() == outlet(0)->propagate());
      const auto address = outlet(0)->address();
      stack.undo();
      stack.redo();
      REQUIRE(outlet(2));
      CHECK(outlet(2)->address() == address);

      f.start();
      Clips::Launcher::launch(launcher, {.clip = first, .quantization = 0.});
      CHECK(f.center() == red);
      Clips::Launcher::launch(launcher, {.clip = second, .quantization = 0.});
      CHECK(f.center() == green);
    }
    SECTION("but not that of a lane after it")
    {
      f.to_window(*outlet(0));
      edit([&](auto& e) { Clips::Launcher::addLane(e, launcher, 0); });
      add(0, "0., 1., 0.");
      REQUIRE(outlet(0));
      CHECK(!outlet(0)->address().address.isSet());
      CHECK(outlet(1)->address().address.isSet());
    }
  });
}
#endif

TEST_CASE("Processes that have the address of a window are stacked in their order", "[gfx][window]")
{
  with_document([](Fixture& f) {
    using namespace score::test::effects;
    auto& stack = f.doc.commandStack();
    auto& interval = base_interval(f.doc);
    f.add_window();

    // From bottom to top: a sequencer and two shaders
    auto& seq = make(f.doc);
    auto& dc = f.doc.context();
    REQUIRE(addLane(seq, -1, key(isf_filter), solid("1., 0., 0."), dc));
    setPattern(seq, dc, pattern(seq, {"1111"}));
    f.to_window(*seq.outlet(PortType::Texture));
    auto& process = f.add(isf_filter, solid("0., 1., 0."));
    f.to_window(of_type(process.outlets(), PortType::Texture));
    auto& top = f.add(isf_filter, solid("0., 0., 1."));
    f.to_window(of_type(top.outlets(), PortType::Texture));

    f.start();
    CHECK(f.center() == blue);

    const auto remove = [&](const Id<Process::ProcessModel>& id) {
      f.commands().submit(new Scenario::Command::RemoveProcessFromInterval{interval, id});
    };
    const auto first = seq.id(), second = process.id(), third = top.id();
    remove(first);
    CHECK(f.center() == blue);
    stack.undo();
    CHECK(f.center() == blue);
    remove(second);
    stack.undo();
    CHECK(f.center() == blue);
    remove(third);
    CHECK(f.center() == green);
    stack.undo();
    CHECK(f.center() == blue);

    f.commands().submit(new Scenario::Command::PutProcessBefore{interval, first, third});
    CHECK(f.center() == green);
    stack.undo();
    CHECK(f.center() == blue);

    // As when it plays from the start
    f.stop();
    f.start();
    CHECK(f.center() == blue);
  });
}
