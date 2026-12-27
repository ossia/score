#pragma once
#include <Process/Thumbnail.hpp>

namespace Midi
{
class ThumbnailPainter final : public Process::ThumbnailPainter
{
  SCORE_CONCRETE("c1b0d1a6-7f0b-4dd6-8f2e-8f8a3f6c7d15")

  bool matches(const Process::ProcessModel& proc) const noexcept override;
  bool paint(
      QPainter& painter, const Process::ProcessModel& proc, const QRectF& rect,
      TimeVal begin, TimeVal end, const QBrush& brush) const override;
  Crowded crowded() const noexcept override { return Crowded::Overlaid; }
};
}
