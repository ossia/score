#include <Threedim/PoseRefinement.hpp>

#include <Eigen/Dense>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <random>
#include <string>

using namespace Threedim;

namespace
{
constexpr int W = 160, H = 100;

//! What the camera at (camPos, camRot) measures for a projector at C looking
//! along fwd: per projector pixel, the camera-frame direction to its hit.
std::vector<float> measure(
    const RoomGeometry& room, const Eigen::Vector3d& C, Eigen::Vector3d fwd,
    const std::array<float, 3>& camPos, const std::array<float, 3>& camRot)
{
  fwd.normalize();
  const Eigen::Vector3d right = fwd.cross(Eigen::Vector3d::UnitY()).normalized();
  const Eigen::Vector3d up = right.cross(fwd);
  const Eigen::Matrix3d R = eulerRotation(camRot);
  const Eigen::Vector3d O(camPos[0], camPos[1], camPos[2]);
  std::vector<float> m(std::size_t(W) * H * 4, 0.f);
  for(int y = 0; y < H; y++)
    for(int x = 0; x < W; x++)
    {
      const Eigen::Vector3d r
          = (fwd + right * ((x + 0.5 - W / 2.) / 130.) - up * ((y + 0.5 - H / 2.) / 130.))
                .normalized();
      const float t = room.cast(
          {float(C.x()), float(C.y()), float(C.z())},
          {float(r.x()), float(r.y()), float(r.z())});
      if(t <= 0.f)
        continue;
      const Eigen::Vector3d X = C + double(t) * r;
      const Eigen::Vector3d d = (R.transpose() * (X - O)).normalized();
      float* q = &m[(std::size_t(y) * W + x) * 4];
      q[0] = float(d.x());
      q[1] = float(d.y());
      q[2] = float(d.z());
      q[3] = 1.f;
    }
  return m;
}
}

TEST_CASE("The camera pose is found from the outputs' projector consistency", "[threedim][pose]")
{
  const auto room = RoomGeometry::box(3.f, 2.f, 2.5f, 2.5f, 1.4f, 1.6f);
  const std::array<float, 3> truePos{0.2f, 0.1f, -0.3f}, trueRot{3.f, -5.f, 1.f};
  std::vector<std::vector<float>> maps{
      measure(room, {0.0, 1.2, 1.0}, {0.0, -0.7, -1.0}, truePos, trueRot),
      measure(room, {0.5, 1.0, 0.5}, {-1.0, -0.6, -0.3}, truePos, trueRot),
      measure(room, {-0.5, 0.8, 0.0}, {1.0, 0.0, -0.2}, truePos, trueRot)};
  std::vector<DirectionMap> dm;
  for(auto& m : maps)
    dm.push_back({&m, W, H});

  const auto fit = refineCameraPose(dm, room, {0.f, 0.f, 0.f}, {0.f, 0.f, 0.f});
  INFO("before " << fit.residualBefore << " after " << fit.residualAfter << " pos "
                 << fit.position[0] << " " << fit.position[1] << " " << fit.position[2]
                 << " rot " << fit.rotation[0] << " " << fit.rotation[1] << " "
                 << fit.rotation[2]);
  REQUIRE(fit.ok);
  CHECK(fit.outputsUsed == 3);
  CHECK(fit.residualAfter < 0.2);
  CHECK(fit.residualBefore > 5. * fit.residualAfter);
  for(int i = 0; i < 3; i++)
  {
    CHECK(std::abs(fit.position[i] - truePos[i]) < 0.03f);
    CHECK(std::abs(fit.rotation[i] - trueRot[i]) < 0.3f);
  }
}

TEST_CASE("Two runs of one output are aligned by the camera's rotation", "[threedim][pose]")
{
  const auto room = RoomGeometry::box(3.f, 2.f, 2.5f, 2.5f, 1.4f, 1.6f);
  const std::array<float, 3> rot{4.f, 9.f, -2.f};
  auto first = measure(room, {0.0, 1.2, 1.0}, {0.0, -0.7, -1.0}, {0, 0, 0}, {0, 0, 0});
  auto turned = measure(room, {0.0, 1.2, 1.0}, {0.0, -0.7, -1.0}, {0, 0, 0}, rot);
  for(std::size_t i = 0; i < turned.size(); i += 4 * 7)
    turned[i + 3] = 0.f;
  const auto a = alignDirections({{&turned, &first}});
  REQUIRE(a.ok);
  CHECK(a.residualArcmin < 0.05);
  CHECK(a.angleDeg > 5.);
  rotateDirections(turned, a.rotation);
  double worst = 0.;
  for(std::size_t i = 0; i < turned.size(); i += 4)
    if(turned[i + 3] > 0.5f && first[i + 3] > 0.5f)
    {
      const Eigen::Vector3d u(turned[i], turned[i + 1], turned[i + 2]),
          v(first[i], first[i + 1], first[i + 2]);
      worst = std::max(worst, std::atan2(u.cross(v).norm(), u.dot(v)) * 180. / M_PI * 60.);
    }
  CHECK(worst < 0.05);
}

TEST_CASE("Outputs on one wall do not constrain the camera pose", "[threedim][pose]")
{
  const auto room = RoomGeometry::box(3.f, 2.f, 2.5f, 2.5f, 1.4f, 1.6f);
  const std::array<float, 3> truePos{0.2f, 0.1f, -0.3f}, trueRot{3.f, -5.f, 1.f};
  auto m = measure(room, {0.0, 0.2, -1.5}, {0.0, 0.0, -1.0}, truePos, trueRot);
  const std::vector<DirectionMap> dm{{&m, W, H}};
  const auto fit = refineCameraPose(dm, room, {0.f, 0.f, 0.f}, {0.f, 0.f, 0.f});
  INFO(fit.status);
  CHECK_FALSE(fit.ok);
  CHECK(fit.outputsPlanar == 1);
  CHECK(fit.outputsUsed == 0);
  CHECK(fit.position == std::array<float, 3>{0.f, 0.f, 0.f});
  CHECK(fit.status.find("do not constrain") != std::string::npos);
}

TEST_CASE("A pose already right is not reported as refined", "[threedim][pose]")
{
  const auto room = RoomGeometry::box(3.f, 2.f, 2.5f, 2.5f, 1.4f, 1.6f);
  const std::array<float, 3> truePos{0.2f, 0.1f, -0.3f}, trueRot{3.f, -5.f, 1.f};
  std::vector<std::vector<float>> maps{
      measure(room, {0.0, 1.2, 1.0}, {0.0, -0.7, -1.0}, truePos, trueRot),
      measure(room, {0.5, 1.0, 0.5}, {-1.0, -0.6, -0.3}, truePos, trueRot)};
  std::vector<DirectionMap> dm;
  for(auto& m : maps)
    dm.push_back({&m, W, H});
  const auto fit = refineCameraPose(dm, room, truePos, trueRot);
  INFO(fit.status << " before " << fit.residualBefore << " after " << fit.residualAfter);
  CHECK_FALSE(fit.ok);
  CHECK(fit.residualBefore < 0.05);
  CHECK(fit.position == truePos);
  CHECK(fit.rotation == trueRot);
}

TEST_CASE("Two runs are aligned despite pixels that moved", "[threedim][pose]")
{
  const auto room = RoomGeometry::box(3.f, 2.f, 2.5f, 2.5f, 1.4f, 1.6f);
  const std::array<float, 3> rot{4.f, 9.f, -2.f};
  auto first = measure(room, {0.0, 1.2, 1.0}, {0.0, -0.7, -1.0}, {0, 0, 0}, {0, 0, 0});
  auto turned = measure(room, {0.0, 1.2, 1.0}, {0.0, -0.7, -1.0}, {0, 0, 0}, rot);
  for(std::size_t i = 0; i < turned.size(); i += 4)
    if((i / 4) % 10 < 3)
    {
      turned[i] = -turned[i];
      turned[i + 1] += 0.5f;
    }
  const auto a = alignDirections({{&turned, &first}});
  REQUIRE(a.ok);
  INFO("residual " << a.residualArcmin << " inliers " << a.inliers << " of " << a.pairs);
  const Eigen::Matrix3d R
      = Eigen::Map<const Eigen::Matrix<double, 3, 3, Eigen::RowMajor>>(a.rotation.data());
  const Eigen::Matrix3d truth = eulerRotation(rot);
  CHECK((R - truth).norm() < 1e-3);
  CHECK(a.inliers > a.pairs / 2);
}

TEST_CASE("The camera rotation alone is refined from a known position", "[threedim][pose]")
{
  const auto room = RoomGeometry::box(3.f, 2.f, 2.5f, 2.5f, 1.4f, 0.f);
  const std::array<float, 3> truePos{0.2f, 0.1f, -0.3f}, trueRot{3.f, -5.f, 1.f};
  std::vector<std::vector<float>> maps{
      measure(room, {0.0, 1.2, 1.0}, {0.0, -0.7, -1.0}, truePos, trueRot),
      measure(room, {0.5, 1.0, 0.5}, {-1.0, -0.6, -0.3}, truePos, trueRot)};
  std::vector<DirectionMap> dm;
  for(auto& m : maps)
    dm.push_back({&m, W, H});
  const auto fit = refineCameraPose(dm, room, truePos, {0.f, 0.f, 0.f}, false);
  INFO(fit.status << " before " << fit.residualBefore << " after " << fit.residualAfter);
  REQUIRE(fit.ok);
  CHECK(fit.position == truePos);
  for(int i = 0; i < 3; i++)
    CHECK(std::abs(fit.rotation[i] - trueRot[i]) < 0.3f);
}

namespace
{
//! 1 arcmin on every direction, with one in 9 of those the refinement samples
//! left for speed.
std::vector<float> noisy(std::vector<float> m, uint32_t seed)
{
  std::mt19937 rng{seed};
  std::normal_distribution<double> g(0., M_PI / 180. / 60.);
  for(std::size_t i = 0; i < m.size(); i += 4)
  {
    const std::size_t x = i / 4 % W, y = i / 4 / W;
    for(int c = 0; c < 3; c++)
      m[i + c] += float(g(rng));
    if(x / 4 % 3 != 1 || y / 4 % 3 != 1)
      m[i + 3] = 0.f;
  }
  return m;
}
}

TEST_CASE("What parallel corners leave free is kept and named", "[threedim][pose]")
{
  const auto room = RoomGeometry::box(5.f, 5.f, 3.f, 3.f, 4.f, 4.f);
  const std::array<float, 3> truePos{0.1f, 0.f, -0.1f}, trueRot{2.f, -3.f, 0.f};
  std::vector<std::vector<float>> maps{
      noisy(measure(room, {0.2, 0.1, 0.2}, {1.0, 0.0, -1.0}, truePos, trueRot), 1),
      noisy(measure(room, {-0.2, -0.1, 0.1}, {-1.0, 0.0, -1.0}, truePos, trueRot), 2)};
  std::vector<DirectionMap> dm;
  for(auto& m : maps)
    dm.push_back({&m, W, H});
  const auto fit = refineCameraPose(dm, room, {0.f, 0.3f, 0.f}, {0.f, 0.f, 0.f});
  INFO(fit.status << " pos " << fit.position[0] << " " << fit.position[1] << " "
                  << fit.position[2] << " residual " << fit.residualAfter);
  CHECK(fit.ok);
  CHECK(std::abs(fit.position[1] - 0.3f) < 0.06f);
  CHECK(fit.status.find("do not constrain") != std::string::npos);
  CHECK(fit.status.find("position along y") != std::string::npos);
}

TEST_CASE("Outputs on one wall do not pull the pose from what the corners say", "[threedim][pose]")
{
  const auto room = RoomGeometry::box(3.f, 2.f, 2.5f, 2.5f, 1.4f, 1.6f);
  const std::array<float, 3> truePos{0.2f, 0.1f, -0.3f}, trueRot{3.f, -5.f, 1.f};
  std::vector<std::vector<float>> maps{
      noisy(measure(room, {0.0, 1.2, 1.0}, {0.0, -0.7, -1.0}, truePos, trueRot), 1),
      noisy(measure(room, {0.5, 1.0, 0.5}, {-1.0, -0.6, -0.3}, truePos, trueRot), 2),
      noisy(measure(room, {0.4, 0.1, 0.2}, {0.0, 0.0, -1.0}, truePos, trueRot), 3),
      noisy(measure(room, {-0.2, 0.1, -1.2}, {1.0, 0.0, 0.0}, truePos, trueRot), 4)};
  std::vector<DirectionMap> dm;
  for(auto& m : maps)
    dm.push_back({&m, W, H});
  const auto fit = refineCameraPose(dm, room, {0.f, 0.3f, -0.3f}, {0.f, 0.f, 0.f});
  INFO(fit.status << " pos " << fit.position[0] << " " << fit.position[1] << " "
                  << fit.position[2] << " residual " << fit.residualAfter);
  REQUIRE(fit.ok);
  for(int i = 0; i < 3; i++)
  {
    CHECK(std::abs(fit.position[i] - truePos[i]) < 0.06f);
    CHECK(std::abs(fit.rotation[i] - trueRot[i]) < 0.8f);
  }
}

TEST_CASE("The projector fit refuses a map smaller than its size", "[threedim][pose]")
{
  CHECK(projectorFitResidual(std::vector<float>(16, 1.f), 100, 100) < 0.);
}
