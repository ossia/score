#pragma once
#include <Process/Thumbnail.hpp>

namespace Messages
{
//! A row per address, a mark per message
class ThumbnailPainter final : public Process::ThumbnailPainter
{
  SCORE_CONCRETE("6d1f3c52-8a0b-4b7e-9c55-2f0f7f2f6a18")

  bool matches(const Process::ProcessModel& proc) const noexcept override;
  bool paint(
      QPainter& painter, const Process::ProcessModel& proc, const QRectF& rect,
      TimeVal begin, TimeVal end, const QBrush& brush) const override;
};
}
