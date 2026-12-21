#pragma once
#include <Library/Preview/PreviewData.hpp>

#include <stop_token>

namespace Library::Preview
{
//! Companions are named relative to the scene's directory.
Result inspectScene(const QString& path, std::stop_token stop);
}
