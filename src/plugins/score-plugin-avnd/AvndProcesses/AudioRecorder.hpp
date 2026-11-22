#pragma once
#include <score/document/DocumentContext.hpp>
#include <score/tools/File.hpp>

#include <ossia/audio/drwav_write_handle.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/buffer_pool.hpp>
#include <ossia/detail/lockfree_queue.hpp>
#include <ossia/network/value/detail/value_conversion_impl.hpp>

#include <QFile>

#include <AvndProcesses/AddressTools.hpp>
#include <AvndProcesses/Utils.hpp>
#include <halp/audio.hpp>
#include <halp/callback.hpp>

namespace avnd_tools
{
/** Records audio into a WAV file.
 *  
 *  Writing to the disk is done in a worker thread as is tradition.
 */
struct AudioRecorder
{
  halp_meta(name, "Audio recorder")
  halp_meta(author, "ossia team")
  halp_meta(category, "Audio/Recording")
  halp_meta(description, "Records audio to a file")
  halp_meta(c_name, "avnd_audio_recorder")
  halp_meta(
      manual_url,
      "https://ossia.io/score-docs/processes/audio-utilities.html#audio-recorder")
  halp_meta(uuid, "4463dddc-6acf-4106-a680-fed67d8030da")

  using audio_buffer = boost::container::vector<double>;

  // Threaded worker
  struct recorder_thread;
  struct reset_message
  {
    std::string path;
    int rate{};
    bool must_record{};
    bool operator()(recorder_thread& self);
  };

  struct process_message
  {
    int frames{};
    audio_buffer data;
    //! The size a whole tick takes, which the buffer is given before it is
    //! used again.
    std::size_t needed{};
    bool operator()(recorder_thread& self);
  };
  using worker_message = ossia::variant<reset_message, process_message>;

  struct recorder_thread
  {
    //! How many changes of the controls can wait for the worker, and the
    //! length of a path they are told with without allocating.
    static constexpr int max_controls = 32;
    static constexpr int path_capacity = 1024;

    explicit recorder_thread(const score::DocumentContext& context)
        : document{context}
    {
    }

    //! What was recorded and not written yet when the task pool went away with
    //! its jobs, as score quits.
    ~recorder_thread() { write_messages(); }

    document_location document;
    ossia::drwav_write_handle f;
    std::string filename;
    //! What the take is written to: the time is that of Record, the number is
    //! chosen when the file is created.
    QString pattern;
    //! Empty until the file is created.
    std::string actual_filename;
    //! The file's channel count, fixed from the first sound of a recording.
    int channels = 0;
    int rate = 0;
    bool must_record = false;
    //! Only silence was written so far: an input whose upstream has not
    //! played yet is silent on a default channel count, not on its own.
    bool silent = true;
    //! Frames recorded before any audio told the channel count: written as
    //! silence at the start of the file once it is known.
    int64_t pending_silence = 0;
    std::vector<double> zeros;

    //! The buffers the audio thread copies its ticks in: taken there, given
    //! back here once written.
    ossia::object_pool<audio_buffer> pool;
    std::size_t buffer_capacity = 0;

    //! What the audio thread asks, in order. `jobs` counts what was asked and
    //! not carried out: a job is only posted when it leaves 0, so that a single
    //! one runs at a time.
    ossia::spsc_queue<worker_message> messages;
    std::atomic_int jobs{};

    //! Paths with their memory, for the changes of the controls: taken by the
    //! audio thread, given back here.
    ossia::spsc_queue<std::string> paths;

    //! The files finished, for the audio thread to tell.
    ossia::spsc_queue<std::string> finished;

    //! Audio thread. Never allocates: `messages` has room for every buffer and
    //! every path. True when a job has to be posted.
    [[nodiscard]] bool post(worker_message&& m)
    {
      messages.enqueue(std::move(m));
      return jobs.fetch_add(1, std::memory_order_acq_rel) == 0;
    }

    //! Worker threads.
    void run_jobs()
    {
      int asked = jobs.load(std::memory_order_acquire);
      while(asked != 0)
      {
        write_messages();
        asked = jobs.fetch_sub(asked, std::memory_order_acq_rel) - asked;
      }
    }

    void write_messages()
    {
      worker_message m{reset_message{}};
      while(messages.try_dequeue(m))
        if(ossia::visit([&](auto& msg) { return msg(*this); }, m))
          finished.enqueue(actual_filename);
    }

    //! Main thread, before the first tick.
    void reserve(std::size_t capacity, int count)
    {
      buffer_capacity = capacity;
      // Every buffer, every change of the controls, and the end.
      messages = ossia::spsc_queue<worker_message>(count + max_controls + 1);
      paths = ossia::spsc_queue<std::string>(max_controls + 1);
      for(int i = 0; i < max_controls; i++)
      {
        std::string path;
        path.reserve(path_capacity);
        paths.enqueue(std::move(path));
      }
      for(int i = 0; i < count; i++)
      {
        audio_buffer b;
        b.reserve(capacity);
        pool.release(std::move(b));
      }
    }

    //! Grows a buffer to what the ticks have needed, then puts it back.
    void give_back(audio_buffer b, std::size_t needed)
    {
      buffer_capacity = std::max(buffer_capacity, needed);
      if(b.capacity() < buffer_capacity)
        b.reserve(buffer_capacity);
      pool.release(std::move(b));
    }

    bool reopen()
    {
      if(must_record)
      {
        // A recording runs from its start: what comes before the first audio
        // is silence, not missing.
        f.close();
        channels = 0;
        silent = true;
        pending_silence = 0;
        actual_filename.clear();
        pattern = locate_file_pattern(this->filename, document.roots());
        return false;
      }
      else
      {
        bool must_reply = false;
        if(f.is_open() && f.written_frames() > 0)
        {
          must_reply = true;
        }
        f.close();
        channels = 0;
        silent = true;
        pending_silence = 0;
        return must_reply;
      }
    }

    //! Opens the take's file, creating it the first time. A file that cannot
    //! be written does not stay there empty.
    bool open_file()
    {
      const bool numbered = pattern.contains("%n");
      if(actual_filename.empty())
        actual_filename
            = (numbered ? create_numbered_file(pattern) : pattern).toStdString();
      if(actual_filename.empty())
        return false;

      f.open(actual_filename, channels, rate, 16);
      if(f.is_open())
        return true;

      if(numbered)
        QFile::remove(QString::fromStdString(actual_filename));
      actual_filename.clear();
      return false;
    }

    void write_silence(int64_t frames)
    {
      constexpr int64_t chunk = 4096;
      if(std::ssize(zeros) < chunk)
        zeros.assign(chunk, 0.);
      const double** arr = (const double**)alloca(channels * sizeof(double*));
      for(int c = 0; c < channels; ++c)
        arr[c] = zeros.data();
      while(frames > 0)
      {
        const auto n = std::min(frames, chunk);
        f.write_pcm_frames(n, arr);
        frames -= n;
      }
    }

    void write(int frames, audio_buffer& data)
    {
      if(!must_record || pattern.isEmpty() || frames <= 0)
        return;

      const int these_channels = data.size() / frames;
      if(!f.is_open())
      {
        if(these_channels == 0)
        {
          pending_silence += frames;
          return;
        }
        channels = these_channels;
        if(!open_file())
          return;
        write_silence(std::exchange(pending_silence, 0));
      }

      if(silent && ossia::any_of(data, [](double v) { return v != 0.; }))
      {
        silent = false;
        if(these_channels != channels)
        {
          const int64_t before = f.written_frames();
          channels = these_channels;
          if(!open_file())
            return;
          write_silence(before);
        }
      }

      // Channels the input lacks in this buffer are silent, extra ones dropped.
      if(std::ssize(zeros) < frames)
        zeros.assign(frames, 0.);
      const double** arr = (const double**)alloca(channels * sizeof(double*));
      for(int c = 0; c < channels; ++c)
        arr[c] = c < these_channels ? data.data() + c * frames : zeros.data();

      f.write_pcm_frames(frames, arr);
    }
  };
  std::shared_ptr<recorder_thread> impl;

  struct
  {
    std::function<void(std::shared_ptr<recorder_thread>)> request;
    //! The end of a take is written once the recorder is gone.
    static bool must_run(const std::shared_ptr<recorder_thread>&) noexcept
    {
      return true;
    }
    static void work(std::shared_ptr<recorder_thread> t) { t->run_jobs(); }
  } worker;

  AudioRecorder() = default;
  AudioRecorder(const AudioRecorder&) = delete;
  AudioRecorder& operator=(const AudioRecorder&) = delete;

  //! The worker closes the file, whatever is left to write in it.
  ~AudioRecorder()
  {
    if(impl && worker.request)
      post(reset_message{{}, current_rate, false});
  }

  void post(worker_message&& m)
  {
    if(impl->post(std::move(m)))
      worker.request(impl);
  }

  // Object definition
  struct
  {
    halp::dynamic_audio_bus<"Audio", double> audio;
    struct : halp::lineedit<"File pattern", "">
    {
      //! What it writes, for the project's files
      static consteval bool output_path() { return true; }
      void update(AudioRecorder& self) { self.update(); }
    } filename;

    struct : halp::toggle<"Record">
    {
      void update(AudioRecorder& self)
      {
        if(prev != value)
        {
          prev = value;
          self.update();
        }
      }
      bool prev{false};
    } record;
  } inputs;

  struct
  {
    halp::callback<"Filename", std::string> finished;
  } outputs;

  const score::DocumentContext* ossia_document_context{};
  int current_rate = 0;
  //! Ticks not recorded, or not whole: no buffer was free, or the worker is
  //! too late to be told of the controls.
  int dropped_blocks = 0;

  //! The binding prepares again, from the audio thread, when the input's
  //! channel count or the engine buffer change: the worker keeps the channel
  //! count of a take's first audio, and only a new rate is told to it.
  void prepare(halp::setup s)
  {
    SCORE_ASSERT(ossia_document_context);
    if(!impl)
    {
      impl = std::make_shared<recorder_thread>(*ossia_document_context);
      // A quarter of a second of ticks, of up to 16 channels or the input's.
      const int frames = std::max(1, s.frames);
      const int rate = std::max(1, int(s.rate));
      impl->reserve(
          std::size_t(std::max(16, s.input_channels)) * std::size_t(frames),
          std::max(4, rate / 4 / frames + 1));
    }
    if(std::exchange(current_rate, int(s.rate)) != int(s.rate))
      update();
  }

  void update()
  {
    if(!impl)
      return;
    if(!inputs.record)
      must_stop = true;
    must_start = inputs.record;
    send_controls();
  }

  //! Tells the worker of the controls. When it is too late to take them, they
  //! wait here for a next tick, the stop of a take before the start of another.
  bool send_controls()
  {
    if(must_stop && send_control(false))
      must_stop = false;
    if(must_start && !must_stop && send_control(true))
      must_start = false;
    return !must_stop && !must_start;
  }

  bool send_control(bool record)
  {
    std::string path;
    if(!impl->paths.try_dequeue(path))
      return false;
    path.assign(inputs.filename.value);
    post(reset_message{std::move(path), current_rate, record});
    return true;
  }

  void operator()(int frames)
  {
    if(!std::exchange(started, true))
      update();

    // The files are finished once recording has stopped: said before anything
    // that only applies while recording
    for(std::string file; impl->finished.try_dequeue(file);)
      outputs.finished(std::move(file));

    const bool told = send_controls();

    // Nothing to write while not recording: no buffer leaves the pool and
    // nothing is posted to the worker.
    if(!inputs.record)
      return;

    if(!told)
    {
      dropped_blocks++;
      return;
    }

    // Over several buffers when one is too small for all the channels.
    const int channels = inputs.audio.channels;
    const auto needed = std::size_t(channels) * std::size_t(frames);
    for(int first = 0; first < frames;)
    {
      audio_buffer data = impl->pool.acquire();
      if(data.capacity() == 0)
      {
        // The worker has not given the buffers back yet.
        dropped_blocks++;
        return;
      }

      int count = frames - first;
      if(channels > 0)
        count = int(std::min(std::size_t(count), data.capacity() / channels));
      if(count == 0)
      {
        dropped_blocks++;
        data.clear();
        post(process_message{0, std::move(data), needed});
        return;
      }

      data.resize(
          std::size_t(channels) * std::size_t(count), boost::container::default_init);
      for(int c = 0; c < channels; c++)
        std::copy_n(
            inputs.audio.samples[c] + first, count,
            data.data() + std::size_t(c) * std::size_t(count));

      post(process_message{count, std::move(data), needed});
      first += count;
    }
  }

  bool started{};
  //! What the worker was not told yet.
  bool must_stop{};
  bool must_start{};
  std::optional<int64_t> first_message_sent_pos;
  std::optional<int64_t> last_message_sent_pos;
};

inline bool AudioRecorder::reset_message::operator()(recorder_thread& self)
{
  self.filename = path;
  self.paths.enqueue(std::move(path));
  self.rate = rate;
  self.must_record = must_record;
  return self.reopen();
}

inline bool AudioRecorder::process_message::operator()(recorder_thread& self)
{
  self.write(frames, data);
  self.give_back(std::move(data), needed);
  return false;
}
}
