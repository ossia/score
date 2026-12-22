#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace Threedim
{
//! An RGBA float camera frame. `serial` counts the frames the camera
//! delivered when the caller knows it; 0 = unknown, then a frame counts as new
//! at least Options::intervalMs after the previous one if it differs from it,
//! or Options::repeatMs after it.
struct CameraFrame
{
  const float* rgba{};
  int width{}, height{};
  uint64_t serial{};
  //! serial follows the camera's own count of its frames.
  bool counted{};
};

//! Raw -> linear per channel, sampled at i / (size - 1); empty = as they are.
using CameraTable = std::array<std::vector<float>, 3>;

//! Camera pixels the projector lights, and what they read in the dark and lit.
struct LitPixels
{
  std::vector<std::size_t> pixels;
  std::vector<float> dark, bright;
  //! Mean change between two frames of one pattern, over the mean span.
  float noise{};
};

//! The capture of one shown pattern: waits for it to settle, then averages
//! the frames that follow, and gives up when none comes. Structured light
//! and LED discovery capture their patterns through it.
class PatternCapture
{
public:
  enum class Level
  {
    Any,
    //! The projector is black: the reference of the next ones.
    Dark,
    //! Pixels get brighter than the reference.
    Rise,
    //! The pixels that rose get closer to the reference than to their peak.
    Fall
  };
  struct Options
  {
    double settleMs{400.};
    int frames{1};
    //! Without an accepted frame for this long, the capture fails.
    double timeoutMs{5000.};
    double intervalMs{30.};
    double repeatMs{200.};
    //! The first frame must differ from the last one of the previous pattern.
    bool requireChange{};
    //! With requireChange, how many patterns in a row may leave the image as it
    //! was: each is taken after unchangedMs.
    int unchanged{};
    double unchangedMs{1000.};
    //! What the pattern does to the level of the image, waited for whatever
    //! the latency of the camera.
    Level level{Level::Any};
    //! The change of linear luminance that counts.
    float levelChange{0.05f};
    //! Per channel, raw camera value -> linear, sampled at i / (size - 1).
    const CameraTable* linearise{};
    //! Frames taken but left out of the average, after the change was seen.
    int discard{};
    //! Keep the average raw RGB too.
    bool rgb{};
    //! Raw values at or above are clipped.
    float clipLevel{2.f};
  };
  enum class State
  {
    Settling,
    Capturing,
    Done,
    //! No frame came.
    NoFrame,
    //! Frames came, none changed as the pattern did.
    Unchanged,
    SizeChanged
  };

  //! A new run: the next frames may have any size, and nothing to change from.
  void reset() noexcept;
  //! The pattern was shown at `now`.
  void begin(double now, const Options& o);
  //! One tick, with the latest frame (rgba null when none).
  State feed(double now, const CameraFrame& f);

  State state() const noexcept { return m_state; }
  bool failed() const noexcept { return m_state >= State::NoFrame; }
  bool wantsFrame() const noexcept { return m_state == State::Capturing; }
  //! Whether the last feed took its frame.
  bool accepted() const noexcept { return m_accepted; }
  int width() const noexcept { return m_w; }
  int height() const noexcept { return m_h; }

  //! When Done: mean linear luminance, raw RGB (Options::rgb), clipped pixels.
  std::vector<float>& luminance() noexcept { return m_lum; }
  std::vector<float>& rgb() noexcept { return m_rgb; }
  std::vector<uint8_t>& clipped() noexcept { return m_clipped; }
  //! Mean of luminance().
  float mean() const noexcept { return m_mean; }
  //! From the pattern shown to its first frame taken.
  double latency() const noexcept { return m_latency; }

  //! Raw -> linear table of a gamma.
  static CameraTable gammaTable(float gamma, int size = 4096);

  //! From the last dark and lit patterns; empty before.
  const LitPixels& lit() const noexcept { return m_lit; }

private:
  void keepNoise(const CameraFrame& f);
  uint64_t signature(const CameraFrame& f) const noexcept;
  //! The luminance of about 4096 pixels.
  std::vector<float> sample(const CameraFrame& f) const;
  bool levelReached(const CameraFrame& f);
  void keepLevel();

  Options m_opt;
  State m_state{State::Done};
  double m_shownAt{}, m_waitFrom{}, m_lastAt{-1e300};
  uint64_t m_lastSerial{};
  int m_w{}, m_h{};
  int m_taken{};
  int m_discarded{};
  bool m_accepted{};
  bool m_sawFrame{};
  bool m_hasPrevious{};
  int m_unchanged{};
  uint64_t m_previous{}, m_last{};
  std::vector<float> m_lum, m_rgb;
  std::vector<uint8_t> m_clipped;
  float m_mean{};
  std::vector<float> m_dark;
  //! Samples that rose, and the middle of their rise.
  LitPixels m_lit;
  float m_middle{};
  std::vector<float> m_lastSample, m_change;
  double m_latency{};
};

//! Whether the luminances a and b may be a pattern and its inverse: a pixel is not
//! lit by both, nor by none. When the pattern varies all over the image (`waves`),
//! the ones darker in a are also brighter in b.
bool mayBeInverse(
    const LitPixels& lit, const std::vector<float>& a, const std::vector<float>& b,
    bool waves);

//! How far four waves, each a quarter of a period after the last one, are from
//! adding up to the same light two by two, relative to their amplitude. The error
//! of the phase, in radians, is about half as much.
float quarterError(
    const LitPixels& lit, const std::array<const std::vector<float>*, 4>& waves);

//! The capture of patterns shown one after the other without waiting for the
//! camera, whose frames come some time later. The frames are cut where the
//! image changes; each piece is the next pattern shown when it comes as long
//! after it as the first one did, and gives an average of `frames` images that
//! hold nothing of its neighbours. A pattern without that many is missed, to be
//! shown again. When the patterns cannot be told apart for sure, the stream is
//! Broken.
class PatternStream
{
public:
  struct Options
  {
    int frames{1};
    //! Camera frames a pattern is shown for.
    int hold{4};
    double timeoutMs{5000.};
    //! From a pattern shown to its first frame, at most.
    double maxLatencyMs{2000.};
    const CameraTable* linearise{};
    float clipLevel{2.f};
    //! How many patterns in a row may leave the image as it was.
    int unchanged{2};
  };
  enum class State
  {
    Idle,
    Running,
    Broken
  };

  //! The dark pattern has been shown for long enough to be what the camera
  //! sees; the bright one follows, then the patterns.
  void begin(const LitPixels& lit, const Options& o);
  void stop() noexcept { m_state = State::Idle; }
  //! What a pattern needs: the camera reads it is shown for, 0 for Options::hold,
  //! and how much of its neighbours its frames may hold.
  struct Need
  {
    int hold{};
    float share{0.05f};
  };
  //! Pattern `id` was shown at `now`; the first one is the bright one.
  void shown(int id, double now, Need need);
  //! No other pattern follows the last one shown for now.
  void finish() noexcept { m_finished = true; }
  //! The last pattern was shown for long enough.
  bool wantsNext() const noexcept;
  void feed(double now, const CameraFrame& f);

  State state() const noexcept { return m_state; }
  const char* reason() const noexcept { return m_reason; }
  //! From the bright pattern shown to its first frame.
  double latency() const noexcept { return m_latency; }

  struct Captured
  {
    int id{};
    bool missed{};
    std::vector<float> luminance;
    std::vector<uint8_t> clipped;
  };
  //! The patterns captured or missed, in the order they were shown.
  std::deque<Captured>& captured() noexcept { return m_captured; }

private:
  struct Shown
  {
    int id{};
    double at{};
    float share{};
  };
  //! The frames of one pattern.
  struct Piece
  {
    int id{-1};
    //! The first frame of the change, and the first one after it.
    double from{}, whole{};
    int count{};
    //! Frames in a row that look the same.
    int still{};
    float share{};
    bool placed{}, unchanged{}, missed{};
    std::vector<float> sum;
    std::vector<std::vector<float>> samples;
    std::vector<float> luminance;
    std::vector<uint8_t> clipped;
  };
  std::vector<float> sample(const CameraFrame& f) const;
  float distance(const std::vector<float>& a, const std::vector<float>& b) const;
  void open(double now, const CameraFrame& f, std::vector<float> s);
  void take(const CameraFrame& f, std::vector<float> s);
  //! The current piece is the next pattern shown.
  bool follow(float still);
  bool place();
  bool complete(const Piece& p) const noexcept;
  void deliver(Piece& p);
  void fail(const char* why);

  Options m_opt;
  State m_state{State::Idle};
  const char* m_reason{""};
  LitPixels m_lit;
  float m_span{1.f};
  int m_w{}, m_h{};
  std::deque<Shown> m_shown;
  std::deque<Captured> m_captured;
  Piece m_before, m_now;
  std::vector<float> m_previous;
  bool m_finished{}, m_measured{};
  int m_reads{}, m_hold{}, m_unchanged{}, m_gaps{};
  uint64_t m_serial{};
  double m_lastAt{}, m_shownAt{}, m_interval{}, m_latency{}, m_lag{};
};
}
