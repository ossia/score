#pragma once

// A document played by the engine buffer by buffer, with what it draws read
// back: that of a process, or that of a window device the ports have for address.

#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/Commands/ReorderCables.hpp>
#include <Process/Dataflow/UserPorts.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Metadata/ChangeElementName.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Device/Protocol/DeviceInterface.hpp>
#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <Gfx/GfxApplicationPlugin.hpp>
#include <Gfx/GfxContext.hpp>
#include <Gfx/GfxExecNode.hpp>
#include <Gfx/GfxParameter.hpp>
#include <Gfx/Graph/BackgroundNode.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Settings/Model.hpp>
#include <Gfx/WindowDevice.hpp>
#include <EffectSequencer/LaneSeam.hpp>
#include <Nodal/Process.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <ossia/detail/flat_set.hpp>
#include <ossia/gfx/texture_parameter.hpp>
#include <ossia/network/generic/generic_device.hpp>

#include <core/command/CommandStack.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <QCoreApplication>

#if defined(SCORE_TEST_CLIPS)
#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Commands/Edit.hpp>
#include <Clips/Commands/Forwarding.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/Operations.hpp>
#include <Clips/Track/Rows.hpp>
#include <Clips/Track/TrackModel.hpp>
#endif

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/EffectSequencer.hpp>
#include <score_test/Gfx.hpp>
#include <score_test/Played.hpp>
#include <score_test/Process.hpp>

using namespace score::test;
using Process::PortType;

namespace
{
const char* const isf_filter = "74ca45ff-92c9-44a0-8f1a-754dea05ee1b";
const char* const cube = "1e923d52-3494-49e8-8698-b001405000da";
const char* const pbr_mesh = "d7a2f5c9-3e8b-4b1d-a6f2-5c8e9d1f3b7a";
const char* const viewer = "e8e99740-31b8-4392-8098-4255759d38a6";
const char* const transform = "7a9f2b41-4d58-4e93-b7c2-0f5d3e8a6b1c";
const char* const model_display = "9ce44e4b-eeb6-4042-bb7f-9d0b28190daf";

QString solid(const char* color)
{
  return QStringLiteral(R"_(/*{ "ISFVSN": "2", "INPUTS": [] }*/
void main() { gl_FragColor = vec4(%1, 1.); }
)_").arg(QString::fromUtf8(color));
}
const QString passthrough = QStringLiteral(R"_(/*{ "ISFVSN": "2",
"INPUTS": [ { "NAME": "image", "TYPE": "image" } ] }*/
void main() { gl_FragColor = IMG_THIS_PIXEL(image); }
)_");

UuidKey<Process::ProcessModel> key(const char* uuid)
{
  return UuidKey<Process::ProcessModel>::fromString(QString::fromUtf8(uuid));
}

template <typename Ports>
auto& of_type(const Ports& ports, PortType t)
{
  for(auto p : ports)
    if(p->type() == t)
      return *p;
  FAIL("no such port");
  throw;
}

//! The device named here has no window: its picture is read back.
const char* const window_name = "Out";

struct Fixture
{
  score::Document& doc;
  Gfx::DocumentPlugin& gfx{doc.context().plugin<Gfx::DocumentPlugin>()};
  std::optional<Played> play;
  score::gfx::BackgroundNode* sink{};
  int32_t sink_id{-1};
  int32_t source_id{-1};

  ~Fixture() { stop(); }

  CommandDispatcher<> commands() { return CommandDispatcher<>{doc.context().commandStack}; }

  Process::Cable& cable(const Process::Port& from, const Process::Port& to)
  {
    auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc);
    const auto id = getStrongId(model.cables);
    commands().submit(new Dataflow::CreateCable{
        model, id, Process::CableType::ImmediateGlutton, from, to});
    return model.cables.at(id);
  }

  Process::ProcessModel& add(const char* uuid, const QString& data = {})
  {
    auto p = add_process(doc, QString::fromUtf8(uuid), data);
    REQUIRE(p);
    return *p;
  }

  Process::Port& add_port(Process::ProcessModel& p, bool input, PortType t)
  {
    auto cmd = p.userPorts()->makeAdd(input, t, {});
    REQUIRE(cmd);
    commands().submit(cmd);
    if(input)
      return *p.inlets().back();
    return *p.outlets().back();
  }

  //! Boxes in a scenario in a box of the main scenario, each with a process.
  struct Boxes
  {
    Scenario::ProcessModel* inner{};
    std::vector<Scenario::IntervalModel*> boxes;
    std::vector<Process::ProcessModel*> processes;
  };
  Boxes nested(const std::vector<std::pair<const char*, QString>>& procs)
  {
    Boxes b;
    auto& outer = base_scenario(doc);
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
    auto& box = m.createIntervalAfter(
        outer, outer.startEvent().states().front(), Scenario::Point{TimeVal::fromMsecs(60000), 0.2});
    auto p = m.createProcessInNewSlot(
        box, Metadata<ConcreteKey_k, Scenario::ProcessModel>::get(), QString{});
    REQUIRE(p);
    b.inner = safe_cast<Scenario::ProcessModel*>(p);
    double y = 0.2;
    for(auto& [uuid, data] : procs)
    {
      auto& state = m.createState(*b.inner, b.inner->startEvent().id(), y);
      auto& itv = m.createIntervalAfter(
          *b.inner, state.id(), Scenario::Point{TimeVal::fromMsecs(50000), y});
      auto proc = m.createProcessInNewSlot(itv, key(uuid), data);
      REQUIRE(proc);
      b.boxes.push_back(&itv);
      b.processes.push_back(proc);
      y += 0.2;
    }
    m.commit();
    return b;
  }

  //! Before start(). Its address is window_name.
  score::gfx::BackgroundNode& add_window()
  {
    auto& plug = doc.context().plugin<Explorer::DeviceDocumentPlugin>();
    Device::DeviceSettings set;
    set.name = window_name;
    set.protocol = Gfx::WindowProtocolFactory::static_concreteKey();
    Gfx::WindowSettings ws;
    ws.mode = Gfx::WindowMode::Single;
    ws.inputWidth = 64;
    ws.inputHeight = 64;
    set.deviceSpecificSettings = QVariant::fromValue(ws);
    commands().submit(new Explorer::Command::LoadDevice{plug, std::move(set)});
    auto dev = plug.list().findDevice(window_name);
    REQUIRE(dev);
    REQUIRE(dev->getDevice());
    auto p = dynamic_cast<Gfx::gfx_parameter_base*>(
        dev->getDevice()->get_root_node().get_parameter());
    REQUIRE(p);
    window = dynamic_cast<score::gfx::BackgroundNode*>(p->node);
    REQUIRE(window);
    return *window;
  }
  void to_window(const Process::Port& port)
  {
    commands().submit(new Process::ChangePortAddress{
        port, State::AddressAccessor{State::Address{window_name, {}}}});
  }
  score::gfx::BackgroundNode* window{};

  void start() { play.emplace(doc); }
  void start(const Process::ProcessModel& shown)
  {
    start();
    auto node = std::make_unique<score::gfx::BackgroundNode>();
    node->shared_readback = std::make_shared<QRhiReadbackResult>();
    node->setSize(QSize{64, 64});
    sink = node.get();
    sink_id = gfx.context.register_node(std::move(node));
    show(shown);
  }

  void stop()
  {
    play.reset();
    sink = nullptr;
    if(sink_id >= 0)
      gfx.context.unregister_node(std::exchange(sink_id, -1));
  }
  void restart(const Process::ProcessModel& shown)
  {
    stop();
    start(shown);
  }

  void show(const Process::ProcessModel& shown)
  {
    auto& out = of_type(shown.outlets(), PortType::Texture);
    auto it = play->plug.context().setup.outlets.find(&out);
    REQUIRE(it != play->plug.context().setup.outlets.end());
    auto n = dynamic_cast<Gfx::gfx_exec_node*>(it->second.first.get());
    REQUIRE(n);
    source_id = n->id;
  }

  void ticks(int n)
  {
    for(int i = 0; i < n; i++)
    {
      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      ossia::audio_tick_state st{};
      gfx.exec.startTick(st);
      play->one_buffer();
      if(sink_id >= 0)
        gfx.exec.setEdge(
            Gfx::port_index{source_id, 0}, Gfx::port_index{sink_id, 0},
            Process::CableType::ImmediateGlutton);
      gfx.exec.endTick(st);
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
      QCoreApplication::processEvents();
    }
  }

  score::test::gfx::ReadbackImage image()
  {
    play->sync();
    ticks(3);
    gfx.context.renderFrames(3);
    return drawn(*(sink ? sink : window));
  }
  static score::test::gfx::ReadbackImage drawn(const score::gfx::BackgroundNode& node)
  {
    const auto& rb = *node.shared_readback;
    score::test::gfx::ReadbackImage img;
    img.width = rb.pixelSize.width();
    img.height = rb.pixelSize.height();
    img.bytes = rb.data;
    return img;
  }

  struct Graph
  {
    ossia::flat_set<const score::gfx::Node*> nodes;
    std::size_t passes{};
    std::size_t renderers{};
  };
  //! What is rendered for the sink
  Graph graph()
  {
    (void)image();
    Graph g;
    auto visit = [&](auto& self, const score::gfx::Node& node) -> void {
      if(!g.nodes.insert(&node).second)
        return;
      for(auto in : node.input)
        for(auto e : in->edges)
        {
          g.passes++;
          self(self, *e->source->node);
        }
    };
    const auto& out = *(sink ? sink : window);
    visit(visit, out);
    REQUIRE(out.renderer());
    g.renderers = out.renderer()->renderers.size();
    return g;
  }

  std::array<int, 3> center()
  {
    const auto img = image();
    REQUIRE(img.valid());
    const auto p = img.at(32, 32);
    return {p[0], p[1], p[2]};
  }
};

using rgb = std::array<int, 3>;
constexpr rgb black{0, 0, 0}, red{255, 0, 0}, green{0, 255, 0}, blue{0, 0, 255};

template <typename F>
void with_document(F f, score::gfx::GraphicsApi api = score::gfx::OpenGL)
{
  std::string skip;
  qputenv("SCORE_FORCE_OFFSCREEN_WINDOW", window_name);
  run_in_gui_app([&](const score::GUIApplicationContext& app) {
    auto& settings = app.settings<Gfx::Settings::Model>();
    settings.setVSync(false);
    const Gfx::Settings::GraphicsApis apis{};
    settings.setGraphicsApi(
        api == score::gfx::Vulkan  ? apis.Vulkan
        : api == score::gfx::Metal ? apis.Metal
        : api == score::gfx::D3D11 ? apis.D3D11
        : api == score::gfx::D3D12 ? apis.D3D12
                                   : apis.OpenGL);
    std::string probed;
    if(!score::test::gfx::probe_api(api, probed))
    {
      skip = std::string("no ") + score::test::gfx::backend_name(api);
      return;
    }
    auto doc = new_document(app);
    REQUIRE(doc);
    Fixture fix{*doc};
    f(fix);
  });
  if(!skip.empty())
    SKIP(skip);
}
}
