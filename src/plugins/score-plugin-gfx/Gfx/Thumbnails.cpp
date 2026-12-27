#include "Thumbnails.hpp"

#include <Process/Dataflow/Port.hpp>

#include <Gfx/Images/Process.hpp>
#include <Gfx/Video/Process.hpp>
#include <Video/Thumbnailer.hpp>

#include <score/tools/ProjectFiles.hpp>
#include <score/tools/ThreadPool.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/flat_map.hpp>
#include <ossia/detail/flicks.hpp>
#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/lockfree_queue.hpp>
#include <ossia/detail/math.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QPainter>
#include <QPixmapCache>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <span>
#include <utility>
#include <vector>

namespace Gfx
{
namespace
{
using clock = std::chrono::steady_clock;
constexpr int thumbnail_height = 96;

//! As many images as fit from one end of `rect` to the other, each in the same width
//! which it fills. dateOf(i, count) tells which one, imageAt(i, date) gives it.
void paintStrip(
    QPainter& p, const QRectF& rect, const QRectF& seen, double aspect, auto dateOf,
    auto imageAt)
{
  const QRectF shown = rect & seen;
  const double natural = rect.height() * aspect;
  if(!(natural >= 4.) || shown.isEmpty())
    return;
  const auto count = std::max(int64_t(1), int64_t(std::llround(rect.width() / natural)));
  const double width = rect.width() / double(count);
  const auto edge
      = [&](int64_t i) { return std::round(rect.x() + double(i) * width); };

  p.save();
  p.setClipRect(shown, Qt::IntersectClip);
  p.setRenderHint(QPainter::SmoothPixmapTransform, true);
  const auto first = int64_t((shown.left() - rect.x()) / width);
  for(auto i = first; i < count && edge(i) < shown.right(); i++)
  {
    const auto img = imageAt(i, dateOf(i, count));
    if(!img)
      continue;
    // A line of the clip stays between two of them
    const double gap = i + 1 < count && width >= 8. ? 1. : 0.;
    const QRectF cell{edge(i), rect.y(), edge(i + 1) - edge(i) - gap, rect.height()};
    if(!(cell.width() > 0.))
      continue;
    const auto part = cell.size().scaled(QSizeF{img->size()}, Qt::KeepAspectRatio);
    p.drawImage(
        cell, *img,
        QRectF{
            QPointF{(img->width() - part.width()) / 2., (img->height() - part.height()) / 2.},
            part});
  }
  p.restore();
}

void paintFitted(
    QPainter& p, const QRectF& rect, const QImage& img, Qt::Alignment align)
{
  const QSizeF size = QSizeF{img.size()}.scaled(rect.size(), Qt::KeepAspectRatio);
  p.save();
  p.setRenderHint(QPainter::SmoothPixmapTransform, true);
  const double left = rect.width() - size.width();
  p.drawImage(
      QRectF{
          {rect.x() + (align & Qt::AlignRight ? left : left / 2.),
           rect.center().y() - size.height() / 2.},
          size},
      img);
  p.restore();
}
}

namespace
{
//! Of the brightness of an image in small: below it is what share of its pixels
int brightnessAt(const QImage& img, double share) noexcept
{
  std::array<int32_t, 256> count{};
  int32_t total = 0;
  for(int y = 0; y < img.height(); y += 2)
    for(int x = 0; x < img.width(); x += 2, total++)
      count[qGray(img.pixel(x, y))]++;
  const auto below = int32_t(total * share);
  int32_t sum = 0;
  for(int i = 0; i < 256; i++)
    if((sum += count[i]) > below)
      return i;
  return 255;
}
}

bool isBlack(const QImage& image) noexcept
{
  return image.isNull() || brightnessAt(image, 0.98) < 24;
}

QImage lightened(QImage image)
{
  constexpr int wanted = 150;
  const int bright = image.isNull() ? 0 : brightnessAt(image, 0.95);
  if(bright < 4 || bright >= wanted)
    return image;
  const double gamma
      = std::clamp(std::log(wanted / 255.) / std::log(bright / 255.), 0.6, 1.);
  std::array<uchar, 256> table;
  for(int i = 0; i < 256; i++)
    table[i] = uchar(std::lround(255. * std::pow(i / 255., gamma)));
  image.convertTo(QImage::Format_RGB888);
  for(int y = 0; y < image.height(); y++)
    for(auto &c : std::span{image.scanLine(y), std::size_t(3 * image.width())})
      c = table[c];
  return image;
}

/**
 * The images of the videos which were painted lately, by date in their file.
 *
 * Interface thread only. What is missing is decoded a batch at a time for each
 * file, and shows up in the queue of the batch until the next paint.
 */
class VideoStrips
{
public:
  struct Frame
  {
    QImage image;
    clock::time_point used, received;
    //! Before it was made lighter
    bool black{};
  };
  struct Decoded
  {
    int64_t date{};
    QImage image;
    bool black{};
  };
  struct Batch
  {
    std::vector<int64_t> dates;
    ossia::spsc_queue<Decoded> images;
    std::atomic<double> aspect{};
    std::atomic_bool done{};
  };
  struct Strip
  {
    ossia::flat_map<int64_t, Frame> frames;
    std::vector<int64_t> wanted;
    std::shared_ptr<Batch> batch;
    double aspect{16. / 9.};
    clock::time_point used;
  };

  Strip& at(const QString& path)
  {
    const auto now = clock::now();
    if(!m_strips.contains(path))
      forgetUnused(m_strips, max_files, now);
    auto& strip = m_strips[path];
    strip.used = now;
    receive(strip, now);
    return strip;
  }

  //! The image at this date, or the closest there is, which may be none.
  //! `complete` becomes false when a better one is on its way.
  static const QImage* find(Strip& strip, int64_t date, bool& complete)
  {
    const auto now = clock::now();
    if(const auto it = strip.frames.find(date); date < 0 && it == strip.frames.end())
    {
      complete = false;
      strip.wanted.push_back(date);
      return nullptr;
    }
    auto it = strip.frames.lower_bound(date);
    if(it != strip.frames.end() && it->first == date)
    {
      it->second.used = now;
      if(!it->second.image.isNull())
        return &it->second.image;
      // The file may be there by now
      if(now - it->second.received > retry)
        strip.wanted.push_back(date);
      return nullptr;
    }
    complete = false;
    strip.wanted.push_back(date);
    if(it == strip.frames.end())
    {
      if(it == strip.frames.begin())
        return nullptr;
      --it;
    }
    return it->second.image.isNull() ? nullptr : &it->second.image;
  }

  //! In place of a date: the first image from there which is not black
  static constexpr int64_t firstFrom(int64_t date) noexcept { return -1 - date; }

  //! For where something has to be recognized: the image at this date or, if it is
  //! black, the first one after it which is not.
  static const QImage* findSeen(Strip& strip, int64_t date, bool& complete)
  {
    const auto image = find(strip, date, complete);
    if(const auto it = strip.frames.find(date);
       it != strip.frames.end() && !it->second.image.isNull() && it->second.black)
      if(const auto other = find(strip, firstFrom(date), complete))
        return other;
    return image;
  }

  //! Once what is in view was asked for.
  static void decode(const QString& path, Strip& strip)
  {
    if(strip.batch || strip.wanted.empty())
    {
      strip.wanted.clear();
      return;
    }
    // In one direction: a video is read forward
    std::ranges::sort(strip.wanted);
    strip.wanted.erase(
        std::ranges::unique(strip.wanted).begin(), strip.wanted.end());
    auto batch = std::make_shared<Batch>();
    batch->dates = std::exchange(strip.wanted, {});
    strip.batch = batch;
    score::TaskPool::instance().post([path, batch = std::move(batch)] {
      ::Video::VideoThumbnailer reader{path};
      reader.setupRescale(thumbnail_height);
      batch->aspect.store(reader.aspectRatio(), std::memory_order_relaxed);
      for(const auto date : batch->dates)
      {
        auto image = read(reader, date);
        const bool black = isBlack(image);
        batch->images.enqueue({date, lightened(std::move(image)), black});
      }
      batch->done.store(true, std::memory_order_release);
    });
  }

private:
  static QImage read(::Video::VideoThumbnailer& reader, int64_t date)
  {
    if(date >= 0)
      return reader.process(date);
    const int64_t from = firstFrom(date);
    const auto first = reader.process(from);
    if(!isBlack(first))
      return first;
    // Further each time: a file can be black for long
    constexpr auto second = ossia::flicks_per_second<int64_t>;
    for(int64_t after = second / 4; after <= 64 * second; after *= 2)
    {
      auto image = reader.process(from + after);
      if(image.isNull())
        break;
      if(!isBlack(image))
        return image;
    }
    return first;
  }

  static constexpr std::size_t max_files = 64;
  static constexpr std::size_t max_frames = 256;
  //! What is not in view any more
  static constexpr auto unused = std::chrono::seconds{2};
  static constexpr auto retry = std::chrono::seconds{2};

  static void receive(Strip& strip, clock::time_point now)
  {
    if(!strip.batch)
      return;
    auto& batch = *strip.batch;
    const bool done = batch.done.load(std::memory_order_acquire);
    Decoded image;
    while(batch.images.try_dequeue(image))
    {
      strip.aspect = batch.aspect.load(std::memory_order_relaxed);
      strip.frames[image.date] = {std::move(image.image), now, now, image.black};
    }
    if(!done)
      return;
    strip.batch.reset();
    forgetUnused(strip.frames, max_frames, now);
  }

  static void forgetUnused(auto& map, std::size_t max, clock::time_point now)
  {
    if(map.size() < max)
      return;
    for(auto it = map.begin(); it != map.end();)
      if(now - it->second.used > unused)
        it = map.erase(it);
      else
        ++it;
  }

  ossia::hash_map<QString, Strip> m_strips;
};

namespace
{
//! Of a file, from the time of its process.
int64_t fileDate(const Video::Model& video, int64_t t)
{
  if(const auto loop = video.loopDuration().impl; video.loops() && loop > 0)
    t %= loop;
  // As it is played: the seconds of the file per second of the process
  const double ratio = video.ignoreTempo() ? 1. : video.nativeTempo() / 120.;
  return int64_t(double(video.startOffset().impl + t) * ratio);
}

const QImage* imageOf(const Images::Model& images)
{
  int64_t index = 0;
  if(const auto in = qobject_cast<const Process::ControlInlet*>(images.inlets()[0]))
    index = ossia::convert<int>(in->value());
  for(const auto& img : images.images())
  {
    if(ossia::valid_index(index, img.frames))
      return &img.frames[index];
    index -= std::ssize(img.frames);
  }
  return nullptr;
}

QImage thumbnailOf(const QImage& img)
{
  if(img.height() <= thumbnail_height)
    return img;
  const auto key = QStringLiteral("gfx-thumbnail-%1").arg(img.cacheKey());
  if(QPixmap pix; QPixmapCache::find(key, &pix))
    return pix.toImage();
  // The first step costs the same whatever the size of the image
  const auto thumbnail
      = img.scaledToHeight(std::min(img.height(), 4 * thumbnail_height))
            .scaledToHeight(thumbnail_height, Qt::SmoothTransformation);
  QPixmapCache::insert(key, QPixmap::fromImage(thumbnail));
  return thumbnail;
}
}

VideoThumbnailPainter::VideoThumbnailPainter()
    : m_strips{std::make_unique<VideoStrips>()}
{
}
VideoThumbnailPainter::~VideoThumbnailPainter() = default;

bool VideoThumbnailPainter::matches(const Process::ProcessModel& proc) const noexcept
{
  return proc.concreteKey() == Metadata<ConcreteKey_k, Video::Model>::get();
}

bool VideoThumbnailPainter::paint(
    QPainter& painter, const Process::ProcessModel& proc, const QRectF& rect,
    TimeVal begin, TimeVal end, const QBrush&) const
{
  return paintStrip(painter, proc, rect, rect, begin, end);
}

bool VideoThumbnailPainter::paintStrip(
    QPainter& painter, const Process::ProcessModel& proc, const QRectF& rect,
    const QRectF& seen, TimeVal begin, TimeVal end) const
{
  const auto& video = static_cast<const Video::Model&>(proc);
  const auto path = video.absolutePath();
  if(path.isEmpty() || score::isRemoteUrl(path) || video.isMissing() || end <= begin)
    return true;

  auto& strip = m_strips->at(path);
  bool complete = true;
  Gfx::paintStrip(
      painter, rect, seen, strip.aspect,
      [&](int64_t i, int64_t count) {
    // What is in the middle of its part of the clip
    const double step = double((end - begin).impl) / double(count);
    const auto date = begin.impl + int64_t((double(i) + 0.5) * step);
    // The same images serve for lengths which are close
    const auto precision
        = int64_t(std::bit_floor(uint64_t(std::max(step / 8., 1.))));
    return fileDate(video, date / precision * precision);
  },
      [&](int64_t i, int64_t date) -> const QImage* {
    if(date < 0)
      return nullptr;
    // The others are true to their date, black or not: one looks for a moment there
    return i == 0 ? VideoStrips::findSeen(strip, date, complete)
                  : VideoStrips::find(strip, date, complete);
  });
  VideoStrips::decode(path, strip);
  return complete;
}

bool VideoThumbnailPainter::paintImage(
    QPainter& painter, const Process::ProcessModel& proc, const QRectF& rect,
    TimeVal at, Qt::Alignment align) const
{
  const auto& video = static_cast<const Video::Model&>(proc);
  const auto path = video.absolutePath();
  const auto date = fileDate(video, std::max(int64_t(0), at.impl));
  if(path.isEmpty() || score::isRemoteUrl(path) || video.isMissing() || date < 0)
    return true;

  auto& strip = m_strips->at(path);
  bool complete = true;
  if(const auto img = VideoStrips::find(strip, VideoStrips::firstFrom(date), complete))
    paintFitted(painter, rect, *img, align);
  VideoStrips::decode(path, strip);
  return complete;
}

QString VideoThumbnailPainter::missingFile(const Process::ProcessModel& proc) const
{
  const auto& video = static_cast<const Video::Model&>(proc);
  return video.isMissing() ? video.path() : QString{};
}

bool ImagesThumbnailPainter::matches(const Process::ProcessModel& proc) const noexcept
{
  return proc.concreteKey() == Metadata<ConcreteKey_k, Images::Model>::get();
}

bool ImagesThumbnailPainter::paint(
    QPainter& painter, const Process::ProcessModel& proc, const QRectF& rect, TimeVal,
    TimeVal, const QBrush&) const
{
  if(const auto img = imageOf(static_cast<const Images::Model&>(proc)))
  {
    const auto thumbnail = thumbnailOf(*img);
    const double width = rect.height() * thumbnail.width() / thumbnail.height();
    painter.save();
    painter.setClipRect(rect, Qt::IntersectClip);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.drawImage(QRectF{rect.x(), rect.y(), width, rect.height()}, thumbnail);
    painter.restore();
  }
  return true;
}

bool ImagesThumbnailPainter::paintImage(
    QPainter& painter, const Process::ProcessModel& proc, const QRectF& rect,
    TimeVal, Qt::Alignment align) const
{
  if(const auto img = imageOf(static_cast<const Images::Model&>(proc)))
    paintFitted(painter, rect, thumbnailOf(*img), align);
  return true;
}

QString ImagesThumbnailPainter::missingFile(const Process::ProcessModel& proc) const
{
  return static_cast<const Images::Model&>(proc).missingImage();
}
}
