#pragma once
#include <Process/Thumbnail.hpp>

#include <QImage>

#include <score_plugin_gfx_export.h>

#include <memory>

namespace Gfx
{
class VideoStrips;

//! Whether there is nothing to see in it, as before a film fades in
[[nodiscard]] SCORE_PLUGIN_GFX_EXPORT bool isBlack(const QImage& image) noexcept;
//! The same, or a little lighter if it is dark: what is in it is recognized in
//! small. For the thumbnails only.
[[nodiscard]] SCORE_PLUGIN_GFX_EXPORT QImage lightened(QImage image);

//! The frames of a video, decoded in other threads as they come into view.
class VideoThumbnailPainter final : public Process::ThumbnailPainter
{
  SCORE_CONCRETE("4a0c5a5b-9d6a-4c5a-8d3e-0f3f0a9d6c11")
public:
  VideoThumbnailPainter();
  ~VideoThumbnailPainter() override;

  bool matches(const Process::ProcessModel& proc) const noexcept override;
  bool paint(
      QPainter& painter, const Process::ProcessModel& proc, const QRectF& rect,
      TimeVal begin, TimeVal end, const QBrush& brush) const override;
  bool drawsImages() const noexcept override { return true; }
  bool paintStrip(
      QPainter& painter, const Process::ProcessModel& proc, const QRectF& rect,
      const QRectF& seen, TimeVal begin, TimeVal end) const override;
  bool paintImage(
      QPainter& painter, const Process::ProcessModel& proc, const QRectF& rect,
      TimeVal date, Qt::Alignment align) const override;
  QString missingFile(const Process::ProcessModel& proc) const override;

private:
  std::unique_ptr<VideoStrips> m_strips;
};

class ImagesThumbnailPainter final : public Process::ThumbnailPainter
{
  SCORE_CONCRETE("c2f1f7f4-5b0e-4f0c-93a5-1f0d6f6a7e52")
public:
  bool matches(const Process::ProcessModel& proc) const noexcept override;
  bool paint(
      QPainter& painter, const Process::ProcessModel& proc, const QRectF& rect,
      TimeVal begin, TimeVal end, const QBrush& brush) const override;
  bool drawsImages() const noexcept override { return true; }
  bool isStill() const noexcept override { return true; }
  bool paintImage(
      QPainter& painter, const Process::ProcessModel& proc, const QRectF& rect,
      TimeVal date, Qt::Alignment align) const override;
  QString missingFile(const Process::ProcessModel& proc) const override;
};
}
