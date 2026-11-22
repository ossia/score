// The Audio recorder as the ossia binding drives it: prepared on the main
// thread, then ticked on the audio thread, which hands each tick to a worker
// that writes the file. The worker is run by the test between ticks.

#include "AllocCounter.hpp"

#include <Process/ExecutionSetup.hpp>

#include <Scenario/Document/Interval/IntervalExecution.hpp>

#include <Crousti/Executor.hpp>
#include <Crousti/WorkerBinding.hpp>
#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>

#include <score/tools/ThreadPool.hpp>

#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/detail/thread.hpp>

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QPointer>
#include <QTemporaryDir>

#include <Avnd/Factories.hpp>
#include <AvndProcesses/AudioRecorder.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Project.hpp>

#include <cmath>
#include <dr_wav.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace
{
struct wav_file
{
  int channels{};
  int64_t frames{};
  std::vector<float> samples;
};
wav_file read_wav(const std::string& path)
{
  drwav wav;
  REQUIRE(drwav_init_file(&wav, path.c_str(), nullptr));
  wav_file res{int(wav.channels), int64_t(wav.totalPCMFrameCount), {}};
  res.samples.resize(res.frames * res.channels);
  drwav_read_pcm_frames_f32(&wav, wav.totalPCMFrameCount, res.samples.data());
  drwav_uninit(&wav);
  return res;
}
}

namespace
{
using Recorder = avnd_tools::AudioRecorder;

double value(int c, int64_t k)
{
  return (c + 1) / 70. + double(k) * 1e-6;
}

struct recorder_harness
{
  static constexpr int max_channels = 64;
  // Before the recorder, which posts a last job as it goes
  std::vector<std::shared_ptr<Recorder::recorder_thread>> jobs;
  std::array<std::vector<double>, max_channels> in_buf;
  std::array<double*, max_channels> in_ptr{};
  std::vector<std::string> finished;
  int64_t written{};
  Recorder rec;

  explicit recorder_harness(const score::DocumentContext& ctx)
  {
    jobs.reserve(4096);
    rec.outputs.finished.call.context = &finished;
    rec.outputs.finished.call.function = [](void* self, std::string f) {
      static_cast<std::vector<std::string>*>(self)->push_back(std::move(f));
    };
    rec.ossia_document_context = &ctx;
    rec.worker.request = [this](std::shared_ptr<Recorder::recorder_thread> t) {
      jobs.push_back(std::move(t));
    };
    for(int c = 0; c < max_channels; c++)
    {
      in_buf[c].resize(8192);
      in_ptr[c] = in_buf[c].data();
    }
  }

  //! One tick of `frames` frames: frame k since the start of channel c is
  //! value(c, k).
  void tick(int channels, int frames)
  {
    for(int c = 0; c < channels; c++)
      for(int i = 0; i < frames; i++)
        in_buf[c][i] = value(c, written + i);
    written += frames;
    rec.inputs.audio.samples = in_ptr.data();
    rec.inputs.audio.channels = channels;
    rec(frames);
  }

  //! What the worker thread does with the jobs posted so far.
  void run_worker()
  {
    for(auto& t : jobs)
      decltype(rec.worker)::work(t);
    jobs.clear();
  }

  void prepare(int channels, int frames)
  {
    rec.prepare(halp::setup{
        .input_channels = channels,
        .output_channels = 0,
        .frames = frames,
        .rate = 48000.});
  }

  //! The Record button.
  void record(bool on)
  {
    rec.inputs.record.value = on;
    rec.inputs.record.update(rec);
  }
};
}

TEST_CASE("Audio recorder: prepared again from its tick, it keeps its worker and posts nothing",
          "[avnd][audio][recorder]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    recorder_harness h{doc->context()};
    h.rec.prepare(halp::setup{.input_channels = 2, .output_channels = 0, .frames = 64, .rate = 48000.});
    REQUIRE(h.rec.impl);
    const auto* worker = h.rec.impl.get();
    h.tick(2, 64);
    h.run_worker();

    // The binding prepares again when the input's channel count or the
    // engine buffer change.
    int allocated = 0;
    {
      alloc_counter::scope counter;
      h.rec.prepare(halp::setup{.input_channels = 1, .output_channels = 0, .frames = 128, .rate = 48000.});
      allocated = counter.allocations();
    }
    CHECK(allocated == 0);
    CHECK(h.rec.impl.get() == worker);
    CHECK(h.jobs.empty());
  });
}

TEST_CASE("Audio recorder: a tick allocates nothing, and what it records is in the file",
          "[avnd][audio][recorder]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const std::string path = dir.filePath("take.wav").toStdString();
    {
      recorder_harness h{doc->context()};
      h.rec.inputs.filename.value = path;
      h.rec.inputs.record.value = true;
      h.rec.inputs.record.prev = true;
      h.rec.prepare(halp::setup{.input_channels = 2, .output_channels = 0, .frames = 64, .rate = 48000.});
      h.tick(2, 64);
      h.run_worker();

      int allocated = 0;
      for(int i = 0; i < 100; i++)
      {
        {
          alloc_counter::scope counter;
          h.tick(2, 64);
          allocated += counter.allocations();
        }
        h.run_worker();
      }
      CHECK(allocated == 0);
      CHECK(h.rec.dropped_blocks == 0);

      // Stops the recording: the file is closed.
      h.rec.inputs.record.value = false;
      h.rec.update();
      h.run_worker();
    }

    drwav wav;
    REQUIRE(drwav_init_file(&wav, path.c_str(), nullptr));
    CHECK(wav.channels == 2);
    CHECK(wav.totalPCMFrameCount == 101 * 64);
    std::vector<float> samples(wav.totalPCMFrameCount * wav.channels);
    drwav_read_pcm_frames_f32(&wav, wav.totalPCMFrameCount, samples.data());
    drwav_uninit(&wav);
    int64_t wrong = 0;
    for(int64_t k = 0; k < int64_t(wav.totalPCMFrameCount); k++)
      for(int c = 0; c < 2; c++)
        wrong += std::abs(samples[2 * k + c] - value(c, k)) > 1e-4;
    CHECK(wrong == 0);
  });
}

TEST_CASE("Audio recorder: with no buffer back from the worker, a tick is dropped, not allocated",
          "[avnd][audio][recorder]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    recorder_harness h{doc->context()};
    h.rec.inputs.record.value = true;
    h.rec.inputs.record.prev = true;
    h.rec.prepare(halp::setup{.input_channels = 2, .output_channels = 0, .frames = 64, .rate = 48000.});
    h.tick(2, 64);
    h.run_worker();

    // The worker is stalled: the ticks use up the buffers, then are dropped.
    int allocated = 0;
    {
      alloc_counter::scope counter;
      for(int i = 0; i < 1000; i++)
        h.tick(2, 64);
      allocated = counter.allocations();
    }
    CHECK(allocated == 0);
    CHECK(h.rec.dropped_blocks > 0);
    CHECK(h.jobs.size() == 1);

    // Back from the worker, the buffers are used again.
    h.run_worker();
    const int dropped = h.rec.dropped_blocks;
    h.tick(2, 64);
    CHECK(h.rec.dropped_blocks == dropped);

    // A tick larger than the buffers takes several; the worker grows them.
    h.run_worker();
    h.tick(4, 2048);
    CHECK(h.rec.dropped_blocks == dropped);
    h.run_worker();
    CHECK(h.rec.impl->buffer_capacity >= std::size_t(4 * 2048));
  });
}

TEST_CASE("Audio recorder: not recording, a tick takes no buffer and posts nothing",
          "[avnd][audio][recorder]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    recorder_harness h{doc->context()};
    h.rec.prepare(halp::setup{.input_channels = 2, .output_channels = 0, .frames = 64, .rate = 48000.});
    h.tick(2, 64);
    h.run_worker();
    for(int i = 0; i < 100; i++)
      h.tick(2, 64);
    CHECK(h.jobs.empty());
    CHECK(h.rec.dropped_blocks == 0);
  });
}

TEST_CASE("Audio recorder: once stopped, it says which file it wrote",
          "[avnd][audio][recorder]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const std::string path = dir.filePath("take.wav").toStdString();
    recorder_harness h{doc->context()};
    const auto& finished = h.finished;
    h.rec.inputs.filename.value = path;
    h.rec.inputs.record.value = true;
    h.rec.inputs.record.prev = true;
    h.rec.prepare(halp::setup{.input_channels = 2, .output_channels = 0, .frames = 64, .rate = 48000.});
    for(int i = 0; i < 10; i++)
    {
      h.tick(2, 64);
      h.run_worker();
    }
    CHECK(finished.empty());

    // Stopped: the worker closes the file, the next tick gives its name
    h.rec.inputs.record.value = false;
    h.rec.update();
    h.run_worker();
    h.tick(2, 64);
    REQUIRE(finished.size() == 1);
    CHECK(finished[0] == path);

    // Once only
    h.tick(2, 64);
    CHECK(finished.size() == 1);
  });
}

TEST_CASE(
    "Audio recorder: jobs run by several threads are written in order",
    "[avnd][audio][recorder]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const std::string path = dir.filePath("take.wav").toStdString();

    recorder_harness h{doc->context()};
    h.rec.inputs.filename.value = path;
    h.rec.inputs.record.value = true;
    h.rec.inputs.record.prev = true;
    h.rec.prepare(
        halp::setup{
            .input_channels = 2, .output_channels = 0, .frames = 64, .rate = 48000.});
    h.run_worker();

    constexpr int ticks = 2000;
    ossia::mpmc_queue<std::shared_ptr<Recorder::recorder_thread>> queue;
    h.rec.worker.request = [&](std::shared_ptr<Recorder::recorder_thread> t) {
      queue.enqueue(std::move(t));
    };
    std::atomic_bool done{};
    std::array<std::thread, 4> pool;
    for(auto& t : pool)
      t = std::thread{[&] {
        std::shared_ptr<Recorder::recorder_thread> job;
        for(;;)
        {
          if(queue.try_dequeue(job))
          {
            decltype(h.rec.worker)::work(job);
          }
          else if(done)
            break;
          else
            std::this_thread::yield();
        }
      }};
    for(int i = 0; i < ticks; i++)
    {
      while(h.rec.impl->messages.size_approx() > 16)
        std::this_thread::yield();
      h.tick(2, 64);
    }
    done = true;
    for(auto& t : pool)
      t.join();
    CHECK(h.rec.dropped_blocks == 0);
    h.rec.worker.request = {};
    h.rec.impl->f.close();

    const auto w = read_wav(path);
    CHECK(w.frames == ticks * 64);
    int64_t wrong = 0;
    for(int64_t k = 0; k < w.frames; k++)
      for(int c = 0; c < 2; c++)
        wrong += std::abs(w.samples[2 * k + c] - float(value(c, k))) > 1e-4f;
    CHECK(wrong == 0);
  });
}

TEST_CASE(
    "Audio recorder: recorders with the same pattern do not share a file",
    "[avnd][audio][recorder]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    {
      QFile f{dir.filePath("take_0000.wav")};
      REQUIRE(f.open(QIODevice::WriteOnly));
      f.write("mine");
    }

    // Both start before any audio reaches either.
    recorder_harness a{doc->context()}, b{doc->context()};
    for(auto* h : {&a, &b})
    {
      h->rec.inputs.filename.value = dir.filePath("take_%n.wav").toStdString();
      h->prepare(2, 64);
      h->tick(0, 64);
      h->record(true);
      h->run_worker();
    }
    for(int i = 0; i < 4; i++)
      a.tick(2, 64);
    a.run_worker();
    for(int i = 0; i < 6; i++)
      b.tick(1, 64);
    b.run_worker();
    for(auto* h : {&a, &b})
    {
      h->record(false);
      h->run_worker();
      h->tick(2, 64);
      REQUIRE(h->finished.size() == 1);
    }

    CHECK(QFile{dir.filePath("take_0000.wav")}.size() == 4);
    CHECK(a.finished[0] == dir.filePath("take_0001.wav").toStdString());
    CHECK(b.finished[0] == dir.filePath("take_0002.wav").toStdString());
    const auto wa = read_wav(dir.filePath("take_0001.wav").toStdString());
    CHECK(wa.channels == 2);
    CHECK(wa.frames == 4 * 64);
    const auto wb = read_wav(dir.filePath("take_0002.wav").toStdString());
    CHECK(wb.channels == 1);
    CHECK(wb.frames == 6 * 64);
  });
}

TEST_CASE(
    "Audio recorder: a numbered file is created once, whoever asks",
    "[avnd][audio][recorder]")
{
  // Nothing is shared between the threads but the folder, as between two
  // instances of score.
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString pattern = dir.filePath("take_%n.wav");
  constexpr int each = 50;
  std::array<std::vector<QString>, 4> names;
  {
    std::array<std::thread, 4> threads;
    for(std::size_t t = 0; t < threads.size(); t++)
      threads[t] = std::thread{[&, t] {
        for(int i = 0; i < each; i++)
          names[t].push_back(avnd_tools::create_numbered_file(pattern));
      }};
    for(auto& t : threads)
      t.join();
  }
  std::vector<QString> all;
  for(auto& n : names)
    all.insert(all.end(), n.begin(), n.end());
  std::sort(all.begin(), all.end());
  CHECK(!all.front().isEmpty());
  CHECK(std::adjacent_find(all.begin(), all.end()) == all.end());
  CHECK(QDir{dir.path()}.entryList(QDir::Files).size() == 4 * each);

  CHECK(avnd_tools::create_numbered_file(dir.filePath("none/take_%n.wav")).isEmpty());
}

TEST_CASE(
    "Audio recorder: a take that is empty or cannot be written leaves no file",
    "[avnd][audio][recorder]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    recorder_harness h{doc->context()};
    h.rec.inputs.filename.value = dir.filePath("take_%n.wav").toStdString();
    h.prepare(2, 64);

    // No channel ever came
    h.record(true);
    h.tick(0, 64);
    h.record(false);
    h.run_worker();
    CHECK(QDir{dir.path()}.isEmpty());

    // The writer refuses the format
    h.record(true);
    h.run_worker();
    h.rec.impl->rate = 0;
    h.tick(2, 64);
    h.run_worker();
    h.record(false);
    h.run_worker();
    CHECK(QDir{dir.path()}.isEmpty());

    h.tick(2, 64);
    CHECK(h.finished.empty());
  });
}

TEST_CASE(
    "Audio recorder: takes finished before the same tick are all told, in order",
    "[avnd][audio][recorder]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    recorder_harness h{doc->context()};
    h.rec.inputs.filename.value = dir.filePath("take_%n.wav").toStdString();
    h.prepare(2, 64);
    for(int take = 0; take < 3; take++)
    {
      h.record(true);
      h.tick(2, 64);
      h.record(false);
    }
    h.run_worker();
    h.tick(2, 64);
    REQUIRE(h.finished.size() == 3);
    for(int take = 0; take < 3; take++)
      CHECK(
          h.finished[take]
          == dir.filePath(QStringLiteral("take_000%1.wav").arg(take)).toStdString());
  });
}

TEST_CASE(
    "Audio recorder: many channels are recorded from their first block",
    "[avnd][audio][recorder]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const std::string path = dir.filePath("take.wav").toStdString();
    recorder_harness h{doc->context()};
    h.rec.inputs.filename.value = path;
    // Nothing plays yet when it is prepared
    h.prepare(0, 512);
    h.record(true);

    constexpr int channels = 64;
    constexpr int ticks = 40;
    int allocated = 0;
    for(int i = 0; i < ticks; i++)
    {
      {
        alloc_counter::scope counter;
        h.tick(channels, 512);
        allocated += counter.allocations();
      }
      h.run_worker();
    }
    CHECK(allocated == 0);
    CHECK(h.rec.dropped_blocks == 0);
    h.record(false);
    h.run_worker();

    const auto w = read_wav(path);
    CHECK(w.channels == channels);
    REQUIRE(w.frames == ticks * 512);
    int64_t wrong = 0;
    for(int64_t k = 0; k < w.frames; k++)
      for(int c = 0; c < channels; c++)
        wrong += std::abs(w.samples[channels * k + c] - value(c, k)) > 1e-4;
    CHECK(wrong == 0);
  });
}

TEST_CASE(
    "Audio recorder: Record pressed again and again while the worker is stalled",
    "[avnd][audio][recorder]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    recorder_harness h{doc->context()};
    h.rec.inputs.filename.value = dir.filePath("take_%n.wav").toStdString();
    h.prepare(2, 64);
    h.tick(2, 64);
    h.run_worker();

    const bool recording_at_the_end = GENERATE(false, true);
    int allocated = 0;
    {
      alloc_counter::scope counter;
      for(int i = 0; i < 500; i++)
      {
        h.record(true);
        h.tick(2, 64);
        h.record(false);
        h.tick(2, 64);
      }
      if(recording_at_the_end)
        h.record(true);
      allocated = counter.allocations();
    }
    CHECK(allocated == 0);

    h.run_worker();
    h.tick(2, 64);
    h.run_worker();
    CHECK(h.rec.impl->must_record == recording_at_the_end);
    // Each take the worker was told of has the block it was made of
    const auto takes = QDir{dir.path()}.entryList(QDir::Files);
    CHECK(takes.size() > 1);
    h.record(false);
    h.run_worker();
    for(const auto& take : takes)
      CHECK(read_wav(dir.filePath(take).toStdString()).frames == 64);
  });
}

TEST_CASE(
    "Audio recorder: a job the task pool drops as score quits is written",
    "[avnd][audio][recorder]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const std::string path = dir.filePath("take.wav").toStdString();
    std::vector<std::shared_ptr<Recorder::recorder_thread>> queue;
    {
      recorder_harness h{doc->context()};
      h.rec.worker.request
          = [&](std::shared_ptr<Recorder::recorder_thread> t) { queue.push_back(t); };
      h.rec.inputs.filename.value = path;
      h.prepare(2, 64);
      h.record(true);
      for(int i = 0; i < 10; i++)
        h.tick(2, 64);
    }
    CHECK(!QFile::exists(QString::fromStdString(path)));
    queue.clear();
    CHECK(read_wav(path).frames == 10 * 64);
  });
}

namespace
{
//! Keeps every thread of the task pool busy until it is released.
struct held_task_pool
{
  std::shared_ptr<std::atomic_bool> released = std::make_shared<std::atomic_bool>();
  held_task_pool()
  {
    // At least as many as the pool has threads. A thread takes what this one
    // posts in order: these come before anything posted next.
    for(int i = 0; i < 8; i++)
      score::TaskPool::instance().post([r = released] { r->wait(false); });
  }
  void release()
  {
    *released = true;
    released->notify_all();
  }
  ~held_task_pool() { release(); }
};
}

TEST_CASE(
    "Audio recorder: in a playing node, all is written though the workers only run once "
    "it stopped",
    "[avnd][audio][recorder][exec]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath("take.wav");
    // The pattern is relative to the document
    doc->metadata().setFileName(dir.filePath("show.score"));
    const bool close_document = GENERATE(false, true);
    CAPTURE(close_document);

    auto* proc = score::test::add_process(
        *doc, QStringLiteral("4463dddc-6acf-4106-a680-fed67d8030da"), {});
    REQUIRE(proc);
    auto control = [&](int i) {
      auto c = qobject_cast<Process::ControlInlet*>(proc->inlets()[i]);
      REQUIRE(c);
      return c;
    };
    control(1)->setValue(std::string{"take.wav"});
    control(2)->setValue(true);

    held_task_pool workers;
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, score::test::base_interval(*doc));
    score::test::run_exec(plug);
    REQUIRE(plug.baseScenario());
    auto& procs = plug.baseScenario()->baseInterval().processes();
    auto it = procs.find(proc->id());
    REQUIRE(it != procs.end());
    auto comp = it->second;
    REQUIRE(comp->node);
    auto& node = *comp->node;

    auto& st = *plug.context().execState;
    const int frames = st.bufferSize;
    int64_t date = 0;
    //! `channels` channels at `level`; 0: nothing upstream has played yet.
    auto tick = [&](int channels, double level) {
      const auto flicks = [&](int64_t n) {
        return ossia::time_value{
            int64_t(n * ossia::flicks_per_second<double> / st.sampleRate)};
      };
      ossia::token_request tk;
      tk.prev_date = flicks(date);
      tk.date = flicks(date + frames);
      tk.start_sample = 0;
      tk.length_sample = frames;
      date += frames;
      auto& in = *node.root_inputs()[0]->target<ossia::audio_port>();
      in.set_channels(channels);
      for(auto& chan : in.get())
        chan.assign(frames, level);
      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      node.run(tk, ossia::exec_state_facade{&st});
      node.process_time(tk, st);
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
      QApplication::processEvents();
    };

    // A source heard late gives the file its channels.
    for(int i = 0; i < 5; i++)
      tick(0, 0.);
    for(int i = 0; i < 5; i++)
      tick(4, 0.5);

    const std::weak_ptr gone = comp->node;
    comp->OSSIAProcess().stop();
    comp.reset();
    plug.clear();
    const QPointer<score::Document> open{doc};
    if(close_document)
      ctx.docManager.forceCloseDocument(ctx, *doc);
    QApplication::processEvents();
    score::test::flush_deferred_deletes();
    REQUIRE(!open == close_document);
    REQUIRE(gone.expired());
    REQUIRE(!QFile::exists(path));
    workers.release();

    // Finished: the header has the size
    const auto finished = [&] {
      drwav wav;
      if(!drwav_init_file(&wav, path.toStdString().c_str(), nullptr))
        return false;
      const auto n = wav.totalPCMFrameCount;
      drwav_uninit(&wav);
      return n == drwav_uint64(10 * frames);
    };
    QElapsedTimer t;
    t.start();
    while(!finished() && t.elapsed() < 20000)
      QApplication::processEvents(QEventLoop::AllEvents, 5);

    const auto w = read_wav(path.toStdString());
    CHECK(w.channels == 4);
    REQUIRE(w.frames == 10 * frames);
    CHECK(w.samples[0] == 0.f);
    CHECK(w.samples[5 * frames * w.channels - 1] == 0.f);
    CHECK(w.samples[5 * frames * w.channels] != 0.f);
    CHECK(w.samples.back() != 0.f);
  });
}
