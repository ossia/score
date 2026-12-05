// The guides of the Geometry viewer: the plane is the ground of the world,
// which its axes lie on, wherever auto-fit puts the camera.

#include <Threedim/GeometryViewer/Node.hpp>
#include <Threedim/GeometryViewer/SceneMonitor.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <memory>

using Catch::Approx;

TEST_CASE("The plane of the Geometry viewer stays with its axes", "[threedim][viewer]")
{
  Gfx::GeometryViewer::GeometryViewerNode node;
  node.monitor = std::make_shared<Gfx::GeometryViewer::SceneMonitor>();

  // A geometry well above the ground and away from the origin, framed
  REQUIRE(node.fitBounds(ossia::aabb{{9.f, 4.f, -1.f}, {11.f, 6.f, 1.f}}));
  CHECK(node.center[0] == Approx(10.f));
  CHECK(node.center[1] == Approx(5.f));
  CHECK(node.center[2] == Approx(0.f));

  // The plane is not brought under the geometry: it holds the axes
  CHECK(node.guides.plane);
  CHECK(node.guides.axes);
  CHECK(node.guides.origin[1] == 0.f);
  // and is drawn around what is looked at
  CHECK(node.guides.origin[0] == Approx(10.f));
  CHECK(node.guides.origin[2] == Approx(0.f));

  // The same after the geometry moved
  REQUIRE(node.fitBounds(ossia::aabb{{-1.f, -8.f, 19.f}, {1.f, -6.f, 21.f}}));
  CHECK(node.center[1] == Approx(-7.f));
  CHECK(node.guides.origin[1] == 0.f);
  CHECK(node.guides.origin[2] == Approx(20.f));

  // The views are told what the camera looks at
  Gfx::GeometryViewer::SceneMonitor::View view;
  REQUIRE(node.monitor->view.consume(view));
  CHECK(view.centre[0] == Approx(0.f));
  CHECK(view.centre[1] == Approx(-7.f));
  CHECK(view.centre[2] == Approx(20.f));
  // and how large a cell of the plane is
  CHECK(view.cell == node.guides.spacing);
  CHECK(view.cell > 0.f);

  // which follows the size of what is framed
  REQUIRE(node.fitBounds(ossia::aabb{{-0.001f, -0.001f, -0.001f}, {0.001f, 0.001f, 0.001f}}));
  REQUIRE(node.monitor->view.consume(view));
  CHECK(view.cell < 0.01f);
  REQUIRE(node.fitBounds(ossia::aabb{{-5000.f, -5000.f, -5000.f}, {5000.f, 5000.f, 5000.f}}));
  REQUIRE(node.monitor->view.consume(view));
  CHECK(view.cell > 100.f);
}
