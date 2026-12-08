#pragma once
#include <score/application/ApplicationContext.hpp>

#include <score_plugin_audio_export.h>

namespace Audio
{
//! What the audio engine runs at, as the settings adopted it from the driver.
struct EngineFormat
{
  double rate{48000.};
  int buffer_size{512};
  //! Largest tick the engine may run, for buffers sized once
  int max_block{8192};
};

SCORE_PLUGIN_AUDIO_EXPORT
EngineFormat engineFormat(const score::ApplicationContext& ctx);
}
