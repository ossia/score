#pragma once
#include <score/serialization/JSONVisitor.hpp>

#include <magic_enum/magic_enum.hpp>

namespace Nodal
{
//! What magic_enum::enum_name saved.
template <typename T>
[[nodiscard]] T savedEnum(const JsonValue& v, T otherwise)
{
  return v.isString() ? magic_enum::enum_cast<T>(v.toStdString()).value_or(otherwise)
                      : otherwise;
}
}
