#pragma once
#include <ossia/dataflow/geometry_port.hpp>

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace Gfx::GeometryViewer
{
//! A point of a cloud as the viewer draws it: 20 bytes, read by the GPU as
//! position (3 floats), color0 (4 normalised bytes), width (1 float).
struct CloudPoint
{
  float position[3];
  //! As shown on the screen, not linear.
  uint8_t rgba[4];
  //! Diameter in the units of the cloud: a gaussian splat is drawn as a disc
  //! of its own size. 0: the viewer's point size.
  float width;
};
static_assert(sizeof(CloudPoint) == 20);

/**
 * A primitive cloud (a point cloud, or gaussian splats, as the PLY, splat
 * and spz parsers give them: rows of named columns) turned into points the
 * viewer can draw: where each one is, its colour, its size.
 *
 * The points are in a shuffled order, so that the first n of them are an even
 * thinning of the whole. A cloud larger than `max_points` is thinned to that.
 */
struct CloudPoints
{
  std::shared_ptr<const std::vector<CloudPoint>> points;
  //! The points as a primitive: topology points, one vertex buffer.
  std::shared_ptr<const ossia::mesh_primitive> primitive;
  //! Where the bulk of the points is: the 1st to the 99th hundredth on each
  //! axis. A splat scene has stray points far away, and bounds that include
  //! them frame nothing. Empty (min > max) without points.
  ossia::aabb bounds{{1.f, 1.f, 1.f}, {-1.f, -1.f, -1.f}};
  //! Rows of the cloud, before any thinning.
  uint64_t source_count{};
  //! Gaussian splats: the points have a width.
  bool splats{};
};

inline constexpr std::size_t max_cloud_points = 8'000'000;

/**
 * The points of a cloud. Converted once per cloud for the whole application:
 * whoever asks next (another viewer, another thread) gets the same object for
 * as long as somebody holds it. Thread-safe. Null when the cloud has no rows
 * in memory or no x, y, z columns.
 *
 * Converts on the thread that calls it, seconds for millions of points: for
 * worker threads. The others have requestCloudPoints.
 */
std::shared_ptr<const CloudPoints>
cloudPoints(const ossia::primitive_cloud_component& cloud);

//! The points of a cloud, being made by a worker thread. Held by who waits
//! for them: once nobody does, the conversion is given up.
struct CloudRequest
{
  //! Raised once `points` is written, which does not change afterwards
  std::atomic_bool done{};
  //! Null when the cloud has nothing to draw
  std::shared_ptr<const CloudPoints> points;

  bool ready() const noexcept { return done.load(std::memory_order_acquire); }
};

/**
 * The same points without waiting for them: ready at once when somebody holds
 * them already, else converted on score::TaskPool. All who ask for a cloud
 * share one request. Thread-safe.
 *
 * Null when the cloud has no rows in memory; also, with `start` false, when
 * its points are neither made nor being made.
 */
std::shared_ptr<const CloudRequest>
requestCloudPoints(const ossia::primitive_cloud_component_ptr& cloud, bool start = true);
}
