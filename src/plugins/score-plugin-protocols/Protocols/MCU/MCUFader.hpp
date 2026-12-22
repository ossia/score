#pragma once
#include <ossia/math/safe_math.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>

namespace Protocols
{
// One MCU motor. Physical moves are observations, never requests to move the
// motor. Only feedback received during a grab can override the hand on release.
class MCUFader
{
public:
  static constexpr int maximum = 0x3fff;

  float moved(uint16_t value) noexcept
  {
    m_position = value;
    return value / float(maximum);
  }

  std::optional<uint16_t> feedback(float value) noexcept
  {
    if(!ossia::safe_isfinite(value))
      return {};
    m_target = std::lround(std::clamp(value, 0.f, 1.f) * maximum);
    return reconcile();
  }

  std::optional<uint16_t> touch(bool down) noexcept
  {
    m_touched = down;
    return reconcile();
  }

private:
  std::optional<uint16_t> reconcile() noexcept
  {
    if(m_touched || !m_target)
      return {};
    const auto target = m_target;
    m_target.reset();
    if(target == m_position)
      return {};
    m_position = target;
    return target;
  }

  std::optional<uint16_t> m_position;
  std::optional<uint16_t> m_target;
  bool m_touched{};
};
}
