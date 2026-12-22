#include "StructuredLightSession.hpp"

#include <ossia/detail/lockfree_queue.hpp>
#include <ossia/math/safe_math.hpp>

#include <QFile>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <utility>
#include <variant>

namespace Threedim
{
struct StructuredLightSession::Outbox
{
  struct Computed
  {
    uint64_t generation{};
    int projector{};
    Result result;
  };
  struct Prepared
  {
    uint64_t generation{};
    std::shared_ptr<const score::gfx::photometric::CameraResponse> crf;
    std::string error;
  };

  struct Loaded
  {
    //! The runs started when it was asked for.
    uint64_t runs{};
    Result result;
  };
  struct Saved
  {
    bool endsRun{};
    std::string status;
  };
  using Message = std::variant<Computed, Prepared, Loaded, Saved>;

  ossia::mpmc_queue<std::unique_ptr<Message>> messages;
  std::atomic<int> inflight{};

  template <typename T>
  void send(T&& m)
  {
    messages.enqueue(std::make_unique<Message>(std::forward<T>(m)));
  }
};

StructuredLightSession::StructuredLightSession()
    : m_outbox{std::make_shared<Outbox>()}
    , m_images(1)
{
}

StructuredLightSession::~StructuredLightSession()
{
  cancelComputation();
}

void StructuredLightSession::cancelComputation() noexcept
{
  if(m_cancel)
    m_cancel->store(true, std::memory_order_relaxed);
  m_generation++;
}

void StructuredLightSession::post(std::function<void()> job)
{
  m_outbox->inflight++;
  auto run = [job = std::move(job), box = std::weak_ptr<Outbox>{m_outbox}] {
    job();
    if(auto b = box.lock())
      b->inflight--;
  };
  if(m_executor)
    m_executor(std::move(run));
  else
    run();
}

bool StructuredLightSession::busy() const noexcept
{
  return m_outbox->inflight.load() > 0;
}

bool StructuredLightSession::wantsCamera() const noexcept
{
  return m_phase == Phase::Capturing && (overlapping() || m_capture.wantsFrame());
}

bool StructuredLightSession::wantsPositions() const noexcept
{
  return wantsCamera() && m_job.mode == DepthCamera && m_k >= 0 && m_k <= 1;
}

const StructuredLightSession::Display& StructuredLightSession::image(int p) const noexcept
{
  static const Display none;
  return p >= 0 && p < int(m_images.size()) ? m_images[p] : none;
}

void StructuredLightSession::showPattern(int k, float level)
{
  if(m_shown == k && m_shownLevel == level && !m_images[m_projector].idle
     && m_images[m_projector].projector == m_projector
     && m_images[m_projector].width == m_seq.width
     && m_images[m_projector].height == m_seq.height)
    return;
  const std::size_t n = std::size_t(m_seq.width) * m_seq.height;
  for(int p = 0; p < int(m_images.size()); p++)
  {
    auto& d = m_images[p];
    const bool lit = p == m_projector;
    if(!lit && !d.idle && d.width == m_seq.width && d.height == m_seq.height
       && d.projector == -1)
      continue;
    d.width = m_seq.width;
    d.height = m_seq.height;
    d.projectors = m_projectors;
    d.idle = false;
    d.projector = lit ? p : -1;
    d.rgba.resize(n * 4);
    if(!lit || k < 0)
    {
      for(std::size_t i = 0; i < n; i++)
      {
        d.rgba[i * 4 + 0] = d.rgba[i * 4 + 1] = d.rgba[i * 4 + 2] = 0;
        d.rgba[i * 4 + 3] = 255;
      }
    }
    else if(k >= m_seq.count())
    {
      const std::size_t e = std::size_t(k - m_seq.count());
      const auto c = e < m_extras.size() ? m_extras[e].rgb : std::array<float, 3>{};
      uint8_t v[3];
      for(int i = 0; i < 3; i++)
        v[i] = uint8_t(std::lround(std::clamp(c[i], 0.f, 1.f) * 255.f));
      for(std::size_t i = 0; i < n; i++)
      {
        d.rgba[i * 4 + 0] = v[0];
        d.rgba[i * 4 + 1] = v[1];
        d.rgba[i * 4 + 2] = v[2];
        d.rgba[i * 4 + 3] = 255;
      }
    }
    else
      sl::renderPattern(m_seq, k, level, d.rgba.data());
    d.version++;
  }
  m_shown = k;
  m_shownIdle = -1;
  m_shownLevel = level;
}

void StructuredLightSession::showIdle(const Settings& s)
{
  const int w = std::max(1, s.projectorWidth), h = std::max(1, s.projectorHeight);
  const int count = std::max(1, s.projectors);
  if(int(m_images.size()) != count)
    m_images.resize(count);
  const bool same = std::all_of(m_images.begin(), m_images.end(), [&](const Display& d) {
    return d.idle && d.width == w && d.height == h && d.projectors == count;
  });
  if(m_shown == -1 && m_shownIdle == s.idle && m_shownLevel == s.level && same)
    return;
  const std::size_t n = std::size_t(w) * h;
  for(int p = 0; p < count; p++)
  {
    auto& d = m_images[p];
    d.width = w;
    d.height = h;
    d.rgba.resize(n * 4);
    if(s.idle == TestGrid)
      sl::renderTestGrid(w, h, s.level, d.rgba.data());
    else
    {
      const uint8_t c
          = s.idle == White ? uint8_t(std::lround(std::clamp(s.level, 0.f, 1.f) * 255.f)) : 0;
      for(std::size_t i = 0; i < n; i++)
      {
        d.rgba[i * 4 + 0] = d.rgba[i * 4 + 1] = d.rgba[i * 4 + 2] = c;
        d.rgba[i * 4 + 3] = 255;
      }
    }
    d.projector = p;
    d.projectors = count;
    d.idle = true;
    d.version++;
  }
  m_shown = -1;
  m_shownIdle = s.idle;
  m_shownLevel = s.level;
}

void StructuredLightSession::note(const Result& r, bool accumulate)
{
  if(!r.ok)
    return;
  if(r.response && r.projectorIndex == 0)
    for(int c = 0; c < 3; c++)
      m_measuredGamma[c] = float(r.response->channels[c].gamma);
  if(!(r.intrinsics[0] > 0.f) || r.mode != DepthCamera)
    return;
  if(r.fromFile)
  {
    m_loadedK = r.intrinsics;
    return;
  }
  if(r.intrinsicsLocked)
    return;
  m_lastSolvedK = r.intrinsics;
  if(!accumulate)
    return;
  m_solvedKs.push_back(r.intrinsics);
  if(m_solvedKs.size() > 8)
    m_solvedKs.erase(m_solvedKs.begin());
  for(int c = 0; c < 4; c++)
  {
    std::vector<float> v;
    for(auto& k : m_solvedKs)
      v.push_back(k[c]);
    std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
    float med = v[v.size() / 2];
    if(v.size() % 2 == 0)
      med = 0.5f * (med + *std::max_element(v.begin(), v.begin() + v.size() / 2));
    m_accumulatedK[c] = med;
  }
}

void StructuredLightSession::load(const QString& path)
{
  // One asked for during a run never replaces its results.
  const uint64_t runs = running() ? 0 : m_runs + 1;
  post([path, runs, box = std::weak_ptr<Outbox>{m_outbox}] {
    auto r = loadFile(path);
    if(auto b = box.lock())
      b->send(Outbox::Loaded{runs, std::move(r)});
  });
}

void StructuredLightSession::save(const QString& path)
{
  if(m_results.empty())
  {
    m_status = "Failed: no result to save";
    return;
  }
  write(path, false);
}

void StructuredLightSession::write(const QString& path, bool endsRun)
{
  post([path, endsRun, results = m_results, box = std::weak_ptr<Outbox>{m_outbox}] {
    std::string saved, failed;
    for(std::size_t i = 0; i < results.size(); i++)
    {
      const auto& r = results[i];
      const QString p = projectorPath(path, int(i));
      const std::string name = p.toStdString();
      QString err;
      bool written = false;
      try
      {
        written = r && r->ok && !r->fromFile && saveFile(p, *r, &err);
      }
      catch(const std::exception& e)
      {
        err = QString::fromUtf8(e.what());
      }
      if(written)
        saved += (saved.empty() ? "" : ", ") + name + ".json";
      else
        failed += (failed.empty() ? "" : ", ") + name
                  + (!r || !r->ok    ? " (no result)"
                     : r->fromFile ? " (loaded from a file, not saved again)"
                                   : " (" + err.toStdString() + ")");
    }
    auto status = failed.empty()  ? "Saved " + saved
                  : saved.empty() ? "Failed: " + failed
                                  : "Saved " + saved + "; failed: " + failed;
    if(auto b = box.lock())
      b->send(Outbox::Saved{endsRun, std::move(status)});
  });
}

void StructuredLightSession::resolveIntrinsics(const Settings& s, Job& job) const
{
  job.intrinsicsMode = s.intrinsicsMode;
  job.lockK = false;
  job.kNote.clear();
  if(job.intrinsicsMode == SolveIntrinsics)
    return;

  std::array<float, 4> k{};
  if(job.intrinsicsMode == LockIntrinsics)
  {
    k = s.lockedIntrinsics;
    if(!(k[0] > 0.f && k[1] > 0.f) && s.throwRatio > 0.f)
    {
      const float W = float(m_seq.width), H = float(m_seq.height);
      const float f = s.throwRatio * W;
      k = {f, f, (W - 1.f) / 2.f - s.lensShift[0] * W, (H - 1.f) / 2.f + s.lensShift[1] * H};
    }
  }
  else
  {
    if(m_loadedK[0] > 0.f)
      k = m_loadedK;
    else if(m_lastSolvedK[0] > 0.f)
      k = m_lastSolvedK;
  }
  if(k[0] > 0.f && k[1] > 0.f)
  {
    job.lockK = true;
    job.lockedK = k;
  }
  else
  {
    job.kNote = job.intrinsicsMode == LockIntrinsics
                    ? "warning: Lock without Locked intrinsics nor Throw ratio, solved "
                      "instead"
                    : "warning: Lock to loaded without a loaded or solved calibration, "
                      "solved instead";
  }
}

void StructuredLightSession::stop(const Settings& s, const std::string& status, Events& ev)
{
  if(m_phase == Phase::Preparing || m_phase == Phase::Capturing)
  {
    if(s.captureExposure > 0.f && m_exposureSent != s.captureExposure)
    {
      ev.exposure = s.captureExposure;
      m_exposureSent = s.captureExposure;
    }
    ev.autoExposure = s.autoExposureAfter;
  }
  cancelComputation();
  m_phase = Phase::Idle;
  m_held.clear();
  m_job = Job{};
  m_extras.clear();
  m_capture.reset();
  m_status = status;
}

void StructuredLightSession::abort(const Settings& s, Events& ev, const std::string& status)
{
  if(m_phase == Phase::Idle)
    return;
  stop(runSettings(s), status, ev);
}

const StructuredLightSession::Settings&
StructuredLightSession::runSettings(const Settings& live) noexcept
{
  m_settings.idle = live.idle;
  m_settings.autoExposureAfter = live.autoExposureAfter;
  return m_settings;
}

bool StructuredLightSession::start(const Settings& s, const Run& run, double now, Events& ev)
{
  if(m_phase != Phase::Idle)
    return false;
  if(!run.exposures.empty() && !(s.captureExposure > 0.f))
  {
    m_status = "Failed: an exposure bracket needs a Capture exposure to return the camera to";
    return false;
  }
  m_settings = s;
  m_seq = sl::GraySequence::make(s.projectorWidth, s.projectorHeight, s.minStripe);
  if(s.phaseShift)
    m_seq.enablePhase(s.phaseSteps, s.phasePeriod, s.projectorGamma);
  m_generation++;
  m_cancel = std::make_shared<std::atomic_bool>(false);
  m_projectors = std::max(1, s.projectors);
  m_images.resize(m_projectors);
  m_runResults.assign(m_projectors, std::nullopt);
  m_unsure.assign(m_projectors, 0);
  m_held.clear();
  m_submitted = m_pending = 0;
  m_runs++;
  m_autoSave = run.autoSave;
  m_latency = 0.;
  m_hold = 0;
  m_counted = false;
  m_capture.reset();
  m_projector = 0;
  m_bracket = run.exposures;
  m_crfProjector = 0;
  m_extras = extras(s, 0);
  m_framesBefore = 0;
  m_framesTotal
      = frameCount()
        + (m_projectors - 1) * (m_seq.count() + int(extras(s, -1).size()));
  ev.autoExposure = false;
  m_exposureSettling = true;
  if(s.captureExposure > 0.f)
  {
    ev.exposure = s.captureExposure;
    m_exposureSent = s.captureExposure;
  }
  m_runCrf.reset();
  m_runCrfRejected = false;
  m_runCrfPending = !run.exposures.empty();
  m_runNote.clear();
  m_beginPending = false;
  if(!run.cameraResponse.isEmpty())
  {
    m_phase = Phase::Preparing;
    m_status = "Reading the camera response " + run.cameraResponse.toStdString();
    post([path = run.cameraResponse, gen = m_generation,
          box = std::weak_ptr<Outbox>{m_outbox}] {
      Outbox::Prepared p;
      p.generation = gen;
      QFile f{path};
      if(!f.open(QIODevice::ReadOnly))
        p.error = "cannot read " + path.toStdString();
      else if(auto crf = decodeCameraResponse(f.readAll()); !crf)
        p.error = path.toStdString() + " is not a camera response";
      else if(!plausible(*crf))
        p.error = path.toStdString()
                  + " does not rise with the codes: rejected, camera gamma used instead";
      else
        p.crf = std::move(crf);
      if(auto b = box.lock())
        b->send(std::move(p));
    });
    return true;
  }
  m_linear = PatternCapture::gammaTable(s.cameraGamma);
  m_phase = Phase::Capturing;
  beginProjector(s, now);
  beginPattern(s, now, ev);
  return true;
}

std::vector<StructuredLightCore::Extra>
StructuredLightSession::extras(const Settings& s, int projector) const
{
  return makeExtras(
      s.responseLevels, s.compensation, m_bracket, projector == m_crfProjector ? 0 : 1,
      s.mixLevels);
}

void StructuredLightSession::beginProjector(const Settings& s, double now)
{
  m_k = -1;
  m_overlap = s.overlap ? Overlap::Possible : Overlap::Off;
  m_broken = m_missed = 0;
  m_next.clear();
  m_shownAhead.clear();
  m_retried.clear();
  m_halves.clear();
  m_mismatches = 0;
  m_job = Job{};
  m_job.seq = m_seq;
  m_job.cancel = m_cancel;
  m_job.mode = s.mode;
  m_job.projectorIndex = m_projector;
  if(m_projector > 0)
    m_extras = extras(s, m_projector);
}

namespace
{
// Its frames, and one that is part of the change.
constexpr int overlapMargin = 1;
constexpr int overlapMinReads = 4;
//! A phase pattern gives the position from its values, where a bit is only
//! compared with its inverse: its frames wait for the last traces of the pattern
//! before, which some cameras keep for a few frames.
constexpr int overlapPhaseReads = 4;
constexpr float overlapPhaseShare = 0.015f;
constexpr int overlapRetryReads = 2;
constexpr int overlapAttempts = 4;
constexpr int overlapMisses = 8;
//! After as many the patterns are waited for, and after twice as many the light in
//! the room is what changes.
constexpr int overlapMismatches = 4;
//! Of four phase steps: a webcam measures up to 0.03, a pattern that holds a third of
//! another one more than 0.15.
constexpr float overlapQuarterError = 0.1f;

//! The patterns that must add up with pattern k, itself included: its inverse, and
//! for a phase step those a quarter of a period apart when there are.
std::vector<int> checkedWith(const sl::GraySequence& seq, int k)
{
  if(!seq.isPhase(k))
    return {k & ~1, k | 1};
  const int n = seq.phaseSteps, step = (k - seq.grayCount()) % n, first = k - step;
  if(n % 4 == 0)
  {
    const int q = n / 4, j = first + step % q;
    return {j, j + q, j + 2 * q, j + 3 * q};
  }
  if(n % 2 == 0)
    return {first + step % (n / 2), first + step % (n / 2) + n / 2};
  return {};
}
}

int StructuredLightSession::overlapReads(int frames, bool phase) noexcept
{
  return std::max(overlapMinReads, std::max(1, frames) + overlapMargin)
         + (phase ? overlapPhaseReads : 0);
}

void StructuredLightSession::beginOverlap(const Settings& s, double now)
{
  PatternStream::Options o;
  o.frames = s.frames;
  o.hold = std::max(m_hold, overlapReads(s.frames, false));
  o.timeoutMs = s.timeoutMs;
  o.maxLatencyMs = 2. * m_latency + 500.;
  o.linearise = &m_linear;
  o.clipLevel = 0.985f;
  m_hold = o.hold;
  m_stream.begin(m_capture.lit(), o);
  m_overlap = Overlap::Running;
  showPattern(0, s.level);
  m_stream.shown(-1, now, {});
}

void StructuredLightSession::tickOverlap(
    const Settings& s, double now, const Frame& frame, Events& ev)
{
  m_stream.feed(now, frame.camera);
  auto& captured = m_stream.captured();
  while(!captured.empty())
  {
    auto c = std::move(captured.front());
    captured.pop_front();
    m_shownAhead.pop_front();
    if(c.missed)
    {
      m_next.push_back(c.id);
      m_retried.push_back(c.id);
      m_missed++;
    }
    else if(!addChecked(s, now, ev, c.id, std::move(c.luminance), std::move(c.clipped)))
      return;
  }
  m_k = m_seq.count() - int(m_next.size() + m_shownAhead.size());
  if(m_k == m_seq.count())
  {
    m_stream.stop();
    m_overlap = Overlap::Off;
    if(m_k >= frameCount())
      endProjector(s, now, ev, {});
    else
      beginPattern(s, now, ev);
    return;
  }
  const bool broken = m_stream.state() == PatternStream::State::Broken;
  if(broken || m_missed >= overlapMisses || m_mismatches >= overlapMismatches)
  {
    m_next.insert(m_next.begin(), m_shownAhead.begin(), m_shownAhead.end());
    m_shownAhead.clear();
    m_stream.stop();
    m_missed = 0;
    m_hold++;
    m_overlap = ++m_broken >= overlapAttempts || m_mismatches >= overlapMismatches
                    ? Overlap::Off
                    : Overlap::Draining;
    beginPattern(s, now, ev);
    return;
  }
  if(m_stream.wantsNext())
  {
    if(m_next.empty())
    {
      m_stream.finish();
      return;
    }
    const int k = m_next.front();
    m_next.pop_front();
    m_shownAhead.push_back(k);
    showPattern(k, s.level);
    PatternStream::Need need;
    need.hold = m_hold + overlapRetryReads * int(std::ranges::count(m_retried, k));
    if(m_seq.isPhase(k))
    {
      need.hold += overlapPhaseReads;
      need.share = overlapPhaseShare;
    }
    m_stream.shown(k, now, need);
    m_status = "Capturing pattern " + std::to_string(m_k + 1) + " / "
               + std::to_string(frameCount());
    if(m_projectors > 1)
      m_status += " of projector " + std::to_string(m_projector + 1) + " / "
                  + std::to_string(m_projectors);
  }
}

bool StructuredLightSession::addPattern(
    const Settings& s, double now, Events& ev, int k, std::vector<float> luminance,
    std::vector<uint8_t> clipped)
{
  m_job.decoder.markSaturated(clipped);
  if(!m_job.decoder.add(k, luminance))
  {
    endProjector(s, now, ev, "Failed: " + m_job.decoder.error());
    return false;
  }
  return true;
}

bool StructuredLightSession::addChecked(
    const Settings& s, double now, Events& ev, int k, std::vector<float> luminance,
    std::vector<uint8_t> clipped)
{
  const auto group = checkedWith(m_seq, k);
  if(group.empty())
    return addPattern(s, now, ev, k, std::move(luminance), std::move(clipped));
  m_halves[k] = {std::move(luminance), std::move(clipped)};
  if(!std::ranges::all_of(group, [&](int p) { return m_halves.contains(p); }))
    return true;
  const auto of = [&](int i) -> const std::vector<float>& {
    return m_halves[group[i]].luminance;
  };
  const auto& lit = m_capture.lit();
  const bool phase = m_seq.isPhase(k);
  const bool fits
      = group.size() == 2
            ? mayBeInverse(lit, of(0), of(1), phase)
            : mayBeInverse(lit, of(0), of(2), phase) && mayBeInverse(lit, of(1), of(3), phase)
                  && quarterError(lit, {&of(0), &of(1), &of(2), &of(3)}) < overlapQuarterError;
  if(!fits && m_mismatches < 2 * overlapMismatches)
  {
    m_mismatches++;
    for(int p : group)
    {
      m_halves.erase(p);
      m_next.push_back(p);
      m_retried.push_back(p);
    }
    return true;
  }
  if(!fits)
    m_unsure[m_projector] = 1;
  for(int p : group)
  {
    auto half = std::move(m_halves[p]);
    m_halves.erase(p);
    if(!addPattern(s, now, ev, p, std::move(half.luminance), std::move(half.clipped)))
      return false;
  }
  return true;
}

void StructuredLightSession::beginPattern(const Settings& s, double now, Events& ev)
{
  if(m_overlap == Overlap::Draining)
  {
    showPattern(1, s.level);
    PatternCapture::Options o;
    o.settleMs = std::max(s.settleMs, 1.25 * m_latency);
    o.timeoutMs = std::max(s.timeoutMs, 2. * m_latency + s.settleMs);
    o.linearise = &m_linear;
    m_capture.begin(now, o);
    return;
  }
  if(m_k == 2 && m_k < m_seq.count() && m_next.empty() && !m_capture.lit().pixels.empty())
  {
    for(int k = m_k; k < m_seq.count(); k++)
      m_next.push_back(k);
    if(m_overlap == Overlap::Possible && m_counted)
    {
      beginOverlap(s, now);
      return;
    }
  }
  if(!m_next.empty())
    m_k = m_next.front();
  showPattern(m_k, s.level);
  PatternCapture::Options o;
  o.settleMs = m_k == 1 ? 0. : std::max(s.settleMs, 1.25 * m_latency);
  o.frames = s.frames;
  o.discard = m_k == 0 || m_k == 1 ? 1 : 0;
  o.timeoutMs = std::max(s.timeoutMs, 2. * m_latency + s.settleMs);
  o.requireChange = m_k > 1 && m_k < m_seq.count();
  o.unchanged = 2;
  o.level = m_k < 0    ? PatternCapture::Level::Dark
            : m_k == 0 ? PatternCapture::Level::Rise
            : m_k == 1 ? PatternCapture::Level::Fall
                       : PatternCapture::Level::Any;
  o.levelChange = std::max(0.01f, s.minSignal);
  o.linearise = &m_linear;
  o.rgb = m_k <= 1 || m_k >= m_seq.count();
  o.clipLevel = 0.985f;
  if(m_k >= m_seq.count())
    if(const auto& e = m_extras[m_k - m_seq.count()];
       e.exposure > 0.f && e.exposure != m_exposureSent)
    {
      ev.exposure = e.exposure;
      m_exposureSent = e.exposure;
      o.settleMs = std::max(o.settleMs, s.exposureSettleMs);
    }
  if(m_k < 0 && s.captureExposure > 0.f && m_exposureSent != s.captureExposure)
  {
    ev.exposure = s.captureExposure;
    m_exposureSent = s.captureExposure;
    o.settleMs = std::max(o.settleMs, s.exposureSettleMs);
  }
  if(std::exchange(m_exposureSettling, false))
    o.settleMs = std::max(o.settleMs, s.exposureSettleMs);
  m_capture.begin(now, o);
  m_status = m_k < 0 ? "Capturing the image without light"
                     : "Capturing pattern " + std::to_string(m_k + 1) + " / "
                           + std::to_string(frameCount());
  if(m_projectors > 1)
    m_status += " of projector " + std::to_string(m_projector + 1) + " / "
                + std::to_string(m_projectors);
  if(m_k == 0 && m_seq.phaseSteps > 0)
    m_status += " (phase " + std::to_string(m_seq.phaseSteps) + " steps, period "
                + std::to_string(m_seq.period) + " px)";
}

void StructuredLightSession::accumulatePositions(const Settings& s, const Frame& t)
{
  // Of the averaged frames of the white, and all those of the black.
  if(m_k < 0 || (m_k == 0 && m_capture.luminance().empty()))
    return;
  if(s.mode != DepthCamera || m_k > 1 || !t.positions || t.positionsWidth <= 0
     || t.positionsHeight <= 0)
    return;
  const int cw = m_capture.width(), ch = m_capture.height();
  const int pw = t.positionsWidth, ph = t.positionsHeight;
  m_job.positionFrames++;
  for(int y = 0; y < ch; y++)
  {
    const int py = std::min(ph - 1, int((y + 0.5) * ph / ch));
    for(int x = 0; x < cw; x++)
    {
      const int px = std::min(pw - 1, int((x + 0.5) * pw / cw));
      const float* p = t.positions + (std::size_t(py) * pw + px) * 4;
      if(!(p[3] > 0.f) || !(p[2] > 0.f) || !ossia::safe_isfinite(p[0]) || !ossia::safe_isfinite(p[1])
         || !ossia::safe_isfinite(p[2]))
        continue;
      const std::size_t i = std::size_t(y) * cw + x;
      m_job.positions[i * 3] += p[0];
      m_job.positions[i * 3 + 1] += p[1];
      m_job.positions[i * 3 + 2] += p[2];
      m_job.positionCount[i]++;
      m_job.zMin[i] = std::min(m_job.zMin[i], p[2]);
      m_job.zMax[i] = std::max(m_job.zMax[i], p[2]);
    }
  }
}

void StructuredLightSession::submit(Job job)
{
  m_pending++;
  m_submitted++;
  const bool bracket = std::any_of(job.extras.begin(), job.extras.end(), [](const Extra& e) {
    return e.kind == CrfFrame && !e.rgbCapture.empty();
  });
  post([job = std::make_shared<Job>(std::move(job)), bracket, gen = m_generation,
        box = std::weak_ptr<Outbox>{m_outbox}]() mutable {
    Outbox::Computed out;
    out.generation = gen;
    out.projector = job->projectorIndex;
    try
    {
      std::vector<float> exposures;
      if(bracket)
      {
        for(auto& e : job->extras)
          if(e.kind == CrfFrame
             && std::find(exposures.begin(), exposures.end(), e.exposure) == exposures.end())
            exposures.push_back(e.exposure);
        auto crf = exposures.size() > 1 ? solveCameraResponse(*job) : nullptr;
        if(crf && plausible(*crf))
          job->crf = std::move(crf);
        else
          job->crfRejected = true;
        for(auto& e : job->extras)
          if(e.kind == CrfFrame)
            e.rgbCapture = {};
      }
      out.result = compute(std::move(*job));
      if(bracket && out.result.crf)
        out.result.crfExposures = std::move(exposures);
    }
    catch(const std::exception& e)
    {
      out.result = {};
      out.result.status = std::string("Failed: ") + e.what();
    }
    job.reset();
    if(auto b = box.lock())
      b->send(std::move(out));
  });
}

void StructuredLightSession::endProjector(
    const Settings& s, double now, Events& ev, std::string failed)
{
  auto& job = m_job;
  job.failed = std::move(failed);
  job.worldFromCamera = s.worldFromCamera;
  const auto k = s.cameraIntrinsics;
  job.cameraIntrinsics = k;
  job.lens = s.lens;
  const int cw = job.decoder.width(), ch = job.decoder.height();
  if(!(k[0] > 0.f) || !(k[1] > 0.f))
  {
    const auto K = CameraLens::intrinsicsFromFov(s.lens.model, s.fov, cw, ch);
    job.cameraIntrinsics = {float(K[0]), float(K[1]), float(K[2]), float(K[3])};
  }
  job.minSignal = s.minSignal;
  job.minBits = s.minBits;
  job.holeRadius = s.holeRadius;
  job.depthJump = s.depthJump;
  job.ransac = s.ransac;
  resolveIntrinsics(s, job);
  job.surface = s.surface;
  job.maxPlanes = s.maxPlanes;
  job.planeThreshold = s.planeThreshold;
  job.cameraGamma = s.cameraGamma;
  int frames = frameCount();
  job.extras = std::move(m_extras);
  m_extras.clear();
  if(!job.failed.empty())
  {
    // The next projector measures the camera response.
    if(m_runCrfPending && m_projector == m_crfProjector)
    {
      frames -= int(std::count_if(job.extras.begin(), job.extras.end(), [](const Extra& e) {
        return e.kind == CrfFrame;
      }));
      m_crfProjector++;
      m_runCrfPending = m_crfProjector < m_projectors;
    }
    job.extras.clear();
  }
  job.crf = m_runCrf;
  job.crfRejected = m_runCrfRejected;
  job.compGamut = s.compGamut;
  job.compStrength = s.compStrength;
  job.compGradient = s.compGradient;
  job.mixLevels = s.compensation && s.responseLevels > 0 ? s.mixLevels : 0;
  job.compBlack = s.compBlack;
  job.keepPixels = s.keepPixels;
  job.latencyMs = m_latency;

  if(m_runCrfPending && job.failed.empty() && m_projector != m_crfProjector)
    m_held.push_back(std::move(job));
  else
    submit(std::move(job));
  m_job = Job{};

  if(m_projector + 1 < m_projectors)
  {
    m_framesBefore += frames;
    m_projector++;
    beginProjector(s, now);
    beginPattern(s, now, ev);
    return;
  }
  if(s.captureExposure > 0.f && m_exposureSent != s.captureExposure)
  {
    ev.exposure = s.captureExposure;
    m_exposureSent = s.captureExposure;
  }
  ev.autoExposure = s.autoExposureAfter;
  m_capture.reset();
  m_phase = Phase::Computing;
  m_status = "Decoding";
  m_projector = 0;
  showIdle(s);
  if(m_pending == 0 && m_held.empty())
    finishRun(s, ev);
}

void StructuredLightSession::finishRun(const Settings& s, Events& ev)
{
  std::vector<Result> all;
  for(auto& r : m_runResults)
  {
    if(r)
      all.push_back(std::move(*r));
    else
    {
      Result failed;
      failed.status = "Failed: not computed";
      all.push_back(std::move(failed));
    }
  }
  m_runResults.clear();
  commonCompensation(all);
  m_results.clear();
  std::string status;
  bool any = false;
  for(std::size_t i = 0; i < all.size(); i++)
  {
    note(all[i], s.accumulateIntrinsics);
    any |= all[i].ok;
    if(!m_runNote.empty() && all[i].ok)
      all[i].status += "; camera response file " + m_runNote;
    if(all[i].ok && i < m_unsure.size() && m_unsure[i])
      all[i].status += "; warning: some patterns do not add up, the light in the room may have "
                       "changed: calibrate again";
    if(all.size() > 1)
      status += (i ? " | P" : "P") + std::to_string(i + 1) + ": " + all[i].status;
    else
      status = all[i].status;
    m_results.push_back(std::make_shared<const Result>(std::move(all[i])));
  }
  m_resultVersion++;
  m_status = status;
  if(any && !m_autoSave.isEmpty())
  {
    m_phase = Phase::Saving;
    write(m_autoSave, true);
    return;
  }
  m_phase = Phase::Idle;
  ev.done = any;
}

void StructuredLightSession::collect(const Settings& s, Events& ev)
{
  std::vector<Outbox::Computed> computed;
  std::optional<Outbox::Prepared> prepared;
  std::optional<std::string> saved, runSaved;
  std::optional<Result> loaded;
  uint64_t loadedRuns{};
  for(std::unique_ptr<Outbox::Message> m; m_outbox->messages.try_dequeue(m);)
  {
    if(auto* c = std::get_if<Outbox::Computed>(m.get()))
      computed.push_back(std::move(*c));
    else if(auto* p = std::get_if<Outbox::Prepared>(m.get()))
      prepared = std::move(*p);
    else if(auto* w = std::get_if<Outbox::Saved>(m.get()))
      (w->endsRun ? runSaved : saved) = std::move(w->status);
    else if(auto* l = std::get_if<Outbox::Loaded>(m.get()))
    {
      loaded = std::move(l->result);
      loadedRuns = l->runs;
    }
  }
  if(saved)
    m_status = *saved;
  if(runSaved && m_phase == Phase::Saving)
  {
    m_status += "; " + *runSaved;
    m_phase = Phase::Idle;
    ev.done = true;
  }
  else if(runSaved && m_phase == Phase::Idle)
    m_status = *runSaved;
  if(loaded)
  {
    if(loaded->ok)
      note(*loaded, s.accumulateIntrinsics);
    const bool current = m_phase == Phase::Idle && loadedRuns == m_runs + 1;
    if(current)
      m_status = loaded->status;
    if(loaded->ok && current)
    {
      m_results = {std::make_shared<const Result>(std::move(*loaded))};
      m_resultVersion++;
    }
  }
  if(prepared && prepared->generation == m_generation && m_phase == Phase::Preparing)
  {
    m_runCrf = prepared->crf;
    m_runCrfRejected = !prepared->crf;
    m_linear = PatternCapture::gammaTable(s.cameraGamma);
    if(m_runCrf)
      for(int c = 0; c < 3; c++)
      {
        m_linear[c].resize(4096);
        for(std::size_t i = 0; i < m_linear[c].size(); i++)
          m_linear[c][i] = float(
              m_runCrf->linear(c, float(i) / float(m_linear[c].size() - 1)));
      }
    m_phase = Phase::Capturing;
    beginProjector(s, 0.);
    m_runNote = prepared->error;
    m_beginPending = true;
  }
  for(auto& c : computed)
  {
    if(c.generation != m_generation || c.projector < 0
       || c.projector >= int(m_runResults.size()))
      continue;
    m_pending--;
    if(c.projector == m_crfProjector && m_runCrfPending)
    {
      m_runCrfPending = false;
      m_runCrf = c.result.crf;
      m_runCrfRejected = !m_runCrf;
      for(auto& h : m_held)
      {
        h.crf = m_runCrf;
        h.crfRejected = !m_runCrf;
        submit(std::move(h));
      }
      m_held.clear();
    }
    m_runResults[c.projector] = std::move(c.result);
  }
  if(m_phase == Phase::Computing && m_pending == 0 && m_held.empty())
    finishRun(s, ev);
}

void StructuredLightSession::tick(
    const Settings& live, double now, const Frame& frame, Events& ev)
{
  const Settings& s = running() ? runSettings(live) : live;
  collect(s, ev);
  if(m_beginPending)
  {
    m_beginPending = false;
    beginPattern(s, now, ev);
  }
  switch(m_phase)
  {
    case Phase::Idle:
      showIdle(live);
      m_progress = m_results.empty() ? 0.f : 1.f;
      return;
    case Phase::Preparing:
    case Phase::Computing:
    case Phase::Saving:
      break;
    case Phase::Capturing:
    {
      if(frame.camera.rgba)
        m_counted = frame.camera.counted;
      if(m_overlap == Overlap::Running)
      {
        tickOverlap(s, now, frame, ev);
        break;
      }
      const auto state = m_capture.feed(now, frame.camera);
      if(m_capture.accepted())
      {
        if(m_job.decoder.width() == 0)
        {
          const int cw = m_capture.width(), ch = m_capture.height();
          m_job.decoder.reset(cw, ch, m_seq);
          m_job.decoder.setContrast(s.contrast);
          m_job.decoder.setPhaseMinModulation(s.phaseMinModulation);
          const std::size_t n = std::size_t(cw) * ch;
          if(s.mode == DepthCamera)
          {
            m_job.positions.assign(n * 3, 0.f);
            m_job.positionCount.assign(n, 0);
            m_job.zMin.assign(n, 1e30f);
            m_job.zMax.assign(n, -1e30f);
          }
        }
        accumulatePositions(s, frame);
      }
      const std::string where = (m_k < 0 ? "the image without light"
                                         : "pattern " + std::to_string(m_k + 1))
                                + " of projector " + std::to_string(m_projector + 1);
      switch(state)
      {
        case PatternCapture::State::NoFrame:
          stop(
              s,
              "Failed: no camera frame for " + std::to_string(int(s.timeoutMs))
                  + " ms at " + where + " (is the camera streaming?)",
              ev);
          return;
        case PatternCapture::State::SizeChanged:
          stop(s, "Aborted: the camera size changed during the capture", ev);
          return;
        case PatternCapture::State::Unchanged:
          endProjector(
              s, now, ev,
              m_k <= 1 ? "Failed: the camera does not see projector "
                             + std::to_string(m_projector + 1)
                             + ": its patterns do not change the image"
                       : "Failed: the camera image stopped changing at " + where
                             + " (frozen camera?)");
          break;
        case PatternCapture::State::Done:
        {
          if(m_overlap == Overlap::Draining)
          {
            beginOverlap(s, now);
            break;
          }
          const bool extra = m_k >= m_seq.count();
          if(m_k == 0)
          {
            m_job.whiteRGB = std::move(m_capture.rgb());
          }
          else if(m_k == 1)
          {
            m_latency = std::max(m_latency, m_capture.latency());
            m_job.blackRGB = std::move(m_capture.rgb());
          }
          if(!extra && m_k >= 0)
          {
            const bool added = m_next.empty()
                                   ? addPattern(
                                       s, now, ev, m_k, m_capture.luminance(),
                                       m_capture.clipped())
                                   : addChecked(
                                       s, now, ev, m_k, m_capture.luminance(),
                                       m_capture.clipped());
            if(!added)
              break;
          }
          else if(extra)
          {
            auto& e = m_extras[m_k - m_seq.count()];
            if(e.kind == CrfFrame && frame.exposure > 0.f)
              e.exposure = frame.exposure;
            auto& rgb = m_capture.rgb();
            if(e.full)
              e.rgbCapture = std::move(rgb);
            else
            {
              const int cw = m_capture.width(), ch = m_capture.height();
              const int S = std::max(1, m_job.extraStride);
              const int sw = (cw + S - 1) / S, shh = (ch + S - 1) / S;
              e.rgbCapture.resize(std::size_t(sw) * shh * 3);
              for(int y = 0; y < shh; y++)
                for(int x = 0; x < sw; x++)
                  for(int c = 0; c < 3; c++)
                    e.rgbCapture[(std::size_t(y) * sw + x) * 3 + c]
                        = rgb[(std::size_t(y * S) * cw + x * S) * 3 + c];
            }
          }
          if(!m_next.empty())
          {
            m_next.pop_front();
            m_k = m_next.empty() ? m_seq.count() : m_next.front();
          }
          else
            m_k++;
          if(m_k >= frameCount())
            endProjector(s, now, ev, {});
          else
            beginPattern(s, now, ev);
          break;
        }
        default:
          break;
      }
      break;
    }
  }

  const float within = m_phase == Phase::Capturing && !overlapping() && m_capture.state()
                                                          == PatternCapture::State::Capturing
                           ? 0.5f
                           : 0.f;
  const int taken = m_next.empty() && m_shownAhead.empty()
                        ? m_k
                        : m_seq.count() - int(m_next.size() + m_shownAhead.size());
  m_progress = m_phase == Phase::Computing || m_phase == Phase::Saving
                   ? 0.99f
                   : std::min(
                       0.99f,
                       (m_framesBefore + std::max(0, taken) + within) / float(std::max(1, m_framesTotal)));
}
}
