#pragma once
#include <ossia/math/safe_math.hpp>

#include <Eigen/Core>

namespace score::gfx
{
//! Eigen's allFinite() is always true under -ffast-math.
template <typename Derived>
bool allFinite(const Eigen::MatrixBase<Derived>& m) noexcept
{
  for(Eigen::Index c = 0; c < m.cols(); c++)
    for(Eigen::Index r = 0; r < m.rows(); r++)
      if(!ossia::safe_isfinite(m(r, c)))
        return false;
  return true;
}
}
