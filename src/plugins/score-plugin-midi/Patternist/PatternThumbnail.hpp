#pragma once
#include <Process/Thumbnail.hpp>

#include <ossia/detail/hash_map.hpp>

#include <QObject>

#include <memory>

namespace Patternist
{
class ProcessModel;

//! The steps of the pattern that is shown, where they are played, with a row for
//! each lane which has some.
class ThumbnailPainter final : public Process::ThumbnailPainter
{
  SCORE_CONCRETE("6f0c0e55-93d1-4b0e-8a4f-0c7f5a1d2b94")
public:
  ThumbnailPainter();
  ~ThumbnailPainter() override;

private:
  bool matches(const Process::ProcessModel& proc) const noexcept override;
  bool paint(
      QPainter& painter, const Process::ProcessModel& proc, const QRectF& rect,
      TimeVal begin, TimeVal end, const QBrush& brush) const override;
  Crowded crowded() const noexcept override { return Crowded::Overlaid; }

  //! Laid out once in time, then drawn at any zoom
  struct Steps;
  const Steps& stepsOf(const ProcessModel& proc) const;
  mutable ossia::hash_map<const QObject*, std::unique_ptr<Steps>> m_steps;
  //! What the lifetime of the processes is followed from
  QObject m_context;
};
}
