#pragma once
#include <string>
#include <utility>

namespace score::gfx::rtdetail
{
//! Shared by the ray tracing layer's sources: they report a failure through an
//! optional string.
inline void setError(std::string* error, std::string text)
{
  if(error)
    *error = std::move(text);
}
}
