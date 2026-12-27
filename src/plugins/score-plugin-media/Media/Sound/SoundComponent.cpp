#include "SoundComponent.hpp"

#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/ExecutionTransaction.hpp>

#include <Scenario/Execution/score2OSSIA.hpp>

#include <Media/AudioDecoder.hpp>
#include <Media/Libav.hpp>
#include <Media/MediaFileHandle.hpp>
#include <Media/Tempo.hpp>

#include <score/tools/Bind.hpp>
#include <score/tools/File.hpp>
#include <score/tools/ThreadPool.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/nodes/dummy.hpp>
#include <ossia/dataflow/nodes/sound.hpp>
#if SCORE_HAS_LIBAV
#include <ossia/dataflow/nodes/sound_libav.hpp>
#endif
#include <ossia/dataflow/nodes/sound_mmap.hpp>
#include <ossia/dataflow/nodes/sound_ref.hpp>
#include <ossia/detail/triple_buffer.hpp>

namespace
{
// Both libav backends resample on the way in, so theirs is the graph's rate.
static int material_sample_rate(const Media::AudioFile& f, int graphSampleRate) noexcept
{
  struct
  {
    int graph;
    int operator()(ossia::monostate) const noexcept { return graph; }
    int
    operator()(const std::shared_ptr<Media::AudioFile::LibavReader>& r) const noexcept
    {
      return r->decoder.convertedSampleRate;
    }
    int operator()(const Media::AudioFile::LibavStreamReader&) const noexcept
    {
      return graph;
    }
    int operator()(const Media::AudioFile::SndfileReader& r) const noexcept
    {
      return r.decoder.convertedSampleRate;
    }
    int operator()(const Media::AudioFile::MmapReader& r) const noexcept
    {
      return r.wav.sampleRate();
    }
  } _{graphSampleRate};
  const int rate = ossia::apply(_, f.unsafe_handle());
  return rate > 0 ? rate : graphSampleRate;
}

static std::unique_ptr<ossia::resampler> make_resampler(
    ossia::audio_stretch_mode mode, const Media::AudioFile& f, int graphSampleRate,
    bool restartable) noexcept
{
  auto res = std::make_unique<ossia::resampler>();
  const auto channels = f.channels();
  const int rate = material_sample_rate(f, graphSampleRate);
  res->reset(0, mode, channels, rate, graphSampleRate);
  if(restartable)
  {
    score::TaskPool::instance();
    res->make_restartable(
        [](const std::shared_ptr<ossia::stretcher_spare>& spare) noexcept {
      return score::TaskPool::instance().try_post([spare] { spare->run(); });
    }, rate);
  }
  return res;
}

static bool isSilent(const Media::AudioFile& file)
{
  return file.empty() || (file.finishedDecoding() && file.decodedSamples() <= 0);
}

}
namespace Media
{

// dr_wav borrows its buffer. Keep the mapping on the node, not on the
// component: the graph may still run after the document released its file.
class MappedSound final : public ossia::nodes::sound_mmap
{
public:
  std::shared_ptr<QFile> mapping;
};

class SoundComponentSetup
{
public:
  static void construct(Execution::SoundComponent& component)
  {
    auto handle = component.currentFile();

    struct
    {
      Execution::SoundComponent& component;
      const AudioFile& file;
      void operator()(ossia::monostate) const noexcept
      {
        // Note : we need to construct a dummy node in case there is nothing,
        // because else the parent interval will destroy the component so
        // even if the sound is created afterwards there won't be any component
        // anymore

        auto node = std::make_shared<ossia::dummy_sound_node>();
        component.wire(*node);
        component.node = node;
        component.m_ossia_process = std::make_shared<ossia::sound_process>(node);
      }
      void
      operator()(const std::shared_ptr<Media::AudioFile::LibavReader>& r) const noexcept
      {
        Execution::Transaction commands{component.system()};

        auto node = ossia::make_node<ossia::nodes::sound_ref>(
            *component.system().execState.get());

        component.wire(*node);
        component.node = node;
        component.m_ossia_process = std::make_shared<ossia::sound_process>(node);
        update_ref(node, file, r, component, commands);

        commands.run_all();
      }
#if SCORE_HAS_LIBAV
      void operator()(const Media::AudioFile::LibavStreamReader& r) const noexcept
      {
        Execution::Transaction commands{component.system()};

        auto node = ossia::make_node<ossia::nodes::sound_libav>(
            *component.system().execState.get());

        component.wire(*node);
        component.node = node;
        component.m_ossia_process = std::make_shared<ossia::sound_process>(node);
        update_libav(node, file, r, component, commands);

        commands.run_all();
      }
#else
      void operator()(const Media::AudioFile::LibavStreamReader&) const noexcept { }
#endif
      void operator()(const Media::AudioFile::SndfileReader& r) const noexcept
      {
        Execution::Transaction commands{component.system()};

        auto node = ossia::make_node<ossia::nodes::sound_ref>(
            *component.system().execState.get());

        component.wire(*node);
        component.node = node;
        component.m_ossia_process = std::make_shared<ossia::sound_process>(node);
        update_sndfile(node, file, r, component, commands);

        commands.run_all();
      }
      void operator()(const Media::AudioFile::MmapReader& r) const noexcept
      {
        Execution::Transaction commands{component.system()};

        auto node = ossia::make_node<MappedSound>(*component.system().execState.get());

        component.wire(*node);
        component.node = node;
        component.m_ossia_process = std::make_shared<ossia::sound_process>(node);
        update_mmap(node, file, r, component, commands);

        commands.run_all();
      }
    } _{component, *handle};
    if(isSilent(*handle))
      _(ossia::monostate{});
    else
      ossia::apply(_, handle->m_impl);
  }

  static void update(Execution::SoundComponent& component)
  {
    std::shared_ptr<AudioFile> handle = component.currentFile();

    struct
    {
      Execution::SoundComponent& component;
      AudioFile& file;
      void operator()(ossia::monostate) const noexcept
      {
        // Failed and cleared files are terminal. Keep the ports and process
        // alive for the next File edit without leaving the previous PCM live.
        Execution::Transaction commands{component.system()};
        commands.push_back(component.loopUpdate());
        auto old = component.node;
        if(!std::dynamic_pointer_cast<ossia::dummy_sound_node>(old))
        {
          auto silent
              = ossia::make_node<ossia::dummy_sound_node>(*component.system().execState);
          component.wire(*silent);
          replace_node(old, silent, commands);
        }
        commands.run_all();
      }

      void replace_node(
          const std::shared_ptr<ossia::graph_node>& old_node,
          const std::shared_ptr<ossia::graph_node>& n,
          Execution::Transaction& commands) const noexcept
      {
        OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
        auto& setup = component.system().setup;
        auto& proc = component.process();
        // The cables of every port go from the old node to the new one
        const auto& doc = component.system().context().doc;
        const auto each_cable = [&](auto&& f) {
          for(auto* in : proc.inlets())
            for(auto& c : in->cables())
              f(c.find(doc));
          for(auto* out : proc.outlets())
            for(auto& c : out->cables())
              f(c.find(doc));
        };
        each_cable([&](Process::Cable& c) { setup.removeCable(c, commands); });
        setup.unregister_node(component.process(), old_node, commands);
        setup.register_node(component.process(), n, commands);
        setup.replace_node(component.OSSIAProcessPtr(), n, commands);
        component.nodeChanged(old_node, n, &commands);
        component.node = n;
        each_cable([&](Process::Cable& c) { setup.connectCable(c, commands); });
      }

      void
      operator()(const std::shared_ptr<Media::AudioFile::LibavReader>& r) const noexcept
      {
        Execution::Transaction commands{component.system()};
        commands.push_back(component.loopUpdate());
        auto old_node = component.node;

        if(auto nr = std::dynamic_pointer_cast<ossia::nodes::sound_ref>(old_node))
        {
          update_ref(nr, file, r, component, commands);
          // Reloaded in place: signal HandleNodeChange to re-issue transport.
          component.nodeChanged(old_node, old_node, &commands);
        }
        else
        {
          auto n = ossia::make_node<ossia::nodes::sound_ref>(
              *component.system().execState.get());
          component.wire(*n);
          update_ref(n, file, r, component, commands);
          this->replace_node(old_node, n, commands);
        }

        commands.run_all();
      }
#if SCORE_HAS_LIBAV
      void operator()(const Media::AudioFile::LibavStreamReader& r) const noexcept
      {
        Execution::Transaction commands{component.system()};
        commands.push_back(component.loopUpdate());
        auto old_node = component.node;

        if(auto nr = std::dynamic_pointer_cast<ossia::nodes::sound_libav>(old_node))
        {
          update_libav(nr, file, r, component, commands);
          component.nodeChanged(old_node, old_node, &commands);
        }
        else
        {
          auto n = ossia::make_node<ossia::nodes::sound_libav>(
              *component.system().execState.get());
          component.wire(*n);
          update_libav(n, file, r, component, commands);
          this->replace_node(old_node, n, commands);
        }

        commands.run_all();
      }
#else
      void operator()(const Media::AudioFile::LibavStreamReader&) const noexcept { }
#endif
      void operator()(const Media::AudioFile::SndfileReader& r) const noexcept
      {
        Execution::Transaction commands{component.system()};
        commands.push_back(component.loopUpdate());
        auto old_node = component.node;

        if(auto nr = std::dynamic_pointer_cast<ossia::nodes::sound_ref>(old_node))
        {
          update_sndfile(nr, file, r, component, commands);
          component.nodeChanged(old_node, old_node, &commands);
        }
        else
        {
          auto n = ossia::make_node<ossia::nodes::sound_ref>(
              *component.system().execState.get());
          component.wire(*n);
          update_sndfile(n, file, r, component, commands);
          this->replace_node(old_node, n, commands);
        }

        commands.run_all();
      }
      void operator()(const Media::AudioFile::MmapReader& r) const noexcept
      {
        if(!r.wav)
          return;

        Execution::Transaction commands{component.system()};
        commands.push_back(component.loopUpdate());
        auto old_node = component.node;

        if(auto nm = std::dynamic_pointer_cast<MappedSound>(old_node))
        {
          update_mmap(nm, file, r, component, commands);
          component.nodeChanged(old_node, old_node, &commands);
        }
        else
        {
          auto n = ossia::make_node<MappedSound>(*component.system().execState.get());
          component.wire(*n);
          update_mmap(n, file, r, component, commands);
          this->replace_node(old_node, n, commands);
        }

        commands.run_all();
      }
    } _{component, *handle};

    if(isSilent(*handle))
      _(ossia::monostate{});
    else
      ossia::apply(_, handle->m_impl);
  }

#if SCORE_HAS_LIBAV
  static void update_libav(
      const std::shared_ptr<ossia::nodes::sound_libav>& n, const AudioFile& handle,
      const Media::AudioFile::LibavStreamReader& r, Execution::SoundComponent& component,
      Execution::Transaction& commands)
  {
    const auto p = component.currentPlayback();
    const int rate = component.system().execState->sampleRate;
    auto state = ossia::nodes::sound_libav::prepare_sound(r.path, r.stream, rate);
    ossia::nodes::sound_libav probe;
    probe.swap_sound(state);
    auto resampler = prepare_resampler(probe, handle, component);
    probe.swap_sound(state);
    commands.push_back(
        [n, next = std::move(state), tempo = p.tempo,
         res = std::move(resampler), upmix = p.upmix,
         start = component.process().startChannel()]() mutable {
      n->swap_sound(next);
      n->set_start(start);
      n->set_upmix(upmix);
      n->swap_resampler(*res);
      n->set_native_tempo(tempo);
    });
  }
#endif

  //! The resampler of a sound which is about to be swapped in, through a node
  //! that has that sound: the first start is then prepared as the next ones are.
  template <typename Node>
  static std::unique_ptr<ossia::resampler> prepare_resampler(
      Node& probe, const AudioFile& handle, const Execution::SoundComponent& component)
  {
    const auto p = component.currentPlayback();
    auto& st = *component.system().execState;
    auto res = make_resampler(p.mode, handle, st.sampleRate, component.m_restartable);
    if(!res->spare())
      return res;

    const auto& ctx = component.system();
    probe.set_loop_info(ctx.time(p.length), ctx.time(p.offset), p.loops);
    probe.set_native_tempo(p.tempo);
    std::swap(probe.m_resampler, *res);
    probe.prepare_start(tempoAtStartDate(component.process()), {&st}, component.m_startsFrom);
    std::swap(probe.m_resampler, *res);
    return res;
  }

  static void update_ram(
      const std::shared_ptr<ossia::nodes::sound_ref>& n, const AudioFile& handle,
      std::unique_ptr<ossia::nodes::sound_sampler::material> next,
      Execution::SoundComponent& component, Execution::Transaction& commands)
  {
    const auto p = component.currentPlayback();
    ossia::nodes::sound_ref probe;
    probe.m_sampler.swap_sound(next);
    auto resampler = prepare_resampler(probe, handle, component);
    probe.m_sampler.swap_sound(next);
    commands.push_back(
        [n, next = std::move(next), tempo = p.tempo, res = std::move(resampler),
         upmix = p.upmix, start = component.process().startChannel()]() mutable {
      n->m_sampler.swap_sound(next);
      n->set_start(start);
      n->set_upmix(upmix);
      n->swap_resampler(*res);
      n->set_native_tempo(tempo);
    });
  }

  static void update_ref(
      const std::shared_ptr<ossia::nodes::sound_ref>& n, const AudioFile& handle,
      const std::shared_ptr<Media::AudioFile::LibavReader>& r,
      Execution::SoundComponent& component, Execution::Transaction& commands)
  {
    // Alias the reader's counter to retain its owner through the last audio
    // block. Growing the readable prefix needs no GUI or execution command.
    auto next = ossia::nodes::sound_sampler::prepare_sound(
        r->handle, r->decoder.convertedSampleRate, {r, &r->decoder.decoded});
    update_ram(n, handle, std::move(next), component, commands);
  }

  static void update_sndfile(
      const std::shared_ptr<ossia::nodes::sound_ref>& n, const AudioFile& handle,
      const Media::AudioFile::SndfileReader& r, Execution::SoundComponent& component,
      Execution::Transaction& commands)
  {
    auto next = ossia::nodes::sound_sampler::prepare_sound(
        r.handle, r.decoder.convertedSampleRate);
    update_ram(n, handle, std::move(next), component, commands);
  }

  static void update_mmap(
      const std::shared_ptr<MappedSound>& n, const AudioFile& handle,
      const Media::AudioFile::MmapReader& r, Execution::SoundComponent& component,
      Execution::Transaction& commands)
  {
    const auto p = component.currentPlayback();
    // Swap both borrowed cursor and owner. The transaction now holds the
    // outgoing pair until the GUI drains the execution garbage queue.
    auto next = std::make_unique<AudioFile::MmapReader>(r);
    ossia::nodes::sound_mmap probe;
    probe.swap_sound(next->wav);
    auto resampler = prepare_resampler(probe, handle, component);
    probe.swap_sound(next->wav);
    commands.push_back(
        [n, next = std::move(next), tempo = p.tempo, res = std::move(resampler),
         upmix = p.upmix, start = component.process().startChannel()]() mutable {
      n->swap_sound(next->wav);
      n->mapping.swap(next->file);
      n->set_start(start);
      n->set_upmix(upmix);
      n->swap_resampler(*res);
      n->set_native_tempo(tempo);
    });
  }
};
}
namespace Execution
{
namespace
{
// One producer (node), one consumer (edition queue). Coalesce a burst of
// File values to the latest selection without copying a string into a job.
class FileRequests
{
public:
  explicit FileRequests(std::size_t capacity)
      : m_paths{capacity}
  {
  }

  //! True when a job has to be queued to take the path
  bool push(const std::string& path)
  {
    m_paths.produce(path.begin(), path.end());
    return !m_queued.exchange(true, std::memory_order_acq_rel);
  }

  void cancel() noexcept { m_queued.store(false, std::memory_order_release); }

  const std::string* take()
  {
    m_queued.exchange(false, std::memory_order_acq_rel);
    return m_paths.consume() ? &m_paths.read_buffer() : nullptr;
  }

private:
  ossia::triple_buffer_raw<char, std::string> m_paths;
  std::atomic_bool m_queued{};
};

bool isReadable(const Media::AudioFile& file)
{
  return file.finishedDecoding() || file.absoluteFileName().isEmpty()
         || file.decodedSamples() > 0;
}
}

bool SoundComponent::followsDocument() const noexcept
{
  return !process().publishingFile() && !m_waitingForFile && !m_liveFile;
}

Media::Sound::PlaybackState SoundComponent::currentPlayback() const
{
  return m_livePlayback ? *m_livePlayback : process().playbackState();
}

ExecutionCommand SoundComponent::loopUpdate() const
{
  const auto p = currentPlayback();
  const auto length = system().time(p.length);
  const auto offset = system().time(p.offset);
  return [proc = m_ossia_process, loops = p.loops, length, offset] {
    proc->set_loops(loops);
    proc->set_loop_duration(length);
    proc->set_start_offset(offset);
  };
}

SoundComponent::SoundComponent(
    Media::Sound::ProcessModel& element, const Execution::Context& ctx, QObject* parent)
    : Execution::ProcessComponent_T<Media::Sound::ProcessModel, ossia::node_process>{
          element, ctx, "Executor::SoundComponent", parent}
    , m_recomputer{*this}
{
  Media::SoundComponentSetup{}.construct(*this);
  // Nothing else has the process yet
  if(m_ossia_process)
    loopUpdate()();
  connect(
      &element, &Media::Sound::ProcessModel::fileChanged, this,
      &SoundComponent::on_fileChanged);

  // Import publishes all three values in the material transaction. Only
  // independent inspector edits need their own execution command.
  const auto bounds = [this] {
    if(followsDocument())
      in_exec(loopUpdate());
  };
  con(element, &Process::ProcessModel::loopsChanged, this, bounds);
  con(element, &Process::ProcessModel::loopDurationChanged, this, bounds);
  con(element, &Process::ProcessModel::startOffsetChanged, this, bounds);

  auto node_action = [this](auto&& f, bool routing = false) {
    if(!routing && !followsDocument())
      return;
    if(auto n_ref = std::dynamic_pointer_cast<ossia::nodes::sound_ref>(this->node))
      in_exec([n_ref, ff = std::move(f)]() mutable { ff(*n_ref); });
    else if(
        auto n_mmap = std::dynamic_pointer_cast<ossia::nodes::sound_mmap>(this->node))
      in_exec([n_mmap, ff = std::move(f)]() mutable { ff(*n_mmap); });
#if SCORE_HAS_LIBAV
    else if(
        auto n_lav = std::dynamic_pointer_cast<ossia::nodes::sound_libav>(this->node))
      in_exec([n_lav, ff = std::move(f)]() mutable { ff(*n_lav); });
#endif
  };

  con(element, &Media::Sound::ProcessModel::startChannelChanged, this, [=, &element] {
    // Output routing belongs to the track, not to the temporary material.
    node_action(
        [start = element.startChannel()](auto& node) { node.set_start(start); }, true);
  });
  con(element, &Media::Sound::ProcessModel::upmixChannelsChanged, this, [=, &element] {
    node_action(
        [start = element.upmixChannels()](auto& node) { node.set_upmix(start); });
  });
  con(element, &Media::Sound::ProcessModel::nativeTempoChanged, this, [=, &element] {
    node_action(
        [start = element.nativeTempo()](auto& node) { node.set_native_tempo(start); });
  });
  con(element, &Media::Sound::ProcessModel::stretchModeChanged, this,
      [this, node_action, &element] {
    if(!followsDocument())
      return;
    node_action([r = make_resampler(
                     element.stretchMode(), *currentFile(),
                     this->system().execState->sampleRate,
                     m_restartable)](auto& node) mutable {
      node.swap_resampler(*r);
    });
  });

  // A preallocated reader is already installed on initial load. Its first
  // samples are visible even if the UI has not yet handled newData.
  if(!element.file()->finishedDecoding() && element.file()->empty())
    awaitCurrentFile();
}

void SoundComponent::on_fileChanged()
{
  // An edit wins over a temporary address, including a pending decoder.
  m_livePlayback.reset();
  m_liveFile.reset();
  awaitCurrentFile();
}

void SoundComponent::awaitCurrentFile()
{
  if(auto pending = m_pendingFile.lock())
  {
    pending->on_newData.disconnect<&Recomputer::recompute>(m_recomputer);
    pending->on_finishedDecoding.disconnect<&Recomputer::recompute>(m_recomputer);
  }
  m_pendingFile.reset();
  m_waitingForFile = true;

  const auto file = currentFile();
  if(isReadable(*file))
  {
    recompute();
    return;
  }

  // Keep the old clip coherent until the first prefix arrives. The terminal
  // notification covers failure without a single decoded frame.
  m_pendingFile = file;
  file->on_newData.connect<&Recomputer::recompute>(m_recomputer);
  file->on_finishedDecoding.connect<&Recomputer::recompute>(m_recomputer);
}

void SoundComponent::recompute()
{
  if(!m_waitingForFile || !isReadable(*currentFile()))
    return;

  m_waitingForFile = false;
  Media::SoundComponentSetup{}.update(*this);
}

bool SoundComponent::isLoaded(ossia::time_value date) const
{
  const auto file = currentFile();
  if(!file || file->finishedDecoding())
    return true;
  // It may be played faster than it was made
  constexpr double most = 2., ahead = 0.5;
  const double seconds = double(date.impl) / ossia::flicks_per_second<double>;
  return double(file->decodedSamples())
         >= (most * seconds + ahead) * double(file->sampleRate());
}

std::shared_ptr<Media::AudioFile> SoundComponent::currentFile() const noexcept
{
  return m_liveFile ? m_liveFile : process().file();
}

void SoundComponent::wire(ossia::sound_node& n)
{
#if defined(_WIN32)
  constexpr std::size_t capacity = 32768 * 3; // extended UTF-16 paths as UTF-8
#else
  constexpr std::size_t capacity = 4096;
#endif
  n.reserve_file_path(capacity);

  auto requests = std::make_shared<FileRequests>(capacity);
  n.on_file = [self = QPointer<SoundComponent>{this}, &n, requests = std::move(requests),
               wq = system().weakEditionQueue()](const std::string& path) {
    const auto q = wq.lock();
    if(!q || !requests->push(path))
      return;

    const bool queued = q->try_enqueue([self, requests] {
      const auto* latest = requests->take();
      if(self && latest)
        self->playFile(QString::fromStdString(*latest));
    });
    if(!queued)
    {
      requests->cancel();
      n.retry_file_request();
    }
  };
}

void SoundComponent::playFile(const QString& path)
{
  const auto& ctx = system().context().doc;
  const auto abs = score::locateFilePath(path, ctx);
  if(path.isEmpty() || process().file()->absoluteFileName() == abs)
  {
    if(m_liveFile)
      on_fileChanged();
    return;
  }

  auto next = Media::AudioFileManager::instance().get(abs, -1, ctx);
  if(next == m_liveFile)
    return;
  // A transient File value is a clip of its own. Publish its material,
  // tempo, stretch and boundaries before the seek, without editing the score.
  m_livePlayback = process().importFile(abs).playback;
  m_liveFile = std::move(next);
  awaitCurrentFile();
}

void SoundComponent::setRestartable(bool b, ossia::time_value from)
{
  m_startsFrom = from;
  if(std::exchange(m_restartable, b) != b && !m_waitingForFile)
    Media::SoundComponentSetup{}.update(*this);
  ProcessComponent::setRestartable(b, from);
}

SoundComponent::~SoundComponent() { }
}
