#pragma once
#include <ossia/dataflow/nodes/media.hpp>
#include <QString>
#include <stop_token>

namespace Freesound
{
//! Read at most thirty seconds, converted to the active score device rate.
ossia::audio_handle decodeAudition(const QString& path, int rate, std::stop_token stop);
}
