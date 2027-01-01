// =============================================================================
// L3/registry — the dynamic-texture-slot staleness sweep prevents a dangling
// bind.
//
// MECHANISM. resolveDynamicSlot() caches a NON-OWNING raw QRhiTexture* per slot,
// keyed by globalResourceId. When a producer swaps its texture (new id) the old
// slot would keep a dangling pointer that the consumer binds every frame (the
// 4-slot map rarely fills, so LRU eviction never fires) -> use-after-free. Each
// slot is therefore stamped when it is resolved this frame, and
// sweepStaleDynamicTextureSlots() (invoked per-frame from sweepMeshSlabs, after
// the resolve pass, before the bind pass) clears any slot not re-resolved since
// the previous sweep.
//
// This test drives only public methods (resolveDynamicSlot / sweepMeshSlabs /
// textureChannel) and observes the BEHAVIOUR: a slot whose texture is no longer
// resolved must be cleared (nulled) so it can never be bound as a dangling
// pointer.
//
// REGRESSION GUARD. After resolving texture A, then (a new frame) resolving only
// texture B and running the per-frame sweep, A's slot must be nullptr. Without
// the sweep it stays pointing at the orphaned A. Backend-independent, but run
// on each available backend so a real QRhi exists.
//
//   DISPLAY=:0 SCORE_TEST_API=opengl ctest -R gfx_dynamic_slot
//   DISPLAY=:0 SCORE_TEST_API=vulkan ctest -R gfx_dynamic_slot
// =============================================================================

#include <score_test/Gfx.hpp>

#include <Gfx/Graph/GpuResourceRegistry.hpp>
#include <Gfx/Graph/RenderState.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

using namespace score::test::gfx;
using Reg = score::gfx::GpuResourceRegistry;

namespace
{
struct Outcome
{
  bool skipped = false;
  std::string backend;
  bool ran = false;
  // Slot-vector snapshot after the second sweep.
  int slotCount = 0;
  bool slot0Cleared = false; // A's slot must be nulled
  bool bStillBound = false;  // B's slot must remain valid
  bool claimedStays = false;
  bool unclaimedGoes = false;
};
}

TEST_CASE(
    "dynamic-slot registry clears a stale (orphaned) texture slot",
    "[gfx][l3][registry][dynamic-slot]")
{
  const auto backend = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(backend));

  Outcome out;
  out.backend = backend_name(backend);

  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    std::string probed;
    if(!probe_api(backend, probed))
    {
      out.skipped = true;
      return;
    }

    auto st = score::gfx::createRenderState(backend, QSize{32, 32}, nullptr);
    if(!st || !st->rhi)
    {
      out.skipped = true;
      return;
    }
    QRhi& rhi = *st->rhi;

    // Two DISTINCT textures => distinct globalResourceIds. A models the
    // producer's first texture; B the one it recreates after a resolution
    // change. Both are kept alive (the guard is about the SLOT being unbound,
    // not about A being freed) so nothing is ever dereferenced stale. Owned
    // here; declared outside the reg block so they outlive the assertions.
    auto* A = rhi.newTexture(QRhiTexture::RGBA8, QSize{16, 16}, 1);
    auto* B = rhi.newTexture(QRhiTexture::RGBA8, QSize{24, 24}, 1);
    A->create();
    B->create();

    {
      Reg reg;
      const auto ch = Reg::TextureChannel::BaseColor;

      // Frame 1: the material resolves A -> slot for A is stamped this frame.
      const int slotA = reg.resolveDynamicSlot(ch, A);
      reg.sweepMeshSlabs(1); // A was just resolved -> the sweep keeps it

      // Frame 2: the producer swapped its texture; the material now resolves B
      // only. A is NOT re-resolved -> it is orphaned.
      const int slotB = reg.resolveDynamicSlot(ch, B);
      reg.sweepMeshSlabs(2); // the sweep clears A's slot; keeps B

      auto& state = reg.textureChannel(ch);
      out.slotCount = int(state.dynamicTextures.size());
      if(slotA >= 0 && slotA < out.slotCount)
        out.slot0Cleared = (state.dynamicTextures[slotA] == nullptr);
      // B must still be bound at its slot.
      if(slotB >= 0 && slotB < out.slotCount)
        out.bStillBound = (state.dynamicTextures[slotB] == B);

      // A renderer whose scene stays the same claims B: other ones sweep, and
      // resolve A, without B losing its slot. Let go of, it is swept.
      const int renderer{};
      reg.claimDynamicTextures(&renderer, 1ull << slotB);
      for(int frame = 3; frame < 6; frame++)
      {
        reg.resolveDynamicSlot(ch, A);
        reg.sweepMeshSlabs(frame);
      }
      out.claimedStays = state.dynamicTextures[slotB] == B
                         && reg.resolveDynamicSlot(ch, B) == slotB;
      reg.claimDynamicTextures(&renderer, 0);
      reg.sweepMeshSlabs(6);
      reg.sweepMeshSlabs(7);
      out.unclaimedGoes = state.dynamicTextures[slotB] == nullptr;
      out.ran = true;

      // reg destroyed at end of this block (before we free A/B): its dynamic
      // slots are non-owning, so it won't touch A/B.
    }

    delete A;
    delete B;
    st->destroy();
  });

  if(out.skipped)
    SKIP(out.backend + ": backend unavailable headless");
  INFO("backend=" << out.backend << " slots=" << out.slotCount);
  REQUIRE(out.ran);

  // A's slot (not re-resolved in frame 2) must be cleared so it can never be
  // bound as a dangling pointer.
  CHECK(out.slot0Cleared);
  // The live texture B must remain bound.
  CHECK(out.bStillBound);
  CHECK(out.claimedStays);
  CHECK(out.unclaimedGoes);
}


TEST_CASE(
    "a slot ref stamped before a registry teardown is never live after it",
    "[gfx][l3][registry][generation]")
{
  // isLive() compares the ref's generation against the arena's per-slot
  // generation table. A teardown that bumps every generation and then clears
  // the table throws the bump away: init() re-seeds every slot, and a ref
  // stamped before the teardown compares EQUAL to a freshly-allocated slot at
  // the same index -- the classic ABA. A consumer then validates a dead ref
  // and reads GPU bytes that now belong to someone else.
  const auto backend = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(backend));

  bool skipped = false;
  std::string why;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    std::string probed;
    if(!probe_api(backend, probed))
    {
      skipped = true;
      why = probed;
      return;
    }
    auto st = score::gfx::createRenderState(backend, QSize{32, 32}, nullptr);
    if(!st || !st->rhi)
    {
      skipped = true;
      why = "no rhi";
      return;
    }
    QRhi& rhi = *st->rhi;

    Reg reg;
    auto* batch = rhi.nextResourceUpdateBatch();
    reg.init(rhi, *batch);

    const auto arena = Reg::Arena::RawTransform;
    const auto slot = reg.allocate(arena, 64);
    REQUIRE(slot.valid());
    const auto stale = reg.toOssiaRef(slot);

    // Positive control: the ref IS live before anything is torn down. Without
    // this the assertions below pass just as well on a broken isLive() that
    // always returns false.
    REQUIRE(reg.isLive(stale));

    // destroyOwned(), not destroy(): destroy() is the destructor fallback that
    // nulls the arena buffers without deleting them, leaking them here.
    reg.destroyOwned();
    CHECK_FALSE(reg.isLive(stale)); // table retired, nothing to match

    // Re-init and take the SAME slot index again: this is the ABA. Its
    // generation must not collide with the one the stale ref is carrying.
    auto* batch2 = rhi.nextResourceUpdateBatch();
    reg.init(rhi, *batch2);
    const auto fresh = reg.allocate(arena, 64);
    REQUIRE(fresh.valid());
    CHECK(fresh.slot_index == slot.slot_index); // same slot: the A-B-A shape
    CHECK(fresh.generation != stale.generation);

    INFO(
        "stale gen=" << stale.generation << " fresh gen=" << fresh.generation
                     << " slot=" << fresh.slot_index);
    CHECK_FALSE(reg.isLive(stale));
    CHECK(reg.isLive(reg.toOssiaRef(fresh)));

    reg.destroyOwned();
    // RenderState has no destructor: destroy() is what frees the QRhi.
    st->destroy();
  });

  if(skipped)
    SKIP(why);
}
