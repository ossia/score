#include <QApplication>

#include <score_test/Document.hpp>
#include <score_test/Gfx.hpp>

#if defined(SCORE_ACADEMY_HAS_SMCUBE)
#include <Crousti/CpuFilterNode.hpp>
#include <Crousti/GfxNode.hpp>
#include <Crousti/ProcessModel.hpp>

#include <ossia/detail/flicks.hpp>

#include <Academy/Color/Spektrafilm.hpp>
#endif
#if defined(SCORE_ACADEMY_HAS_OCIO)
#include <Process/Commands/SetControlValue.hpp>
#include <Process/Execution/ProcessComponent.hpp>

#include <score/serialization/JSONVisitor.hpp>

#include <Execution/DocumentPlugin.hpp>
#include <Gfx/GfxApplicationPlugin.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/detail/thread.hpp>

#include <score_test/Project.hpp>
#endif

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

namespace
{
using namespace score::test;
using namespace score::test::gfx;

#if defined(SCORE_ACADEMY_HAS_SMCUBE)
// Deliver at the same port indices as the execution node. Unchanged inlets
// must keep their previous values across ticks and render-list rebuilds.
void send(score::gfx::Node& node, int inlet, ossia::value v)
{
  score::gfx::Message m;
  m.node_id = node.nodeId;
  m.input.resize(inlet + 1);
  m.input[inlet] = std::move(v);
  node.process(std::move(m));
}

template <typename T, typename Check>
void render(score::gfx::GraphicsApi api, Check verify, bool composite = false)
{
  bool skip{};
  std::string error;
  run_in_gui_app([&](const score::GUIApplicationContext& app) {
    auto* doc = new_document(app);
    if(!doc)
    {
      error = "No document";
      return;
    }
    const auto& ctx = doc->context();
    oscr::ProcessModel<T> model(
        TimeVal::fromMsecs(1000), Id<Process::ProcessModel>{1}, ctx, nullptr);
    GfxPipeline p;
    const auto n = p.addNode(
        std::make_unique<oscr::GfxNode<T>>(
            model, std::weak_ptr<Execution::ExecutionCommandQueue>{},
            Gfx::exec_controls{}, 1, ctx));
    const auto src = p.addIsf(
        composite ? QStringLiteral(GFX_TEST_CORPUS_DIR "/alpha-straight-red.fs")
                  : QStringLiteral(GFX_TEST_CORPUS_DIR "/isf-solid-color-opaque.fs"));
    if(n < 0 || src < 0)
    {
      error = "Cannot build nodes: " + p.error();
      return;
    }
    auto* out = p.imageOut(src, 0);
    auto* in = nth_image_input(*p.node(n), 0);
    p.wire(out, in);
    const auto sink = p.addSink({96, 64});
    if(composite)
    {
      const auto green
          = p.addIsf(QStringLiteral(GFX_TEST_CORPUS_DIR "/alpha-straight-green.fs"));
      const auto view
          = p.addIsf(QStringLiteral(GFX_TEST_CORPUS_DIR "/alpha-opaque-view.fs"));
      if(green < 0 || view < 0)
      {
        error = "Cannot build composite fixture: " + p.error();
        return;
      }
      p.wire(p.imageOut(green, 0), in);
      p.wire(p.nodeImageOut(n), p.imageIn(view, 0));
      p.wire(p.imageOut(view, 0), p.sinkInput(sink));
    }
    else
      p.wire(p.nodeImageOut(n), p.sinkInput(sink));
    if(!p.create(api))
    {
      skip = p.skipped();
      error = skip ? p.skipReason() : "Cannot create graph: " + p.error();
      return;
    }
    // Finish shader preparation without enabling the step clock: playback
    // must use the execution messages, not synthetic frame dates.
    auto& node = static_cast<oscr::GfxNode<T>&>(*p.node(n));
    node.drainWorker(true);
    verify(p, node, sink, out, in);
    error = p.error();
  });
  if(skip)
    SKIP(error);
  REQUIRE(error.empty());
}

TEST_CASE("Spektrafilm respects coverage of composited image cables", "[gfx][academy]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  ReadbackImage bypass, grade;
  render<Academy::Spektrafilm>(
      api, [&](GfxPipeline& p, auto& node, int sink, auto*, auto*) {
    send(node, 11, true); // the input render target stores premultiplied RGBA
    send(node, 10, 0.f);
    p.render(3);
    bypass = p.readback(sink);
    send(node, 10, 1.f);
    send(node, 5, 6.f);
    send(node, 21, 1.f);
    p.render(2);
    grade = p.readback(sink);
  }, true);
  REQUIRE(bypass.valid());
  REQUIRE(grade.valid());
  // Half-green over half-red, with a transparent background.
  // View the stored RGB at left and coverage at right before the opaque sink.
  const auto pixel = bypass.at(24, 32);
  CHECK(std::abs(int(pixel[0]) - 64) <= 2);
  CHECK(std::abs(int(pixel[1]) - 128) <= 2);
  CHECK(pixel[2] == 0);
  CHECK(std::abs(int(bypass.at(72, 32)[0]) - 191) <= 2);
  CHECK(grade.at(72, 32) == bypass.at(72, 32));
  CHECK(grade.at(24, 32) != pixel);
}

TEST_CASE(
    "Spektrafilm delivers film, exposure and animated grain to the sink",
    "[gfx][academy]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  ReadbackImage original, film, bright, fixed, fixed2, a, b;
  ReadbackImage next, next2, sought, disconnected, reconnected, resized;
  ReadbackImage print, print2, shimmer, shimmer2, restored;
  render<Academy::Spektrafilm>(
      api, [&](GfxPipeline& p, auto& node, int sink, auto* out, auto* in) {
    auto read = [&] {
      p.render(1);
      return p.readback(sink);
    };
    send(node, 10, 0.f);
    p.render(2);
    original = read();
    send(node, 10, 1.f);
    film = read();
    send(node, 3, 2.f);
    bright = read();
    // Resolve grain even on a thumbnail-sized 8-bit sink. Two ticks at the
    // same 24-fps film time should only differ after enabling the switch.
    send(node, 14, 8.f);
    send(node, 8, 4.f);
    send(node, 7, 4.f);
    // GfxPipeline::render sends its own frame number as the date. Pump the
    // same execution messages with actual flick dates instead, including
    // 5/24 s, whose float representation lies just below the boundary.
    constexpr int second = ossia::flicks_per_second<int>;
    constexpr int frame = second / 24;
    auto at = [&](int date) {
      pump_frame({&node}, {p.sink(sink)}, date, second);
      return p.readback(sink);
    };
    fixed = at(4 * frame);
    fixed2 = at(4 * frame + 3 * frame / 4);
    next = at(5 * frame);
    next2 = at(5 * frame + frame / 4);
    sought = at(4 * frame);
    send(node, 25, true);
    a = at(4 * frame);
    b = at(4 * frame);
    send(node, 7, 0.f);
    send(node, 17, 3.f);
    send(node, 18, 1.f);
    print = read();
    print2 = read();
    send(node, 25, false);
    send(node, 26, true);
    shimmer = read();
    shimmer2 = read();
    send(node, 26, false);
    restored = read();
    send(node, 17, 0.f);
    p.removeEdgeIncremental(out, in);
    disconnected = read();
    p.addEdgeIncremental(out, in);
    node.drainWorker(true);
    reconnected = read();
    p.resizeSink(sink, {127, 85});
    node.drainWorker(true);
    p.render(2);
    resized = read();
  });
  for(const auto* im : {&original, &film, &bright, &fixed, &fixed2, &a, &b, &resized})
    REQUIRE(im->valid());
  const auto rgb = original.center();
  CHECK(std::abs(int(rgb[0]) - 64) <= 1);
  CHECK(std::abs(int(rgb[1]) - 128) <= 1);
  CHECK(std::abs(int(rgb[2]) - 191) <= 1);
  CHECK(rgb[3] == 255);
  CHECK(film.center() != rgb);
  CHECK(film.center()[1] > 30);
  CHECK(bright.center()[1] > film.center()[1] + 10);
  CHECK((fixed.bytes != bright.bytes));
  CHECK((fixed.bytes == fixed2.bytes));
  for(const auto* im : {&next, &next2, &sought})
    REQUIRE(im->valid());
  CHECK((fixed.bytes != next.bytes));
  CHECK((next.bytes == next2.bytes));
  CHECK((sought.bytes == fixed.bytes));
  CHECK((a.bytes != b.bytes));
  for(const auto* im : {&print, &print2, &shimmer, &shimmer2, &restored})
    REQUIRE(im->valid());
  CHECK((print.bytes != bright.bytes));
  CHECK((print.bytes == print2.bytes));
  CHECK((shimmer.bytes != shimmer2.bytes));
  CHECK((restored.bytes == print.bytes));
  REQUIRE(disconnected.valid());
  REQUIRE(reconnected.valid());
  CHECK((disconnected.bytes != restored.bytes));
  CHECK((disconnected.bytes != bright.bytes));
  CHECK((reconnected.bytes == bright.bytes));
  CHECK(resized.width == 127);
  CHECK(resized.height == 85);
  CHECK(resized.center() == bright.center());
}
#endif

#if defined(SCORE_ACADEMY_HAS_OCIO)
TEST_CASE(
    "OCIO applies an edited destination and keeps its unlisted alias", "[gfx][academy]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  run_in_gui_app([&](const score::GUIApplicationContext& app) {
    auto& settings = app.settings<Gfx::Settings::Model>();
    const Gfx::Settings::GraphicsApis names;
    settings.setGraphicsApi(
        api == score::gfx::D3D11   ? names.D3D11
        : api == score::gfx::D3D12 ? names.D3D12
                                   : QString::fromLatin1(backend_name(api)));
    std::string backend;
    if(!probe_api(api, backend))
      SKIP(backend_name(api) << " unavailable");

    auto* doc = new_document(app);
    REQUIRE(doc);
    auto* model
        = add_process(*doc, QStringLiteral("02a83d67-60b1-443b-a55e-464dbf27cf35"), {});
    REQUIRE(model);
    auto* src = qobject_cast<Process::ComboBox*>(model->inlets().at(2));
    auto* dst = qobject_cast<Process::ComboBox*>(model->inlets().at(3));
    REQUIRE(src);
    REQUIRE(dst);

    auto source = make_isf_node(
        QStringLiteral(GFX_TEST_CORPUS_DIR "/isf-solid-color-opaque.fs"));
    REQUIRE(source.node);

    // Exercise the registered executor, but never drain the live audio queue.
    const auto& ctx = doc->context();
    auto data = std::make_shared<Execution::DocumentPlugin::ContextData>(ctx);
    data->context.alias = data;
    data->execGraph = ossia::make_graph(ossia::graph_setup_options{});
    data->execState = std::make_shared<ossia::execution_state>();
    data->execState->sampleRate = 48000;
    data->execState->bufferSize = 64;
    auto* factory
        = app.interfaces<Execution::ProcessComponentFactoryList>().factory(*model);
    REQUIRE(factory);
    auto component = factory->make(*model, data->context, nullptr);
    REQUIRE(component);
    auto* node = dynamic_cast<Gfx::gfx_exec_node*>(component->node.get());
    REQUIRE(node);

    auto output = std::make_unique<score::gfx::BackgroundNode>();
    const auto pixels = std::make_shared<QRhiReadbackResult>();
    output->shared_readback = pixels;
    output->setSize({96, 64});
    auto& gfx = ctx.plugin<Gfx::DocumentPlugin>();
    const int input = gfx.context.register_node(std::move(source.node));
    const int sink = gfx.context.register_node(std::move(output));

    // ACES Studio's scene_linear role resolves to ACEScg but isn't a listed
    // colour space. The OCIO worker adds source aliases only, not this one.
    const ossia::value alias{std::string{"scene_linear"}};
    CommandDispatcher<>{ctx.commandStack}.submit<Process::SetControlValue>(*dst, alias);
    const auto commands = doc->commandStack().size();
    const auto savedSrc = toJson(*src);
    const auto savedDst = toJson(*dst);
    auto tick = [&](auto publish) {
      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      data->runAudioCommands();
      ossia::audio_tick_state state{};
      gfx.exec.startTick(state);
      publish();
      gfx.exec.endTick(state);
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    };
    tick([&] {
      node->run({}, ossia::exec_state_facade{data->execState.get()});
      gfx.exec.setEdge({input, 0}, {node->id, 0}, Process::CableType::ImmediateGlutton);
      gfx.exec.setEdge({node->id, 0}, {sink, 0}, Process::CableType::ImmediateGlutton);
    });
    // Stepped rendering settles worker jobs, then delivers posted choices.
    gfx.context.renderFrames(3);
    const ReadbackImage result{
        .width = pixels->pixelSize.width(),
        .height = pixels->pixelSize.height(),
        .bytes = pixels->data};
    CHECK(src->count() > 1);
    CHECK(src->value() == ossia::value{std::string{"sRGB - Texture"}});
    CHECK(src->indexOfValue(src->value()) >= 0);
    CHECK(dst->count() > 1);
    CHECK(dst->value() == alias);
    CHECK(dst->indexOfValue(alias) >= 0);
    CHECK(doc->commandStack().size() == commands);
    CHECK(toJson(*src) == savedSrc);
    CHECK(toJson(*dst) == savedDst);

    gfx.context.unregister_node(sink);
    gfx.context.unregister_node(input);
    component->cleanup();
    tick([] { });
    gfx.context.updateGraph();

    REQUIRE(result.valid());
    // sRGB (0.25, 0.5, 0.75) decoded and converted to ACES AP1.
    const auto rgb = result.center();
    CHECK(std::abs(int(rgb[0]) - 33) <= 2);
    CHECK(std::abs(int(rgb[1]) - 53) <= 2);
    CHECK(std::abs(int(rgb[2]) - 122) <= 2);
  });
}
#endif
}
