#pragma once
#include <Process/Thumbnail.hpp>

namespace Automation
{
class ThumbnailPainter final : public Process::ThumbnailPainter
{
  SCORE_CONCRETE("0d9f1f0b-2d0c-4b0e-8a37-6d9a7f2be4c1")

  bool matches(const Process::ProcessModel& proc) const noexcept override;
  bool paint(
      QPainter& painter, const Process::ProcessModel& proc, const QRectF& rect,
      TimeVal begin, TimeVal end, const QBrush& brush) const override;
};
}
