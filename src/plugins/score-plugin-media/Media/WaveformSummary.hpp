#pragma once
#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

namespace Media
{
// Remove the compile time overhead of std::pair for this
struct FloatPair
{
  float first, second;
};

//! Per-channel minimum and maximum of the samples in fixed buckets of frames.
//!
//! Drawing a waveform zoomed out far enough that one pixel column spans
//! thousands of samples otherwise costs a full pass over the file per redraw,
//! whatever the width of the window: the work is proportional to the length of
//! the sound, not to the number of columns. Reducing whole buckets instead
//! divides that by the bucket size.
//!
//! Indexed in source frames -- the same coordinates AudioFile::ViewHandle
//! takes -- so loops, start offsets, tempo and the device pixel ratio never
//! enter into it: a range has passed through all of those before it gets here.
//!
//! Built once, when the file has finished decoding, and never written again.
//! It is passed around as a shared_ptr<const WaveformSummary> and read from the
//! waveform threads without synchronisation of its own; an earlier attempt at
//! this grew its table while readers were walking it, and that is what made it
//! unreliable.
struct WaveformSummary
{
  //! Frames per bucket. A power of two, at least 64.
  int64_t bucket{};

  //! Buckets per channel. The last one may cover fewer than `bucket` frames.
  int64_t bucketCount{};

  int32_t channels{};

  //! Frames the summary accounts for.
  int64_t frames{};

  //! channels * bucketCount pairs, channel-major.
  std::unique_ptr<FloatPair[]> data;

  const FloatPair* channel(int c) const noexcept
  {
    return data.get() + c * bucketCount;
  }

  //! Bucket size keeping the table within a fixed budget whatever the length of
  //! the sound. Short sounds get the finest bucket, which is what decides the
  //! zoom at which the summary starts paying: it only helps once a pixel column
  //! spans several buckets, so 64 frames means it engages from roughly 256
  //! samples per pixel -- well inside the range one actually works at. Long
  //! sounds trade that back for memory: an hour of stereo lands on 128 frames
  //! and 20 MB, ten hours on 1024 and 25 MB.
  static int64_t bucketFor(int64_t frames, int32_t channels) noexcept
  {
    constexpr int64_t max_bytes = 32ll * 1024 * 1024;
    constexpr int64_t max_bucket = 1ll << 20;
    const int64_t max_buckets
        = max_bytes / (int64_t(sizeof(FloatPair)) * std::max(1, int(channels)));

    int64_t b = 64;
    while(b < max_bucket && frames / b > max_buckets)
      b *= 2;
    return b;
  }
};

//! The peaks of all the channels together, over ranges four times longer from
//! one level to the next: drawing a column of pixels reads a few of them,
//! however long the sound is.
struct WaveformOverview
{
  explicit WaveformOverview(const WaveformSummary& s)
      : bucket{s.bucket}
      , frames{s.frames}
  {
    std::vector<float> level(std::size_t(s.bucketCount), 0.f);
    for(int c = 0; c < s.channels; c++)
    {
      const FloatPair* const v = s.channel(c);
      for(int64_t b = 0; b < s.bucketCount; b++)
        level[b] = std::max({level[b], -v[b].first, v[b].second});
    }
    levels.push_back(std::move(level));
    while(levels.back().size() > 4)
    {
      const auto& prev = levels.back();
      std::vector<float> next((prev.size() + 3) / 4, 0.f);
      for(std::size_t i = 0; i < prev.size(); i++)
        next[i / 4] = std::max(next[i / 4], prev[i]);
      levels.push_back(std::move(next));
    }
  }

  //! Highest absolute value in [from, to), rounded to buckets.
  float peak(int64_t from, int64_t to) const noexcept
  {
    from = std::max(int64_t(0), from);
    to = std::min(frames, to);
    if(from >= to)
      return 0.f;
    int64_t span = bucket;
    std::size_t l = 0;
    while(l + 1 < levels.size() && span * 4 <= to - from)
    {
      span *= 4;
      l++;
    }
    const auto& level = levels[l];
    const auto last = std::min(int64_t(level.size()) - 1, (to - 1) / span);
    float res = 0.f;
    for(int64_t i = from / span; i <= last; i++)
      res = std::max(res, level[i]);
    return res;
  }

  int64_t bucket{};
  int64_t frames{};
  std::vector<std::vector<float>> levels;
};
}
