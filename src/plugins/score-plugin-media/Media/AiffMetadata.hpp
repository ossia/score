#pragma once
#include <Media/AudioLoopMetadata.hpp>

#include <ossia/audio/chunks/aiff.h>

#include <score_plugin_media_export.h>

#include <memory>

namespace Media
{
struct SCORE_PLUGIN_MEDIA_EXPORT AiffMetadata final : AudioLoopMetadata
{
  struct Marker
  {
    QString name;
    uint32_t position{};
    uint16_t id{};
  };

  std::vector<Marker> markers;
  std::optional<ossia_aiff_inst> instrument;
  std::optional<ossia_aiff_basc> basic;
  std::optional<uint16_t> appleType;

  static std::shared_ptr<AiffMetadata>
  read(const QString& path, uint64_t frames, uint32_t rate);
};
}
