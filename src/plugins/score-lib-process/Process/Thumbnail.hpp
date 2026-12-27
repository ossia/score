#pragma once
#include <Process/TimeValue.hpp>

#include <score/plugins/Interface.hpp>
#include <score/plugins/InterfaceList.hpp>

#include <QString>

#include <score_lib_process_export.h>

#include <cstdint>
#include <span>

class QBrush;
class QPainter;
class QRectF;

namespace Process
{
class ProcessModel;

//! Fills boxes on whole pixels of the screen, one at least: they come out the same
//! whatever part of them is painted again.
SCORE_LIB_PROCESS_EXPORT void
fillPixels(QPainter& painter, std::span<const QRectF> boxes, const QBrush& brush);

/**
 * @brief Draws what a process holds, small and at once.
 *
 * For the views which show many processes without a layer for each: called
 * while painting, for all of those on screen, it must neither decode nor wait
 * for anything.
 */
class SCORE_LIB_PROCESS_EXPORT ThumbnailPainter : public score::InterfaceBase
{
  SCORE_INTERFACE(ThumbnailPainter, "b0a4a5d2-0f0e-4a77-8d57-5e6d3f3f1a94")
public:
  ~ThumbnailPainter() override;

  virtual bool matches(const ProcessModel& proc) const noexcept = 0;

  //! What the process plays from `begin` to `end`, in its time, across `rect`.
  //! False if there will be more to draw soon, without the process changing.
  virtual bool paint(
      QPainter& painter, const ProcessModel& proc, const QRectF& rect, TimeVal begin,
      TimeVal end, const QBrush& brush) const
      = 0;

  //! Whether `paint` draws the images the process shows, and not their course.
  virtual bool drawsImages() const noexcept;

  //! For those which draw images: some of what it shows from `begin` to `end`, whole
  //! and evenly placed over all of `rect`, of which only `seen` has to be drawn.
  //! False as for `paint`.
  virtual bool paintStrip(
      QPainter& painter, const ProcessModel& proc, const QRectF& rect,
      const QRectF& seen, TimeVal begin, TimeVal end) const;

  //! Whether it shows the same image throughout: `paint` then draws it once, at
  //! the left of `rect`.
  virtual bool isStill() const noexcept;

  //! Where there is not a row for each of the processes: the images stay, else
  //! what is kept, else what can be read one over the other, else the first.
  enum class Crowded : uint8_t
  {
    Left,
    Overlaid,
    Kept
  };
  virtual Crowded crowded() const noexcept;

  //! The image that it shows at `date`, for those which draw images: where
  //! there is only room for one, whole. False if it will be there soon.
  virtual bool paintImage(
      QPainter& painter, const ProcessModel& proc, const QRectF& rect, TimeVal date,
      Qt::Alignment align) const;

  //! The file the process plays, if it could not be found
  virtual QString missingFile(const ProcessModel& proc) const;
};

class SCORE_LIB_PROCESS_EXPORT ThumbnailPainterList final
    : public score::InterfaceList<ThumbnailPainter>
{
public:
  ~ThumbnailPainterList() override;

  [[nodiscard]] const ThumbnailPainter* find(const ProcessModel& proc) const noexcept;
};
}
