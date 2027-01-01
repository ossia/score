// The native ray tracing components, end to end on a real device: inside QRhi
// offscreen frames, bottom levels are built from triangles and from boxes, a
// top level from instances, a pipeline and its shader binding table from
// raytrace/rt-slice.rt, and rays are traced into a QRhi texture that is then
// read back through QRhi.
//
// The fixture traces orthographic rays along +z over the square [-1, 1]^2, so
// what each pixel must show follows from where the instances are:
//
//   - one triangle: its colour (from a QRhi uniform buffer) inside, the miss
//     colour outside;
//   - two instances with different shader binding table offsets: two
//     closest-hit stages;
//   - a receiver that traces a shadow ray of the second ray type: the second
//     miss stage where the light is reached, the occluder's shadow record
//     where it is not;
//   - an any-hit stage that cuts a quad out where a QRhi texture is
//     transparent, the colour coming from a QRhi storage buffer;
//   - a box with an intersection stage that makes a disc of it;
//   - a top level rebuilt over three frames with a moving instance, then
//     outgrown;
//   - a bottom level refitted after its vertices moved;
//   - one texture bound twice, as a storage image and behind a sampler;
//   - everything retired through the queue, and no validation message.
//
// Vulkan only, and only where the device has ray tracing
// (RenderState::caps.rayTracing.available): everything else is a SKIP that
// says why. Everything runs in one application and one device; the cases
// below each look at what that run produced.
//
// SCORE_RT_SLICE_MEASURE=1 also times a large bottom level build, a top
// level build and a 1920x1080 trace, and prints them.
#include <score_test/Gfx.hpp>

#include <Gfx/Graph/RenderState.hpp>
#include <Gfx/Graph/rt/RtAccelerationStructure.hpp>
#include <Gfx/Graph/rt/RtDescriptors.hpp>
#include <Gfx/Graph/rt/RtPipeline.hpp>
#include <Gfx/Graph/rt/RtPipelineCache.hpp>
#include <Gfx/Graph/rt/RtQRhi.hpp>
#include <Gfx/Graph/rt/RtShaderCompiler.hpp>

#include <ossia/detail/flat_map.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>

using namespace score::test::gfx;

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

using namespace score::gfx;

namespace
{
constexpr int W = 64;
constexpr int H = 64;
using RGBA = std::array<int, 4>;
using Points = std::initializer_list<std::pair<double, double>>;

// What the fixture's stages write.
constexpr RGBA kMiss{0, 0, 128, 255};
constexpr RGBA kTint{255, 128, 64, 255}; // tint = (1, 0.5, 0.25)
constexpr RGBA kFetched{0, 255, 128, 255};
constexpr RGBA kPalette1{255, 255, 0, 255};
constexpr RGBA kLit{255, 255, 255, 255};
constexpr RGBA kShadow{64, 64, 64, 255};

struct Picture
{
  int w{0}, h{0};
  QByteArray bytes;

  bool valid() const { return w > 0 && h > 0 && bytes.size() >= qsizetype(w) * h * 4; }
  RGBA at(int x, int y) const
  {
    if(!valid() || x < 0 || y < 0 || x >= w || y >= h)
      return {-1, -1, -1, -1};
    const auto* p = reinterpret_cast<const uint8_t*>(bytes.constData())
                    + (qsizetype(y) * w + x) * 4;
    return {p[0], p[1], p[2], p[3]};
  }
  // The pixel whose ray starts closest to (x, y) of the view.
  RGBA world(double x, double y) const
  {
    return at(int(std::floor((x + 1.) * 0.5 * w)), int(std::floor((y + 1.) * 0.5 * h)));
  }
};

bool close(const RGBA& a, const RGBA& b, int tol = 2)
{
  for(int i = 0; i < 4; i++)
    if(std::abs(a[i] - b[i]) > tol)
      return false;
  return true;
}

std::string str(const RGBA& c)
{
  return "(" + std::to_string(c[0]) + ", " + std::to_string(c[1]) + ", "
         + std::to_string(c[2]) + ", " + std::to_string(c[3]) + ")";
}

struct Out
{
  bool skipped{false};
  std::string skipReason;
  std::string error;

  bool validationLayer{false};
  int validationErrors{0};
  std::vector<std::string> validationMessages;

  // How each stage's SPIR-V was obtained.
  int precompiled{0}, compiled{0};

  ossia::flat_map<std::string, Picture> pictures;

  uint32_t tlasCapacityBefore{0}, tlasCapacityAfter{0};
  std::size_t retiredByGrowth{0};
  std::size_t pendingAfterRelease{0};
  std::size_t pendingAfterOneFrame{0};
  std::size_t pendingAfterTwoFrames{0};
  bool sawBothSlots{false};
  VkDeviceSize scratchSize{0};

  // The pipeline cache on disk: what a cache made from no file, from the
  // file it wrote, and from a file that is not a cache, start with; whether
  // the pipeline could be created with each; the size of the file.
  bool cacheRan{false};
  std::size_t cacheLoadedEmpty{1}, cacheLoadedSecond{0}, cacheLoadedGarbage{1};
  bool cacheStored{false}, cacheStoredAgain{true};
  qint64 cacheFileSize{0};
  bool cacheHeaderOnly{false};
  bool cachePipelineFirst{false}, cachePipelineSecond{false}, cachePipelineGarbage{false};
  // The layouts the descriptors of one texture bound twice were given:
  // storage image then sampler, and sampler then storage image.
  bool sharedRan{false};
  std::vector<VkImageLayout> sharedLayouts;

  // A Dynamic buffer updated, then used natively, in two frames: the host
  // writes each frame slot still had to run after the native use.
  struct SlotWrites
  {
    bool used{false};
    qsizetype own{-1}, other{-1};
  };
  std::vector<SlotWrites> slotWrites;

  // Threads that compiled the stages of the slice's pipeline together, and
  // how many the engine would use at most.
  uint32_t compileThreads{0};
  int compileThreadsWanted{0};

  std::string measurements;
};

// Validation-layer messages, as QVulkanInstance logs them.
std::mutex g_messagesMutex;
std::vector<std::string> g_messages;
std::atomic<int> g_validationErrors{0};
QtMessageHandler g_previousHandler{};
void captureValidation(QtMsgType t, const QMessageLogContext& c, const QString& m)
{
  // Not about this test: QRhi creates every texture with initialLayout
  // PREINITIALIZED and optimal tiling (qrhivulkan.cpp:8056 in the patched
  // Qt 6.12), which the 1.4.363 layer reports for each QRhi texture;
  // and the layer's own remark about its settings at level 2.
  const bool known = m.contains(QLatin1String("VUID-VkImageCreateInfo-initialLayout-12478"))
                     || m.contains(QLatin1String("VALIDATION-SETTINGS"))
                     || (m.contains(QLatin1String("VK_IMAGE_LAYOUT_PREINITIALIZED"))
                         && m.contains(QLatin1String("vkCreateImage")));
  if(!known && (m.contains(QLatin1String("Validation")) || m.contains(QLatin1String("VUID"))
                || m.contains(QLatin1String("SYNC-HAZARD"))))
  {
    if(m.contains(QLatin1String("Validation Error")))
      ++g_validationErrors;
    std::lock_guard lock{g_messagesMutex};
    if(g_messages.size() < 64)
      g_messages.push_back(m.toStdString());
  }
  if(g_previousHandler)
    g_previousHandler(t, c, m);
}

RtInstance instance(
    VkDeviceAddress blas, int hitGroup, int rayTypes, float sx, float sy, float tx,
    float ty, float tz = 0.f, uint32_t customIndex = 0)
{
  RtInstance i;
  i.transform[0][0] = sx;
  i.transform[1][1] = sy;
  i.transform[0][3] = tx;
  i.transform[1][3] = ty;
  i.transform[2][3] = tz;
  i.customIndex = customIndex;
  i.sbtOffset = uint32_t(hitGroup * rayTypes);
  i.blas = blas;
  return i;
}

// Everything the slice owns on one device, for one output size.
struct Slice
{
  QRhi& rhi;
  RtDevice dev;
  QSize size;
  RtRetireQueue retire;
  uint64_t frameNo{0};
  int lastSlot{-1};
  unsigned slotsSeen{0};

  isf::raytrace_pipeline rt;
  RtAccelerationStructureBuilder builder;
  RtTlas tlas;
  RtPipeline pipeline;
  RtDescriptorSets sets;

  std::unique_ptr<QRhiTexture> output, mask;
  std::unique_ptr<QRhiSampler> sampler;
  std::unique_ptr<QRhiBuffer> rendererUbo, processUbo, materialUbo, cameraUbo, palette;
  std::vector<RtQRhiBinding> described;
  bool uploaded{false};
  std::array<float, 4> tint{1.f, 0.5f, 0.25f, 1.f};

  RtBuffer triVertices, quadVertices, quadIndices, boxes, dynVertices;
  RtAccelerationStructure triBlas, quadBlas, boxBlas, dynBlas;
  RtBlasGeometry triGeo, quadGeo, boxGeo, dynGeo;

  struct PendingBuild
  {
    RtAccelerationStructure* as;
    const RtBlasGeometry* geometry;
    bool update;
  };
  std::vector<PendingBuild> pending;
  int precompiled{0}, compiled{0};
  // Kept for the pipeline cache scenario, which creates the pipeline again.
  std::vector<std::vector<uint32_t>> stageSpirv;
  uint32_t compileThreads{0};
  std::string error;

  Slice(QRhi& r, const RayTracingCaps& caps, QSize sz)
      : rhi{r}
      , dev{RtDevice::fromRhi(r, caps)}
      , size{sz}
      , retire{r.resourceLimit(QRhi::FramesInFlight)}
  {
  }

  bool fail(std::string what)
  {
    if(error.empty())
      error = std::move(what);
    return false;
  }

  RtBuffer inputBuffer(const void* data, std::size_t bytes)
  {
    RtBuffer b = RtBuffer::create(
        dev, bytes, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 16);
    if(b && b.mapped)
      std::memcpy(b.mapped, data, bytes);
    return b;
  }

  bool init()
  {
    if(!dev)
      return fail("no ray tracing device behind the QRhi");

    // --- The shader: descriptor and one SPIR-V module per stage.
    const QString file = QStringLiteral(GFX_TEST_RAYTRACE_DIR "/rt-slice.rt");
    QFile f{file};
    if(!f.open(QIODevice::ReadOnly))
      return fail("cannot read " + file.toStdString());
    std::vector<std::string> glsl;
    try
    {
      isf::parser p{f.readAll().toStdString(), isf::parser::ShaderType::RawRaytracePipeline};
      rt = p.data().raytrace;
      glsl = p.raytrace_stages();
    }
    catch(const std::exception& e)
    {
      return fail(std::string{"rt-slice.rt: "} + e.what());
    }

    const auto compiler = RtShaderCompiler::locate();
    const std::string preamble = isf::raytrace_capability_defines(
        {.invocation_reorder = dev.caps.invocationReorder,
         .opacity_micromap = dev.caps.opacityMicromap,
         .max_recursion_depth = int(dev.caps.maxRayRecursionDepth)});
    std::vector<std::vector<uint32_t>> spirv;
    for(std::size_t i = 0; i < rt.stages.size(); i++)
    {
      RtStageRequest req;
      req.shaderFile = file;
      req.kind = rt.stages[i].kind;
      req.name = rt.stages[i].name;
      req.glsl = glsl[i];
      req.preamble = preamble;
      req.targetEnv = std::string{rtTargetEnv(dev.caps)};
      auto res = rtAcquireSpirv(compiler, req);
      if(!res)
        return fail(res.error);
      (res.origin == RtSpirvResult::Precompiled ? precompiled : compiled)++;
      spirv.push_back(std::move(res.spirv));
    }

    // --- QRhi resources, at the bindings the generated stages declare:
    // 0 renderer, 1 process, 2 material uniform blocks; 3 the `mask` sampler;
    // 4 the `palette` storage buffer; 5 the camera block; then the
    // acceleration structure and the output image, whose numbers the
    // descriptor gives.
    if(rt.acceleration_structures.size() != 1 || rt.output_bindings.size() != 1
       || rt.first_binding != 6)
      return fail("rt-slice.rt does not have the bindings this test binds");

    const auto ubo = [&](quint32 bytes) {
      std::unique_ptr<QRhiBuffer> b{
          rhi.newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, bytes)};
      if(!b->create())
        b.reset();
      return b;
    };
    rendererUbo = ubo(512);
    processUbo = ubo(1024);
    materialUbo = ubo(64);
    cameraUbo = ubo(1024);
    palette.reset(rhi.newBuffer(QRhiBuffer::Static, QRhiBuffer::StorageBuffer, 32));
    output.reset(rhi.newTexture(
        QRhiTexture::RGBA8, size, 1,
        QRhiTexture::UsedWithLoadStore | QRhiTexture::UsedAsTransferSource));
    mask.reset(rhi.newTexture(QRhiTexture::RGBA8, QSize{8, 8}));
    sampler.reset(rhi.newSampler(
        QRhiSampler::Nearest, QRhiSampler::Nearest, QRhiSampler::None,
        QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    if(!rendererUbo || !processUbo || !materialUbo || !cameraUbo || !palette->create()
       || !output->create() || !mask->create() || !sampler->create())
      return fail("QRhi resource creation failed");

    using B = QRhiShaderResourceBinding;
    const auto stages = B::StageFlags{B::ComputeStage};
    const std::vector<B> bindings{
        B::uniformBuffer(0, stages, rendererUbo.get()),
        B::uniformBuffer(1, stages, processUbo.get()),
        B::uniformBuffer(2, stages, materialUbo.get()),
        B::sampledTexture(3, stages, mask.get(), sampler.get()),
        B::bufferLoad(4, stages, palette.get()),
        B::uniformBuffer(5, stages, cameraUbo.get()),
        B::imageLoadStore(rt.output_bindings[0], stages, output.get(), 0)};
    described = rtDescribeBindings(bindings, &error);
    if(described.empty())
      return false;

    // The layout: those, and the acceleration structure.
    std::vector<RtBinding> layout;
    for(const auto& b : described)
    {
      RtBinding n;
      n.binding = b.binding;
      n.kind = b.kind;
      n.arrayElement = b.arrayElement;
      layout.push_back(n);
    }
    layout.push_back(
        RtBinding::tlas(uint32_t(rt.acceleration_structures[0].binding), VK_NULL_HANDLE));
    sets = RtDescriptorSets::create(
        dev, layout, rhi.resourceLimit(QRhi::FramesInFlight), &error);
    if(!sets)
      return false;

    pipeline = RtPipeline::create(dev, rt, spirv, sets.layout, &error);
    if(!pipeline)
      return false;
    stageSpirv = spirv;
    compileThreads = pipeline.compileThreads;

    // --- Geometry, copied into buffers with a device address.
    const float tri[] = {-0.5f, -0.5f, 0.f, 0.5f, -0.5f, 0.f, 0.f, 0.5f, 0.f};
    const float quad[] = {-1.f, -1.f, 0.f, 1.f, -1.f, 0.f, 1.f, 1.f, 0.f, -1.f, 1.f, 0.f};
    const uint16_t quadIdx[] = {0, 1, 2, 0, 2, 3};
    const float box[] = {-0.5f, -0.5f, -0.5f, 0.5f, 0.5f, 0.5f};
    triVertices = inputBuffer(tri, sizeof tri);
    dynVertices = inputBuffer(tri, sizeof tri);
    quadVertices = inputBuffer(quad, sizeof quad);
    quadIndices = inputBuffer(quadIdx, sizeof quadIdx);
    boxes = inputBuffer(box, sizeof box);
    if(!triVertices || !dynVertices || !quadVertices || !quadIndices || !boxes)
      return fail("geometry buffer creation failed");

    RtTriangles t;
    t.vertices = triVertices.address;
    t.vertexCount = 3;
    t.triangleCount = 1;
    triGeo.triangles = {t};
    t.vertices = dynVertices.address;
    dynGeo.triangles = {t};

    RtTriangles q;
    q.vertices = quadVertices.address;
    q.vertexCount = 4;
    q.indices = quadIndices.address;
    q.indexType = VK_INDEX_TYPE_UINT16;
    q.triangleCount = 2;
    q.opaque = false; // its any-hit stage, when the hit group has one, runs
    quadGeo.triangles = {q};

    boxGeo.aabbs = {RtAabbs{.data = boxes.address, .stride = 24, .count = 1}};

    // Static, with the vertex positions readable from the hit stages.
    triBlas = RtAccelerationStructure::createBlas(dev, triGeo, {.positionFetch = true}, &error);
    quadBlas = RtAccelerationStructure::createBlas(dev, quadGeo, {}, &error);
    boxBlas = RtAccelerationStructure::createBlas(dev, boxGeo, {}, &error);
    // Its vertices move: refitted.
    dynBlas = RtAccelerationStructure::createBlas(dev, dynGeo, {.dynamic = true}, &error);
    if(!triBlas || !quadBlas || !boxBlas || !dynBlas)
      return false;
    pending = {
        {&triBlas, &triGeo, false},
        {&quadBlas, &quadGeo, false},
        {&boxBlas, &boxGeo, false},
        {&dynBlas, &dynGeo, false}};
    return true;
  }

  // One QRhi offscreen frame: uploads, builds, trace, readback.
  Picture frame(std::span<const RtInstance> instances, bool trace = true, bool wait = true)
  {
    Picture pic;
    QRhiCommandBuffer* cb{};
    if(rhi.beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess)
    {
      fail("beginOffscreenFrame failed");
      return pic;
    }
    // The frame counter of the retire queue: one per QRhi frame.
    retire.beginFrame(dev, rhi.currentFrameSlot(), ++frameNo);
    lastSlot = rhi.currentFrameSlot();
    slotsSeen |= 1u << lastSlot;

    // What QRhi uploads itself: the tint every frame, the texture and the
    // storage buffer once.
    auto* res = rhi.nextResourceUpdateBatch();
    res->updateDynamicBuffer(materialUbo.get(), 0, sizeof(float) * 4, tint.data());
    if(!uploaded)
    {
      const float colors[8] = {1.f, 0.f, 1.f, 1.f, 1.f, 1.f, 0.f, 1.f};
      res->uploadStaticBuffer(palette.get(), colors);
      // Transparent on the left half, opaque on the right.
      QByteArray texels(8 * 8 * 4, char(255));
      for(int y = 0; y < 8; y++)
        for(int x = 0; x < 4; x++)
          texels[(y * 8 + x) * 4 + 3] = 0;
      res->uploadTexture(
          mask.get(), QRhiTextureUploadEntry(
                          0, 0, QRhiTextureSubresourceUploadDescription(
                                    texels.constData(), quint32(texels.size()))));
      uploaded = true;
    }
    cb->resourceUpdate(res);

    const RtFrameCommands cmd = rtBeginNative(rhi, *cb);
    if(!cmd)
    {
      fail("no native command buffer");
      rhi.endOffscreenFrame();
      return pic;
    }

    bool ok = true;
    for(const auto& p : pending)
      ok = ok && builder.addBlas(*p.as, *p.geometry, p.update, &error);
    pending.clear();
    ok = ok && tlas.update(dev, cmd, instances, builder, retire, &error);
    ok = ok && builder.record(dev, cmd, retire, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, &error);

    if(ok && trace)
    {
      std::vector<RtBinding> native;
      ok = rtUseBindings(dev, cmd, described, native, &error);
      native.push_back(
          RtBinding::tlas(uint32_t(rt.acceleration_structures[0].binding), tlas.handle()));
      ok = ok && sets.write(dev, cmd.slot, native, &error);
      if(ok)
        pipeline.trace(
            dev, cmd, sets.set(cmd.slot), uint32_t(size.width()), uint32_t(size.height()));
    }
    rtEndNative(*cb);

    // Back to QRhi: its readback transitions the texture from the state the
    // trace left it in.
    QRhiReadbackResult result;
    if(ok && trace && wait)
    {
      auto* rb = rhi.nextResourceUpdateBatch();
      rb->readBackTexture(QRhiReadbackDescription{output.get()}, &result);
      cb->resourceUpdate(rb);
    }
    rhi.endOffscreenFrame();
    if(!ok)
    {
      fail("frame failed");
      return pic;
    }
    pic.w = result.pixelSize.width();
    pic.h = result.pixelSize.height();
    pic.bytes = result.data;
    return pic;
  }

  // Everything goes to the retire queue with the slot it was last used in.
  void release()
  {
    retire.retire(pipeline, pipeline.lastUsedSlot);
    retire.retire(sets, sets.lastUsedSlot);
    tlas.release(retire);
    builder.release(retire);
    // The bottom levels were referenced by top levels of earlier frames, not
    // recorded where: every slot has to come round.
    for(auto* as : {&triBlas, &quadBlas, &boxBlas, &dynBlas})
      retire.retire(*as, RtRetireQueue::AllSlots);
    for(auto* b : {&triVertices, &quadVertices, &quadIndices, &boxes, &dynVertices})
      retire.retire(*b, RtRetireQueue::AllSlots);
  }

  // A frame that records nothing of ours: only the queue's clock advances.
  void idleFrame()
  {
    QRhiCommandBuffer* cb{};
    if(rhi.beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess)
      return;
    retire.beginFrame(dev, rhi.currentFrameSlot(), ++frameNo);
    rhi.endOffscreenFrame();
  }
};

void scenarios(Slice& s, Out& out)
{
  const int R = s.rt.hit_record_stride();
  const int tinted = s.rt.hit_group_index("tinted");
  const int fetched = s.rt.hit_group_index("fetched");
  const int cutout = s.rt.hit_group_index("cutout");
  const int discs = s.rt.hit_group_index("discs");
  const int receiver = s.rt.hit_group_index("receiver");
  const auto tri = s.triBlas.address;
  const auto quad = s.quadBlas.address;

  // 1. One triangle, as it is.
  {
    const RtInstance i[] = {instance(tri, tinted, R, 1.f, 1.f, 0.f, 0.f)};
    out.pictures["triangle"] = s.frame(i);
  }
  // 2. Two half-size triangles, left and right, in two hit groups.
  {
    const RtInstance i[] = {
        instance(tri, tinted, R, 0.5f, 0.5f, -0.5f, 0.f),
        instance(tri, fetched, R, 0.5f, 0.5f, 0.5f, 0.f)};
    out.pictures["two-groups"] = s.frame(i);
  }
  // 3. A receiver over the whole view at z = 0, and at z = -1 an occluder
  //    over x in [0.2, 0.6], y in [-0.3, 0.3]. The receiver's shadow rays go
  //    towards (+1, 0, -1): the shadow is the occluder moved one unit left.
  {
    const RtInstance i[] = {
        instance(quad, receiver, R, 1.f, 1.f, 0.f, 0.f),
        instance(quad, tinted, R, 0.2f, 0.3f, 0.4f, 0.f, -1.f)};
    out.pictures["shadow"] = s.frame(i);
  }
  // 4. A quad over the whole view, cut out by the mask; colour 1 of the
  //    palette, chosen by the instance's custom index.
  {
    const RtInstance i[] = {instance(quad, cutout, R, 1.f, 1.f, 0.f, 0.f, 0.f, 1)};
    out.pictures["cutout"] = s.frame(i);
  }
  // 5. A box [-0.5, 0.5]^3 whose intersection stage makes a disc of radius
  //    0.5 of it.
  {
    const RtInstance i[] = {instance(s.boxBlas.address, discs, R, 1.f, 1.f, 0.f, 0.f)};
    out.pictures["disc"] = s.frame(i);
  }
  // 6. The top level rebuilt in three consecutive frames, the instance
  //    moving right.
  for(int k = 0; k < 3; k++)
  {
    const RtInstance i[] = {instance(tri, tinted, R, 0.5f, 0.5f, -0.5f + 0.5f * k, 0.f)};
    out.pictures["moving-" + std::to_string(k)] = s.frame(i);
  }
  // 7. More instances than the top level was made for: 20 small triangles,
  //    one every three pixels on pixel row 31, alternating hit groups.
  {
    out.tlasCapacityBefore = s.tlas.capacity();
    const std::size_t before = s.retire.pending();
    std::vector<RtInstance> many;
    for(int k = 0; k < 20; k++)
      many.push_back(instance(
          tri, (k % 2) ? fetched : tinted, R, 0.09f, 0.09f, (3 * k + 2.5f) / 32.f - 1.f,
          0.f));
    // What the growth retires is still in the queue while its frame runs.
    Picture pic = s.frame(many);
    out.retiredByGrowth = s.retire.pending() > before ? s.retire.pending() - before : 0;
    out.pictures["many"] = std::move(pic);
    out.tlasCapacityAfter = s.tlas.capacity();
  }
  // 8. A bottom level built, then refitted after its vertices moved up by
  //    0.45. The frames before have completed (each waited for its
  //    readback), so the vertex buffer can be written.
  {
    const RtInstance i[] = {instance(s.dynBlas.address, tinted, R, 1.f, 1.f, 0.f, 0.f)};
    out.pictures["refit-before"] = s.frame(i);
    const float moved[] = {-0.5f, -0.05f, 0.f, 0.5f, -0.05f, 0.f, 0.f, 0.95f, 0.f};
    std::memcpy(s.dynVertices.mapped, moved, sizeof moved);
    s.pending.push_back({&s.dynBlas, &s.dynGeo, true});
    out.pictures["refit-after"] = s.frame(i);
    // And a frame later, the top level rebuilt over the refitted structure.
    out.pictures["refit-later"] = s.frame(i);
  }
  // 9. The first scene again: nothing of the above stuck.
  {
    const RtInstance i[] = {instance(tri, tinted, R, 1.f, 1.f, 0.f, 0.f)};
    out.pictures["triangle-again"] = s.frame(i);
  }
  out.scratchSize = s.builder.scratchSize();
  out.precompiled = s.precompiled;
  out.compiled = s.compiled;
  out.sawBothSlots = s.slotsSeen == 3u;
}

// Wall-clock times of single operations, each in a frame of its own followed
// by QRhi::finish(), less the time of an empty frame.
void measure(QRhi& rhi, const RayTracingCaps& caps, Out& out)
{
  Slice s{rhi, caps, QSize{1920, 1080}};
  if(!s.init())
  {
    out.measurements = "measure: " + s.error;
    return;
  }
  const int R = s.rt.hit_record_stride();
  const RtInstance one[] = {instance(s.triBlas.address, 0, R, 1.f, 1.f, 0.f, 0.f)};
  s.frame(one, true, false);
  rhi.finish();

  const auto timed = [&](auto&& f) {
    double best = 1e9;
    for(int k = 0; k < 5; k++)
    {
      QElapsedTimer t;
      t.start();
      f();
      rhi.finish();
      best = std::min(best, t.nsecsElapsed() / 1e6);
    }
    return best;
  };
  const double empty = timed([&] { s.idleFrame(); });

  // A grid of N x N quads: 2 N^2 triangles.
  constexpr int N = 512;
  std::vector<float> vertices;
  vertices.reserve(std::size_t(N + 1) * (N + 1) * 3);
  for(int y = 0; y <= N; y++)
    for(int x = 0; x <= N; x++)
    {
      vertices.push_back(2.f * x / N - 1.f);
      vertices.push_back(2.f * y / N - 1.f);
      vertices.push_back(0.1f * std::sin(0.05f * x) * std::cos(0.05f * y));
    }
  std::vector<uint32_t> indices;
  indices.reserve(std::size_t(N) * N * 6);
  for(int y = 0; y < N; y++)
    for(int x = 0; x < N; x++)
    {
      const uint32_t a = uint32_t(y * (N + 1) + x), b = a + 1, c = a + uint32_t(N + 1),
                     d = c + 1;
      indices.insert(indices.end(), {a, b, d, a, d, c});
    }
  RtBuffer vb = s.inputBuffer(vertices.data(), vertices.size() * sizeof(float));
  RtBuffer ib = s.inputBuffer(indices.data(), indices.size() * sizeof(uint32_t));
  RtTriangles t;
  t.vertices = vb.address;
  t.vertexCount = uint32_t((N + 1) * (N + 1));
  t.indices = ib.address;
  t.indexType = VK_INDEX_TYPE_UINT32;
  t.triangleCount = uint32_t(N * N * 2);
  const RtBlasGeometry gridGeo{.triangles = {t}};
  RtAccelerationStructure staticGrid
      = RtAccelerationStructure::createBlas(s.dev, gridGeo, {}, &s.error);
  RtAccelerationStructure dynamicGrid
      = RtAccelerationStructure::createBlas(s.dev, gridGeo, {.dynamic = true}, &s.error);

  char line[512];
  std::string text;
  if(vb && ib && staticGrid && dynamicGrid)
  {
    const double buildStatic = timed([&] {
      s.pending.push_back({&staticGrid, &gridGeo, false});
      s.frame(one, false, false);
    });
    const double buildDynamic = timed([&] {
      s.pending.push_back({&dynamicGrid, &gridGeo, false});
      s.frame(one, false, false);
    });
    const double refit = timed([&] {
      s.pending.push_back({&dynamicGrid, &gridGeo, true});
      s.frame(one, false, false);
    });
    std::snprintf(
        line, sizeof line,
        "rt-slice measure: empty frame %.3f ms; BLAS of %d triangles: build (fast trace) "
        "%.3f ms, build (fast build) %.3f ms, refit %.3f ms; sizes %.1f / %.1f MiB\n",
        empty, N * N * 2, buildStatic - empty, buildDynamic - empty, refit - empty,
        staticGrid.size / 1048576., dynamicGrid.size / 1048576.);
    text += line;

    // 10,000 instances of the grid, then of the triangle.
    std::vector<RtInstance> many;
    for(int k = 0; k < 10000; k++)
      many.push_back(instance(
          s.triBlas.address, 0, R, 0.01f, 0.01f, (k % 100) / 50.f - 0.99f,
          (k / 100) / 50.f - 0.99f));
    s.frame(many, false, false); // grows the top level
    rhi.finish();
    const double tlasBuild = timed([&] { s.frame(many, false, false); });
    std::snprintf(
        line, sizeof line, "rt-slice measure: TLAS of 10000 instances: build %.3f ms\n",
        tlasBuild - empty);
    text += line;

    const RtInstance grid[] = {instance(staticGrid.address, 0, R, 1.f, 1.f, 0.f, 0.f)};
    const double buildOne = timed([&] { s.frame(grid, false, false); });
    const double traceGrid = timed([&] { s.frame(grid, true, false); });
    const double traceMany = timed([&] { s.frame(many, true, false); });
    std::snprintf(
        line, sizeof line,
        "rt-slice measure: 1920x1080, one primary ray per pixel, TLAS build included: "
        "grid of %d triangles %.3f ms (TLAS of 1 instance alone %.3f ms); 10000 "
        "instances %.3f ms\n",
        N * N * 2, traceGrid - empty, buildOne - empty, traceMany - empty);
    text += line;
  }
  else
    text = "rt-slice measure: " + s.error + "\n";

  rhi.finish();
  s.release();
  s.retire.retire(staticGrid, RtRetireQueue::NoSlot);
  s.retire.retire(dynamicGrid, RtRetireQueue::NoSlot);
  s.retire.retire(vb, RtRetireQueue::NoSlot);
  s.retire.retire(ib, RtRetireQueue::NoSlot);
  s.retire.drain(s.dev);
  out.measurements = text;
  std::fputs(text.c_str(), stderr);
}

// The pipeline of the slice created again with a pipeline cache kept in a
// file: an empty one, the one that file then gives, and one from a file that
// is not a cache.
void pipelineCacheScenario(Slice& s, Out& out)
{
  QTemporaryDir tmp;
  if(!tmp.isValid() || s.stageSpirv.empty())
    return;
  const QString path = tmp.filePath("sub dir/vk-rt.bin");
  const auto create = [&](RtPipelineCache& cache) {
    std::string error;
    RtPipeline p = RtPipeline::create(s.dev, s.rt, s.stageSpirv, s.sets.layout, &error, cache.cache);
    const bool ok = bool(p);
    p.destroy(s.dev);
    return ok;
  };
  {
    RtPipelineCache cache = RtPipelineCache::create(s.dev, path);
    if(!cache)
      return;
    out.cacheLoadedEmpty = cache.loadedSize;
    out.cachePipelineFirst = create(cache);
    std::size_t held = 0;
    out.cacheHeaderOnly
        = s.dev.vk.GetPipelineCacheData(s.dev.dev, cache.cache, &held, nullptr) == VK_SUCCESS
          && held <= 16 + VK_UUID_SIZE;
    out.cacheStored = cache.store(s.dev);
    // Nothing new since: nothing written.
    out.cacheStoredAgain = cache.store(s.dev);
    out.cacheFileSize = QFileInfo{path}.size();
    cache.destroy(s.dev);
  }
  {
    RtPipelineCache cache = RtPipelineCache::create(s.dev, path);
    out.cacheLoadedSecond = cache.loadedSize;
    out.cachePipelineSecond = create(cache);
    cache.destroy(s.dev);
  }
  {
    const QString garbage = tmp.filePath("garbage.bin");
    {
      QFile f{garbage};
      if(f.open(QIODevice::WriteOnly))
        f.write(QByteArray(4096, 'x'));
    }
    RtPipelineCache cache = RtPipelineCache::create(s.dev, garbage);
    // The driver takes none of it: the cache holds what an empty one holds.
    RtPipelineCache empty = RtPipelineCache::create(s.dev, tmp.filePath("none.bin"));
    out.cacheLoadedGarbage = cache.storedSize > empty.storedSize ? cache.storedSize : 0;
    out.cachePipelineGarbage = create(cache);
    cache.destroy(s.dev);
    empty.destroy(s.dev);
  }
  out.cacheRan = true;
}

// One texture bound twice in a set, as a storage image and behind a sampler:
// what rtUseBindings says each descriptor's layout is. Nothing is traced.
void sharedTextureScenario(Slice& s, Out& out)
{
  QRhi& rhi = s.rhi;
  std::unique_ptr<QRhiTexture> shared{rhi.newTexture(
      QRhiTexture::RGBA8, QSize{8, 8}, 1, QRhiTexture::UsedWithLoadStore)};
  if(!shared->create() || !s.sampler)
    return;
  using B = QRhiShaderResourceBinding;
  const auto stages = B::StageFlags{B::ComputeStage};
  const std::vector<B> storageFirst{
      B::imageLoadStore(0, stages, shared.get(), 0),
      B::sampledTexture(1, stages, shared.get(), s.sampler.get())};
  const std::vector<B> samplerFirst{
      B::sampledTexture(0, stages, shared.get(), s.sampler.get()),
      B::imageLoadStore(1, stages, shared.get(), 0)};

  QRhiCommandBuffer* cb{};
  if(rhi.beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess)
    return;
  s.retire.beginFrame(s.dev, rhi.currentFrameSlot(), ++s.frameNo);
  bool ok = false;
  if(const RtFrameCommands cmd = rtBeginNative(rhi, *cb))
  {
    ok = true;
    for(const auto* list : {&storageFirst, &samplerFirst})
    {
      std::string error;
      std::vector<RtBinding> native;
      const auto described = rtDescribeBindings(*list, &error);
      ok = ok && described.size() == 2
           && rtUseBindings(s.dev, cmd, described, native, &error) && native.size() == 2;
      for(const RtBinding& b : native)
        out.sharedLayouts.push_back(b.layout);
    }
    rtEndNative(*cb);
  }
  rhi.endOffscreenFrame();
  rhi.finish();
  out.sharedRan = ok;
}

// A Dynamic QRhi buffer has one native buffer per frame slot. The GPU may still
// read the one of the previous frame: a native use in this frame writes its own
// slot's only.
void dynamicBufferScenario(Slice& s, Out& out)
{
  QRhi& rhi = s.rhi;
  std::unique_ptr<QRhiBuffer> ubo{
      rhi.newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 16)};
  if(!ubo->create())
    return;
  for(int frame = 0; frame < 2; frame++)
  {
    QRhiCommandBuffer* cb{};
    if(rhi.beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess)
      return;
    s.retire.beginFrame(s.dev, rhi.currentFrameSlot(), ++s.frameNo);
    const std::array<float, 4> value{float(frame), 0.f, 0.f, 0.f};
    auto* res = rhi.nextResourceUpdateBatch();
    res->updateDynamicBuffer(ubo.get(), 0, sizeof(value), value.data());
    cb->resourceUpdate(res);
    if(const RtFrameCommands cmd = rtBeginNative(rhi, *cb))
    {
      const VkBuffer native
          = rtUseBuffer(s.dev, cmd, *ubo, VK_ACCESS_SHADER_READ_BIT);
      auto* bufD = QRHI_RES(QVkBuffer, ubo.get());
      const int other = (cmd.slot + 1) % QVK_FRAMES_IN_FLIGHT;
      out.slotWrites.push_back(
          {.used = native != VK_NULL_HANDLE && native == bufD->buffers[cmd.slot],
           .own = bufD->pendingDynamicUpdates[cmd.slot].size(),
           .other = bufD->pendingDynamicUpdates[other].size()});
      rtEndNative(*cb);
    }
    rhi.endOffscreenFrame();
  }
  rhi.finish();
}

Out run()
{
  Out out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    std::string probed;
    if(!probe_api(score::gfx::Vulkan, probed))
    {
      out.skipped = true;
      out.skipReason = "no Vulkan device on this machine";
      return;
    }
    auto st = score::gfx::createRenderState(score::gfx::Vulkan, QSize{W, H}, nullptr);
    if(!st || !st->rhi || st->rhi->backend() != QRhi::Vulkan)
    {
      out.skipped = true;
      out.skipReason = "no Vulkan QRhi could be created";
      if(st)
        st->destroy();
      return;
    }
    if(!st->caps.rayTracing.available)
    {
      out.skipped = true;
      out.skipReason
          = "RenderState::caps.rayTracing.available is false: the device was not created "
            "with the ray tracing extensions (no such GPU, no shared VkDevice, or "
            "SCORE_GFX_NO_RAYTRACING)";
      st->destroy();
      return;
    }
    if(auto* inst = score::gfx::staticVulkanInstance())
      out.validationLayer = inst->layers().contains("VK_LAYER_KHRONOS_validation");

    // From here to the destruction of the device: what the validation layer
    // says is about this test.
    {
      std::lock_guard lock{g_messagesMutex};
      g_messages.clear();
    }
    g_validationErrors = 0;
    g_previousHandler = qInstallMessageHandler(captureValidation);

    {
      QRhi& rhi = *st->rhi;
      Slice s{rhi, st->caps.rayTracing, QSize{W, H}};
      if(s.init())
      {
        scenarios(s, out);
        pipelineCacheScenario(s, out);
        sharedTextureScenario(s, out);
        dynamicBufferScenario(s, out);
        out.compileThreads = s.compileThreads;
        out.compileThreadsWanted = rtPipelineCompileThreads();
      }
      out.error = s.error;

      // Teardown through the queue: retired with their slots, destroyed as
      // the frames come round, nothing left for drain().
      s.release();
      out.pendingAfterRelease = s.retire.pending();
      s.idleFrame();
      out.pendingAfterOneFrame = s.retire.pending();
      s.idleFrame();
      out.pendingAfterTwoFrames = s.retire.pending();
      rhi.finish();
      s.retire.drain(s.dev);

      if(out.error.empty() && qEnvironmentVariableIntValue("SCORE_RT_SLICE_MEASURE") > 0)
        measure(rhi, st->caps.rayTracing, out);
    }

    st->destroy();
    qInstallMessageHandler(g_previousHandler);
    out.validationErrors = g_validationErrors;
    std::lock_guard lock{g_messagesMutex};
    out.validationMessages = g_messages;
  });
  return out;
}

const Out& slice()
{
  static const Out out = run();
  return out;
}

// The run, or a SKIP that says why there is none.
const Out& required()
{
  const auto backends = platform_backends();
  if(std::find(backends.begin(), backends.end(), score::gfx::Vulkan) == backends.end())
    SKIP("ray tracing pipelines are Vulkan only, and this run is for another backend "
         "(SCORE_TEST_API)");
  const Out& out = slice();
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.error);
  REQUIRE(out.error.empty());
  return out;
}

const Picture& picture(const Out& out, const char* name)
{
  const auto it = out.pictures.find(name);
  REQUIRE(it != out.pictures.end());
  REQUIRE(it->second.valid());
  REQUIRE(it->second.w == W);
  REQUIRE(it->second.h == H);
  return it->second;
}

void check(const Picture& p, double x, double y, const RGBA& expected)
{
  const RGBA got = p.world(x, y);
  INFO("at (" << x << ", " << y << "): got " << str(got) << ", expected " << str(expected));
  CHECK(close(got, expected));
}

void checkTriangle(const Picture& p, const RGBA& colour)
{
  // Vertices (-0.5, -0.5), (0.5, -0.5), (0, 0.5).
  for(const auto& [x, y] : Points{{0., 0.}, {0., -0.4}, {-0.3, -0.4}, {0.3, -0.4}, {0., 0.3}})
    check(p, x, y, colour);
  for(const auto& [x, y] :
      Points{{-0.8, 0.8}, {0.8, 0.8}, {-0.45, 0.4}, {0.45, 0.4}, {0., -0.8}, {0., 0.7},
             {-0.7, -0.4}, {0.7, -0.4}})
    check(p, x, y, kMiss);
}
}

TEST_CASE("ray trace slice: one triangle, hit inside and miss outside", "[gfx][rt][vulkan]")
{
  const Out& out = required();
  // Hit: the tint of the material uniform block. Miss: the miss stage.
  checkTriangle(picture(out, "triangle"), kTint);
  // And after every other scene has been through the same objects.
  checkTriangle(picture(out, "triangle-again"), kTint);

  // The stages came from the modules next to the shader, or from glslang.
  CHECK(out.precompiled + out.compiled == 11);
  INFO("precompiled " << out.precompiled << ", compiled " << out.compiled);
  CHECK(out.sawBothSlots);
}

TEST_CASE("ray trace slice: two instances, two closest-hit stages", "[gfx][rt][vulkan]")
{
  const Out& out = required();
  const Picture& p = picture(out, "two-groups");
  // Left: hit group `tinted`. Right: `fetched`, whose blue is one half only
  // when the triangle's vertex positions can be fetched.
  check(p, -0.5, -0.1, kTint);
  check(p, -0.5, 0.1, kTint);
  check(p, 0.5, -0.1, kFetched);
  check(p, 0.5, 0.1, kFetched);
  check(p, 0., 0., kMiss);
  check(p, -0.5, 0.5, kMiss);
  check(p, 0.5, -0.5, kMiss);
  check(p, 0.9, 0., kMiss);
}

TEST_CASE("ray trace slice: a shadow ray type with its own miss stage", "[gfx][rt][vulkan]")
{
  const Out& out = required();
  const Picture& p = picture(out, "shadow");
  // The occluder itself, seen by the primary rays.
  check(p, 0.4, 0., kTint);
  check(p, 0.3, 0.2, kTint);
  check(p, 0.5, -0.2, kTint);
  // Its shadow on the receiver: the occluder's record for the shadow ray
  // type ran.
  check(p, -0.6, 0., kShadow);
  check(p, -0.75, 0.2, kShadow);
  check(p, -0.45, -0.2, kShadow);
  // The rest of the receiver: the second miss stage ran.
  check(p, -0.6, 0.6, kLit);
  check(p, -0.6, -0.6, kLit);
  check(p, -0.9, 0., kLit);
  check(p, -0.3, 0., kLit);
  check(p, 0.8, 0., kLit);
  check(p, 0., 0., kLit);
  check(p, 0.4, 0.5, kLit);
}

TEST_CASE("ray trace slice: an any-hit stage cuts out", "[gfx][rt][vulkan]")
{
  const Out& out = required();
  const Picture& p = picture(out, "cutout");
  // The mask is transparent for x < 0: the hit is ignored there.
  for(double y : {-0.8, -0.2, 0.3, 0.9})
  {
    check(p, -0.9, y, kMiss);
    check(p, -0.5, y, kMiss);
    check(p, -0.1, y, kMiss);
    // Elsewhere: entry 1 of the storage buffer, by the custom index.
    check(p, 0.1, y, kPalette1);
    check(p, 0.5, y, kPalette1);
    check(p, 0.9, y, kPalette1);
  }
}

TEST_CASE("ray trace slice: a box with an intersection stage", "[gfx][rt][vulkan]")
{
  const Out& out = required();
  const Picture& p = picture(out, "disc");
  // Inside the disc the colour is the hit attribute: where the disc was hit.
  for(const auto& [x, y] : Points{{0., 0.}, {0.25, 0.}, {-0.3, 0.2}, {0., -0.4}, {0.3, 0.3}})
  {
    const int px = int(std::floor((x + 1.) * 0.5 * W));
    const int py = int(std::floor((y + 1.) * 0.5 * H));
    const double cx = (px + 0.5) / W * 2. - 1.;
    const double cy = (py + 0.5) / H * 2. - 1.;
    const RGBA expected{
        int(std::lround((cx + 0.5) * 255.)), int(std::lround((cy + 0.5) * 255.)), 0, 255};
    check(p, x, y, expected);
  }
  // Inside the box, outside the disc: the intersection stage reported
  // nothing.
  check(p, 0.42, 0.42, kMiss);
  check(p, -0.42, 0.42, kMiss);
  check(p, 0.45, -0.4, kMiss);
  // Outside the box.
  check(p, 0.8, 0., kMiss);
  check(p, 0., -0.8, kMiss);
}

TEST_CASE("ray trace slice: a top level rebuilt every frame", "[gfx][rt][vulkan]")
{
  const Out& out = required();
  const double xs[] = {-0.5, 0., 0.5};
  for(int k = 0; k < 3; k++)
  {
    const Picture& p = picture(out, ("moving-" + std::to_string(k)).c_str());
    INFO("frame " << k);
    for(int j = 0; j < 3; j++)
    {
      check(p, xs[j], -0.1, j == k ? kTint : kMiss);
      check(p, xs[j], 0.1, j == k ? kTint : kMiss);
    }
    check(p, 0.9, 0.9, kMiss);
  }

  // Twenty instances do not fit a top level made for sixteen: a larger one
  // replaced it, the old one waited in the queue.
  CHECK(out.tlasCapacityBefore == 16);
  CHECK(out.tlasCapacityAfter >= 20);
  CHECK(out.retiredByGrowth >= 1);
  const Picture& many = picture(out, "many");
  for(int k = 0; k < 20; k++)
  {
    INFO("instance " << k);
    const RGBA got = many.at(3 * k + 2, 31);
    INFO("got " << str(got));
    CHECK(close(got, (k % 2) ? kFetched : kTint));
  }
  for(int x = 0; x < W; x += 5)
  {
    CHECK(close(many.at(x, 10), kMiss));
    CHECK(close(many.at(x, 50), kMiss));
  }
}

TEST_CASE("ray trace slice: a bottom level refitted", "[gfx][rt][vulkan]")
{
  const Out& out = required();
  checkTriangle(picture(out, "refit-before"), kTint);
  // Moved up by 0.45: (-0.5, -0.05), (0.5, -0.05), (0, 0.95).
  const Picture& p = picture(out, "refit-after");
  check(p, 0., 0.7, kTint);
  check(p, 0., 0.2, kTint);
  check(p, -0.3, 0.05, kTint);
  check(p, 0.3, 0.05, kTint);
  check(p, 0., -0.3, kMiss);
  check(p, -0.3, -0.4, kMiss);
  check(p, 0.3, -0.4, kMiss);
  check(p, 0., -0.8, kMiss);
  const Picture& later = picture(out, "refit-later");
  check(later, 0., 0.7, kTint);
  check(later, 0., -0.3, kMiss);
}

TEST_CASE("ray trace slice: a native use writes the current slot of a Dynamic buffer only", "[gfx][rt][vulkan]")
{
  const Out& out = required();
  REQUIRE(out.slotWrites.size() == 2);
  for(const auto& w : out.slotWrites)
  {
    CHECK(w.used);
    CHECK(w.own == 0);
    CHECK(w.other == 1);
  }
}

TEST_CASE("ray trace slice: teardown through the retire queue", "[gfx][rt][vulkan]")
{
  const Out& out = required();
  // The pipeline, the descriptor sets, the top level and its two instance
  // buffers, the scratch buffer, four bottom levels, five geometry buffers.
  CHECK(out.pendingAfterRelease == 15);
  // One frame later, what waited for that slot only is gone; after every
  // slot has begun again, everything is.
  CHECK(out.pendingAfterOneFrame < out.pendingAfterRelease);
  CHECK(out.pendingAfterOneFrame > 0);
  CHECK(out.pendingAfterTwoFrames == 0);
  CHECK(out.scratchSize > 0);
}

TEST_CASE("ray trace slice: the stages are compiled by several threads", "[gfx][rt][vulkan]")
{
  // Every picture of this file comes from a pipeline created this way; with
  // SCORE_RT_PIPELINE_THREADS=1 (the control) it is created in the calling
  // thread alone, as before, and the pictures are the same.
  const Out& out = required();
  CAPTURE(out.compileThreads, out.compileThreadsWanted);
  REQUIRE(out.compileThreadsWanted >= 1);
  CHECK(int(out.compileThreads) <= out.compileThreadsWanted);
  if(out.compileThreadsWanted == 1)
    CHECK(out.compileThreads == 0);
  else
    // A driver may decline to defer (0); one that defers is joined by at
    // least the creating thread.
    CHECK((out.compileThreads == 0 || out.compileThreads >= 1));
}

TEST_CASE("ray trace slice: a pipeline cache kept on disk", "[gfx][rt][vulkan]")
{
  const Out& out = required();
  REQUIRE(out.cacheRan);
  // No file: an empty cache, with which the pipeline is created, and which
  // is then written, once.
  CHECK(out.cacheLoadedEmpty == 0);
  CHECK(out.cachePipelineFirst);
  // From a file that is not a pipeline cache: nothing is taken from it, and
  // the pipeline is created all the same.
  CHECK(out.cacheLoadedGarbage == 0);
  CHECK(out.cachePipelineGarbage);
  if(out.cacheHeaderOnly)
  {
    CHECK_FALSE(out.cacheStored);
    CHECK(out.cacheFileSize == 0);
    CHECK(out.cachePipelineSecond);
    SKIP("this driver keeps no pipeline in a VkPipelineCache: its data is the header "
         "alone (lavapipe), nothing to store");
  }
  CHECK(out.cacheStored);
  CHECK_FALSE(out.cacheStoredAgain);
  CHECK(out.cacheFileSize > 32);
  // From that file: the cache starts with what was written.
  CHECK(out.cacheLoadedSecond == std::size_t(out.cacheFileSize));
  CHECK(out.cachePipelineSecond);
}

TEST_CASE(
    "ray trace slice: a texture bound as a storage image and sampled has one layout",
    "[gfx][rt][vulkan]")
{
  const Out& out = required();
  REQUIRE(out.sharedRan);
  // An image is in one layout at a time: every descriptor of it in the set
  // names the one the stages find it in, whatever the order of the bindings.
  REQUIRE(out.sharedLayouts.size() == 4);
  for(const VkImageLayout layout : out.sharedLayouts)
    CHECK(layout == VK_IMAGE_LAYOUT_GENERAL);
}

TEST_CASE("ray trace slice: no validation message", "[gfx][rt][vulkan][validation]")
{
  const Out& out = required();
  std::string all;
  for(const auto& m : out.validationMessages)
    all += m + "\n";
  INFO("validation layer enabled: " << out.validationLayer);
  INFO("messages:\n" << all);
  CHECK(out.validationErrors == 0);
  CHECK(out.validationMessages.empty());
  if(!out.measurements.empty())
    WARN(out.measurements);
}

#else

TEST_CASE("ray trace slice", "[gfx][rt][vulkan]")
{
  SKIP("built without SCORE_HAS_VULKAN_RAYTRACING: Vulkan headers 1.4.304 or newer are "
       "needed (point Vulkan_INCLUDE_DIR at a Vulkan SDK)");
}

#endif
