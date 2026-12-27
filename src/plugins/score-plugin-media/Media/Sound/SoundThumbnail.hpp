#pragma once
#include <Process/Thumbnail.hpp>

namespace Media::Sound
{
class ThumbnailPainter final : public Process::ThumbnailPainter
{
  SCORE_CONCRETE("5b1f6f0e-61ab-4c2f-a4b0-0a2b9be3a2ad")

  bool matches(const Process::ProcessModel& proc) const noexcept override;
  bool paint(
      QPainter& painter, const Process::ProcessModel& proc, const QRectF& rect,
      TimeVal begin, TimeVal end, const QBrush& brush) const override;
  Crowded crowded() const noexcept override { return Crowded::Kept; }
  QString missingFile(const Process::ProcessModel& proc) const override;
};
}
