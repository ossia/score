#include <Process/Drop/ClipMetadata.hpp>

#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval_State_Event_TimeSync.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Audio/Settings/Model.hpp>
#include <Media/AudioDecoder.hpp>
#include <Media/Libav.hpp>
#include <Media/Sound/SoundModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QDataStream>
#include <QElapsedTimer>
#include <QFile>
#include <QMimeData>
#include <QTemporaryDir>
#include <QThread>
#include <QUrl>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/DroppedFiles.hpp>
#include <score_test/Process.hpp>
#include <score_test/Recording.hpp>

namespace
{
enum class Tag
{
  OneShot,
  Effect,
  Region,
  SyncedRegion,
  Octave,
  RenderTail,
  SingleFrame
};

QString writeClip(const QString& path, Tag tag)
{
  const int frames = tag == Tag::Octave       ? 384000
                     : tag == Tag::RenderTail ? 96240
                                              : 48000;
  score::test::write_ramp_wav(path, 48000, frames);
  QFile file{path};
  REQUIRE(file.open(QIODevice::ReadWrite));
  REQUIRE(file.seek(file.size()));
  QDataStream out{&file};
  out.setByteOrder(QDataStream::LittleEndian);
  if(tag == Tag::OneShot || tag == Tag::SyncedRegion || tag == Tag::Octave)
  {
    out.writeRawData("acid", 4);
    out << quint32(24) << quint32(tag == Tag::OneShot) << quint32(0) << quint32(0)
        << quint32(tag == Tag::Octave ? 8 : 2) << quint16(4) << quint16(4)
        << quint32(tag == Tag::SyncedRegion ? 0x42b40000 : 0); // 90 stored, 120 counted
  }
  if(tag == Tag::Effect || tag == Tag::Region)
  {
    // Three beats at 90 BPM would last two seconds, not one. Keep the
    // native tempo without opting into automatic synchronization.
    const QByteArray xml{
        "<BWFXML><STEINBERG><ATTR_LIST>"
        "<ATTR><NAME>TempoSync</NAME><VALUE>0</VALUE></ATTR>"
        "<ATTR><NAME>MusicalBeats</NAME><VALUE>3</VALUE></ATTR>"
        "<ATTR><NAME>MusicalTempo</NAME><VALUE>90</VALUE></ATTR>"
        "</ATTR_LIST></STEINBERG></BWFXML>"};
    out.writeRawData("iXML", 4);
    out << xml;
    if(xml.size() % 2)
      out << quint8(0);
  }
  if(tag == Tag::RenderTail)
  {
    out.writeRawData("LIST", 4);
    out << quint32(26);
    out.writeRawData("INFOISFT", 8);
    out << quint32(13);
    out.writeRawData("FL Studio 10\0", 14);
    out.writeRawData("smpl", 4);
    out << quint32(60);
    for(int i = 0; i < 7; ++i)
      out << quint32(0);
    out << quint32(1) << quint32(0) << quint32(0x20000) << quint32(1024) << quint32(0)
        << quint32(95999) << quint32(0) << quint32(0);
  }
  if(tag == Tag::Region || tag == Tag::SyncedRegion || tag == Tag::SingleFrame)
  {
    // smpl endpoints are inclusive: [250 ms, 750 ms) or just frame 12000.
    out.writeRawData("smpl", 4);
    out << quint32(60);
    for(int i = 0; i < 7; ++i)
      out << quint32(0);
    out << quint32(1) << quint32(0) << quint32(1) << quint32(0) << quint32(12000)
        << quint32(tag == Tag::SingleFrame ? 12000 : 35999) << quint32(0) << quint32(0);
  }
  const auto size = quint32(file.pos() - 8);
  REQUIRE(file.seek(4));
  out << size;
  REQUIRE(out.status() == QDataStream::Ok);
  return path;
}
}

TEST_CASE(
    "Audio drops size a nested interval and its sampler region in the final mode",
    "[integration][media][sound][drop]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    score::test::files_become_processes(ctx);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto hit = writeClip(dir.filePath("hit.wav"), Tag::OneShot);
    const auto effect = writeClip(dir.filePath("effect.wav"), Tag::Effect);
    const auto region = writeClip(dir.filePath("region.wav"), Tag::Region);
    const auto synced = writeClip(dir.filePath("synced.wav"), Tag::SyncedRegion);
    const auto rendered = writeClip(dir.filePath("bass 120bpm.wav"), Tag::RenderTail);
    const auto octave = writeClip(dir.filePath("riff 120bpm.wav"), Tag::Octave);
    const auto tiny = writeClip(dir.filePath("tiny.wav"), Tag::SingleFrame);

    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenario = score::test::base_scenario(*doc);
    auto& stack = doc->commandStack();
    const auto original = TimeVal::fromMsecs(3000.);
    auto* create = new Scenario::Command::CreateInterval_State_Event_TimeSync{
        scenario, scenario.states.begin()->id(), original, 0.3, false};
    const auto id = create->createdInterval();
    CommandDispatcher<>{doc->context().commandStack}.submit(create);
    auto& interval = scenario.interval(id);
    const auto index = stack.currentIndex();
    const auto& drops = ctx.interfaces<Scenario::IntervalDropHandlerList>();

    using Drag = halp::clip_stretch;
    using Mode = ossia::audio_stretch_mode;
    for(double bpm : {90., 180., 240.})
    {
      const bool nested = bpm == 240.;
      score::test::base_interval(*doc).duration.setSpeed(nested ? 1. : bpm / 120.);
      interval.duration.setSpeed(nested ? 2. : 1.);
      const auto drop
          = [&](const QString& path, Drag drag, Mode mode, double native, bool loops) {
        CAPTURE(bpm, path.toStdString(), Process::to_string(drag));
        QMimeData mime;
        mime.setUrls({QUrl::fromLocalFile(path)});
        if(drag != Drag::automatic)
          mime.setData(
              QString::fromUtf8(Process::clip_metadata_mime.data()),
              QByteArray::fromStdString(
                  Process::encode_clip_metadata({path.toStdString()}, drag)));
        REQUIRE(drops.drop(doc->context(), interval, {10, 10}, mime));
        mode = ossia::effective_stretch_mode(mode);
        const double scale = (mode == Mode::None ? bpm : native) / 120.;
        const auto check = [&] {
          REQUIRE(stack.currentIndex() == index + 1);
          REQUIRE(interval.processes.size() == 1);
          auto* clip
              = qobject_cast<Media::Sound::ProcessModel*>(&*interval.processes.begin());
          REQUIRE(clip);
          CHECK(clip->nativeTempo() == native);
          CHECK(clip->stretchMode() == mode);
          CHECK(clip->loops() == loops);
          if(path == octave)
          {
            CHECK(interval.duration.defaultDuration().msec() == 8000. * scale);
            CHECK(
                clip->loopDuration().msec()
                == 8000. * (mode == Mode::None ? 1. : scale));
            CHECK(clip->file()->samples() == 384000);
            return;
          }
          if(path == rendered)
          {
            CHECK(interval.duration.defaultDuration().msec() == 2000. * scale);
            CHECK(clip->loopDuration().msec() == 2000.);
            CHECK(clip->startOffset() == TimeVal::zero());
            CHECK(clip->file()->samples() == 96240);
            return;
          }
          CHECK(interval.duration.defaultDuration().msec() == 1000. * scale);
          // An unstretched source window is measured in file seconds,
          // even when its interval is measured in musical seconds.
          const double window = mode == Mode::None ? 1. : scale;
          CHECK(clip->startOffset().msec() == (loops ? 250. : 0.) * window);
          CHECK(clip->loopDuration().msec() == (loops ? 500. : 1000.) * window);
          if(loops)
          {
            auto range = clip->usedFileRange();
            REQUIRE(range);
            CHECK(range->start == 0.25);
            CHECK(range->duration == 0.5);
          }
        };
        const auto undo = [&] {
          stack.undo();
          REQUIRE(stack.currentIndex() == index);
          REQUIRE(interval.processes.empty());
          REQUIRE(interval.duration.defaultDuration() == original);
        };
        check();
        undo();
        // Redo must restore the decision, not re-read a changed preference.
        if(path == octave)
          ctx.settings<Audio::Settings::Model>().setPreferFilenameTempo(native != 120.);
        stack.redo();
        INFO("after redo");
        check();
        undo();
      };
      drop(rendered, Drag::repitch, Mode::Repitch, 120., true);
      drop(rendered, Drag::none, Mode::None, 120., true);
      drop(hit, Drag::automatic, Mode::None, bpm, false);
      drop(effect, Drag::automatic, Mode::None, 90., false);
      drop(region, Drag::automatic, Mode::None, 90., true);
      drop(region, Drag::repitch, Mode::Repitch, 90., true);
      drop(region, Drag::timestretch, Mode::RubberBandStandard, 90., true);
      drop(region, Drag::none, Mode::None, 90., true);
      auto& settings = ctx.settings<Audio::Settings::Model>();
      const bool previous = settings.getPreferStoredTempo();
      settings.setPreferStoredTempo(false);
      drop(synced, Drag::repitch, Mode::Repitch, 120., true);
      settings.setPreferStoredTempo(true);
      drop(synced, Drag::repitch, Mode::Repitch, 90., true);
      drop(synced, Drag::none, Mode::None, 90., true);
      settings.setPreferStoredTempo(previous);
      const bool preferFilename = settings.getPreferFilenameTempo();
      settings.setPreferFilenameTempo(false);
      drop(octave, Drag::repitch, Mode::Repitch, 60., true);
      settings.setPreferFilenameTempo(true);
      drop(octave, Drag::repitch, Mode::Repitch, 120., true);
      settings.setPreferFilenameTempo(true);
      drop(octave, Drag::none, Mode::None, 120., true);
      settings.setPreferFilenameTempo(preferFilename);
      drop(tiny, Drag::automatic, Mode::None, bpm, false);
    }
  });
}

TEST_CASE(
    "Reloading a loop does not reapply filename preferences",
    "[integration][sound][drop]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    score::test::files_become_processes(ctx);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto path = writeClip(dir.filePath("riff 120bpm.wav"), Tag::Octave);
    auto& settings = ctx.settings<Audio::Settings::Model>();
    const auto previous = settings.getPreferFilenameTempo();
    settings.setPreferFilenameTempo(false);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(path)});
    const auto& drops = ctx.interfaces<Scenario::IntervalDropHandlerList>();
    REQUIRE(
        drops.drop(doc->context(), score::test::base_interval(*doc), {10, 10}, mime));
    settings.setPreferFilenameTempo(true);
    const auto check = [](score::Document* document) {
      REQUIRE(document);
      auto& root = score::test::base_interval(*document);
      const Media::Sound::ProcessModel* clip{};
      for(const auto& process : root.processes)
        if(const auto* sound = qobject_cast<const Media::Sound::ProcessModel*>(&process))
        {
          REQUIRE_FALSE(clip);
          clip = sound;
        }
      REQUIRE(clip);
      CHECK(clip->nativeTempo() == 60.);
      CHECK(clip->loops());
      CHECK(clip->loopDuration().sec() == 4.);
    };
    check(doc);
    check(score::test::reload_via_json(ctx, *doc));
    check(score::test::reload_via_bytes(ctx, *doc));
    settings.setPreferFilenameTempo(previous);
  });
}

TEST_CASE("A multi-file drop reuses its initial metadata", "[integration][sound][drop]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    score::test::files_become_processes(ctx);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = score::test::base_interval(*doc);
    const auto count = root.processes.size();
    std::vector<std::shared_ptr<const Media::WavMetadata>> owners;
    QList<QUrl> urls;
    for(int i = 0; i < 64; ++i)
    {
      const auto path
          = writeClip(dir.filePath(QString::number(i) + ".wav"), Tag::OneShot);
      urls.push_back(QUrl::fromLocalFile(path));
      const auto info = Media::probe(path);
      REQUIRE(info);
      REQUIRE(info->wav);
      owners.push_back(info->wav);
    }
    QMimeData mime;
    mime.setUrls(urls);
    const auto& drops = ctx.interfaces<Scenario::IntervalDropHandlerList>();
    REQUIRE(drops.drop(doc->context(), root, {10, 10}, mime));
    REQUIRE(root.processes.size() == count + owners.size());
    for(int i = 0; i < urls.size(); ++i)
    {
      const auto info = Media::AudioDecoder::find_info(urls[i].toLocalFile());
      REQUIRE(info);
      CHECK(info->wav == owners[i]);
    }
    doc->commandStack().undo();
    CHECK(root.processes.size() == count);
  });
}

#if defined(SCORE_TEST_AUDIO_IMPORT_ENGINE)
#include <Process/Dataflow/ControlWidgets.hpp>
#if defined(SCORE_TEST_NODAL_SOUND)
#include <Process/Execution/ProcessComponent.hpp>

#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>

#include <Nodal/Process.hpp>

#include <score/model/ComponentUtils.hpp>
#endif
#include <Process/ExecutionContext.hpp>

#include <Scenario/Document/Interval/IntervalExecution.hpp>

#include <Audio/Settings/Model.hpp>
#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/editor/scenario/time_interval.hpp>

#include <score_test/Execution.hpp>

namespace
{
QString writeAppleRamp(const QString& path)
{
  QFile file{path};
  REQUIRE(file.open(QIODevice::WriteOnly));
  QDataStream out{&file};
  out.setByteOrder(QDataStream::BigEndian);
  out.writeRawData("FORM", 4);
  out << quint32(0);
  out.writeRawData("AIFFCOMM", 8);
  out << quint32(18) << quint16(1) << quint32(48000) << quint16(16) << quint16(0x400e)
      << quint64(0xbb80000000000000ULL);
  // AIFF's non-consecutive marker IDs delimit [12000,36000).
  out.writeRawData("MARK", 4);
  out << quint32(18) << quint16(2) << quint16(7) << quint32(12000) << quint16(0)
      << quint16(13) << quint32(36000) << quint16(0);
  out.writeRawData("INST", 4);
  out << quint32(20) << quint64(0x3c00007f017f0000ULL) << quint16(1) << quint16(7)
      << quint16(13) << quint32(0) << quint16(0);
  out.writeRawData("SSND", 4);
  out << quint32(96008) << quint64(0);
  for(int i = 0; i < 48000; ++i)
    out << qint16(i - 24000);
  const auto size = quint32(file.pos() - 8);
  REQUIRE(file.seek(4));
  out << size;
  REQUIRE(out.status() == QDataStream::Ok);
  return path;
}

std::vector<float> renderClip(
    Execution::DocumentPlugin& plug, ossia::time_process& p, double bpm, int frames,
    int output = 0)
{
  auto& state = *plug.context().execState;
  REQUIRE(state.sampleRate == 48000);
  auto& node = *p.node;
  auto* audio = node.root_outputs().front()->target<ossia::audio_port>();
  REQUIRE(audio);
  std::vector<float> samples;
  samples.reserve(frames);
  const auto date = [bpm](int frame) {
    return ossia::time_value{int64_t(
        frame * (ossia::flicks_per_second<double> / 48000.) * bpm / ossia::root_tempo)};
  };
  for(int pos = 0; pos < frames; pos += 512)
  {
    const int count = std::min(frames - pos, 512);
    state.bufferSize = count;
    ossia::token_request tick{
        date(pos),
        date(pos + count),
        date(frames),
        ossia::time_value{0},
        bpm / ossia::root_tempo,
        {4, 4},
        bpm};
    tick.start_sample = 0;
    tick.length_sample = count;
    audio->get().clear();
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    p.state(tick);
    node.run(tick, ossia::exec_state_facade{&state});
    node.requested_tokens.clear();
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    REQUIRE(audio->channels() > output);
    const auto& channel = audio->channel(output);
    REQUIRE(int(channel.size()) >= count);
    samples.insert(samples.end(), channel.begin(), channel.begin() + count);
  }
  return samples;
}

void checkLiveFile(
    Execution::DocumentPlugin& plug, ossia::time_process& process,
    Media::Sound::ProcessModel& clip, const QString& hit)
{
  const auto ask = [&](const QString& path) {
    const auto& inputs = process.node->root_inputs();
    REQUIRE_FALSE(inputs.empty());
    auto* file = inputs.front()->target<ossia::value_port>();
    REQUIRE(file);
    file->write_value(path.toStdString(), 0);
    renderClip(plug, process, 120., 512);
    file->clear();
    plug.contextData()->processEditCommands();
    score::test::run_exec(plug);
  };
  // A temporary one-shot must not inherit the document's loop or offset.
  ask(hit);
  CHECK_FALSE(process.loops());
  CHECK(renderClip(plug, process, 120., 512).front() == float(1e-6));
  REQUIRE(clip.loops());
  clip.setStartChannel(1);
  score::test::run_exec(plug);
  CHECK(renderClip(plug, process, 120., 512, 1).front() == float(1e-6));
  clip.setStartChannel(0);
  score::test::run_exec(plug);
  ask(clip.userFilePath());
  CHECK(process.loops());
  CHECK(process.loop_duration() == plug.context().time(clip.loopDuration()));
  CHECK(renderClip(plug, process, 120., 512).front() == float(12001 * 1e-6));
}

#if SCORE_HAS_LIBAV
void checkDelayedFile(
    Execution::DocumentPlugin& plug, ossia::time_process& process,
    Media::Sound::ProcessModel& clip, score::Document& doc, const QString& hit,
    const QString& stereo)
{
  drwav_data_format fmt{drwav_container_riff, DR_WAVE_FORMAT_IEEE_FLOAT, 2, 48000, 32};
  drwav writer{};
  REQUIRE(drwav_init_file_write(&writer, stereo.toStdString().c_str(), &fmt, nullptr));
  const std::vector<float> signal(2 * 48000, .25f);
  REQUIRE(drwav_write_pcm_frames(&writer, 48000, signal.data()) == 48000);
  drwav_uninit(&writer);
  const auto original = clip.playbackState();
  auto selected = clip.importFile(stereo).playback;
  // Track 0 requests LibavStream. For decoded sizes below 100 MiB,
  // load_libav_stream delegates to the asynchronous libav RAM reader.
  selected.stream = 0;
  // Prepare the real asynchronous reader, but hold back Qt event delivery.
  // Wait for the worker to stop writing before controlling the watermark, so
  // the test does not depend on whether the first block beat the GUI thread.
  const auto pending = Media::AudioFileManager::instance().get(stereo, selected.stream);
  const auto* reader = pending->unsafe_handle().target<Media::AudioFile::libav_ptr>();
  REQUIRE(reader);
  QElapsedTimer timer;
  timer.start();
  while(pending->decodedSamples() < 48000 && timer.elapsed() < 5000)
    QThread::msleep(1);
  REQUIRE(pending->decodedSamples() == 48000);
  REQUIRE_FALSE(pending->finishedDecoding());
  auto& ready = (*reader)->decoder.decoded;
  ready.store(0, std::memory_order_release);
  clip.applyPlayback(selected);
  REQUIRE(clip.file() == pending);
  score::test::run_exec(plug);
  CHECK(renderClip(plug, process, 120., 512).front() == float(12001 * 1e-6));
  ready.store(137, std::memory_order_release);
  clip.file()->on_newData();
  score::test::run_exec(plug);
  const auto partial = renderClip(plug, process, 120., 512);
  CHECK(partial.front() == .25f);
  CHECK(partial[136] == .25f);
  CHECK(partial[137] == 0.f);
  CHECK(partial.back() == 0.f);
  // Return to the still-decoding cached reader after the first notification.
  // It already has usable frames; no second notification should be needed.
  clip.applyPlayback(original);
  score::test::run_exec(plug);
  clip.applyPlayback(selected);
  score::test::run_exec(plug);
  CHECK(renderClip(plug, process, 120., 512).front() == .25f);
  ready.store(48000, std::memory_order_release);
  CHECK(renderClip(plug, process, 120., 512).back() == .25f);
  const auto installed = process.node;
  REQUIRE(score::test::spin_until([&] { return clip.file()->finishedDecoding(); }));
  score::test::run_exec(plug);
  CHECK(process.node == installed);
  CHECK(renderClip(plug, process, 120., 512).front() == .25f);
  WidgetFactory::submitFile(
      doc.context(), *clip.fileInlet, ossia::value{hit.toStdString()});
  score::test::run_exec(plug);
  CHECK(clip.stream() == -1);
  CHECK(renderClip(plug, process, 120., 512).front() == float(1e-6));
  doc.commandStack().undo();
  score::test::run_exec(plug);
  CHECK(clip.stream() == 0);
  CHECK(renderClip(plug, process, 120., 512).front() == .25f);
  clip.applyPlayback(original);
  score::test::run_exec(plug);
}
#endif

// Drive the enclosing interval, not a hand-built sound token. Switch material
// while running to exercise HandleNodeChange's nonzero transport branch.
void checkRunningInterval(
    Execution::DocumentPlugin& plug, ossia::time_process& process,
    Media::Sound::ProcessModel& clip, score::Document& doc, const QString& hit)
{
  auto& interval = *plug.baseScenario()->baseInterval().OSSIAInterval();
  auto& state = *plug.context().execState;
  constexpr int block = 512;
  constexpr int64_t delta = ossia::flicks_per_second<int64_t> * block / 48000;
  state.bufferSize = block;
  ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
  interval.start();
  ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  for(int n = 0; n < 100; ++n)
  {
    if(n == 1)
    {
      REQUIRE(interval.get_date().impl == delta);
      WidgetFactory::submitFile(
          doc.context(), *clip.fileInlet, ossia::value{hit.toStdString()});
      score::test::run_exec(plug);
    }
    if(n == 2)
    {
      doc.commandStack().undo();
      score::test::run_exec(plug);
    }
    if(n == 16 || n == 48)
    {
      ossia::tempo_curve curve;
      curve.set_x0(0);
      curve.set_y0(n == 16 ? 90. : 120.);
      interval.set_tempo_curve(std::move(curve));
      interval.set_speed(n == 16 ? 1. : 2.);
    }
    const auto& node = process.node;
    auto* out = node->root_outputs().front()->target<ossia::audio_port>();
    REQUIRE(out);
    out->get().clear();
    ossia::token_request parent;
    parent.tempo = 120.;
    parent.speed = 1.;
    parent.signature = {4, 4};
    parent.start_sample = 0;
    parent.length_sample = block;
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    interval.tick(ossia::time_value{delta}, parent);
    const auto count = node->requested_tokens.size();
    double tempo{};
    for(const auto& token : node->requested_tokens)
    {
      tempo = token.tempo;
      node->run(token, ossia::exec_state_facade{&state});
    }
    node->requested_tokens.clear();
    interval.node->requested_tokens.clear();
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    CAPTURE(n);
    REQUIRE(count == 1);
    REQUIRE(tempo == (n < 16 ? 120. : n < 48 ? 90. : 240.));
    REQUIRE(out->channels() > 0);
    REQUIRE(out->channel(0).size() == block);
    for(int i : {0, 511})
    {
      const int pos = n * block + i;
      const int frame = n == 1 ? pos : 12000 + pos % 24000;
      REQUIRE(float(out->channel(0)[i]) == float((frame + 1) * 1e-6));
    }
  }
  ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
  interval.stop();
  ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
}
}

TEST_CASE(
    "Dropped clips render the source frames on the document graph",
    "[integration][media][sound][drop][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    score::test::files_become_processes(ctx);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto hit = writeClip(dir.filePath("hit.wav"), Tag::OneShot);
    const auto effect = writeClip(dir.filePath("effect.wav"), Tag::Effect);
    const auto wave = writeClip(dir.filePath("region.wav"), Tag::Region);
    const auto apple = writeAppleRamp(dir.filePath("markers.aiff"));
    auto& settings = ctx.settings<Audio::Settings::Model>();
    const int oldRate = settings.getRate();
    settings.setRate(48000);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = score::test::base_interval(*doc);
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    const auto& drops = ctx.interfaces<Scenario::IntervalDropHandlerList>();
    const auto count = root.processes.size();
    for(double bpm : {90., 120., 180.})
    {
      root.duration.setSpeed(bpm / 120.);
      for(const auto& path : {wave, apple, hit, effect})
      {
        CAPTURE(bpm, path.toStdString());
        QMimeData mime;
        mime.setUrls({QUrl::fromLocalFile(path)});
        REQUIRE(drops.drop(doc->context(), root, {10, 10}, mime));
        REQUIRE(root.processes.size() == count + 1);
        Media::Sound::ProcessModel* clip{};
        for(auto& proc : root.processes)
          if(auto* sound = qobject_cast<Media::Sound::ProcessModel*>(&proc))
            clip = sound;
        REQUIRE(clip);
        REQUIRE(
            score::test::spin_until([&] { return clip->file()->finishedDecoding(); }));
        plug.reload(true, root);
        score::test::run_exec(plug);
        const auto& procs = plug.baseScenario()->baseInterval().processes();
        const auto it = procs.find(clip->id());
        REQUIRE(it != procs.end());
        const bool loop = path == wave || path == apple;
        auto& process = it->second->OSSIAProcess();
        REQUIRE(process.loops() == loop);
        const auto samples = renderClip(plug, process, bpm, 48000);
        for(int i : {0, 1, 23999, 24000, 24001, 47999})
        {
          CAPTURE(i);
          const int frame = loop ? 12000 + i % 24000 : i;
          const auto expected = path == apple ? float(frame - 24000) / 32768.f
                                              : float((frame + 1) * 1e-6);
          CHECK(samples[i] == expected);
        }
        if(path == wave)
        {
          if(bpm == 120.)
          {
            for(double playback : {90., 180., 240.})
            {
              CAPTURE(playback);
              const auto changed = renderClip(plug, process, playback, 48000);
              CHECK(changed == samples);
            }
          }
          // Keep the execution process: swaps and undo must take effect at
          // the queue boundary, without a document reload between renders.
          auto& stack = doc->commandStack();
          WidgetFactory::submitFile(
              doc->context(), *clip->fileInlet, ossia::value{hit.toStdString()});
          for(int step = 0; step < 4; ++step)
          {
            CAPTURE(step);
            if(step == 2)
              stack.redo();
            else if(step != 0)
              stack.undo();
            const bool region = step % 2;
            REQUIRE(process.loops() == !region);
            REQUIRE(score::test::spin_until([&] {
              return clip->file()->finishedDecoding();
            }));
            score::test::run_exec(plug);
            REQUIRE(process.loops() == region);
            REQUIRE(
                process.loop_duration() == plug.context().time(clip->loopDuration()));
            const auto next = renderClip(plug, process, bpm, 512);
            CHECK(next.front() == float((region ? 12001 : 1) * 1e-6));
          }
          if(bpm == 120.)
          {
            for(const auto& bad : {dir.filePath("missing.wav"), QString{}})
            {
              CAPTURE(bad.toStdString());
              const auto* reader
                  = clip->file()->unsafe_handle().target<Media::AudioFile::MmapReader>();
              REQUIRE(reader);
              std::weak_ptr<QFile> mapping = reader->file;
              WidgetFactory::submitFile(
                  doc->context(), *clip->fileInlet, ossia::value{bad.toStdString()});
              // The old node can still render until the transaction runs.
              Media::AudioFileManager::instance().releaseUnusedMappings();
              CHECK_FALSE(mapping.expired());
              score::test::run_exec(plug);
              CHECK(clip->file()->finishedDecoding());
              clip->setLoops(true);
              clip->setLoops(false);
              clip->setStartOffset(TimeVal::fromMsecs(100));
              score::test::run_exec(plug);
              CHECK_FALSE(process.loops());
              // A missing file must no longer render the previous mapping.
              const auto& node = process.node;
              REQUIRE(node);
              REQUIRE(node->label() == "dummy_sound_node");
              REQUIRE_FALSE(node->root_outputs().empty());
              auto* out = node->root_outputs().front()->target<ossia::audio_port>();
              REQUIRE(out);
              out->get().clear();
              auto& state = *plug.context().execState;
              state.bufferSize = 512;
              constexpr auto end
                  = ossia::time_value{ossia::flicks_per_second<int64_t> * 512 / 48000};
              ossia::token_request tick{ossia::time_value{0},
                                        end,
                                        end,
                                        ossia::time_value{0},
                                        1.,
                                        {4, 4},
                                        120.};
              tick.start_sample = 0;
              tick.length_sample = 512;
              ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
              process.state(tick);
              node->run(tick, ossia::exec_state_facade{&state});
              node->disable();
              ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
              CHECK(out->empty());
              stack.undo();
              score::test::run_exec(plug);
              REQUIRE(process.loops());
              CHECK(renderClip(plug, process, bpm, 512).front() == float(12001 * 1e-6));
            }
            checkLiveFile(plug, process, *clip, hit);
#if SCORE_HAS_LIBAV
            checkDelayedFile(
                plug, process, *clip, *doc, hit, dir.filePath("stereo.wav"));
#endif
            checkRunningInterval(plug, process, *clip, *doc, hit);
          }
        }
        plug.clear();
        doc->commandStack().undo();
        REQUIRE(root.processes.size() == count);
      }
    }
#if defined(OSSIA_ENABLE_LIBSAMPLERATE)
    // Repitch this 90-BPM region at 120 BPM. Compare away from the seam,
    // since the converter's impulse response straddles both ends there.
    root.duration.setSpeed(1.);
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(wave)});
    mime.setData(
        QString::fromUtf8(Process::clip_metadata_mime.data()),
        QByteArray::fromStdString(
            Process::encode_clip_metadata(
                {wave.toStdString()}, halp::clip_stretch::repitch)));
    REQUIRE(drops.drop(doc->context(), root, {10, 10}, mime));
    plug.reload(true, root);
    score::test::run_exec(plug);
    bool played{};
    for(auto& proc : root.processes)
    {
      auto* clip = qobject_cast<Media::Sound::ProcessModel*>(&proc);
      if(!clip)
        continue;
      REQUIRE(clip->stretchMode() == ossia::audio_stretch_mode::Repitch);
      const auto& procs = plug.baseScenario()->baseInterval().processes();
      const auto it = procs.find(clip->id());
      REQUIRE(it != procs.end());
      auto& process = it->second->OSSIAProcess();
      const auto samples = renderClip(plug, process, 120., 36000);
      for(int i : {3000, 9000, 15000, 21000, 27000, 33000})
      {
        CAPTURE(i);
        const auto frame = 12000 + (i % 18000) * 4 / 3;
        CHECK(std::abs(samples[i] - (frame + 1) * 1e-6) < 0.0001);
      }
      played = true;
    }
    CHECK(played);
    plug.clear();
    doc->commandStack().undo();
#endif
    settings.setRate(oldRate);
  });
}

#if defined(SCORE_TEST_NODAL_SOUND) && SCORE_HAS_LIBAV
TEST_CASE(
    "Nodal Sound swaps a decoded prefix and its bounds together",
    "[nodal][sound][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    score::test::files_become_processes(ctx);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto path = writeClip(dir.filePath("source.wav"), Tag::Region);
    const auto hit = writeClip(dir.filePath("hit.wav"), Tag::OneShot);
    auto& settings = ctx.settings<Audio::Settings::Model>();
    const auto previous = settings.getRate();
    settings.setRate(48000);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = score::test::base_interval(*doc);
    Scenario::Command::AddOnlyProcessToInterval add{
        root, Metadata<ConcreteKey_k, Nodal::Model>::get(), {}, QPointF{}};
    add.redo(doc->context());
    auto& graph = static_cast<Nodal::Model&>(root.processes.at(add.processId()));
    Scenario::Command::AddChildProcess child{
        graph, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), path,
        QPointF{}, Id<Process::ProcessModel>{1}};
    child.redo(doc->context());
    auto& clip
        = static_cast<Media::Sound::ProcessModel&>(graph.nodes.at(child.processId()));
    clip.applyPlayback(clip.importFile(path, ossia::audio_stretch_mode::None).playback);
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, root);
    score::test::run_exec(plug);
    auto* comp = score::findComponent<Execution::ProcessComponent>(clip.components());
    REQUIRE(comp);
    auto& process = comp->OSSIAProcess();
    REQUIRE(process.loops());
    checkDelayedFile(plug, process, clip, *doc, hit, dir.filePath("alt.wav"));
    plug.clear();
    // Initial load: even before UI completion the preallocated node exposes
    // only the contiguous frames published by the decoder.
    auto pending = clip.importFile(hit, ossia::audio_stretch_mode::None).playback;
    pending.stream = 0;
    clip.applyPlayback(pending);
    REQUIRE(clip.file()->unsafe_handle().target<Media::AudioFile::libav_ptr>());
    REQUIRE_FALSE(clip.file()->finishedDecoding());
    plug.reload(true, root);
    score::test::run_exec(plug);
    comp = score::findComponent<Execution::ProcessComponent>(clip.components());
    REQUIRE(comp);
    QElapsedTimer timer;
    timer.start();
    while(clip.file()->decodedSamples() < 512 && timer.elapsed() < 3000)
      QThread::msleep(1);
    REQUIRE_FALSE(clip.file()->finishedDecoding());
    const auto pcm = renderClip(plug, comp->OSSIAProcess(), 120., 512);
    CHECK(pcm[0] == float(1e-6));
    CHECK(pcm[511] == float(512e-6));
    REQUIRE(score::test::spin_until([&] { return clip.file()->finishedDecoding(); }));
    plug.clear();
    settings.setRate(previous);
  });
}
#endif
#endif
