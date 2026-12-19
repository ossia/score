// Unit tests for Gfx/Graph/interop/CpuStagedCapture.hpp's DMA page-lock
// bookkeeping.
//
// A vendor driver that caches its pins by virtual address (AJA's ntv2 driver
// looks them up by address and size) will DMA through the pinned pages of a
// slot that was freed without being unpinned, as soon as the allocator hands
// the same address out again. So release() must unpin exactly the slots it
// pinned, with the size it pinned them with, before freeing them.
//
// QRhi's Null backend: it has no host-import path, so the slots come from the
// plain aligned allocator, which is the path a CPU-staged capture takes on
// GL and D3D11.

#include <Gfx/Graph/interop/CpuStagedCapture.hpp>

#include <QGuiApplication>

#include <QtGlobal>

#include <QtGui/private/qrhi_p.h>

#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
#include <rhi/qrhi_platform.h>
#else
#include <QtGui/private/qrhinull_p.h>
#endif

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

using namespace score::gfx::interop;

namespace
{
void ensureApp()
{
  if(!qApp)
  {
    static int argc = 1;
    static char arg0[] = "CpuStagedCaptureTest";
    static char* argv[] = {arg0, nullptr};
    // Leaked on purpose: see BorrowedHostImportTest.cpp.
    static auto* app = new QGuiApplication(argc, argv);
    (void)app;
  }
}

std::unique_ptr<QRhi> makeNullRhi()
{
  ensureApp();
  QRhiNullInitParams params;
  return std::unique_ptr<QRhi>(QRhi::create(QRhi::Null, &params));
}

struct Pin
{
  const void* ptr;
  std::uint32_t bytes;
  bool operator==(const Pin&) const = default;
};

struct Pins
{
  std::vector<Pin> locked;
  std::vector<Pin> unlocked;
  // Lock calls to refuse, by call index: a card can refuse to pin a slot, and
  // a slot that was never pinned must not be unpinned.
  std::vector<int> refuse;
};

struct RecordingLockPolicy
{
  static constexpr bool has_dma_lock = true;
  static constexpr bool has_gl_fast_path = false;
  static constexpr const char* fixed_name = "CPU-test";
  static constexpr const char* log_tag = "CpuStagedCaptureTest:";

  Pins* pins{};

  bool valid() const noexcept { return pins != nullptr; }
  bool dmaLock(void* ptr, std::uint32_t bytes) noexcept
  {
    const int call = int(pins->locked.size());
    pins->locked.push_back({ptr, bytes});
    return std::ranges::find(pins->refuse, call) == pins->refuse.end();
  }
  void dmaUnlock(void* ptr, std::uint32_t bytes) noexcept
  {
    pins->unlocked.push_back({ptr, bytes});
  }
};

using Capture = CpuStagedCapture<RecordingLockPolicy>;

// Reports a D3D12 host-import alignment on any backend, so that the import
// is attempted after the slots are allocated and pinned, and fails on Null.
struct RefusedImportPolicy : RecordingLockPolicy
{
  static constexpr std::size_t test_d3d12_import_alignment = 65536;
};

constexpr int kW = 16;
constexpr int kH = 8;
constexpr std::uint32_t kBytes = kW * kH * 4;

VideoCaptureStrategyConfig config(QRhi& rhi, QRhiTexture& tex)
{
  VideoCaptureStrategyConfig cfg;
  cfg.rhi = &rhi;
  cfg.outputTexture = &tex;
  cfg.frameByteSize = kBytes;
  cfg.width = kW;
  cfg.height = kH;
  return cfg;
}
} // namespace

TEST_CASE("release unpins every pinned slot, with the size it was pinned with")
{
  auto rhi = makeNullRhi();
  REQUIRE(rhi);
  std::unique_ptr<QRhiTexture> tex{
      rhi->newTexture(QRhiTexture::RGBA8, QSize(kW, kH))};
  REQUIRE(tex->create());

  Pins pins;
  Capture c{&pins};
  REQUIRE(c.init(config(*rhi, *tex)));
  REQUIRE(pins.locked.size() == Capture::kSlotCount);
  for(std::size_t i = 0; i < Capture::kSlotCount; ++i)
    CHECK(pins.locked[i] == Pin{c.slotBuffer(i), kBytes});
  CHECK(pins.unlocked.empty());

  c.release();
  CHECK(pins.unlocked == pins.locked);
  for(std::size_t i = 0; i < Capture::kSlotCount; ++i)
    CHECK(c.slotBuffer(i) == nullptr);

  // A second release has nothing left to unpin.
  c.release();
  CHECK(pins.unlocked.size() == Capture::kSlotCount);
}

TEST_CASE("a slot the card refused to pin is not unpinned")
{
  auto rhi = makeNullRhi();
  REQUIRE(rhi);
  std::unique_ptr<QRhiTexture> tex{
      rhi->newTexture(QRhiTexture::RGBA8, QSize(kW, kH))};
  REQUIRE(tex->create());

  Pins pins;
  pins.refuse = {1};
  Capture c{&pins};
  REQUIRE(c.init(config(*rhi, *tex)));
  REQUIRE(pins.locked.size() == Capture::kSlotCount);

  c.release();
  CHECK(pins.unlocked == std::vector<Pin>{pins.locked[0], pins.locked[2]});
}

TEST_CASE("a re-init after release pins afresh and unpins again")
{
  // The format-change path: the capture node calls release() then init().
  auto rhi = makeNullRhi();
  REQUIRE(rhi);
  std::unique_ptr<QRhiTexture> tex{
      rhi->newTexture(QRhiTexture::RGBA8, QSize(kW, kH))};
  REQUIRE(tex->create());

  Pins pins;
  Capture c{&pins};
  REQUIRE(c.init(config(*rhi, *tex)));
  c.release();
  REQUIRE(c.init(config(*rhi, *tex)));
  c.release();

  REQUIRE(pins.locked.size() == 2 * Capture::kSlotCount);
  CHECK(pins.unlocked == pins.locked);
}

TEST_CASE("a required host import that fails unpins and frees the slots")
{
  // SCORE_GFX_CAPTURE_STRATEGY=hostimport: init() fails once the import is
  // refused, and the renderer drops the strategy without calling release().
  auto rhi = makeNullRhi();
  REQUIRE(rhi);
  std::unique_ptr<QRhiTexture> tex{
      rhi->newTexture(QRhiTexture::RGBA8, QSize(kW, kH))};
  REQUIRE(tex->create());

  const QByteArray previous = qgetenv("SCORE_GFX_CAPTURE_STRATEGY");
  const bool hadPrevious = qEnvironmentVariableIsSet("SCORE_GFX_CAPTURE_STRATEGY");
  qputenv("SCORE_GFX_CAPTURE_STRATEGY", "hostimport");

  Pins pins;
  CpuStagedCapture<RefusedImportPolicy> c{&pins};
  const bool ok = c.init(config(*rhi, *tex));

  if(hadPrevious)
    qputenv("SCORE_GFX_CAPTURE_STRATEGY", previous);
  else
    qunsetenv("SCORE_GFX_CAPTURE_STRATEGY");

  CHECK_FALSE(ok);
  REQUIRE(pins.locked.size() == Capture::kSlotCount);
  CHECK(pins.unlocked == pins.locked);
  for(std::size_t i = 0; i < Capture::kSlotCount; ++i)
    CHECK(c.slotBuffer(i) == nullptr);
}
