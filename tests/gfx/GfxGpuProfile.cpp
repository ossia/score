// SCORE_GFX_GPU_PROFILE prints the passes of a scene without a ray tracing node.
//
// The timestamps go through the render list's ray tracing device helper, which
// only a ray tracing node used to create: elsewhere the variable did nothing.
// In a file of its own, since the variable is read once per process.
//
//   SCORE_TEST_API=vulkan ctest -R gfx_gpu_profile
#include "GfxRaytraceNode.hpp"
#include "IsfTestCommon.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <mutex>
#include <string>
#include <vector>

using namespace score::test::gfx;

namespace
{
struct ProfileMessages
{
  static inline std::mutex mutex;
  static inline std::vector<std::string> lines;
  static inline QtMessageHandler previous{};

  static void handler(QtMsgType t, const QMessageLogContext& c, const QString& m)
  {
    if(m.startsWith(QLatin1String("[gpu-profile]")))
    {
      std::lock_guard lock{mutex};
      lines.push_back(m.toStdString());
    }
    if(previous)
      previous(t, c, m);
  }
};
}

TEST_CASE("the GPU profile does not need a ray tracing node", "[gfx][profile]")
{
  if(!std::ranges::contains(platform_backends(), score::gfx::GraphicsApi::Vulkan))
    SKIP("the profile is Vulkan only, and this run is for another backend");
  qputenv("SCORE_GFX_GPU_PROFILE", "4");
  std::string skipped, error;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int shader = p.addIsf(score::test::gfx::isf::corpus("isf-gradient-x.fs"));
    if(shader < 0)
    {
      error = p.error();
      return;
    }
    const int sink = p.addSink({64, 64});
    p.wire(p.imageOut(shader, 0), p.sinkInput(sink));
    if(!p.create(score::gfx::GraphicsApi::Vulkan))
    {
      skipped = p.skipReason();
      error = p.error();
      return;
    }
    skipped = rtn::rtUnavailable(p);
    if(!skipped.empty())
      return;

    ProfileMessages::previous = qInstallMessageHandler(&ProfileMessages::handler);
    p.render(16);
    qInstallMessageHandler(ProfileMessages::previous);
  });
  REQUIRE(error.empty());
  if(!skipped.empty())
    SKIP(skipped);

  const auto& lines = ProfileMessages::lines;
  REQUIRE(!lines.empty());
  CHECK(lines[0].find("means over") != std::string::npos);
  CHECK(std::ranges::any_of(lines, [](const std::string& l) {
    return l.find("= total") != std::string::npos;
  }));
}
