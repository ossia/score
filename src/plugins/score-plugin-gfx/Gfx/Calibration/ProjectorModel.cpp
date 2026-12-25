#include <Gfx/Calibration/ProjectorModel.hpp>
#include <ossia/math/safe_math.hpp>

#include <Eigen/Dense>

namespace score::gfx::procam
{

bool dlt(
    const std::vector<Vec3>& X, const std::vector<Vec2>& x, const std::vector<int>& idx,
    Mat34& P)
{
  const int n = int(idx.size());
  if(n < 6)
    return false;
  const Eigen::Matrix4d T3 = detail::normalisation<3>(X, idx);
  const Mat3 T2 = detail::normalisation<2>(x, idx);

  Eigen::MatrixXd A(2 * n, 12);
  for(int k = 0; k < n; k++)
  {
    const int i = idx[k];
    const Eigen::Vector4d Xh = T3 * X[i].homogeneous();
    const Vec3 xh = T2 * x[i].homogeneous();
    const double u = xh.x() / xh.z(), v = xh.y() / xh.z();
    A.row(2 * k) << Xh.transpose(), Eigen::RowVector4d::Zero(), -u * Xh.transpose();
    A.row(2 * k + 1) << Eigen::RowVector4d::Zero(), Xh.transpose(), -v * Xh.transpose();
  }
  Eigen::JacobiSVD<Eigen::MatrixXd> svd(A, Eigen::ComputeFullV);
  const auto& sv = svd.singularValues();
  if(!(sv(0) > 0.) || sv(10) < 1e-9 * sv(0))
    return false;
  const Eigen::VectorXd p = svd.matrixV().col(11);
  Mat34 Pn;
  Pn << p.segment<4>(0).transpose(), p.segment<4>(4).transpose(),
      p.segment<4>(8).transpose();
  P = T2.inverse() * Pn * T3;
  return allFinite(P);
}

bool decompose(Mat34 P, Model& m)
{
  Mat3 M = P.leftCols<3>();
  if(M.determinant() < 0.)
  {
    P = -P;
    M = -M;
  }
  // RQ through QR of the row-reversed transpose.
  Mat3 J;
  J << 0, 0, 1, 0, 1, 0, 1, 0, 0;
  const Mat3 Mt = (J * M).transpose();
  Eigen::HouseholderQR<Mat3> qr(Mt);
  const Mat3 Q = qr.householderQ();
  const Mat3 Rr = qr.matrixQR().triangularView<Eigen::Upper>();
  Mat3 K = J * Rr.transpose() * J;
  Mat3 R = J * Q.transpose();
  for(int i = 0; i < 3; i++)
  {
    if(K(i, i) < 0.)
    {
      K.col(i) = -K.col(i);
      R.row(i) = -R.row(i);
    }
  }
  if(R.determinant() < 0. || !(std::abs(K(2, 2)) > 1e-15))
    return false;
  const Vec3 t = K.inverse() * P.col(3);
  K /= K(2, 2);
  m.fx = K(0, 0);
  m.fy = K(1, 1);
  m.cx = K(0, 2);
  m.cy = K(1, 2);
  m.R = R;
  m.t = t;
  m.k1 = m.k2 = 0.;
  return ossia::safe_isfinite(m.fx) && ossia::safe_isfinite(m.fy) && m.fx > 0. && m.fy > 0.
         && allFinite(m.t);
}

double rms(
    const Model& m, const std::vector<Vec3>& X, const std::vector<Vec2>& x,
    const std::vector<int>& idx)
{
  if(idx.empty())
    return 0.;
  double s = 0.;
  for(int i : idx)
  {
    const double e = reprojectionError(m, X[i], x[i]);
    if(!ossia::safe_isfinite(e) || e == std::numeric_limits<double>::max())
      return std::numeric_limits<double>::infinity();
    s += e * e;
  }
  return std::sqrt(s / double(idx.size()));
}

namespace
{
//! fx fy cx cy, rotation, t, k1 k2.
constexpr int parameters = 12;

std::vector<int> activeParameters(bool distortion, bool poseOnly)
{
  std::vector<int> active;
  if(!poseOnly)
    active = {0, 1, 2, 3};
  for(int j = 4; j < 10; j++)
    active.push_back(j);
  if(distortion && !poseOnly)
  {
    active.push_back(10);
    active.push_back(11);
  }
  return active;
}

Model moved(const Model& base, const std::vector<int>& active, const Eigen::VectorXd& reduced)
{
  Eigen::Matrix<double, parameters, 1> d = Eigen::Matrix<double, parameters, 1>::Zero();
  for(std::size_t k = 0; k < active.size(); k++)
    d(active[k]) = reduced(k);
  Model r = base;
  r.fx += d(0);
  r.fy += d(1);
  r.cx += d(2);
  r.cy += d(3);
  const Vec3 w = d.segment<3>(4);
  const double a = w.norm();
  if(a > 0.)
    r.R = Eigen::AngleAxisd(a, w / a).toRotationMatrix() * base.R;
  r.t = base.t + d.segment<3>(7);
  r.k1 += d(10);
  r.k2 += d(11);
  return r;
}

void residuals(
    const Model& m, const std::vector<Vec3>& X, const std::vector<Vec2>& x,
    const std::vector<int>& idx, Eigen::VectorXd& r)
{
  r.resize(2 * idx.size());
  for(std::size_t k = 0; k < idx.size(); k++)
  {
    Vec2 p;
    if(!m.project(X[idx[k]], p))
      p = x[idx[k]] + Vec2(1e3, 1e3);
    r.segment<2>(2 * k) = p - x[idx[k]];
  }
}

std::array<double, parameters> differenceSteps(const Model& m)
{
  const double t = 1e-7 * (1. + m.t.norm());
  return {1e-4 * m.fx, 1e-4 * m.fy, 1e-3, 1e-3, 1e-7, 1e-7, 1e-7, t, t, t, 1e-7, 1e-7};
}

void jacobian(
    const Model& m, const std::vector<Vec3>& X, const std::vector<Vec2>& x,
    const std::vector<int>& idx, const std::vector<int>& active,
    const std::array<double, parameters>& steps, Eigen::MatrixXd& J)
{
  const int np = int(active.size());
  J.resize(2 * idx.size(), np);
  Eigen::VectorXd rp, rm;
  for(int j = 0; j < np; j++)
  {
    Eigen::VectorXd d = Eigen::VectorXd::Zero(np);
    const double h = std::max(steps[active[j]], 1e-12);
    d(j) = h;
    residuals(moved(m, active, d), X, x, idx, rp);
    d(j) = -h;
    residuals(moved(m, active, d), X, x, idx, rm);
    J.col(j) = (rp - rm) / (2. * h);
  }
}
}

void refine(
    Model& m, const std::vector<Vec3>& X, const std::vector<Vec2>& x,
    const std::vector<int>& idx, bool distortion, int maxIterations,
    bool poseOnly)
{
  const auto active = activeParameters(distortion, poseOnly);
  const int np = int(active.size());
  if(int(idx.size()) * 2 < np)
    return;

  Eigen::VectorXd r, r2;
  residuals(m, X, x, idx, r);
  double cost = r.squaredNorm();
  double lambda = 1e-3;
  const auto steps = differenceSteps(m);

  Eigen::MatrixXd Jac;
  for(int it = 0; it < maxIterations; it++)
  {
    jacobian(m, X, x, idx, active, steps, Jac);
    const Eigen::MatrixXd JtJ = Jac.transpose() * Jac;
    const Eigen::VectorXd g = Jac.transpose() * r;
    if(g.lpNorm<Eigen::Infinity>() < 1e-12)
      break;

    bool improved = false;
    for(int tries = 0; tries < 12; tries++)
    {
      Eigen::MatrixXd A = JtJ;
      for(int j = 0; j < np; j++)
        A(j, j) += lambda * std::max(JtJ(j, j), 1e-12);
      const Eigen::VectorXd delta = A.ldlt().solve(-g);
      if(!allFinite(delta))
      {
        lambda *= 10.;
        continue;
      }
      const Model cand = moved(m, active, delta);
      residuals(cand, X, x, idx, r2);
      const double c2 = r2.squaredNorm();
      if(c2 < cost)
      {
        const double rel = (cost - c2) / std::max(cost, 1e-300);
        m = cand;
        r = r2;
        cost = c2;
        lambda = std::max(lambda / 10., 1e-12);
        improved = true;
        if(rel < 1e-12)
          it = maxIterations;
        break;
      }
      lambda *= 10.;
    }
    if(!improved)
      break;
  }
}

PointSpread spread(const std::vector<Vec3>& X, const std::vector<int>& idx)
{
  PointSpread s;
  if(idx.empty())
    return s;
  for(int i : idx)
    s.centroid += X[i];
  s.centroid /= double(idx.size());
  Mat3 cov = Mat3::Zero();
  for(int i : idx)
  {
    const Vec3 d = X[i] - s.centroid;
    cov += d * d.transpose();
  }
  Eigen::SelfAdjointEigenSolver<Mat3> es(cov);
  s.variance = es.eigenvalues();
  s.axes = es.eigenvectors();
  return s;
}

namespace
{
constexpr auto planarError
    = "the 3D points lie on one plane, within their noise: a projection with unknown "
      "intrinsics needs points well off a single plane, or locked intrinsics";

std::vector<int> range(int n)
{
  std::vector<int> v(n);
  std::iota(v.begin(), v.end(), 0);
  return v;
}

//! The thickness of the points over their extent.
double flatness(const std::vector<Vec3>& X, const std::vector<int>& idx)
{
  const auto v = spread(X, idx).variance;
  return v(2) > 0. ? std::sqrt(std::max(0., v(0)) / v(2)) : 0.;
}

//! The variance of the points' distance to `plane` that their neighbours in
//! the image do not share: what is left of an affine fit over the nearest
//! ones. Points scattered through a volume have no such neighbours, so it is
//! bounded by what a depth camera can be wrong by.
double noiseVariance(
    const std::vector<Vec3>& X, const std::vector<Vec2>& x, const std::vector<int>& idx,
    const PointSpread& plane)
{
  constexpr std::size_t around = 12;
  const std::size_t n = idx.size();
  if(n < 100)
    return 0.;
  const Vec3 normal = plane.axes.col(0);
  const std::size_t probes = std::min<std::size_t>(n, 400);
  std::vector<double> var;
  std::vector<std::pair<double, int>> order(n);
  for(std::size_t p = 0; p < probes; p++)
  {
    const Vec2 c = x[idx[p * n / probes]];
    for(std::size_t k = 0; k < n; k++)
      order[k] = {(x[idx[k]] - c).squaredNorm(), idx[k]};
    std::nth_element(order.begin(), order.begin() + around, order.end());
    Eigen::Matrix<double, around, 3> A;
    Eigen::Matrix<double, around, 1> h;
    for(std::size_t k = 0; k < around; k++)
    {
      const int i = order[k].second;
      A.row(k) << 1., x[i].x() - c.x(), x[i].y() - c.y();
      h(k) = normal.dot(X[i] - plane.centroid);
    }
    const Eigen::ColPivHouseholderQR<decltype(A)> qr(A);
    const Vec3 fit = qr.solve(h);
    var.push_back((A * fit - h).squaredNorm() / double(around - qr.rank()));
  }
  std::nth_element(var.begin(), var.begin() + var.size() / 2, var.end());
  const double bound = 0.04 * 0.04 * plane.variance(2) / double(n);
  return std::min(var[var.size() / 2], bound);
}

//! Whether the relief of the points is too little, against the noise on them,
//! to tell the intrinsics from the pose: noise in the relief biases both by
//! about its share of the relief's variance (a projector 2.5 m away by 5 cm here).
bool planarWithinNoise(
    const std::vector<Vec3>& X, const std::vector<Vec2>& x, const std::vector<int>& idx,
    double extraVariance = 0.)
{
  if(coplanar(X, idx))
    return true;
  const auto plane = spread(X, idx);
  const double relief = plane.variance(0) / double(idx.size());
  return relief < 25. * std::max(noiseVariance(X, x, idx, plane), extraVariance);
}

double meanDepth(const Model& m, const std::vector<Vec3>& X, const std::vector<int>& idx)
{
  double z = 0.;
  for(int i : idx)
    z += (m.R * X[i] + m.t).z();
  return z / double(std::max<std::size_t>(1, idx.size()));
}

}

namespace detail
{
bool constrained(
    const Model& m, const std::vector<Vec3>& X, const std::vector<Vec2>& x,
    const std::vector<int>& idx, bool distortion, bool poseOnly)
{
  const auto active = activeParameters(distortion, poseOnly);
  const int np = int(active.size());
  Eigen::MatrixXd J;
  jacobian(m, X, x, idx, active, differenceSteps(m), J);
  Eigen::VectorXd r;
  residuals(m, X, x, idx, r);
  const Eigen::VectorXd norms = J.colwise().norm();
  if(!allFinite(J) || !(norms.minCoeff() > 0.))
    return false;
  const Eigen::MatrixXd Js = J * norms.cwiseInverse().asDiagonal();
  Eigen::SelfAdjointEigenSolver<Eigen::MatrixXd> es(Js.transpose() * Js);
  const auto& ev = es.eigenvalues();
  if(!(ev(0) > 1e-15 * ev(np - 1)))
    return false;
  const double s2 = r.squaredNorm() / double(std::max<int>(1, int(r.size()) - np));
  const Eigen::MatrixXd half = norms.cwiseInverse().asDiagonal() * es.eigenvectors()
                               * ev.cwiseSqrt().cwiseInverse().asDiagonal();
  const Eigen::MatrixXd cov = s2 * half * half.transpose();

  const int rot = poseOnly ? 0 : 4;
  Mat3 tx;
  tx << 0., -m.t.z(), m.t.y(), m.t.z(), 0., -m.t.x(), -m.t.y(), m.t.x(), 0.;
  Eigen::Matrix<double, 3, 6> dp;
  dp << -m.R.transpose() * tx, -m.R.transpose();
  const Mat3 position = dp * cov.block<6, 6>(rot, rot) * dp.transpose();
  if(!(std::sqrt(position.trace()) < 0.1 * std::abs(meanDepth(m, X, idx))))
    return false;
  return poseOnly
         || (std::sqrt(cov(0, 0)) < 0.1 * m.fx && std::sqrt(cov(1, 1)) < 0.1 * m.fy);
}
}

namespace
{
std::vector<int> within(
    const Model& m, const std::vector<Vec3>& X, const std::vector<Vec2>& x,
    const std::vector<int>& all, double threshold)
{
  std::vector<int> in;
  for(int i : all)
    if(reprojectionError(m, X[i], x[i]) < threshold)
      in.push_back(i);
  return in;
}

//! The largest set of points that `hypotheses` (sample -> models) of six (or
//! `minimal`) random ones explain within the threshold.
template <typename F>
std::vector<int> consensus(
    const std::vector<Vec3>& X, const std::vector<Vec2>& x, const std::vector<int>& all,
    int minimal, const Options& opt, F&& hypotheses)
{
  const int N = int(all.size());
  std::mt19937 rng(opt.seed);
  std::uniform_int_distribution<int> pick(0, N - 1);
  std::vector<int> best;
  int maxIter = std::max(1, opt.ransacIterations);
  for(int it = 0; it < maxIter; it++)
  {
    std::vector<int> sample;
    while(int(sample.size()) < minimal)
    {
      const int k = pick(rng);
      if(std::find(sample.begin(), sample.end(), k) == sample.end())
        sample.push_back(k);
    }
    for(const Model& m : hypotheses(sample))
    {
      auto cur = within(m, X, x, all, opt.ransacThreshold);
      if(cur.size() <= best.size())
        continue;
      best = std::move(cur);
      const double pAll = std::pow(double(best.size()) / N, double(minimal));
      if(opt.ransacConfidence > 0. && pAll > 1e-12 && pAll < 1.)
      {
        const double need
            = std::min(1e8, std::log(1. - opt.ransacConfidence) / std::log(1. - pAll));
        maxIter = std::min(maxIter, int(std::ceil(need)) + it + 1);
      }
      else if(pAll >= 1.)
        return best;
    }
  }
  return best;
}

//! A tenth of the points: fewer agree on a wrong model by chance.
std::string minority(std::size_t inliers, int N)
{
  if(inliers * 10 >= std::size_t(N))
    return {};
  return "only " + std::to_string(inliers) + " of " + std::to_string(N)
         + " points agree on a projector";
}
}

Result solve(
    const std::vector<Vec3>& X, const std::vector<Vec2>& x, const Options& opt)
{
  Result res;
  const int N = int(std::min(X.size(), x.size()));
  res.mask.assign(N, 0);
  if(N < 6)
  {
    res.error = "at least 6 correspondences are needed";
    return res;
  }

  const auto all = range(N);
  for(int i = 0; i < N; i++)
    if(!allFinite(X[i]) || !allFinite(x[i]))
    {
      res.error = "a correspondence is not finite";
      return res;
    }
  // Wrong pairs count as noise here, and could hide the relief of the others:
  // under RANSAC the points that agree are judged below.
  const bool planar = planarWithinNoise(X, x, all);
  if(planar && (!opt.ransac || coplanar(X, all)))
  {
    res.error = planarError;
    return res;
  }
  auto fail = [&](std::string error) {
    res.ok = false;
    res.error = planar ? planarError : std::move(error);
    return res;
  };

  std::vector<int> inl = all;
  if(opt.ransac)
  {
    inl = consensus(X, x, all, 6, opt, [&](const std::vector<int>& sample) {
      std::vector<Model> m(1);
      Mat34 P;
      if(!dlt(X, x, sample, P) || !decompose(P, m[0]))
        m.clear();
      return m;
    });
    if(inl.size() < 6)
      return fail("RANSAC found no consensus");
  }

  Mat34 P;
  if(!dlt(X, x, inl, P) || !decompose(P, res.model))
    return fail("degenerate correspondences");

  refine(res.model, X, x, inl, false, opt.maxIterations);
  if(opt.distortion)
    refine(res.model, X, x, inl, true, opt.maxIterations);

  for(int round = 0; opt.ransac && round < 5; round++)
  {
    auto again = within(res.model, X, x, all, opt.ransacThreshold);
    if(again.size() < 6 || again == inl)
      break;
    inl = std::move(again);
    refine(res.model, X, x, inl, opt.distortion, opt.maxIterations);
  }

  for(int i : inl)
    res.mask[i] = 1;
  res.inliers = int(inl.size());
  res.rms = rms(res.model, X, x, inl);
  if(!(ossia::safe_isfinite(res.rms) && res.model.fx > 0. && res.model.fy > 0.))
    return fail("the refinement diverged or left a point behind the projector");
  if(auto e = minority(inl.size(), N); !e.empty())
    return fail(std::move(e));
  const double lateral
      = res.rms * meanDepth(res.model, X, inl) / std::sqrt(2. * res.model.fx * res.model.fy);
  if(planarWithinNoise(X, x, inl, lateral * lateral))
  {
    res.error = planarError;
    return res;
  }
  if(!detail::constrained(res.model, X, x, inl, opt.distortion, false))
    return fail("the points do not determine the intrinsics: spread them out, or lock the "
                "intrinsics");
  res.ok = true;
  return res;
}

namespace detail
{

bool poseDLT(
    const std::vector<Vec3>& X, const std::vector<Vec2>& xn, const std::vector<int>& idx,
    Mat3& R, Vec3& t)
{
  const int n = int(idx.size());
  if(n < 6)
    return false;
  const Eigen::Matrix4d T3 = normalisation<3>(X, idx);
  Eigen::MatrixXd A(2 * n, 12);
  for(int k = 0; k < n; k++)
  {
    const Eigen::Vector4d Xh = T3 * X[idx[k]].homogeneous();
    const double u = xn[idx[k]].x(), v = xn[idx[k]].y();
    A.row(2 * k) << Xh.transpose(), Eigen::RowVector4d::Zero(), -u * Xh.transpose();
    A.row(2 * k + 1) << Eigen::RowVector4d::Zero(), Xh.transpose(), -v * Xh.transpose();
  }
  Eigen::JacobiSVD<Eigen::MatrixXd> svd(A, Eigen::ComputeFullV);
  const auto& sv = svd.singularValues();
  if(!(sv(0) > 0.) || sv(10) < 1e-9 * sv(0))
    return false;
  const Eigen::VectorXd p = svd.matrixV().col(11);
  Mat34 P;
  P << p.segment<4>(0).transpose(), p.segment<4>(4).transpose(),
      p.segment<4>(8).transpose();
  P = P * T3;
  Mat3 M = P.leftCols<3>();
  if(M.determinant() < 0.)
  {
    P = -P;
    M = -M;
  }
  Eigen::JacobiSVD<Mat3> ms(M, Eigen::ComputeFullU | Eigen::ComputeFullV);
  const double scale = ms.singularValues().mean();
  if(!(scale > 1e-15))
    return false;
  R = ms.matrixU() * ms.matrixV().transpose();
  t = P.col(3) / scale;
  int front = 0;
  for(int i : idx)
    front += (R * X[i] + t).z() > 0. ? 1 : -1;
  if(front < 0)
    return false;
  return allFinite(R) && allFinite(t);
}

bool posePlanar(
    const std::vector<Vec3>& X, const std::vector<Vec2>& xn, const std::vector<int>& idx,
    Mat3& R, Vec3& t)
{
  const int n = int(idx.size());
  if(n < 4)
    return false;
  const auto sp = spread(X, idx);
  if(!(sp.variance(2) > 0.) || sp.variance(1) < 1e-8 * sp.variance(2))
    return false;
  const Vec3 c = sp.centroid;
  const Vec3 e1 = sp.axes.col(2).normalized();
  const Vec3 e3 = sp.axes.col(0).normalized();
  const Vec3 e2 = e3.cross(e1);

  std::vector<Vec2> plane(X.size());
  for(int i : idx)
    plane[i] = Vec2((X[i] - c).dot(e1), (X[i] - c).dot(e2));
  const Mat3 Tp = normalisation<2>(plane, idx);
  const Mat3 Tn = normalisation<2>(xn, idx);
  Eigen::MatrixXd A(2 * n, 9);
  for(int k = 0; k < n; k++)
  {
    const Vec3 a = Tp * plane[idx[k]].homogeneous();
    const Vec3 b = Tn * xn[idx[k]].homogeneous();
    const double u = b.x() / b.z(), v = b.y() / b.z();
    A.row(2 * k) << a.transpose(), Eigen::RowVector3d::Zero(), -u * a.transpose();
    A.row(2 * k + 1) << Eigen::RowVector3d::Zero(), a.transpose(), -v * a.transpose();
  }
  Eigen::JacobiSVD<Eigen::MatrixXd> svd(A, Eigen::ComputeFullV);
  const auto& sv = svd.singularValues();
  if(sv.size() >= 8 && !(sv(7) > 1e-10 * sv(0)))
    return false;
  const Eigen::VectorXd h = svd.matrixV().col(8);
  Mat3 H;
  H << h.segment<3>(0).transpose(), h.segment<3>(3).transpose(),
      h.segment<3>(6).transpose();
  H = Tn.inverse() * H * Tp;
  const double l = 2. / (H.col(0).norm() + H.col(1).norm());
  if(!ossia::safe_isfinite(l))
    return false;
  Vec3 r1 = H.col(0) * l, r2 = H.col(1) * l, tp = H.col(2) * l;
  if(tp.z() < 0.)
  {
    r1 = -r1;
    r2 = -r2;
    tp = -tp;
  }
  Mat3 Rp;
  Rp.col(0) = r1;
  Rp.col(1) = r2;
  Rp.col(2) = r1.cross(r2);
  Eigen::JacobiSVD<Mat3> rs(Rp, Eigen::ComputeFullU | Eigen::ComputeFullV);
  Rp = rs.matrixU() * rs.matrixV().transpose();
  if(Rp.determinant() < 0.)
    return false;
  Mat3 B;
  B.col(0) = e1;
  B.col(1) = e2;
  B.col(2) = e3;
  R = Rp * B.transpose();
  t = tp - R * c;
  return allFinite(R) && allFinite(t);
}
}

namespace
{
//! The other pose that a plane seen in weak perspective nearly allows: its
//! relief along the line of sight reversed (Schweighofer & Pinz 2006).
Model mirroredPose(const Model& m, const PointSpread& plane)
{
  const Vec3 c = m.R * plane.centroid + m.t;
  const Vec3 l = c.normalized(), n = plane.axes.col(0);
  Model o = m;
  o.R = (Mat3::Identity() - 2. * l * l.transpose()) * m.R
        * (Mat3::Identity() - 2. * n * n.transpose());
  o.t = c - o.R * plane.centroid;
  return o;
}
}

namespace detail
{
bool indistinguishable(const Model& a, const Model& b, double rmsA, double rmsB, int n)
{
  if(!ossia::safe_isfinite(rmsA) || !ossia::safe_isfinite(rmsB)
     || Eigen::AngleAxisd(a.R * b.R.transpose()).angle() < 0.05)
    return false;
  const double ca = rmsA * rmsA * n, cb = rmsB * rmsB * n;
  return std::abs(ca - cb) < 9. * std::min(ca, cb) / double(std::max(1, 2 * n - 6));
}
}

Result solvePose(
    const std::vector<Vec3>& X, const std::vector<Vec2>& x, const Model& known,
    const Options& opt)
{
  Result res;
  const int N = int(std::min(X.size(), x.size()));
  res.mask.assign(N, 0);
  const auto all = range(N);
  if(N >= 2 && collinear(X, all))
  {
    res.error = "the 3D points are collinear";
    return res;
  }
  if(N < 4 || (N < 6 && flatness(X, all) > 0.02))
  {
    res.error = "at least 4 coplanar or 6 correspondences are needed";
    return res;
  }

  std::vector<Vec2> xn(N);
  for(int i = 0; i < N; i++)
    xn[i] = known.normalise(x[i]);

  // On points near a plane the general estimate rests on their noise, and off
  // one the planar estimate is wrong: both are tried in between.
  auto estimates = [&](const std::vector<int>& idx) {
    std::vector<Model> out;
    Model m = known;
    if(flatness(X, idx) < 0.2 && detail::posePlanar(X, xn, idx, m.R, m.t))
    {
      out.push_back(m);
      out.push_back(mirroredPose(m, spread(X, idx)));
    }
    if(idx.size() >= 6 && detail::poseDLT(X, xn, idx, m.R, m.t))
      out.push_back(m);
    return out;
  };

  bool ambiguous = false;
  auto fit = [&](const std::vector<int>& idx) {
    std::vector<std::pair<double, Model>> fits;
    for(Model m : estimates(idx))
    {
      refine(m, X, x, idx, false, opt.maxIterations, true);
      fits.emplace_back(rms(m, X, x, idx), m);
    }
    if(fits.empty())
      return false;
    const auto best = std::min_element(
        fits.begin(), fits.end(), [](auto& a, auto& b) { return a.first < b.first; });
    res.model = best->second;
    ambiguous = std::any_of(fits.begin(), fits.end(), [&](auto& f) {
      return detail::indistinguishable(
          best->second, f.second, best->first, f.first, int(idx.size()));
    });
    return true;
  };

  std::vector<int> inl = all;
  const int minimal = N < 6 ? 4 : 6;
  if(opt.ransac)
  {
    inl = consensus(X, x, all, minimal, opt, estimates);
    if(int(inl.size()) < minimal)
    {
      res.error = "RANSAC found no consensus";
      return res;
    }
  }

  if(!fit(inl))
  {
    res.error = "degenerate correspondences";
    return res;
  }
  for(int round = 0; opt.ransac && round < 5; round++)
  {
    auto again = within(res.model, X, x, all, opt.ransacThreshold);
    if(int(again.size()) < minimal || again == inl)
      break;
    inl = std::move(again);
    refine(res.model, X, x, inl, false, opt.maxIterations, true);
  }

  for(int i : inl)
    res.mask[i] = 1;
  res.inliers = int(inl.size());
  res.rms = rms(res.model, X, x, inl);
  if(!ossia::safe_isfinite(res.rms))
    res.error = "the refinement diverged or left a point behind the projector";
  else if(auto e = minority(inl.size(), N); !e.empty())
    res.error = std::move(e);
  else if(ambiguous)
    res.error = detail::ambiguousPose;
  else if(!detail::constrained(res.model, X, x, inl, false, true))
    res.error = detail::loosePose;
  res.ok = res.error.empty();
  return res;
}
}
