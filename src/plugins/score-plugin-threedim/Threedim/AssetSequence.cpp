#include "AssetSequence.hpp"

#include <Threedim/PrimitiveCloud/FormatOverride.hpp>

#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/SceneGPUState.hpp>

#include <score/tools/ThreadPool.hpp>

#include <ossia/detail/math.hpp>

#include <QDebug>
#include <QQuaternion>

#include <algorithm>

namespace Threedim
{
std::function<void(AssetSequence&)> AssetSequence::ins::file_t::process(file_type file)
{
  // This runs on the render thread: the folder is listed by the worker.
  return [filename = std::string(file.filename)](AssetSequence& self) mutable {
    self.open(std::move(filename));
  };
}

void AssetSequence::open(std::string filename)
{
  // The file port run again with the file it had, as when the renderers are
  // made again: the frame on screen stays, and the folder is listed again
  // for the files it gained or lost.
  if(filename == m_filename && !m_files.paths.empty())
  {
    post(std::move(filename), worker::list);
    return;
  }
  m_filename = filename;
  m_files = {};
  m_schedule.reset();
  m_generation.next();
  m_shown = -1;
  show(nullptr);
  if(!filename.empty())
    post(std::move(filename), worker::list);
}

void AssetSequence::post(std::string path, int frame)
{
  const uint32_t generation = m_generation.latest();
  if(worker.request)
    worker.request(std::move(path), frame, generation, m_generation.share());
  else if(auto apply = worker::work(path, frame, generation))
    // No host bound the worker: done here.
    apply(*this);
}

void AssetSequence::setFiles(sequence_files files)
{
  if(files == m_files)
    return;
  // Other files under a sequence that plays: the frames parsed and awaited
  // are those of the previous list. What is on screen stays until a frame of
  // this one is parsed.
  if(!m_files.paths.empty())
  {
    m_schedule.reset();
    m_generation.next();
    m_shown = -1;
  }
  m_files = std::move(files);
  m_reported.assign(m_files.paths.size(), false);
  if(const std::string missing = missingFrames(m_files); !missing.empty())
    qWarning().noquote() << "Asset Sequence:" << m_filename.c_str()
                         << ": no file for frames" << missing.c_str()
                         << ": the frame before is shown";
}

void AssetSequence::report(int frame, const std::vector<std::string>& problems)
{
  if(problems.empty() || !ossia::valid_index(frame, m_reported) || m_reported[frame])
    return;
  m_reported[frame] = true;
  for(const std::string& problem : problems)
    qWarning().noquote() << "Asset Sequence:" << m_files.paths[frame].c_str() << ":"
                         << problem.c_str();
}

std::function<void(AssetSequence&)> AssetSequence::worker::work(
    std::string_view path, int frame, uint32_t generation,
    const load_counter::shared& latest)
{
  if(frame == list)
  {
    sequence_files files;
    try
    {
      files = sequenceFiles(path);
    }
    catch(const std::exception& e)
    {
      qWarning().noquote() << "Asset Sequence: could not list the files of"
                           << QString::fromUtf8(path.data(), (qsizetype)path.size())
                           << ":" << e.what();
    }
    return [generation, files = std::move(files)](AssetSequence& self) mutable {
      if(generation == self.m_generation.latest())
        self.setFiles(std::move(files));
    };
  }

  // A frame that could not be read is reported too: it is not asked again
  // at every tick, and what was on screen stays.
  return [frame, generation, asset = loadAssetFile(path, generation, latest.get())](
             AssetSequence& self) mutable {
    if(generation != self.m_generation.latest())
      return;
    self.report(frame, asset.problems);
    const bool ok = bool(asset.scene);
    self.m_schedule.finished(frame, std::move(asset.scene), asset.bytes, ok);
  };
}

void AssetSequence::show(std::shared_ptr<const ossia::scene_state> parsed)
{
  m_shown_state = std::move(parsed);
  m_overridden_state = Threedim::PrimitiveCloud::applyFormatOverride(
      m_shown_state, inputs.format_override.value);
  m_cached_xform.valid = false;
  m_wrapped_state = m_overridden_state
                        ? Threedim::wrapSceneWithTransform(
                              m_overridden_state, inputs, m_cached_xform,
                              m_version_counter, m_xform_ref)
                        : nullptr;
}

void AssetSequence::requestWork()
{
  const int count = (int)m_files.paths.size();
  if(count == 0)
    return;

  sequence_settings settings;
  settings.count = count;
  settings.numbers = m_files.numbers;
  settings.loop = inputs.loop.value;
  settings.ahead = inputs.ahead.value;
  static const int parallel = score::TaskPool::longTaskThreads();
  settings.parallel = parallel;
  settings.budget = uint64_t(std::max(inputs.memory.value, 1)) << 20;

  // Where playback is, in frames: it moves at every tick while playing,
  // which is how the schedule tells playing from standing still.
  const int64_t first = m_files.numbers.front(), last = m_files.numbers.back();
  const int64_t start = std::clamp<int64_t>(inputs.start.value, first, last) - first;
  const double position = process_time * (double)inputs.rate.value + (double)start;
  for(int k : m_schedule.tick(position, settings))
    post(m_files.paths[k], k);
}

void AssetSequence::operator()()
{
  if(m_files.paths.empty())
  {
    outputs.scene_out.scene.state = nullptr;
    outputs.scene_out.dirty = 0;
    return;
  }

  requestWork();

  if(const int frame = m_schedule.shown(); frame != m_shown)
  {
    if(const auto* parsed = m_schedule.value(frame))
    {
      m_shown = frame;
      show(*parsed);
    }
  }

  if(!m_wrapped_state && m_shown_state)
    show(m_shown_state);
  else if(m_wrapped_state && Threedim::transformChanged(inputs, m_cached_xform))
    m_wrapped_state = Threedim::wrapSceneWithTransform(
        m_overridden_state, inputs, m_cached_xform, m_version_counter, m_xform_ref);

  outputs.scene_out.scene.state = m_wrapped_state;
  outputs.scene_out.dirty = m_wrapped_state ? ossia::scene_port::dirty_transform : 0;
}

void AssetSequence::init(score::gfx::RenderList& r, QRhiResourceUpdateBatch& res)
{
  if(!raw_transform_slot.valid())
  {
    raw_transform_slot = r.registry().allocate(
        score::gfx::GpuResourceRegistry::Arena::RawTransform,
        sizeof(score::gfx::RawLocalTransform));
    m_xform_ref = r.registry().toOssiaRef(raw_transform_slot);
    m_cached_xform.valid = false;
    m_wrapped_state.reset();
  }
  if(raw_transform_slot.valid())
  {
    score::gfx::RawLocalTransform seed{};
    r.registry().updateSlot(res, raw_transform_slot, &seed, sizeof(seed));
  }
}

void AssetSequence::update(
    score::gfx::RenderList& r, QRhiResourceUpdateBatch& res, score::gfx::Edge*)
{
  if(!raw_transform_slot.valid())
    return;

  score::gfx::RawLocalTransform xform{};
  xform.translation[0] = inputs.position.value.x;
  xform.translation[1] = inputs.position.value.y;
  xform.translation[2] = inputs.position.value.z;
  const QQuaternion q = QQuaternion::fromEulerAngles(
      inputs.rotation.value.x, inputs.rotation.value.y, inputs.rotation.value.z);
  xform.rotation[0] = q.x();
  xform.rotation[1] = q.y();
  xform.rotation[2] = q.z();
  xform.rotation[3] = q.scalar();
  xform.scale[0] = inputs.scale.value.x;
  xform.scale[1] = inputs.scale.value.y;
  xform.scale[2] = inputs.scale.value.z;
  r.registry().updateSlot(res, raw_transform_slot, &xform, sizeof(xform));
}

void AssetSequence::release(score::gfx::RenderList& r)
{
  if(raw_transform_slot.valid())
    r.registry().free(raw_transform_slot);
  m_xform_ref = {};
  // The wrapped states carry registry refs: rebuilt at the next run.
  m_overridden_state.reset();
  m_wrapped_state.reset();
}
}
