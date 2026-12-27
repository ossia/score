#pragma once
#include <score/tools/GainScale.hpp>

#include <score_lib_process_export.h>

namespace Process
{
//! Of clips, lanes and pads: the loudest that they can be set to is said here only.
inline constexpr score::GainScale volumeScale{};

//! A linear volume within the scale, 0 dB if it is not a number
SCORE_LIB_PROCESS_EXPORT double boundedVolume(double gain) noexcept;
}
