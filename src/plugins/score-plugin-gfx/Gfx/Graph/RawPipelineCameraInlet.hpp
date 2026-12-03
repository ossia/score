#pragma once
// The `camera` uniform block of a raw pipeline node when a Camera is wired to
// the node's camera input: the cameras of that scene are packed into a buffer
// the node owns, which takes the place of the `camera` auxiliary the geometry
// carries.
//
// This owns the buffer and its once-per-frame upload. Finding the scenes on
// the port and swapping the buffer in the node's bindings are the host's.

#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>

#include <ossia/dataflow/geometry_port.hpp>
#include <ossia/detail/small_vector.hpp>

#include <score_plugin_gfx_export.h>

#include <QSize>
#include <QtGui/private/qrhi_p.h>

#include <cstdint>

namespace score::gfx
{
struct SCORE_PLUGIN_GFX_TEST_EXPORT RawPipelineCameraInlet
{
  using Scenes = ossia::small_vector<ossia::scene_spec, 2>;

  //! Created the first time a wired scene has a camera; kept afterwards.
  QRhiBuffer* buffer{};
  //! RenderList frame of the last scene walk.
  int64_t frame{-1};
  //! Whether the scene walked this frame had a camera: `buffer` then backs the
  //! `camera` block, the geometry's own buffer otherwise.
  bool active{false};
  //! A hash of the camera bytes last packed (0 before any): differs when
  //! the cameras of the wired scene, or the size they are packed for, do.
  uint64_t contentHash{0};

  //! Once per RenderList frame: asks `collect(Scenes&)` for the scenes wired to
  //! the camera input and packs their cameras for a target of `renderSize`.
  //! `declaredSize` is the byte size the shader declares for the block.
  template <typename F>
  void update(
      RenderList& renderer, QRhiResourceUpdateBatch& res, QSize renderSize,
      int64_t declaredSize, const char* bufferName, F&& collect)
  {
    if(frame == renderer.frame)
      return;
    frame = renderer.frame;
    active = false;
    Scenes scenes;
    collect(scenes);
    if(scenes.empty())
      return;
    // The scene packed last, for the same target: its cameras are in the
    // buffer already. (A scene state is not written once published; what
    // changes it publishes another, or moves its counters.)
    if(scenes.size() == 1 && buffer && packedState && scenes.front().state == packedState
       && packedState->version == packedVersion
       && packedState->dirty_index == packedDirtyIndex && renderSize == packedFor
       && declaredSize == packedDeclaredSize)
    {
      active = true;
      return;
    }
    packedState.reset();
    pack(renderer, res, renderSize, declaredSize, bufferName, scenes);
    if(active && scenes.size() == 1 && scenes.front().state)
    {
      packedState = scenes.front().state;
      packedVersion = packedState->version;
      packedDirtyIndex = packedState->dirty_index;
      packedFor = renderSize;
      packedDeclaredSize = declaredSize;
    }
  }

  void release();

  //! The scenes wired to the camera input `port` also reach the renderer as
  //! geometries (a scene_spec is unwrapped into one), and the last delivery
  //! becomes NodeRenderer::geometry. Forgets them, and gives `geometry` back
  //! to the node's own geometry input when one of them had taken it. A
  //! negative `port` (no camera input) does nothing.
  static void dropGeometryOfPort(NodeRenderer& renderer, int port);

private:
  //! The one scene whose cameras `buffer` holds, kept alive so that it is
  //! told apart from another at its address, with what it was packed for.
  ossia::scene_state_ptr packedState;
  int64_t packedVersion{};
  int64_t packedDirtyIndex{};
  QSize packedFor{};
  int64_t packedDeclaredSize{};
  //! `buffer` holds the bytes contentHash is the hash of.
  bool uploaded{false};

  void pack(
      RenderList& renderer, QRhiResourceUpdateBatch& res, QSize renderSize,
      int64_t declaredSize, const char* bufferName, const Scenes& scenes);
};
}
