#pragma once
#include <fmt/format.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <type_traits>

namespace Dataset::detail
{
/**
 * @brief What std::to_chars(first, last, value) writes for a finite float or
 * double: the fewest digits that read back as the value, in fixed or
 * scientific notation, whichever is shorter (fixed when both are as long), "."
 * as decimal point, an exponent of at least two digits. Of the texts as
 * short, the nearest to the value: a whole number in fixed notation has the
 * digits of its exact value.
 *
 * Apple's library has those overloads from macOS 13.3 only. @p out has room
 * for 32 characters; returns the end of what is written.
 */
template <typename T>
char* shortestText(char* out, T value) noexcept
{
  static_assert(std::is_same_v<T, float> || std::is_same_v<T, double>);
  using bits_t = std::conditional_t<std::is_same_v<T, float>, uint32_t, uint64_t>;
  bits_t bits{};
  static_assert(sizeof(bits) == sizeof(value));
  std::memcpy(&bits, &value, sizeof(bits));
  // From the bits only: score runs with denormals flushed to zero, where a
  // subnormal compares equal to 0. The sign bit is also that of -0.
  constexpr bits_t sign = bits_t(1) << (8 * sizeof(bits) - 1);
  if(bits & sign)
  {
    *out++ = '-';
    bits &= ~sign;
    std::memcpy(&value, &bits, sizeof(bits));
  }

  // value = digits * 10^exponent, the fewest digits that read back as it;
  // 0 for zero
  const auto dec = fmt::detail::dragonbox::to_decimal(value);
  char digits[24];
  const int n = int(fmt::format_to(digits, "{}", dec.significand) - digits);
  const int e = dec.exponent;
  // d.ddd * 10^x
  const int x = n - 1 + e;
  const int scientific = n + (n > 1) + 2 + (std::abs(x) >= 100 ? 3 : 2);
  const int fixed = e >= 0 ? n + e : -e < n ? n + 1 : 2 + (-e - n) + n;

  if(fixed <= scientific)
  {
    if(e == 0)
      return std::copy(digits, digits + n, out);
    // Whole, past its digits: the digits of the exact value, the nearest of
    // the texts as short
    if(e > 0)
      return fmt::format_to(out, "{:.0f}", double(value));
    if(-e < n)
    {
      out = std::copy(digits, digits + n + e, out);
      *out++ = '.';
      return std::copy(digits + n + e, digits + n, out);
    }
    *out++ = '0';
    *out++ = '.';
    out = std::fill_n(out, -e - n, '0');
    return std::copy(digits, digits + n, out);
  }

  *out++ = digits[0];
  if(n > 1)
  {
    *out++ = '.';
    out = std::copy(digits + 1, digits + n, out);
  }
  *out++ = 'e';
  *out++ = x < 0 ? '-' : '+';
  const int ax = std::abs(x);
  if(ax < 10)
    *out++ = '0';
  return fmt::format_to(out, "{}", ax);
}
}
