#pragma once
#include <Threedim/PatternCapture.hpp>
#include <Threedim/StructuredLightCore.hpp>

#include <ossia/detail/flat_map.hpp>

#include <QString>

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace Threedim
{
//! One Structured Light Calibration run, the library of the Structured Light
//! Calibration process and of the calibration tool. It shows the patterns one
//! projector after the other (image(), one image per projector), captures the
//! camera frames the caller passes to tick() once each pattern has settled,
//! and computes each projector on the executor as soon as its capture ends.
//! It owns no port and no window, and all its methods are called from one
//! thread.
class StructuredLightSession : public StructuredLightCore
{
public:
  //! Holds no string, so building it costs nothing. A run keeps those it was
  //! started with, but for idle and autoExposureAfter.
  struct Settings
  {
    int projectorWidth{1920}, projectorHeight{1080};
    int projectors{1};
    int mode{DepthCamera};
    float fov{60.f};
    CameraLens lens;
    std::array<float, 4> cameraIntrinsics{};
    std::array<float, 16> worldFromCamera{1, 0, 0, 0, 0, -1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1};
    float level{1.f};
    int minStripe{2};
    double settleMs{400.};
    int frames{2};
    //! A pattern whose camera frame does not come, or does not change, within
    //! this fails.
    double timeoutMs{5000.};
    //! Shows the patterns without waiting for the camera between them, when it
    //! counts its frames.
    bool overlap{true};
    float contrast{0.15f};
    float minSignal{0.05f};
    int minBits{6};
    int holeRadius{24};
    float depthJump{0.05f};
    float ransac{};
    int idle{Black};
    int surface{Planes};
    int maxPlanes{2};
    float planeThreshold{0.02f};
    bool phaseShift{true};
    int phaseSteps{4};
    int phasePeriod{};
    float projectorGamma{2.2f};
    float phaseMinModulation{0.1f};
    int intrinsicsMode{SolveIntrinsics};
    std::array<float, 4> lockedIntrinsics{};
    float throwRatio{};
    std::array<float, 2> lensShift{};
    bool accumulateIntrinsics{};
    float cameraGamma{1.f};
    int responseLevels{};
    bool compensation{};
    //! What the camera takes to apply an exposure, or to become manual.
    double exposureSettleMs{1500.};
    float captureExposure{};
    float compGamut{0.85f};
    float compStrength{1.f};
    float compGradient{};
    bool compBlack{};
    int mixLevels{5};
    //! Sent on Auto exposure when the run ends: the camera's state before it.
    bool autoExposureAfter{true};
    bool keepPixels{};
  };

  //! What only start() reads.
  struct Run
  {
    //! Values sent on Camera exposure for the camera response; empty = none.
    std::vector<float> exposures;
    //! A name.crf.json to linearise the captures with.
    QString cameraResponse;
    //! Where to save the results at the end of the run, before it is done;
    //! empty = not saved.
    QString autoSave;
  };

  //! The latest camera frame, and the depth camera's positions when it has them.
  struct Frame
  {
    CameraFrame camera;
    const float* positions{};
    int positionsWidth{}, positionsHeight{};
    //! The exposure the camera applies now, when it can be read back: it may
    //! clamp or round the one it was asked for. 0 = unknown.
    float exposure{};
  };

  //! What the camera should do, and whether a run just completed.
  struct Events
  {
    std::optional<float> exposure;
    std::optional<bool> autoExposure;
    bool done{};
  };

  //! A projector-sized RGBA8 image; version changes with the content.
  struct Display
  {
    int width{}, height{};
    int projector{};
    int projectors{1};
    bool idle{true};
    std::vector<uint8_t> rgba;
    int version{};
  };

  //! Runs a job off the calling thread; the default runs it in place.
  using Executor = std::function<void(std::function<void()>)>;

  StructuredLightSession();
  StructuredLightSession(const StructuredLightSession&) = delete;
  StructuredLightSession& operator=(const StructuredLightSession&) = delete;
  ~StructuredLightSession();

  void setExecutor(Executor e) { m_executor = std::move(e); }

  //! Begins a run; false, with status(), when it cannot run.
  bool start(const Settings& s, const Run& run, double nowMs, Events& ev);
  void abort(const Settings& s, Events& ev, const std::string& status = "Aborted");
  //! One step at wall-clock time nowMs, with the latest camera frame (or none).
  void tick(const Settings& s, double nowMs, const Frame& frame, Events& ev);

  bool running() const noexcept { return m_phase != Phase::Idle; }
  bool capturing() const noexcept { return m_phase == Phase::Capturing; }
  //! Whether the camera is read now: only while a frame is wanted.
  bool wantsCamera() const noexcept;
  bool wantsPositions() const noexcept;
  //! Camera reads a pattern is shown for, at the least, when it is not waited for.
  static int overlapReads(int frames, bool phase) noexcept;
  //! Patterns are shown ahead of the camera: it is to be read all the time.
  bool overlapping() const noexcept
  {
    return m_phase == Phase::Capturing && m_overlap == Overlap::Running;
  }
  const std::string& status() const noexcept { return m_status; }
  void setStatus(std::string s) { m_status = std::move(s); }
  float progress() const noexcept { return m_progress; }

  //! The image of projector p: its pattern while it is captured, black while
  //! another one is, the idle pattern otherwise.
  const Display& image(int p) const noexcept;
  int images() const noexcept { return int(m_images.size()); }
  //! The image of the projector being captured, or the idle one.
  const Display& display() const noexcept { return image(m_projector); }
  //! The projector being captured.
  int projector() const noexcept { return m_projector; }
  int projectors() const noexcept { return m_projectors; }
  const sl::GraySequence& sequence() const noexcept { return m_seq; }

  //! Results of the last completed run (or the loaded file), projector 0 first.
  const std::vector<std::shared_ptr<const Result>>& results() const noexcept
  {
    return m_results;
  }
  int resultVersion() const noexcept { return m_resultVersion; }

  //! Reads a calibration on the executor; it replaces the results once read. A
  //! run in the meantime uses its intrinsics and keeps its own results.
  void load(const QString& path);
  //! Writes every result (path, path_p1, ...) on the executor; status() says
  //! how it went once done.
  void save(const QString& path);
  bool busy() const noexcept;

  std::array<float, 3> measuredGamma() const noexcept { return m_measuredGamma; }
  std::array<float, 4> accumulatedIntrinsics() const noexcept { return m_accumulatedK; }
  //! The camera latency the last run measured, ms; 0 when none.
  double latency() const noexcept { return m_latency; }

  void cancelComputation() noexcept;

  struct Outbox;

private:
  enum class Overlap
  {
    Off,
    Possible,
    Running,
    //! Black is shown until the camera sees it, to begin again.
    Draining
  };
  enum class Phase
  {
    Idle,
    Preparing,
    Capturing,
    Computing,
    Saving
  };
  void post(std::function<void()> job);
  void write(const QString& path, bool endsRun);
  void collect(const Settings& s, Events& ev);
  void note(const Result& r, bool accumulate);
  void beginProjector(const Settings& s, double now);
  void beginPattern(const Settings& s, double now, Events& ev);
  void beginOverlap(const Settings& s, double now);
  void tickOverlap(const Settings& s, double now, const Frame& frame, Events& ev);
  //! Adds pattern k to the decoder; false when the projector ended.
  bool addPattern(
      const Settings& s, double now, Events& ev, int k, std::vector<float> luminance,
      std::vector<uint8_t> clipped);
  //! addPattern once the pattern and its inverse are captured, or both are to be
  //! captured again when they are not the inverse of each other.
  bool addChecked(
      const Settings& s, double now, Events& ev, int k, std::vector<float> luminance,
      std::vector<uint8_t> clipped);
  void endProjector(const Settings& s, double now, Events& ev, std::string failed);
  void submit(Job job);
  void finishRun(const Settings& s, Events& ev);
  void resolveIntrinsics(const Settings& s, Job& job) const;
  int frameCount() const noexcept { return m_seq.count() + int(m_extras.size()); }
  void stop(const Settings& s, const std::string& status, Events& ev);
  std::vector<Extra> extras(const Settings& s, int projector) const;
  void showPattern(int k, float level);
  void showIdle(const Settings& s);
  void accumulatePositions(const Settings& s, const Frame& f);

  //! The settings of the run.
  const Settings& runSettings(const Settings& live) noexcept;

  Settings m_settings;
  Executor m_executor;
  std::shared_ptr<Outbox> m_outbox;
  uint64_t m_generation{};
  uint64_t m_runs{};

  Phase m_phase{Phase::Idle};
  std::string m_status;
  float m_progress{};

  sl::GraySequence m_seq;
  Job m_job;
  PatternCapture m_capture;
  PatternStream m_stream;
  Overlap m_overlap{Overlap::Off};
  //! The patterns to capture: those not shown yet, then those shown.
  std::deque<int> m_next, m_shownAhead;
  std::vector<int> m_retried;
  //! Patterns captured before their inverse.
  struct Half
  {
    std::vector<float> luminance;
    std::vector<uint8_t> clipped;
  };
  ossia::flat_map<int, Half> m_halves;
  int m_mismatches{};
  //! Per projector: patterns were taken though they do not add up.
  std::vector<uint8_t> m_unsure;
  int m_missed{};
  int m_hold{};
  int m_broken{};
  bool m_counted{};
  std::array<std::vector<float>, 3> m_linear;
  std::shared_ptr<const score::gfx::photometric::CameraResponse> m_runCrf;
  bool m_runCrfRejected{};
  bool m_runCrfPending{};
  //! The projector the exposure bracket is shown on, and its exposures.
  int m_crfProjector{};
  std::vector<float> m_bracket;
  bool m_beginPending{};
  std::string m_runNote;
  //! -1: black, before the white.
  int m_k{};
  int m_projector{};
  int m_projectors{1};
  int m_framesBefore{}, m_framesTotal{1};
  double m_latency{};
  float m_exposureSent{};
  //! The camera was just made manual: its first pattern waits for it.
  bool m_exposureSettling{};
  std::vector<Extra> m_extras;
  std::vector<Job> m_held;
  int m_submitted{}, m_pending{};
  std::shared_ptr<std::atomic_bool> m_cancel;
  std::vector<std::optional<Result>> m_runResults;
  QString m_autoSave;

  std::vector<std::shared_ptr<const Result>> m_results;
  int m_resultVersion{};
  std::array<float, 4> m_loadedK{};
  std::array<float, 4> m_lastSolvedK{};
  std::vector<std::array<float, 4>> m_solvedKs;
  std::array<float, 4> m_accumulatedK{};
  std::array<float, 3> m_measuredGamma{};

  std::vector<Display> m_images;
  int m_shown{-2};
  int m_shownIdle{-1};
  float m_shownLevel{-1.f};
};
}
