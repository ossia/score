// GpuResourceRegistry::updateSlot uploads a slot when its bytes changed, or when
// the GPU may not hold them. QRhi's Null backend.
#include <Gfx/Graph/GpuResourceRegistry.hpp>

#include <QtGlobal>

#include <QtGui/private/qrhi_p.h>
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
#include <rhi/qrhi_platform.h>
#else
#include <QtGui/private/qrhinull_p.h>
#endif

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <memory>

using score::gfx::GpuResourceRegistry;
using Arena = GpuResourceRegistry::Arena;

TEST_CASE("slot uploads: unchanged bytes are uploaded once", "[gfx][registry]")
{
  QRhiNullInitParams params;
  std::unique_ptr<QRhi> rhi{QRhi::create(QRhi::Null, &params)};
  REQUIRE(rhi);
  GpuResourceRegistry reg;
  auto* res = rhi->nextResourceUpdateBatch();
  REQUIRE(res);
  reg.init(*rhi, *res);

  std::array<float, 16> bytes{1.f, 2.f, 3.f};
  auto a = reg.allocate(Arena::RawTransform, sizeof(bytes));
  auto b = reg.allocate(Arena::RawTransform, sizeof(bytes));
  auto light = reg.allocate(Arena::RawLight, sizeof(bytes));
  REQUIRE(a.valid());
  REQUIRE(b.valid());
  REQUIRE(light.valid());

  // How many of the three slots are uploaded when each is given `bytes`.
  const auto write = [&] {
    const auto before = reg.slotUploads();
    for(const auto* slot : {&a, &b, &light})
      reg.updateSlot(*res, *slot, bytes.data(), sizeof(bytes));
    return reg.slotUploads() - before;
  };

  CHECK(write() == 3);
  CHECK(write() == 0);

  bytes[5] = 4.f;
  CHECK(write() == 3);
  CHECK(write() == 0);

  SECTION("a dropped batch")
  {
    reg.forgetSlotUploads();
    CHECK(write() == 3);
    CHECK(write() == 0);
  }
  SECTION("a shader wrote one arena")
  {
    reg.forgetSlotUploads(reg.buffer(Arena::RawTransform));
    CHECK(write() == 2);
    reg.forgetSlotUploads(nullptr);
    CHECK(write() == 0);
  }
  SECTION("one slot")
  {
    ossia::gpu_slot_ref ref;
    ref.arena = (uint32_t)a.arena;
    ref.offset = reg.slotOffset(a);
    ref.size = a.size;
    ref.internal_index = a.slot_index;
    ref.generation = a.generation;
    reg.forgetSlotUpload(ref);
    CHECK(write() == 1);
    // One of a slot freed since says nothing of the slot's new owner.
    reg.free(a);
    a = reg.allocate(Arena::RawTransform, sizeof(bytes));
    reg.forgetSlotUpload(ref);
    CHECK(write() == 0);
  }
  SECTION("the content serial moves with the bytes, not with the uploads")
  {
    reg.setContentTracking(true);
    const auto serial = reg.contentSerial();
    reg.forgetSlotUploads();
    CHECK(write() == 3);
    CHECK(reg.contentSerial() == serial);
    bytes[0] = 9.f;
    CHECK(write() == 3);
    CHECK(reg.contentSerial() == serial + 3);
  }

  res->release();
  reg.destroy();
}
