#include <Process/MediaTrimmer.hpp>

namespace Process
{
MediaTrimmer::~MediaTrimmer() = default;
void MediaTrimmer::release(const QString&) const { }
MediaTrimmerList::~MediaTrimmerList() = default;

const MediaTrimmer* MediaTrimmerList::find(const QString& absolutePath) const noexcept
{
  for(auto& trimmer : *this)
    if(trimmer.supports(absolutePath))
      return &trimmer;
  return nullptr;
}

void MediaTrimmerList::release(const QString& absolutePath) const
{
  for(auto& trimmer : *this)
    trimmer.release(absolutePath);
}
}
