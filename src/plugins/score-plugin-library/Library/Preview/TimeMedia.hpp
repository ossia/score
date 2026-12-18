#pragma once
#include <Library/Preview/PreviewData.hpp>

#include <stop_token>

namespace Library::Preview
{
//! Worker thread only.
Result inspectMidi(const QString& path, std::stop_token stop);
Result inspectVideo(const QString& path, bool excerpt, std::stop_token stop);
}
