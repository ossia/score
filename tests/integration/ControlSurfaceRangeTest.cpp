// The controls of a Control surface follow the range of their address: what a
// parameter receives while playing, and controls that are removed.
#include "../unit/FakeDeviceProtocol.hpp"

#include <Process/Commands/SetControlValue.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <ControlSurface/Commands.hpp>
#include <ControlSurface/Process.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/ExecutionController.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/domain/domain.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <catch2/catch_all.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

namespace
{
//! A surface, and a device with one parameter whose range goes from 0 to 10
struct Surface
{
  const score::GUIApplicationContext& app;
  score::Document& doc;
  Explorer::DeviceDocumentPlugin& plug{
      doc.context().plugin<Explorer::DeviceDocumentPlugin>()};
  ControlSurface::Model* surface{};
  State::Address address{"dev", {"v"}};

  Surface(const score::GUIApplicationContext& ctx, score::Document& d)
      : app{ctx}
      , doc{d}
  {
    score::test::fake::registerFakeProtocol(ctx);
    submit(new Explorer::Command::LoadDevice{
        plug, Device::Node{score::test::fake::fakeSettings("dev", {}), nullptr}});
    auto& dev = *plug.rootNode().begin();
    REQUIRE(dev.get<Device::DeviceSettings>().name == "dev");

    Device::AddressSettings as;
    as.name = "v";
    as.value = ossia::vec2f{1.f, 1.f};
    as.domain = ossia::make_domain(0.f, 10.f);
    as.ioType = ossia::access_mode::BI;
    plug.updateProxy.addAddress(Device::NodePath{dev}, as, 0);
    REQUIRE(node());

    surface = dynamic_cast<ControlSurface::Model*>(score::test::add_process(
        doc, "3e9672a5-e005-4392-b062-2b0b3b256d54", {}));
    REQUIRE(surface);
  }

  void submit(score::Command* cmd)
  {
    CommandDispatcher<>{doc.context().commandStack}.submit(cmd);
  }

  Device::Node* node() { return Device::try_getNodeFromAddress(plug.rootNode(), address); }

  void setRange(float min, float max)
  {
    auto settings = node()->get<Device::AddressSettings>();
    settings.domain = ossia::make_domain(min, max);
    plug.updateProxy.updateAddress(Device::NodePath{*node()}, settings);
    score::test::settle();
  }

  //! As dropping the address on the surface does
  Id<Process::Port> add(int id)
  {
    submit(new ControlSurface::AddControl{
        doc.context(), Id<Process::Port>{id}, *surface,
        State::Message{State::AddressAccessor{address}, ossia::vec2f{1.f, 1.f}}});
    return Id<Process::Port>{id};
  }

  Process::ControlInlet& control(const Id<Process::Port>& id)
  {
    auto* ctl = dynamic_cast<Process::MultiSlider*>(surface->inlet(id));
    REQUIRE(ctl);
    return *ctl;
  }

  float maxOf(const Id<Process::Port>& id)
  {
    return control(id).domain().get().convert_max<float>();
  }

  //! What the parameter of the device has
  ossia::vec2f received()
  {
    auto* dev = plug.list().findDevice("dev")->getDevice();
    auto* n = ossia::net::find_node(
        dev->get_root_node(), "/" + address.path.front().toStdString());
    REQUIRE(n);
    REQUIRE(n->get_parameter());
    return ossia::convert<ossia::vec2f>(n->get_parameter()->value());
  }

  bool receives(ossia::vec2f v)
  {
    return score::test::wait_until(
        [&] {
      const auto r = received();
      return std::abs(r[0] - v[0]) < 0.001 && std::abs(r[1] - v[1]) < 0.001;
        },
        3000);
  }
};
}

TEST_CASE(
    "the values sent while playing are in the range the parameter has now",
    "[controlsurface][execution]")
{
  const bool added_while_playing = GENERATE(false, true);
  CAPTURE(added_while_playing);
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Surface s{ctx, *doc};
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();

    Id<Process::Port> id;
    if(!added_while_playing)
      id = s.add(1);
    exec.request_play_global(true);
    score::test::run_events_for(300);
    if(added_while_playing)
      id = s.add(1);

    const auto send = [&](ossia::vec2f v) {
      s.submit(new Process::SetControlValue{s.control(id), v});
      INFO("received " << s.received()[0] << ", " << s.received()[1]);
      CHECK(s.receives(v));
    };
    send({7.f, 2.f});
    s.setRange(0.f, 1.f);
    CHECK(s.maxOf(id) == 1.f);
    send({0.7f, 0.2f});
    s.setRange(-20.f, 20.f);
    send({-14.f, 3.f});

    exec.request_stop();
    score::test::run_events_for(300);
  });
}

TEST_CASE(
    "an address changed while playing is the one that receives",
    "[controlsurface][execution]")
{
  const bool added_while_playing = GENERATE(false, true);
  CAPTURE(added_while_playing);
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Surface s{ctx, *doc};
    Device::AddressSettings as;
    as.name = "w";
    as.value = ossia::vec2f{1.f, 1.f};
    as.domain = ossia::make_domain(0.f, 10.f);
    as.ioType = ossia::access_mode::BI;
    s.plug.updateProxy.addAddress(
        Device::NodePath{*s.plug.rootNode().begin()}, as, 0);
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();

    Id<Process::Port> id;
    if(!added_while_playing)
      id = s.add(1);
    exec.request_play_global(true);
    score::test::run_events_for(300);
    if(added_while_playing)
      id = s.add(1);

    const State::Address v{"dev", {"v"}}, w{"dev", {"w"}};
    const auto send = [&](ossia::vec2f x) {
      s.submit(new Process::SetControlValue{s.control(id), x});
      CHECK(s.receives(x));
    };
    send({7.f, 2.f});
    auto* change = s.surface->changeAddresses(
        [&](const State::AddressAccessor&) { return State::AddressAccessor{w}; });
    REQUIRE(change);
    s.submit(change);
    s.address = w;
    send({3.f, 4.f});
    s.address = v;
    CHECK(s.receives({7.f, 2.f}));
    doc->commandStack().undo();
    doc->commandStack().undo();
    send({5.f, 6.f});

    exec.request_stop();
    score::test::run_events_for(300);
  });
}

TEST_CASE(
    "a value set right after its control is added while playing is sent",
    "[controlsurface][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Surface s{ctx, *doc};
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    exec.request_play_global(true);
    score::test::run_events_for(300);

    // Without an event between the two, nor a tick most of the time. As they are
    // added, the list of the controls is moved in memory.
    for(int i = 1; i <= 20; i++)
    {
      const auto id = s.add(i);
      const ossia::vec2f v{i / 4.f, 10.f - i / 4.f};
      s.control(id).setValue(v);
      if(i % 5 == 0)
      {
        INFO("control " << i);
        CHECK(s.receives(v));
      }
    }

    exec.request_stop();
    score::test::run_events_for(300);
  });
}

TEST_CASE(
    "a control taken out of a surface does not follow its address",
    "[controlsurface][undo]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Surface s{ctx, *doc};
    auto& stack = doc->commandStack();
    const auto kept = s.add(1);
    const auto id = s.add(2);

    // Two controls on one address: both follow it
    s.setRange(0.f, 2.f);
    CHECK(s.maxOf(kept) == 2.f);
    CHECK(s.maxOf(id) == 2.f);

    stack.undo();
    REQUIRE(!s.surface->inlet(id));
    s.setRange(0.f, 3.f);
    CHECK(s.maxOf(kept) == 3.f);

    stack.redo();
    s.setRange(0.f, 4.f);
    CHECK(s.maxOf(kept) == 4.f);
    CHECK(s.maxOf(id) == 4.f);

    s.submit(new ControlSurface::RemoveControl{*s.surface, s.control(id)});
    REQUIRE(!s.surface->inlet(id));
    s.setRange(0.f, 5.f);
    CHECK(s.maxOf(kept) == 5.f);

    stack.undo();
    s.setRange(0.f, 6.f);
    CHECK(s.maxOf(kept) == 6.f);
    CHECK(s.maxOf(id) == 6.f);
  });
}
