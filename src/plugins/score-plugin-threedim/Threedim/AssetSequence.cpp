#include "AssetSequence.hpp"

#include <Threedim/PrimitiveCloud/FormatOverride.hpp>

#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/SceneGPUState.hpp>

#include <QDebug>
#include <QFile>
#include <QQuaternion>

#include <algorithm>
#include <cmath>
#include <thread>

namespace Threedim
{
namespace
{
// What a parsed frame weighs: its volume grids, which a compressed file can
// be many times smaller than; for the rest, the size of its file stands for
// it.
uint64_t frameBytes(const ossia::scene_state& scene, uint64_t file_size)
{
  uint64_t grids = 0;
  if(scene.roots)
  {
    for(const auto& node : *scene.roots)
    {
      if(!node || !node->children)
        continue;
      for(const auto& payload : *node->children)
      {
        const auto* volume = ossia::get_if<ossia::volume_component_ptr>(&payload);
        if(!volume || !*volume)
          continue;
        for(const ossia::volume_grid& grid : (*volume)->grids)
        {
          if(!grid.data)
            continue;
          if(const auto* cpu = ossia::get_if<ossia::buffer_data>(&grid.data->resource))
            grids += uint64_t(std::max<int64_t>(cpu->byte_size, 0));
        }
      }
    }
  }
  return std::max(grids, file_size);
}
}

std::function<void(AssetSequence&)> AssetSequence::ins::file_t::process(file_type file)
{
  if(file.filename.empty())
    return {};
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
  if(filename == m_filename && !m_files.empty())
  {
    post(std::move(filename), worker::list);
    return;
  }
  m_filename = filename;
  m_files.clear();
  m_schedule.reset();
  m_generation++;
  m_shown = -1;
  show(nullptr);
  post(std::move(filename), worker::list);
}

void AssetSequence::post(std::string path, int frame)
{
  if(worker.request)
    worker.request(std::move(path), frame, m_generation);
  else if(auto apply = worker::work(path, frame, m_generation))
    // No host bound the worker: done here.
    apply(*this);
}

std::function<void(AssetSequence&)>
AssetSequence::worker::work(std::string_view path, int frame, uint32_t generation)
{
  if(frame == list)
  {
    std::vector<std::string> files;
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
      if(generation != self.m_generation || files == self.m_files)
        return;
      // Other files under a sequence that plays: the frames parsed and
      // awaited are those of the previous list. What is on screen stays
      // until a frame of this one is parsed.
      if(!self.m_files.empty())
      {
        self.m_schedule.reset();
        self.m_generation++;
        self.m_shown = -1;
      }
      self.m_files = std::move(files);
    };
  }

  std::shared_ptr<const ossia::scene_state> parsed;
  uint64_t weight = 0;
  const QString name = QString::fromUtf8(path.data(), (qsizetype)path.size());
  try
  {
    QFile f(name);
    if(f.open(QIODevice::ReadOnly))
    {
      // Asked once: the file can be written to meanwhile, and what is read
      // must be what was mapped.
      const qint64 size = f.size();
      weight = uint64_t(std::max<qint64>(size, 0));
      // Mapped for the time of the parse: the scene holds its own copies.
      uchar* bytes = size > 0 ? f.map(0, size) : nullptr;
      const halp::text_file_view tv{
          .bytes = std::string_view(reinterpret_cast<const char*>(bytes), bytes ? size : 0),
          .filename = path};
      bool dispatched = false;
      parsed = parseAssetFile(tv, dispatched);
      if(bytes)
        f.unmap(bytes);
    }
    if(!parsed)
      qWarning().noquote() << "Asset Sequence: could not read" << name;
  }
  catch(const std::exception& e)
  {
    qWarning().noquote() << "Asset Sequence: could not read" << name << ":" << e.what();
  }

  if(parsed)
    weight = frameBytes(*parsed, weight);

  // A frame that could not be read is reported too: it is not asked again
  // at every tick, and what was on screen stays.
  return [frame, generation, weight, parsed = std::move(parsed)](AssetSequence& self) mutable {
    if(generation != self.m_generation)
      return;
    const bool ok = bool(parsed);
    self.m_schedule.finished(frame, std::move(parsed), weight, ok);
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

void AssetSequence::operator()()
{
  const int count = (int)m_files.size();
  if(count == 0)
  {
    outputs.scene_out.scene.state = nullptr;
    outputs.scene_out.dirty = 0;
    return;
  }

  sequence_settings settings;
  settings.count = count;
  settings.loop = inputs.loop.value;
  settings.ahead = inputs.ahead.value;
  // A quarter of the cores, four at most: each parse takes one thread of
  // the pool, which the rest of the program shares.
  static const int parallel
      = std::clamp(int(std::thread::hardware_concurrency()) / 4, 1, 4);
  settings.parallel = parallel;
  settings.budget = uint64_t(std::max(inputs.memory.value, 1)) << 20;

  // Where playback is, in frames: it moves at every tick while playing,
  // which is how the schedule tells playing from standing still.
  const double position = process_time * (double)inputs.rate.value + inputs.start.value;
  for(int k : m_schedule.tick(position, settings))
    post(m_files[k], k);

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
