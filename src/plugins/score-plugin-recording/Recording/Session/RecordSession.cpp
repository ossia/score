#include "RecordSession.hpp"
#include <Recording/Takes/PlaceAddressTakes.hpp>
#include <Scenario/Document/State/StateModel.hpp>

#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/LiveTake.hpp>
#include <Media/Commands/ChangeAudioFile.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Process/ProcessMimeSerialization.hpp>
#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/Drop/TakeDrop.hpp>
#include <Process/Execution/ProcessComponent.hpp>
#include <Process/Execution/PortTap.hpp>
#include <ossia/audio/audio_protocol.hpp>
#include <Process/Execution/TapLink.hpp>
#include <Process/ExecutionTransaction.hpp>
#include <Process/Process.hpp>
#include <Process/ExecutionFunctions.hpp>
#include <Process/TakeFiles.hpp>

#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>
#include <Device/Protocol/DeviceInterface.hpp>

#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <ossia/detail/flicks.hpp>
#include <ossia/network/base/node_functions.hpp>

#include <Scenario/Application/TakeHost.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Execution/Clock/ClockFactory.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Document/Event/EventModel.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <Recording/Commands/PlaceTakes.hpp>
#include <Recording/Engine/CountIn.hpp>
#include <Recording/Engine/Metronome.hpp>
#include <Media/Metro/MetroModel.hpp>
#include <Recording/Takes/RecordedNotes.hpp>
#include <Recording/Takes/OverdubNotes.hpp>
#if SCORE_RECORDING_TEXTURES
#include <Gfx/GfxInputDevice.hpp>
#include <Recording/Video/TextureRecorder.hpp>
#endif

#include <ossia/audio/audio_engine.hpp>
#include <ossia/audio/audio_parameter.hpp>
#include <ossia/protocols/midi/midi_device.hpp>
#include <Recording/Record/RecordTools.hpp>
#include <Recording/Takes/Passes.hpp>
#include <Recording/Takes/RecordedCurves.hpp>
#include <Recording/Takes/RecordedValues.hpp>

#include <Automation/AutomationModel.hpp>
#include <Automation/Commands/ChangeAddress.hpp>
#include <Automation/Commands/SetAutomationMax.hpp>
#include <Curve/Commands/UpdateCurve.hpp>
#include <Curve/CurveModel.hpp>
#include <Curve/Settings/CurveSettingsModel.hpp>
#include <Midi/Commands/AddNote.hpp>
#include <Midi/Commands/RemoveNotes.hpp>
#include <Midi/MidiProcess.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/model/ComponentUtils.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/small_vector.hpp>
#include <ossia/editor/scenario/time_interval.hpp>
#include <ossia/editor/scenario/time_process.hpp>
#include <ossia/network/common/destination_qualifiers.hpp>

#include <QDir>
#include <QFile>
#include <QStorageInfo>
#include <QThread>
#include <QFileInfo>
#include <QMimeData>

#include <algorithm>
#include <limits>
#include <QRegularExpression>
#include <QUrl>

#include <wobjectimpl.h>

#include <chrono>

W_OBJECT_IMPL(Recording::RecordSession)

namespace Recording
{
struct RecordSession::Source
{
  QPointer<const Process::Port> port;
  //! Recorded from a port (which can be deleted meanwhile)
  bool fromPort{};
  //! An address placed as a port's take is (in passes or loops)
  bool placedAsPort{};
  //! Added to the dates of the live take: shown in the box the take goes to
  int64_t liveShift{};
  //! From its box to the one the menu was opened on, when both play: a launched
  //! clip does not play at its date in the document
  static constexpr int64_t noShift = std::numeric_limits<int64_t>::min();
  std::shared_ptr<std::atomic<int64_t>> playingShift;
  //! A sound card input: it arrives late, by the latency compensated
  bool hardwareInput{};
  int64_t latencyFrames{};
  //! The latency, as box dates (GUI, once recorded)
  int64_t latencyFlicks() const noexcept
  {
    if(latencyFrames <= 0 || !audio || rate <= 0)
      return 0;
    const double tempo = audio->tempo.load();
    const double ratio = tempo > 0. ? tempo / ossia::root_tempo : 1.;
    return int64_t(std::llround(double(latencyFrames) / rate * ossia::flicks_per_second<double> * ratio));
  }
  bool lost{};
  // Or an address
  State::Address address;
  State::Unit unit;
  //! Its value when the session started
  ossia::value initial;
  //! Received while waiting for playback; it starts the take
  std::optional<ossia::value> pending;

  Process::PortType type{};
  QPointer<Scenario::IntervalModel> box;
  QString prefix;
  //! Of the process or of the address
  QString name;

#if SCORE_RECORDING_TEXTURES
  //! A texture: its frames, and `values` as the clock that dates them
  std::unique_ptr<TextureRecorder> video;
  //! Its encoder was started, when its clock did
  bool videoStarted{};
#endif
  std::shared_ptr<AudioTake> audio;
  std::shared_ptr<MidiTake> midi;
  std::shared_ptr<ValueTake> values;
  std::shared_ptr<ossia::graph_node> node;
  std::unique_ptr<Execution::TapLink> link;

  // Writer thread, then GUI once it is joined
  WavStreamWriter wav;
  QString file;
  int rate{48000};
  std::vector<MidiTake::Event> events;
  std::vector<ValueTake::Event> valueEvents;
  //! The loudest sample of every peakFrames frames written
  std::vector<float> peaks;
  //! The writer thread's pointers to the channels of a block
  std::vector<const float*> channelPtrs;
  float peak{};
  int peakFill{};

  // GUI
  std::unique_ptr<Process::LiveTake> live;
  std::size_t peaksShown{}, valuesShown{};
  //! The notes shown while it records, read as they come
  LiveNotes liveNotes;

  //! What every kind of take has, of the one it records; null for none
  TakeState* take() const noexcept
  {
    return audio  ? static_cast<TakeState*>(audio.get())
           : midi ? static_cast<TakeState*>(midi.get())
                  : static_cast<TakeState*>(values.get());
  }
  int64_t startDate() const noexcept { return take()->startDate.load(); }
  int64_t endDate() const noexcept { return take()->endDate.load(); }
  int state() const noexcept { return take()->state.load(); }
  void requestStop() noexcept
  {
    if(audio)
      audio->stopRequested = true;
    if(midi)
      midi->stopRequested = true;
    if(values)
      values->stopRequested = true;
  }
};

namespace
{
//! The next numbered file of `prefix` in the takes folder
QString newTakeFile(const QString& folder, const QString& prefix, const QString& ext)
{
  const int n = Process::reserveTakeNumber(
      folder, prefix, [&](int k) { return Process::takeFile(folder, prefix, k, ext); });
  return Process::takeFile(folder, prefix, n, ext);
}

//! A name as the start of a take's file name: letters, digits, "_.-" only,
//! which the take numbering and every file system take
QString takePrefix(QString name)
{
  static const QRegularExpression unsafe{QStringLiteral("[^A-Za-z0-9_.-]+")};
  name.replace(unsafe, QStringLiteral("_"));
  while(name.startsWith('_'))
    name.remove(0, 1);
  return name.isEmpty() ? QStringLiteral("Recording") : name;
}

//! "<process>-<port>", fit for a file name
QString prefixFor(const Process::Port& port)
{
  QString name;
  if(auto* proc = Process::parentProcess(&port))
    name = proc->metadata().getName();
  const QString port_name = port.visualName().isEmpty() ? port.name() : port.visualName();
  if(!port_name.isEmpty())
    name += (name.isEmpty() ? QString{} : QStringLiteral("-")) + port_name;
  return takePrefix(std::move(name));
}

Execution::DocumentPlugin* executionOf(const score::DocumentContext& ctx)
{
  return ctx.findPlugin<Execution::DocumentPlugin>();
}

//! A sound card's input: what it gives arrives late
bool isHardwareInput(ossia::net::parameter_base* p) noexcept
{
  // A bus that takes channels of the sound card
  if(auto* b = dynamic_cast<ossia::virtual_audio_parameter*>(p))
    return !b->input_mapping.empty();
  // The sound card's own: /in/main and /in/1, /in/2...
  auto* a = dynamic_cast<ossia::audio_parameter*>(p);
  if(!a)
    return false;
  auto& node = a->get_node();
  // "in" right under the device's root
  auto* parent = node.get_parent();
  auto* root = parent ? parent->get_parent() : nullptr;
  return root && !root->get_parent() && parent->get_name() == "in"
         && dynamic_cast<ossia::audio_protocol*>(&node.get_device().get_protocol());
}

//! The parameter of an address in its device, on the GUI thread
ossia::net::parameter_base*
parameterOf(const score::DocumentContext& ctx, const State::Address& addr)
{
  auto* devices = ctx.findPlugin<Explorer::DeviceDocumentPlugin>();
  if(!devices)
    return nullptr;
  auto* dev = devices->list().findDevice(addr.device);
  auto* ossia_dev = dev ? dev->getDevice() : nullptr;
  if(!ossia_dev)
    return nullptr;
  auto* node = Device::findNodeFromPath(addr.path, *ossia_dev);
  return node ? node->get_parameter() : nullptr;
}

QString prefixFor(const State::Address& addr)
{
  return takePrefix(addr.toString());
}

QString sourceName(const Process::Port& port)
{
  const auto* proc = Process::parentProcess(&port);
  if(!proc)
    return {};
  const auto& meta = proc->metadata();
  return meta.getLabel().isEmpty() ? meta.getName() : meta.getLabel();
}
}

namespace
{
//! Where a box starts in the document: its date and those of the boxes it is in
int64_t dateInDocument(const Scenario::IntervalModel& box)
{
  int64_t date = 0;
  for(const auto* p = &box; p; p = Scenario::closestParentInterval(p->parent()))
  {
    date += p->date().impl;
    if(auto* in = dynamic_cast<const Scenario::ScenarioInterface*>(p->parent()))
      date += in->contentShift().impl;
  }
  return date;
}

//! Added to the dates of what `source` records to have them in `box`
template <typename Source>
int64_t shiftTo(
    const Source& source, const Scenario::IntervalModel& box,
    const RecordOptions& options)
{
  if(&box == options.takesInto && source.playingShift)
    if(const auto shift = source.playingShift->load(std::memory_order_acquire);
       shift != Source::noShift)
      return shift;
  return dateInDocument(*source.box) - dateInDocument(box);
}

//! Where playback starts for a date of what plays in `box`
TimeVal playbackDate(const Scenario::IntervalModel* box, TimeVal date)
{
  if(box)
    date += TimeVal{dateInDocument(*box)};
  return std::max(date, TimeVal::zero());
}
}

RecordSession::RecordSession(const score::DocumentContext& ctx, RecordOptions options)
    : m_ctx{ctx}
    , m_options{options}
{
  m_poll.setInterval(20);
  connect(&m_poll, &QTimer::timeout, this, &RecordSession::poll);
  if(auto* c = ctx.app.findSettings<Curve::Settings::Model>())
    m_curves = CurveOptions::from(*c);
}

RecordSession::~RecordSession()
{
  hideLiveTakes();
  if(auto* exec = executionOf(m_ctx); exec && exec->isPlaying())
    for(auto& itv : m_observed)
      exec->context().executionQueue.enqueue([itv] { itv->remove_observer(); });
  stopListening();
  // Usually long over: the session stopped listening when its recorders
  // were linked or when it finished
  for(auto& dev : m_stoppedListening)
    if(dev)
      dev->waitValueListenersIdle();
  if(m_running)
  {
    // What it changed in the engine is put back, as stop() does
    removeCountIn();
    if(m_latched)
    {
      if(auto* exec = executionOf(m_ctx); exec && exec->isPlaying())
        exec->context().executionQueue.enqueue(
            [p = m_latched, b = m_options.into && m_options.into->muted()] { p->mute(b); });
      m_latched.reset();
    }
    for(auto& s : m_sources)
      s->requestStop();
    m_writing = false;
    if(m_writer.joinable())
      m_writer.join();
  }
  unlockUndo();
  if(m_options.capture && m_discard)
    removeFiles();
  QObject::disconnect(m_started);
  QObject::disconnect(m_finished);
}

bool RecordSession::addSource(const Process::Port& port)
{
  if(m_running)
    return false;
  const auto type = port.type();
  bool texture = false;
#if SCORE_RECORDING_TEXTURES
  texture = type == Process::PortType::Texture && TextureRecorder::canRecord(port);
#endif
  if(type != Process::PortType::Audio && type != Process::PortType::Midi
     && type != Process::PortType::Message && !texture)
    return false;

  auto s = std::make_unique<Source>();
  s->port = &port;
  s->fromPort = true;
  s->type = type;
  s->box = Scenario::closestParentInterval(Process::parentProcess(&port));
  s->prefix = prefixFor(port);
  s->name = sourceName(port);
  if(type == Process::PortType::Audio)
  {
    s->audio = std::make_shared<AudioTake>(8, 1024, 512);
    s->audio->maxChannels = m_options.maxChannels;
    // What an outlet plays in a bus does not come from the sound card.
    s->hardwareInput = qobject_cast<const Process::Inlet*>(&port)
                       && isHardwareInput(parameterOf(m_ctx, port.address().address));
  }
  else if(type == Process::PortType::Midi)
    s->midi = std::make_shared<MidiTake>(65536);
  else if(texture)
    s->values = std::make_shared<ValueTake>(16);
  // Values: their take when the session starts, sized for all of them
  m_sources.push_back(std::move(s));
  return true;
}

bool RecordSession::addAddress(const State::Address& address)
{
  if(m_running)
    return false;
  auto* devices = m_ctx.findPlugin<Explorer::DeviceDocumentPlugin>();
  if(!devices)
    return false;
  // The explorer's node, or the device's parameter when the explorer does
  // not show it
  // A MIDI device as a whole, or one of its channels: its messages, as notes
  if(isMidiStream(*devices, address))
  {
    auto s = std::make_unique<Source>();
    s->address = address;
    s->type = Process::PortType::Midi;
    s->midi = std::make_shared<MidiTake>(65536);
    s->prefix = prefixFor(address);
    s->name = s->prefix;
    m_sources.push_back(std::move(s));
    return true;
  }

  auto* node = Device::try_getNodeFromAddress(devices->rootNode(), address);
  auto* param = parameterOf(m_ctx, address);
  // A node that only groups others holds no value: nothing comes to it
  const bool explorerAddress = node && node->is<Device::AddressSettings>()
                               && node->get<Device::AddressSettings>().ioType.has_value();
  if(!param && !explorerAddress)
    return false;

  auto s = std::make_unique<Source>();
  s->address = address;
  const Device::AddressSettings* settings
      = node && node->is<Device::AddressSettings>() ? &node->get<Device::AddressSettings>()
                                                     : nullptr;
  if(settings)
    s->unit = settings->unit;
  else
    s->unit = param->get_unit();
  s->prefix = prefixFor(address);
  s->name = s->prefix;
  // An audio input is recorded as sound, a camera as video, anything else as
  // its values
  if(dynamic_cast<ossia::audio_parameter*>(param))
  {
    s->type = Process::PortType::Audio;
    s->audio = std::make_shared<AudioTake>(8, 1024, 512);
    s->audio->maxChannels = m_options.maxChannels;
    s->hardwareInput = isHardwareInput(param);
  }
#if SCORE_RECORDING_TEXTURES
  else if(dynamic_cast<Gfx::texture_source_parameter*>(param))
  {
    s->type = Process::PortType::Texture;
    s->values = std::make_shared<ValueTake>(16);
  }
#endif
  else
  {
    s->type = Process::PortType::Message;
    // What it holds now, which its take starts with: the device's value, as
    // the explorer only knows those of the addresses it shows, or of when the
    // document was saved. Only for values: an audio or texture parameter is
    // not read from here.
    s->initial = param ? param->value() : settings ? settings->value : ossia::value{};
  }
  m_sources.push_back(std::move(s));
  return true;
}

bool RecordSession::hasStreamAddresses() const noexcept
{
  return ossia::any_of(m_sources, [](const auto& s) {
    return !s->port
           && (s->type == Process::PortType::Audio || s->type == Process::PortType::Texture
               || s->type == Process::PortType::Midi);
  });
}

void RecordSession::placeInNewBox(
    const Scenario::ProcessModel& scenario, Scenario::Point point,
    AddressPlacement placement, CurveOptions curves, bool playOnFirst)
{
  m_scenario = &scenario;
  m_point = point;
  m_placement = placement;
  m_curves = curves;
  m_playOnFirst = playOnFirst;
}

void RecordSession::placeAfter(
    const Scenario::StateModel& state, AddressPlacement placement, CurveOptions curves,
    bool playOnFirst)
{
  auto* scenario = qobject_cast<const Scenario::ProcessModel*>(state.parent());
  if(!scenario)
    return;
  auto ev = scenario->events.find(state.eventId());
  placeInNewBox(
      *scenario,
      {ev != scenario->events.end() ? ev->date() : TimeVal{}, state.heightPercentage()},
      placement, curves, playOnFirst);
  m_afterState = &state;
}

Scenario::IntervalModel* RecordSession::placedBox() const noexcept
{
  if(m_intoBox)
    return m_intoBox;
  if(!m_placedBox || !m_scenario)
    return nullptr;
  auto it = m_scenario->intervals.find(*m_placedBox);
  return it != m_scenario->intervals.end() ? &*it : nullptr;
}

bool RecordSession::waiting() const noexcept
{
  if(!m_running)
    return false;
  if(!m_recordersCreated)
    return true;
  for(const auto& s : m_sources)
    if(s->link && s->state() == AudioTake::Recording)
      return false;
  return true;
}

void RecordSession::placeInBox(
    Scenario::IntervalModel& box, AddressPlacement placement, CurveOptions curves)
{
  m_intoBox = &box;
  m_placement = placement;
  m_curves = curves;
  m_playOnFirst = false;
}

bool RecordSession::hasAddresses() const noexcept
{
  return ossia::any_of(m_sources, [](const auto& s) { return !s->port; });
}

int64_t RecordSession::freeBytes() const
{
  // The folder and its parents may not exist yet: the nearest one that does.
  // QDir::cdUp refuses to go to a missing parent.
  QString dir = Process::takesFolder(m_ctx);
  while(!QFileInfo::exists(dir))
  {
    const QString parent = QFileInfo{dir}.absolutePath();
    if(parent == dir)
      break;
    dir = parent;
  }
  QStorageInfo info{dir};
  if(!info.isValid() || !info.isReady())
    return -1;
  return info.bytesAvailable();
}

void RecordSession::lockUndo()
{
  // Undoing what is recorded into would lose the take: nothing is undone or
  // redone, from the menus, a script or another document's window, until
  // the takes are placed. Commands are still pushed (live editing).
  if(std::exchange(m_undoLocked, true))
    return;
  m_ctx.document.commandStack().lockHistory();
}

void RecordSession::unlockUndo()
{
  if(std::exchange(m_undoLocked, false))
    m_ctx.document.commandStack().unlockHistory();
}

void RecordSession::capture()
{
  if(!m_options.capture || !m_running)
    return;
  m_discard = false;
  stop();
}

void RecordSession::removeFiles()
{
  for(auto& s : m_sources)
  {
    if(s->wav.isOpen())
      s->wav.close();
    if(!s->file.isEmpty())
      QFile::remove(s->file);
  }
}

std::optional<TimeVal> RecordSession::playFromDate() const
{
  if(!m_options.playFromHere)
    return {};
  // A box that is not the score itself
  const auto boxDate = [](const Scenario::IntervalModel& box) -> std::optional<TimeVal> {
    if(!Scenario::closestParentInterval(box.parent()))
      return {};
    return playbackDate(&box, {});
  };
  // Where the menu was opened: the box, the state, the point
  if(m_options.target == RecordOptions::Target::ThisBox)
  {
    if(const auto* host = m_options.takesHost.data())
      if(const auto* box = Scenario::closestParentInterval(host->parent()))
        return playbackDate(box, m_options.takesDate);
    if(const auto* box = m_options.takesInto.data())
      return m_options.takesDate > TimeVal::zero()
                 ? playbackDate(box, m_options.takesDate)
                 : boxDate(*box);
    if(const auto* st = m_options.takesAfter.data())
    {
      if(const auto* scenario = qobject_cast<const Scenario::ProcessModel*>(st->parent()))
        if(auto ev = scenario->events.find(st->eventId()); ev != scenario->events.end())
          return playbackDate(Scenario::closestParentInterval(scenario), ev->date());
      return {};
    }
    if(const auto* scenario = m_options.takesIn.data())
      return playbackDate(
          Scenario::closestParentInterval(scenario), m_options.takesDate);
  }
  // Else the box the first source plays in
  for(const auto& s : m_sources)
    if(s->box)
      return boxDate(*s->box);
  return {};
}

TimeVal RecordSession::playDate() const
{
  // The point is in the scenario's time: where that is in the document
  return playbackDate(Scenario::closestParentInterval(m_scenario.data()), m_point.date);
}

bool RecordSession::start()
{
  if(m_running || m_sources.empty())
    return false;
  if(const int64_t free = freeBytes(); free >= 0 && free < m_options.minFreeBytes)
  {
    m_error = tr("Not enough free disk space to record: %1 MB left where takes are "
                 "written (%2)")
                  .arg(free >> 20)
                  .arg(Process::takesFolder(m_ctx));
    return false;
  }
  m_diskCheck.start();
  auto* exec = executionOf(m_ctx);
  if(!exec)
    return false;
  // Playback is the shown document's: another one's is not started from here
  // (contexts are copied around: the documents are compared)
  const auto* shown = m_ctx.app.currentDocument();
  if(!exec->isPlaying() && m_options.start != RecordOptions::Start::OnPlay
     && (!shown || &shown->document != &m_ctx.document))
  {
    m_error = tr("This document is not the one shown: play it to record in it");
    return false;
  }
  // Addresses are recorded on the clock of the box their scenario plays in
  if(hasAddresses())
  {
    if(!m_scenario && !m_intoBox)
      return false;
    auto* clock = m_intoBox ? m_intoBox.data()
                            : Scenario::closestParentInterval(m_scenario.data());
    if(!clock)
      return false;
    for(auto& s : m_sources)
      if(!s->port)
        s->box = clock;
  }

  // The values of every message source share the memory set for them
  {
    const auto isValues = [](const auto& s) { return s->type == Process::PortType::Message; };
    const auto count = std::size_t(ossia::count_if(m_sources, isValues));
    m_valueCapacity = valueTakeCapacity(count, m_options.valueMemory);
    for(auto& s : m_sources)
      if(isValues(s))
        s->values = std::make_shared<ValueTake>(m_valueCapacity);
  }

  m_running = true;
  // Capture keeps what is played in the background: the document is as
  // usual until Capture places it
  if(!m_options.capture)
    lockUndo();
  else
    m_discard = true;

  // Counted in: a whole bar of clicks at least, then the next bar line
  const double startRate
      = m_options.countIn && m_options.startRate <= 0. ? 1. : m_options.startRate;
  const double lead = m_options.countIn ? double(std::max(1, m_options.click.bars)) : 0.;
  for(auto& s : m_sources)
  {
    if(s->audio)
    {
      s->audio->startRate = startRate;
      s->audio->leadBars = lead;
      s->audio->length = m_options.length;
      s->audio->lengthBars = m_options.lengthBars;
    }
    if(s->midi)
    {
      s->midi->startRate = startRate;
      s->midi->leadBars = lead;
      s->midi->length = m_options.length;
      s->midi->lengthBars = m_options.lengthBars;
      s->midi->startOnFirstEvent = m_options.start == RecordOptions::Start::FirstEvent;
    }
    if(s->values)
    {
      s->values->startRate = startRate;
      s->values->leadBars = lead;
      s->values->length = m_options.length;
      s->values->lengthBars = m_options.lengthBars;
      // While stopped, the takes of addresses into a new box start together,
      // at the first value any of them gets (listenToDevices), with the
      // playback; while playing, or counted in (playback starts for the
      // clicks), each waits for its own
      s->values->startOnFirstEvent
          = m_options.start == RecordOptions::Start::FirstEvent
            && (s->port || m_intoBox || exec->isPlaying() || m_options.countIn);
    }
    // A texture sends no events: it starts at once or on the grid
    if(s->type == Process::PortType::Texture)
      s->values->startOnFirstEvent = false;
  }

  // Playback ending ends the recording
  m_finished = connect(
      exec, &Execution::DocumentPlugin::finished, this, [this] { finish(); },
      Qt::QueuedConnection);

  // While stopped, the takes of addresses into a new box wait for the first
  // value any of them gets, which starts playback
  const bool firstStarts = !exec->isPlaying()
                           && m_options.start == RecordOptions::Start::FirstEvent
                           && hasAddresses() && !m_intoBox && !m_options.countIn
                           && !hasStreamAddresses();
  // What the addresses get from now until their recorders are linked: the
  // latest value is the one each take starts with (firstValue)
  m_firstReceived = !firstStarts;
  if(hasAddresses())
    listenToDevices();

  m_revealsStart = exec->isPlaying();
  if(exec->isPlaying())
  {
    createRecorders();
  }
  else
  {
    m_started = connect(
        exec, &Execution::DocumentPlugin::started, this,
        [this] { createRecorders(true); }, Qt::DirectConnection);
    if(m_options.start == RecordOptions::Start::FirstEvent && hasAddresses() && !m_intoBox
       && !m_options.countIn)
    {
      // A sound or a camera sends no first message: they start from the point
      if(hasStreamAddresses())
        if(auto* engine = m_ctx.app.findGuiApplicationPlugin<Engine::ApplicationPlugin>())
          engine->execution().on_record(playDate());
    }
    else if(m_options.start != RecordOptions::Start::OnPlay)
    {
      if(auto* engine = m_ctx.app.findGuiApplicationPlugin<Engine::ApplicationPlugin>())
      {
        // Into a new box of a scenario: from where it was asked
        if(hasAddresses() && m_scenario && !m_intoBox)
          engine->execution().on_record(playDate());
        else if(const auto date = playFromDate())
          engine->execution().on_record(*date);
        else
          engine->execution().request_play_global(true);
      }
    }
  }

  // Read here for the writer thread, which does not read the document
  m_folder = Process::takesFolder(m_ctx);
  m_writing = true;
  m_writer = std::thread{[this] { writerLoop(); }};
  m_poll.start();
  if(!m_options.capture)
    showLiveTakes();
  return true;
}

void RecordSession::showLiveTakes()
{
  // Only written to disk: nothing will be placed, nothing to show
  if(m_options.target == RecordOptions::Target::FileOnly)
    return;
  // Where the takes will be placed: free spots, one take under the other
  std::vector<std::pair<const Scenario::IntervalModel*, QPointF>> next;
  for(auto& s : m_sources)
  {
    if(!s->box)
      continue;
    using K = Process::LiveTake;
    const auto kind = s->type == Process::PortType::Texture ? K::Video
                      : s->audio                            ? K::Audio
                      : s->midi                             ? K::Midi
                                                            : K::Values;
    // Shown where the take goes: the box the menu was opened on, else its own
    Scenario::IntervalModel* box = s->box.data();
    s->liveShift = 0;
    const auto host = hostOf(*s).process;
    // A port recorded into a new box: at a point of a scenario, or after a state
    const auto* after = s->port ? m_options.takesAfter.data() : m_afterState.data();
    const Scenario::ProcessModel* newBoxIn{};
    if(s->port && m_options.target == RecordOptions::Target::ThisBox)
      newBoxIn = after ? qobject_cast<const Scenario::ProcessModel*>(after->parent())
                       : m_options.takesIn.data();
    if(m_options.target == RecordOptions::Target::ThisBox && m_options.takesInto)
    {
      box = const_cast<Scenario::IntervalModel*>(m_options.takesInto.data());
      s->liveShift = shiftTo(*s, *box, m_options);
    }
    else if(host)
    {
      if(auto* parent = Scenario::closestParentInterval(host->parent()))
      {
        box = const_cast<Scenario::IntervalModel*>(parent);
        s->liveShift = dateInDocument(*s->box) - dateInDocument(*box);
      }
    }
    // In a new box of a scenario: shown there, in the box the scenario is in
    else if(newBoxIn)
    {
      if(auto* parent = Scenario::closestParentInterval(newBoxIn))
      {
        box = const_cast<Scenario::IntervalModel*>(parent);
        s->liveShift = dateInDocument(*s->box) - dateInDocument(*box);
      }
    }
    QObject* itv = box;
    auto live = std::make_unique<K>(itv, kind, s->prefix);
    {
      auto it = std::find_if(next.begin(), next.end(), [&](auto& n) {
        return n.first == box;
      });
      if(it == next.end())
        it = next.insert(next.end(), {box, nodePosition(*s, *box)});
      live->nodePosition = it->second;
      it->second.ry() += takeNodeSize.height() + 20.;
    }
    live->host = host;
    // Merged into a process of the box: no new node, shown over it
    live->newProcess = m_options.target != RecordOptions::Target::Into;
    if(m_options.target == RecordOptions::Target::Into)
    {
      live->process = m_options.into.data();
      if(auto* autom
         = qobject_cast<const Automation::ProcessModel*>(m_options.into.data()))
        live->range = std::make_pair(autom->min(), autom->max());
    }
    // Addresses into a new box: where that box goes
    const auto* scenario = s->port      ? newBoxIn
                           : !m_intoBox ? m_scenario.data()
                                        : nullptr;
    if(scenario)
    {
      live->scenario = scenario;
      live->scenarioY = after     ? heightAfter(*scenario, *after)
                        : s->port ? m_options.takesY
                                  : m_point.y;
    }
    live->peakPeriod = std::max<int64_t>(
        1, int64_t(double(peakFrames) / std::max(1, s->rate) * ossia::flicks_per_second<double>));
    Process::LiveTakes::instance().add(live.get());
    s->live = std::move(live);
  }
}

void RecordSession::updateLiveTakes()
{
  // What the writer thread collected; it is not waited for
  std::unique_lock lock{m_drainLock, std::try_to_lock};
  // Told once the writer can drain again: the views draw them meanwhile
  auto& changed = m_changedTakes;
  changed.clear();
  changed.reserve(m_sources.size());
  for(auto& s : m_sources)
  {
    auto* live = s->live.get();
    if(!live || !s->link)
      continue;
    const int st = s->state();
    live->recording = st == AudioTake::Recording || st == AudioTake::Done;
    live->countingIn = !live->recording && m_countIn;
    if(!live->recording)
    {
      // Shown where it will start: the point playback starts from with the
      // first value, else where its box plays now
      int64_t at = 0;
      if(m_playOnFirst && !s->port && m_scenario && !m_intoBox
         && !(executionOf(m_ctx) && executionOf(m_ctx)->isPlaying()))
        at = m_point.date.impl;
      else if(s->box)
        at = int64_t(
            s->box->duration.playPercentage()
            * double(s->box->duration.defaultDuration().impl));
      live->start = live->end = at + s->liveShift;
      changed.push_back(live);
      continue;
    }
    if(s->playingShift && m_options.takesInto)
      s->liveShift = shiftTo(*s, *m_options.takesInto, m_options);
    live->start = s->startDate() + s->liveShift;
    live->end = std::max(live->start, s->endDate() + s->liveShift);
    const auto bars = [&](double count) {
      const auto* t = s->take();
      const int num = t ? t->meterNumerator.load() : 4;
      const int den = t ? t->meterDenominator.load() : 4;
      const double qpb = (num > 0 && den > 0) ? 4. * num / den : 4.;
      return int64_t(std::llround(count * qpb * ossia::quarter_duration<int64_t>));
    };
    if(m_options.passes != RecordOptions::Passes::One
       && m_options.target == RecordOptions::Target::ThisBox
       && s->type != Process::PortType::Texture)
      live->passLength = bars(m_options.passBars);
    // A take of a number of bars: shown that long, where it will be placed
    if(m_options.lengthBars > 0. && m_options.passes == RecordOptions::Passes::One
       && m_options.target == RecordOptions::Target::ThisBox)
    {
      live->length = bars(m_options.lengthBars);
      // At the start of its box, it plays in time from there
      const auto box = qobject_cast<const Scenario::IntervalModel*>(live->interval);
      live->turned = m_options.loopFixedLength && !live->host && !live->scenarioY && box
                     && loopsFromStart(*s, *box);
      // The start of the box it is shown in
      live->loopOrigin = s->liveShift;
    }
    if(lock.owns_lock())
    {
      if(s->audio && s->peaks.size() > s->peaksShown)
      {
        live->peaks.insert(
            live->peaks.end(), s->peaks.begin() + s->peaksShown, s->peaks.end());
        s->peaksShown = s->peaks.size();
      }
      if(s->midi && s->liveNotes.update(s->events))
      {
        // The new notes added, the ends of those released set
        const auto& ln = s->liveNotes.notes;
        live->notes.resize(ln.size());
        for(std::size_t i = 0; i < ln.size(); i++)
          live->notes[i] = {
              ln[i].start + s->liveShift, ln[i].end < 0 ? -1 : ln[i].end + s->liveShift,
              ln[i].pitch, ln[i].velocity};
      }
      if(s->values && s->type != Process::PortType::Texture)
      {
        live->changedFrom = std::numeric_limits<int64_t>::max();
        for(; s->valuesShown < s->valueEvents.size(); s->valuesShown++)
        {
          const auto& ev = s->valueEvents[s->valuesShown];
          if(const auto n = numberCount(ev.value))
            for(std::size_t c = 0; c < *n; c++)
              if(const auto v = numberOf(ev.value, int(c), *n))
                live->addValue(ev.date + s->liveShift, *v, int(c));
        }
      }
    }
#if SCORE_RECORDING_TEXTURES
    if(s->video)
      live->frames = s->video->frames();
#endif
    changed.push_back(live);
  }
  if(lock.owns_lock())
    lock.unlock();
  for(auto* live : changed)
    live->changed();
  revealStart();
}

//! Recorded where the score plays already, which can be out of sight
void RecordSession::revealStart()
{
  if(!m_revealsStart)
    return;
  const auto it
      = ossia::find_if(m_changedTakes, [](const auto* live) { return live->recording; });
  if(it == m_changedTakes.end())
    return;
  m_revealsStart = false;
  const auto box = qobject_cast<const Scenario::IntervalModel*>((*it)->interval);
  const auto view
      = score::IDocument::get<Scenario::ScenarioDocumentPresenter>(m_ctx.document);
  if(!box || !view)
    return;
  const auto process = qobject_cast<const Process::ProcessModel*>(
      (*it)->host ? (*it)->host.data() : (*it)->process.data());
  const TimeVal start{(*it)->start};
  std::vector<Scenario::RevealedPlace> places{{box, process, start, start}};
  QTimer::singleShot(0, view, [view, places = std::move(places)] {
    view->reveal(places, true);
  });
}

void RecordSession::touch()
{
  // The automation is silent from a value received until the release after
  // the last one, counted in the time of the box as the curve is cut once
  // placed, whatever the speed it plays at
  bool held = false;
  for(auto& s : m_sources)
  {
    if(!s->values || s->values->events.load(std::memory_order_relaxed) == 0)
      continue;
    const int64_t now = s->values->endDate.load(std::memory_order_relaxed);
    const int64_t last = s->values->lastEventDate.load(std::memory_order_relaxed);
    held |= now - last < m_options.touchRelease;
  }
  if(held == m_touching)
    return;
  m_touching = held;
  if(auto* exec = executionOf(m_ctx); exec && exec->isPlaying())
    exec->context().executionQueue.enqueue(
        [p = m_latched, b = held || (m_options.into && m_options.into->muted())] {
      p->mute(b);
    });
}

void RecordSession::hideLiveTakes()
{
  for(auto& s : m_sources)
    if(s->live)
    {
      Process::LiveTakes::instance().remove(s->live.get());
      s->live.reset();
    }
}

namespace
{
//! The execution of a box: the root box's is the document's, not one of its
//! components
Execution::IntervalComponent*
boxComponent(Execution::DocumentPlugin& exec, Scenario::IntervalModel& box)
{
  if(auto* comp = score::findComponent<Execution::IntervalComponent>(box.components()))
    return comp;
  if(const auto& base = exec.baseScenario(); base && &base->baseInterval().interval() == &box)
    return &base->baseInterval();
  return nullptr;
}
}

void RecordSession::createRecorders(bool atStart)
{
  if(m_recordersCreated || !m_running)
    return;
  auto* exec = executionOf(m_ctx);
  // Linked as playback is set up, before its first tick: a take that starts
  // on the next bar from a stop starts on the first one
  if(!exec || !(exec->isPlaying() || (atStart && exec->baseScenario())))
    return;
  const auto& ectx = exec->context();
  const int rate = ectx.execState ? ectx.execState->sampleRate : 48000;

  for(auto& s : m_sources)
  {
    if(!s->box || (!s->port && s->address.device.isEmpty()))
      continue;
    auto* comp = boxComponent(*exec, *s->box);
    if(!comp || !comp->OSSIAInterval())
      continue;
    auto clock = comp->OSSIAInterval()->node;
    // An empty box ticks its node only when something reads it
    if(auto itv = comp->OSSIAInterval(); !ossia::contains(m_observed, itv))
    {
      m_observed.push_back(itv);
      ectx.executionQueue.enqueue([itv] { itv->add_observer(); });
    }

    if(auto* into = const_cast<Scenario::IntervalModel*>(m_options.takesInto.data());
       into && into != s->box && m_options.target == RecordOptions::Target::ThisBox)
      if(auto* other = boxComponent(*exec, *into); other && other->OSSIAInterval())
      {
        s->playingShift = std::make_shared<std::atomic<int64_t>>(Source::noShift);
        ectx.executionQueue.enqueue([shift = s->playingShift, from = comp->OSSIAInterval(),
                                     to = other->OSSIAInterval()] {
          if(const auto date = to->get_date(); date > ossia::Zero)
            shift->store(
                date.impl - from->get_date().impl, std::memory_order_release);
        });
      }

    s->rate = rate;
    if(s->hardwareInput)
      s->latencyFrames
          = int64_t(m_options.inputLatencyMs) * rate / 1000
            + (m_options.engineLatency && ectx.execState
                   ? ectx.execState->inputLatency + ectx.execState->outputLatency
                   : 0);
    if(s->audio)
    {
      auto node = std::make_shared<audio_record_node>(s->audio, clock);
      // The passes are cut that much later in the file, and to the nearest
      // frame: their start and their length can each be one further than where
      // the take stops
      if(inPasses())
        node->recordAfterEnd(
            s->latencyFrames + 2, ectx.execState ? ectx.execState->bufferSize : 4096);
      s->node = std::move(node);
    }
    else if(s->midi)
      s->node = std::make_shared<midi_record_node>(s->midi, clock);
    else
      s->node = std::make_shared<value_record_node>(s->values, clock);

    if(s->type == Process::PortType::Texture)
    {
#if SCORE_RECORDING_TEXTURES
      // The clock alone; the frames come through the graphics context
      s->link = std::make_unique<Execution::TapLink>(ectx, s->node);
      s->file = newTakeFile(Process::takesFolder(m_ctx), s->prefix, m_options.video.extension());
      if(s->port)
      {
        s->video = std::make_unique<TextureRecorder>(
            *s->port, m_ctx, s->file, m_options.video);
      }
      else
      {
        // A texture input of a device: the node that renders it
        auto producer = [&ctx = m_ctx, addr = s->address]() -> ossia::gfx::port_index {
          if(auto* p = dynamic_cast<Gfx::texture_source_parameter*>(parameterOf(ctx, addr)))
            return p->source();
          return {-1, -1};
        };
        s->video = std::make_unique<TextureRecorder>(
            std::move(producer), m_ctx, s->file, m_options.video);
      }
      // Encoded from when its clock starts (see poll): at once, on the grid
      // or after the count-in
#endif
    }
    else if(s->port)
    {
      s->link = std::make_unique<Execution::TapLink>(*s->port, ectx, s->node);
    }
    else if(s->midi)
    {
      // A MIDI device or channel: what an inlet bound to it gets
      auto* devices = m_ctx.findPlugin<Explorer::DeviceDocumentPlugin>();
      auto* dev = devices ? devices->list().findDevice(s->address.device) : nullptr;
      auto* odev = dev ? dev->getDevice() : nullptr;
      auto* node = !odev ? nullptr
                   : s->address.path.isEmpty()
                       ? &odev->get_root_node()
                       : ossia::net::find_node(
                           odev->get_root_node(),
                           "/" + s->address.path.join('/').toStdString());
      if(node)
        s->link = std::make_unique<Execution::TapLink>(*node, ectx, s->node);
    }
    else if(ectx.execState)
    {
      auto dest = Execution::makeDestination(
          *ectx.execState, State::AddressAccessor{s->address});
      if(dest)
        s->link = std::make_unique<Execution::TapLink>(dest->address(), ectx, s->node);
    }
    if(!s->link || !s->link->linked())
    {
      s->link.reset();
      s->node.reset();
      continue;
    }
    if(s->audio)
      s->audio->startRequested = true;
    else if(s->midi)
      s->midi->startRequested = true;
    else
      s->values->startRequested = true;
  }
  m_recordersCreated = true;
  m_linkedAny = ossia::any_of(m_sources, [](const auto& s) { return bool(s->link); });
  if(!m_linkedAny)
    m_warnings.push_back(
        tr("Nothing could be recorded: what was asked does not run (a plug-in that did "
           "not load, a process that is not executed)"));
  if(m_options.countIn)
  {
    std::shared_ptr<ossia::graph_node> clock;
    std::vector<std::shared_ptr<AudioTake>> audio;
    std::vector<std::shared_ptr<MidiTake>> midi;
    std::vector<std::shared_ptr<ValueTake>> values;
    for(auto& s : m_sources)
    {
      if(!s->link)
        continue;
      if(!clock)
        if(auto* comp = boxComponent(*exec, *s->box); comp && comp->OSSIAInterval())
          clock = comp->OSSIAInterval()->node;
      if(s->audio)
        audio.push_back(s->audio);
      if(s->midi)
        midi.push_back(s->midi);
      if(s->values)
        values.push_back(s->values);
    }
    // The cue output of the document's audio device, as the metronome's
    ossia::net::parameter_base* param = Metronome::cueOutput(m_ctx);
    if(!clock || !param || !Execution::TapTicker::instance())
      m_warnings.push_back(
          tr("The count-in could not click: %1")
              .arg(!param ? tr("the audio device has no output")
                          : tr("what is recorded does not play")));
    if(clock && param && Execution::TapTicker::instance())
    {
      // Reads atomics only: called on the audio thread
      // Until a take starts, or, waiting for its first note or value, until
      // the count-in's bars are over
      const auto counting = [](const TakeState& t) {
        return t.state.load(std::memory_order_relaxed) < TakeState::Recording
               && !t.leadOver.load(std::memory_order_relaxed);
      };
      auto waiting = [audio, midi, values, counting] {
        for(auto& t : audio)
          if(counting(*t))
            return true;
        for(auto& t : midi)
          if(counting(*t))
            return true;
        for(auto& t : values)
          if(counting(*t))
            return true;
        return false;
      };
      auto node = std::make_shared<count_in_node>(rate, clock, std::move(waiting));
      node->metro.sound = std::clamp(m_options.click.sound, 0, int(Media::Metro::Files) - 1);
      node->metro.volume = std::clamp(m_options.click.volume, 0.f, 1.f);
      node->metro.accent = m_options.click.accent;
      // The library's ticks, as the Metronome process plays them
      if(node->metro.sound == Media::Metro::Classic)
        if(auto set = Media::Metro::Model::classicSounds(rate))
          node->metro.swap_sounds(Media::Metro::Classic, set);
      m_countIn = node;
      ectx.executionQueue.enqueue([g = ectx.execGraph, ws = std::weak_ptr{ectx.execState},
                                   node, param] {
        g->add_node(node);
        node->metro.audio_out.address = param;
        if(auto st = ws.lock())
          st->register_port(node->metro.audio_out);
        g->mark_dirty();
      });
      Execution::TapTicker::instance()->add(node);
    }
  }

  // Recorded into an automation: it stops writing while the take records
  // (latch), or while values come (touch, see poll), only in the execution
  if(m_options.target == RecordOptions::Target::Into && m_options.into
     && qobject_cast<const Automation::ProcessModel*>(m_options.into.data()))
    if(auto* comp = score::findComponent<Execution::ProcessComponent>(
           m_options.into->components()))
      if((m_latched = comp->OSSIAProcessPtr()) && !m_options.touch)
        ectx.executionQueue.enqueue([p = m_latched] { p->mute(true); });

  // The start fence: the queue is run in order, so once this has run the
  // recorders are in the graph, their addresses registered with the
  // execution state. A command that threw before it is caught by the tick,
  // and this one still runs. The audio thread does nothing else for it.
  ectx.executionQueue.enqueue(
      [linked = m_linked] { linked->store(true, std::memory_order_release); });
  m_awaitingLinks = true;
  m_linkWaited = 0;
  m_linkCheck.start();
}

void RecordSession::checkLinks()
{
  if(!m_awaitingLinks)
    return;
  if(m_linked->load(std::memory_order_acquire))
  {
    // The values the devices sent before are kept, the latest as the one each
    // address starts with (firstValue); the recorders got those after
    m_awaitingLinks = false;
    stopListening();
    return;
  }
  // A capture keeps nothing of the devices meanwhile: it waits as long as
  // playback lasts. On WASM, a page in the background may get no audio for
  // a while.
#if !defined(__EMSCRIPTEN__)
  if(m_options.capture)
    return;
  // Counted only while an audio thread runs ticks, which run the queue every
  // buffer, the pause tick included: not while stepped, where this thread
  // drives the ticks, nor without an engine running, or stopped
  auto* exec = executionOf(m_ctx);
  auto* clock = Execution::Clock::running(m_ctx.document);
  const auto& engine = m_ctx.app.guiApplicationPlugin<Audio::ApplicationPlugin>().audio;
  const bool runs = exec && exec->isPlaying() && !(clock && clock->stepping()) && engine
                    && engine->running() && !engine->failed()
                    && !engine->stop_processing.load(std::memory_order_relaxed);
  // A gap between two checks is this thread being held (a large document set up
  // as playback starts), not the audio thread: it counts for little
  const qint64 since = std::min<qint64>(m_linkCheck.restart(), 100);
  if(!runs)
  {
    m_linkWaited = 0;
    return;
  }
  m_linkWaited += since;
  // As long as teardown waits for a tick
  const double rate = engine->effective_sample_rate;
  const double buffer_ms = rate > 0 ? 1000. * engine->effective_buffer_size / rate : 0.;
  const qint64 timeout = 1000 + qint64(8. * buffer_ms);
  if(m_linkWaited <= timeout)
    return;
  m_awaitingLinks = false;
  m_gaveUp = true;
  m_warnings.push_back(
      tr("The audio engine did not answer within %1 ms when the recording started: "
         "nothing was recorded")
          .arg(timeout));
  // The recorders it links later are unlinked after, by the commands finish
  // queues behind them
  finish();
#endif
}

int RecordSession::countInBeats() const noexcept
{
  if(auto* n = static_cast<count_in_node*>(m_countIn.get()))
    return n->beats.load(std::memory_order_relaxed);
  return m_countInBeats;
}

void RecordSession::removeCountIn()
{
  if(!m_countIn)
    return;
  m_countInBeats = static_cast<count_in_node&>(*m_countIn).beats.load();
  if(auto* ticker = Execution::TapTicker::instance())
    ticker->remove(m_countIn.get());
  auto* exec = executionOf(m_ctx);
  if(exec && exec->isPlaying())
  {
    const auto& ectx = exec->context();
    ectx.executionQueue.enqueue([g = std::weak_ptr{ectx.execGraph},
                                 ws = std::weak_ptr{ectx.execState},
                                 gcq = ectx.weakGCQueue(), node = std::move(m_countIn)]() mutable {
      auto& out = static_cast<count_in_node&>(*node).metro.audio_out;
      if(auto st = ws.lock())
        st->unregister_port(out);
      if(auto gr = g.lock())
      {
        gr->remove_node(node);
        gr->mark_dirty();
      }
      // Freed on the GUI thread
      if(auto q = gcq.lock())
        q->enqueue(Execution::gc(std::move(node)));
    });
  }
  m_countIn.reset();
}

void RecordSession::listenToDevices()
{
  auto* devices = m_ctx.findPlugin<Explorer::DeviceDocumentPlugin>();
  if(!devices)
    return;
  // What each device was asked to listen to, copied once per device
  struct Requested
  {
    Device::DeviceInterface* device{};
    ossia::hash_set<State::Address> addresses;
  };
  ossia::small_vector<Requested, 2> requested;
  // All the addresses first: the devices' threads read the map once their
  // callbacks are connected
  m_sourcesOfAddress.clear();
  m_sourcesOfAddress.reserve(m_sources.size());
  std::vector<Source*> listened;
  listened.reserve(m_sources.size());
  for(auto& s : m_sources)
  {
    // Values only: a sound, a camera or a MIDI device is not listened to.
    // Not waiting for the first value: only takes that start on their first
    // tick, which a value received before is the one to start with.
    if(s->port || s->type != Process::PortType::Message || !s->values)
      continue;
    if(m_firstReceived
       && (s->values->startOnFirstEvent || s->values->startRate.load() > 0.))
      continue;
    auto& l = m_sourcesOfAddress[s->address];
    if(!l)
      l = std::make_unique<Listened>();
    l->sources.push_back(s.get());
    listened.push_back(s.get());
  }
  for(auto* s : listened)
  {
    auto* dev = devices->list().findDevice(s->address.device);
    if(!dev || !dev->connected())
      continue;
    auto* req = ossia::ptr_find_if(requested, [dev](const auto& r) { return r.device == dev; });
    if(!req)
    {
      req = &requested.emplace_back();
      req->device = dev;
      const auto before = dev->listeningRequests();
      req->addresses.reserve(before.size() + m_sources.size());
      req->addresses.insert(before.begin(), before.end());
    }
    // Connected before its callback is added, and the value it holds read
    // after: what the device's thread sends meanwhile is seen, at worst also
    // as that value
    if(!ossia::contains(m_listened, dev))
    {
      m_listened.push_back(dev);
      dev->connectValueUpdated<&RecordSession::deviceValue>(*this);
    }
    if(req->addresses.insert(s->address).second)
    {
      // Only what comes from now on: the value it holds does not start a take
      dev->setListening(s->address, true, false);
      m_listeningAdded.push_back(s->address);
    }
    // The one read when the source was added may have changed since, unseen
    if(auto* odev = dev->getDevice())
      if(auto* node = Device::findNodeFromPath(s->address.path, *odev))
        if(auto* param = node->get_parameter())
          s->initial = param->value();
  }
}

void RecordSession::stopListening()
{
  for(auto& dev : m_listened)
  {
    if(!dev)
      continue;
    // Without waiting for the calls in flight: the session lives on, and
    // nothing they read (m_sourcesOfAddress, m_linked) goes before it does
    dev->detachValueUpdated<&RecordSession::deviceValue>(*this);
    if(!ossia::contains(m_stoppedListening, dev))
      m_stoppedListening.push_back(dev);
    for(const auto& addr : m_listeningAdded)
      if(addr.device == dev->name())
        dev->setListening(addr, false);
  }
  m_listened.clear();
  m_listeningAdded.clear();
  // Kept: the values the devices sent before wait in their address for the
  // call of takeLatest queued
}

void RecordSession::deviceValue(const State::Address& addr, const ossia::value& v)
{
  // From the device's thread, in the parameter's callbacks: those run under
  // the parameter's lock, which the audio thread takes to register the
  // recorder's callback before it sets m_linked. Seen set here, the recorder
  // got this value; not set, it did not (or, in the instant between the two,
  // it got it too: the same value, on the take's first tick).
  const bool before = !m_linked->load(std::memory_order_acquire);
  // Its recorder got it: firstValue would drop it. Nothing is kept once
  // linked, however late this thread sees it (checkLinks).
  if(!before)
    return;
  // Another address of the device, listened to by something else
  const auto it = m_sourcesOfAddress.find(addr);
  if(it == m_sourcesOfAddress.end())
    return;
  // Only the latest is used: however fast the device sends, one value per
  // address waits, and one call for all of them. Another thread sending to
  // the same address meanwhile frees the one this replaces, or this one.
  delete it->second->latest.exchange(new ossia::value{v}, std::memory_order_seq_cst);
  if(!m_takeQueued.exchange(true, std::memory_order_seq_cst))
    QMetaObject::invokeMethod(this, &RecordSession::takeLatest, Qt::QueuedConnection);
}

void RecordSession::takeLatest()
{
  // Cleared before the values are taken: a value kept after its address was
  // looked at queues another call
  m_takeQueued.store(false, std::memory_order_seq_cst);
  QPointer<RecordSession> self = this;
  for(auto& [addr, l] : m_sourcesOfAddress)
  {
    std::unique_ptr<ossia::value> v{l->latest.exchange(nullptr, std::memory_order_seq_cst)};
    if(!v)
      continue;
    // Playback started from here may end the session
    firstValue(addr, *v, true);
    if(!self)
      return;
  }
}

void RecordSession::firstValue(
    const State::Address& addr, const ossia::value& v, bool beforeLinks)
{
  if(!m_running)
    return;
  // Once the recorders are linked, they get it. Before, the latest value is
  // the one the take starts with, as the first one was: the take starts on
  // the first tick, after all of them.
  if(m_recordersCreated && !beforeLinks)
    return;
  auto it = m_sourcesOfAddress.find(addr);
  if(it == m_sourcesOfAddress.end())
    return;
  for(auto* s : it->second->sources)
    s->pending = v;
  if(m_firstReceived)
    return;
  m_firstReceived = true;
  if(m_playOnFirst)
    if(auto* engine = m_ctx.app.findGuiApplicationPlugin<Engine::ApplicationPlugin>())
      engine->execution().on_record(playDate());
}

void RecordSession::drain()
{
  std::lock_guard _{m_drainLock};
  for(auto& s : m_sources)
  {
    if(s->audio)
    {
      s->audio->drain([&](AudioTake::Block& b) {
        if(b.frames <= 0)
          return;
        if(!s->wav.isOpen() && !s->wav.failed())
        {
          s->file = newTakeFile(m_folder, s->prefix, QStringLiteral("wav"));
          s->wav.open(s->file.toStdString(), b.channels, s->rate, m_options.audioFormat);
        }
        if(!s->wav.isOpen())
          return;
        const int channels = b.channels;
        s->channelPtrs.resize(std::size_t(channels));
        const float** ptrs = s->channelPtrs.data();
        for(int c = 0; c < channels; c++)
          ptrs[c] = b.channel(c);
        s->wav.write(ptrs, b.frames);
        // Peaks for the live view
        for(int64_t f = 0; f < b.frames; f++)
        {
          for(int c = 0; c < channels; c++)
            s->peak = std::max(s->peak, std::abs(ptrs[c][f]));
          if(++s->peakFill == peakFrames)
          {
            s->peaks.push_back(s->peak);
            s->peak = 0.f;
            s->peakFill = 0;
          }
        }
      });
    }
    if(s->midi)
    {
      MidiTake::Event ev;
      while(s->midi->queue.try_dequeue(ev))
        s->events.push_back(ev);
    }
    if(s->values)
    {
      ValueTake::Event ev;
      while(s->values->queue.try_dequeue(ev))
        s->valueEvents.push_back(std::move(ev));
    }
  }
}

void RecordSession::writerLoop()
{
  using namespace std::chrono_literals;
  while(m_writing)
  {
    drain();
    std::this_thread::sleep_for(5ms);
  }
}

void RecordSession::stop()
{

  if(!m_running)
    return;
  for(auto& s : m_sources)
    s->requestStop();
  auto* exec = executionOf(m_ctx);
  // Paused, the graph does not run: the recorders would never end, and
  // nothing writes into their takes
  auto* clock = Execution::Clock::running(m_ctx.document);
  if(!m_recordersCreated || !exec || !exec->isPlaying() || (clock && clock->paused()))
    finish();
  // Else the recorders end on their next tick, which poll() sees
}

void RecordSession::stopNow()
{
  if(!m_running)
    return;
  for(auto& s : m_sources)
    s->requestStop();
  // The recorders end on the audio engine's next tick: waited for, briefly,
  // without running the event loop. Not linked yet, they recorded nothing.
  if(auto* exec = executionOf(m_ctx); m_recordersCreated && exec && exec->isPlaying()
                                      && m_linked->load(std::memory_order_acquire))
  {
    const auto over = [&] {
      return ossia::all_of(m_sources, [](const auto& s) {
        return !s->link || s->state() == AudioTake::Done;
      });
    };
    QElapsedTimer waited;
    waited.start();
    while(!over() && waited.elapsed() < 500)
      QThread::msleep(1);
  }
  finish();
}

void RecordSession::poll()
{
  if(!m_running)
    return;
  // Playback asked for, or awaited: the recorders are made once it runs
  // (DocumentPlugin::started comes before the base scenario is active).
  if(!m_recordersCreated)
  {
    createRecorders();
    return;
  }
  checkLinks();
  if(!m_running)
    return;
  if(++m_liveTick % 4 == 0)
    updateLiveTakes();
  if(m_options.touch && m_latched)
    touch();
  // The disk fills up: everything is stopped and kept before it is full
  if(m_diskCheck.isValid() && m_diskCheck.elapsed() > 1000)
  {
    m_diskCheck.restart();
    if(const int64_t free = freeBytes(); free >= 0 && free < m_options.minFreeBytes / 4)
    {
      m_warnings.push_back(
          tr("The disk where takes are written is almost full: the recording was "
             "stopped"));
      stop();
      return;
    }
  }
  // A port deleted while it records (live editing): its take ends there
  for(auto& s : m_sources)
    if(s->link && s->fromPort && !s->port && !s->lost)
    {
      s->lost = true;
      s->requestStop();
      m_warnings.push_back(
          tr("%1 was deleted while it recorded: its take ends there").arg(s->prefix));
    }
#if SCORE_RECORDING_TEXTURES
  // A video is encoded while its clock records: from when it starts (at once,
  // on the grid or after the count-in) until its bars are over
  for(auto& s : m_sources)
  {
    if(!s->video)
      continue;
    const int st = s->values->state.load(std::memory_order_acquire);
    if(st == TakeState::Recording && !s->videoStarted)
    {
      s->videoStarted = true;
      if(!s->video->start())
      {
        s->video.reset();
        m_warnings.push_back(tr("%1: the video encoder could not start").arg(s->prefix));
      }
    }
    else if(st == TakeState::Done && s->videoStarted)
      s->video->stop();
  }
#endif
  for(auto& s : m_sources)
  {
    if(!s->link)
      continue;
    if(s->state() != AudioTake::Done)
      return;
  }
  finish();
}

void RecordSession::finish()
{
  if(!m_running)
    return;

  m_running = false;
  m_awaitingLinks = false;
  m_poll.stop();
  QObject::disconnect(m_started);
  QObject::disconnect(m_finished);
  stopListening();
  // Sent before the recorders were linked, and still waiting for a turn of the
  // event loop: takeLatest comes too late once the session is over
  for(auto& [addr, l] : m_sourcesOfAddress)
    if(std::unique_ptr<ossia::value> v{
           l->latest.exchange(nullptr, std::memory_order_seq_cst)})
      for(auto* source : l->sources)
        source->pending = *v;

  removeCountIn();
  auto* exec = executionOf(m_ctx);
  const bool engine_over = !exec || !exec->isPlaying();
  if(!engine_over)
    for(auto& itv : m_observed)
      exec->context().executionQueue.enqueue([itv] { itv->remove_observer(); });
  m_observed.clear();
  if(m_latched)
  {
    if(!engine_over)
      exec->context().executionQueue.enqueue(
          [p = m_latched, b = m_options.into && m_options.into->muted()] { p->mute(b); });
    m_latched.reset();
  }
  for(auto& s : m_sources)
  {
    // The block being filled: stopped first, the node gives it up, also when
    // playback goes on or its end was not waited for
    if(s->audio && s->node
       && !static_cast<audio_record_node&>(*s->node).flushStopped() && !m_gaveUp)
      m_warnings.push_back(
          tr("%1: the audio engine did not answer; the end of the take is missing")
              .arg(s->prefix));
    s->link.reset();
  }

#if SCORE_RECORDING_TEXTURES
  for(auto& s : m_sources)
    if(s->video)
      s->video->stop();
#endif
  m_writing = false;
  if(m_writer.joinable())
    m_writer.join();
  drain();
  for(auto& s : m_sources)
  {
    if(!s->wav.isOpen())
      continue;
    // Its tempo, for other programs and score to play it in time
    const int64_t len = s->audio->endDate.load() - s->audio->startDate.load();
    s->wav.setAcid(
        {s->audio->tempo.load(), s->audio->meterNumerator.load(),
         s->audio->meterDenominator.load(), double(len) / ossia::quarter_duration<double>, false});
    s->wav.close();
  }
  warnAboutTiming();

  hideLiveTakes();
  if((m_options.capture && m_discard) || m_gaveUp)
  {
    removeFiles();
  }
  else
  {
    place();
    showPlaced();
    // Capture keeps the loops cut from what played, not all of it
    if(m_options.capture)
      for(auto& s : m_sources)
        if(s->audio && !s->file.isEmpty())
          QFile::remove(s->file);
  }
  unlockUndo();
  finished();
}

bool RecordSession::loopsFromStart(
    const Source& s, const Scenario::IntervalModel& into) const noexcept
{
  // A box of its own is not in the node view it was recorded from, nor is the end
  // of the cable from it to the inlet
  return m_options.placement == RecordOptions::Placement::AtStart
         || qobject_cast<const Process::Inlet*>(s.port.data())
         || into.viewMode() == Scenario::IntervalModel::ViewMode::Nodal;
}

QPointF RecordSession::nodePosition(
    const Source& s, const Scenario::IntervalModel& box,
    const Process::ProcessModel* take) const
{
  const auto* proc = s.port ? Process::parentProcess(s.port.data()) : nullptr;
  if(m_options.nodePosition || !inPasses() || !proc || proc->parent() != &box)
    return take ? take->position() : takeNodePosition(box, m_options.nodePosition);
  // As large as what is shown while it records, then as it is
  constexpr QSizeF shown{Process::LiveTakeNode::width, takeNodeSize.height()};
  const bool before = qobject_cast<const Process::Inlet*>(s.port.data());
  const QPointF beside
      = take ? (before ? Scenario::newProcessPositionBefore(box, *proc, take)
                       : Scenario::newProcessPositionAfter(box, *proc, take))
             : (before ? Scenario::newProcessPositionBefore(box, *proc, shown)
                       : Scenario::newProcessPositionAfter(box, *proc, shown));
  return freeNodePosition(
      box, beside, take ? Scenario::nodeFootprint(*take) : shown, take);
}

Process::ProcessModel* RecordSession::createNode(
    Scenario::Command::Macro& macro, const Source& s, const Scenario::IntervalModel& box,
    const Process::ProcessData& data)
{
  auto* p = macro.createProcess(box, data, nodePosition(s, box));
  if(p)
    if(const auto pos = nodePosition(s, box, p); pos != p->position())
      macro.setProperty<Process::ProcessModel::p_position>(*p, pos);
  return p;
}

Process::ProcessModel* RecordSession::createTake(
    Scenario::Command::Macro& macro, const Source& s, const Scenario::IntervalModel& box,
    const Process::ProcessData& data)
{
  // A slot of its own, whatever the kind of process: an automation would
  // otherwise go over the first one
  auto* p = createNode(macro, s, box, data);
  if(p && !(p->flags() & Process::ProcessFlags::TimeIndependent))
    macro.addLayerInNewSlot(box, *p);
  return p;
}

void RecordSession::connectToInlet(
    Scenario::Command::Macro& macro, const Process::ProcessModel& take,
    const Process::Port& port)
{
  auto* inlet = qobject_cast<const Process::Inlet*>(&port);
  if(!inlet)
    return;
  auto* doc = score::IDocument::try_get<Scenario::ScenarioDocumentModel>(m_ctx.document);
  if(!doc)
    return;
  for(auto* out : take.outlets())
  {
    if(out->type() != inlet->type())
      continue;
    macro.createCable(*doc, *out, *inlet, Process::CableType::ImmediateGlutton);
    return;
  }
}

void RecordSession::setTiming(
    Scenario::Command::Macro& macro, Process::ProcessModel& take, double tempo, bool loop)
{
  auto* sound = qobject_cast<Media::Sound::ProcessModel*>(&take);
  if(!sound || tempo <= 0.)
    return;
  // Said here rather than guessed from the file: a loop follows the tempo of
  // its box, which its bars must keep; a one-shot take plays as it was heard
  macro.submit(new Media::ChangeTempo{*sound, tempo});
  macro.submit(new Media::ChangeStretchMode{
      *sound, loop ? ossia::audio_stretch_mode::RubberBandPercussive
                   : ossia::audio_stretch_mode::None});
}

void RecordSession::warnAboutTiming()
{
  for(auto& s : m_sources)
  {
    const auto* take = s->take();
    const bool changed = take && take->tempoChanged.load();
    if(changed && s->audio)
      m_warnings.push_back(
          tr("%1: the tempo or the speed changed while it recorded; the take plays at "
             "the tempo it started at")
              .arg(s->prefix));
    // Cut in bars: those of the meter it started with
    const bool meter = take && take->meterChanged.load();
    if(meter && inPasses())
      m_warnings.push_back(
          tr("%1: the meter changed while it recorded; its bars are those of the meter "
             "it started with")
              .arg(s->prefix));
    if(const int more = s->audio ? s->audio->lostChannels.load() : 0; more > 0)
      m_warnings.push_back(
          tr("%1: its first %2 channels were recorded, %3 more were not")
              .arg(s->prefix)
              .arg(s->audio->maxChannels)
              .arg(more));
    // Never lost silently
    const int64_t lost = s->audio  ? s->audio->droppedFrames.load()
                         : s->midi ? s->midi->droppedEvents.load()
                         : s->values ? s->values->droppedEvents.load()
                                     : 0;
    if(lost > 0)
      m_warnings.push_back(
          s->audio ? tr("%1: %2 frames could not be written in time and are missing")
                         .arg(s->prefix)
                         .arg(lost)
                   : tr("%1: %2 events came faster than they could be written and are "
                        "missing")
                         .arg(s->prefix)
                         .arg(lost));
    if(s->link && s->audio && s->audio->state.load() == AudioTake::Done
       && s->wav.frames() == 0 && !s->wav.failed())
      m_warnings.push_back(tr("%1 gave nothing to record (no channel?)").arg(s->prefix));
    if(s->wav.failed())
      m_warnings.push_back(
          tr("%1: its file could not be written (%2)").arg(s->prefix, s->file));
  }
}

std::vector<ValueTake::Event> RecordSession::addressValues(const Source& s)
{
  std::vector<ValueTake::Event> r;
  // An address that got nothing is not placed, nor one whose take never ran
  if(!s.values || (!s.pending && s.valueEvents.empty()))
    return r;
  if(s.valueEvents.empty() && s.values->endDate.load() <= s.values->startDate.load())
    return r;
  const int64_t start = s.values->startDate.load();
  const auto is_impulse
      = [](const ossia::value& v) { return v.target<ossia::impulse>() != nullptr; };
  // From the start: the latest it got until then, else what it held. An
  // impulse is not held: only those that came are there.
  auto first = s.valueEvents.begin();
  std::optional<ossia::value> held;
  if(s.pending)
    held = s.pending;
  else if(!is_impulse(s.initial))
    held = s.initial;
  for(; first != s.valueEvents.end() && first->date <= start && !is_impulse(first->value);
      ++first)
    held = first->value;

  r.reserve(s.valueEvents.size() + 1);
  if(held && held->valid())
    r.push_back({start, *std::move(held)});
  r.insert(r.end(), first, s.valueEvents.end());
  return r;
}

bool RecordSession::inPasses() const noexcept
{
  return m_options.target == RecordOptions::Target::ThisBox
         && (m_options.passes != RecordOptions::Passes::One
             || (m_options.loopFixedLength && m_options.lengthBars > 0.));
}

bool RecordSession::placePasses(
    Source& s, Take& t, std::optional<Scenario::Command::Macro>& macro, double bars,
    bool oneLoop)
{
  constexpr int64_t flicks_per_quarter = ossia::quarter_duration<int64_t>;
  const int num = s.take()->meterNumerator.load();
  const int den = s.take()->meterDenominator.load();
  const double quarters_per_bar = (num > 0 && den > 0) ? 4. * num / den : 4.;
  const int64_t length
      = int64_t(std::llround(bars * quarters_per_bar * flicks_per_quarter));
  if(length <= 0)
    return false;
  using P = RecordOptions::Passes;
  std::vector<Pass> passes;
  bool loops = true;
  if(oneLoop)
  {
    // Exactly the length asked: where the take falls short of it, silence
    passes.push_back({t.startDate, t.startDate + length});
  }
  else
  {
    passes = passesOf(t.startDate, t.endDate, length);
    loops = m_options.passes != P::SideBySide;
    if(m_options.capture)
    {
      // What was just played: the last whole bars, up to the length asked
      const int64_t bar = int64_t(std::llround(quarters_per_bar * flicks_per_quarter));
      const int64_t last_line = t.startDate + (t.endDate - t.startDate) / bar * bar;
      const int64_t from = std::max(t.startDate, last_line - length);
      passes.clear();
      if(last_line > from)
        passes.push_back({from, last_line});
    }
    if(m_options.passes == P::LastOnly && !passes.empty())
      passes.erase(passes.begin(), passes.end() - 1);
  }
  if(passes.empty())
    return false;

  const QFileInfo full{t.file};
  const QString ext = full.suffix();
  const auto& handlers = m_ctx.app.interfaces<Process::ProcessDropHandlerList>();
  const double tempo = s.take()->tempo.load();
  constexpr double flicks_per_second = ossia::flicks_per_second<double>;
  const auto frame_of = [&](int64_t flicks) {
    // Frames run in real time, dates in the box's: they part at another tempo
    const double ratio = tempo > 0. ? ossia::root_tempo / tempo : 1.;
    return int64_t(std::llround(double(flicks) / flicks_per_second * s.rate * ratio));
  };
  auto notes = s.midi ? notesOf(s.events, t.endDate) : std::vector<RecordedNote>{};
  quantizeNotes(notes, m_options.midiQuantize);

  bool placed = false;
  bool first = true;
  // Where played, a loop starts there: in a box of its own from there, in a
  // scenario of the box, as a loop plays from the start of its content. At the
  // start of the box, it plays in time from there: its content is turned so
  // that each moment of the box hears what was played there (a start offset
  // would move the loop's window past the end of what was played).
  // The box the menu was opened on, or a new one: the passes are dated there
  // as they were where they played. Cut from what was recorded in the
  // source's time, placed in that box's.
  const Scenario::IntervalModel* base = s.box;
  // Addresses recorded from a scenario: in the new box made for them there
  const bool addressBox = !s.port && !s.fromPort && m_scenario && !m_intoBox;
  const int64_t recorded = passes.back().end - passes.front().start;
  // Side by side in a track: a clip for each pass, where it was played
  const bool clipEach = !loops && hostOf(s).host;
  auto* hostedAll = clipEach ? nullptr
                             : hostedBox(
                                 s, macro, passes.front().start, recorded,
                                 loops ? passes.front().end - passes.front().start
                                       : recorded);
  if(hostedAll)
    base = hostedAll;
  else if(!clipEach && m_options.target == RecordOptions::Target::ThisBox
     && (m_options.takesInto || m_options.takesIn || m_options.takesAfter || addressBox))
  {
    if(!macro)
      macro.emplace(new PlaceTakes, m_ctx);
    if(auto* other = takesBox(*macro))
      base = other;
  }
  const int64_t shift = hostedAll ? hostedShift(s, passes.front().start)
                                  : shiftTo(s, *base, m_options);
  const Scenario::IntervalModel* into = base;
  const bool ownBox
      = loops && !loopsFromStart(s, *base) && passes.front().start + shift > 0;
  const bool hosted
      = clipEach || (!m_hosted.empty() && m_hosted.back().second == base);
  bool beside = false;
  for(std::size_t k = 0; k < passes.size(); k++)
  {
    const Pass& p = passes[k];
    const int64_t len = p.end - p.start;
    // Where in the loop the start of the box falls, for each moment of the box
    // to hear what was played there
    const int64_t phase = (((p.start + shift) % len) + len) % len;
    // At the start of the box: the content starts with it. Only a loop is turned.
    const int64_t rotate = ownBox || !loops ? 0 : phase;
    // The clips of the passes share the sound recorded, each from where it starts in it
    const bool whole = clipEach && s.audio;
    const QString file = whole ? t.file
                               : full.absolutePath() + "/" + full.completeBaseName()
                                     + QStringLiteral("-pass%1.").arg(k + 1) + ext;
    bool ok = false;
    if(s.audio)
    {
      ok = whole || writeWavSegment(
          t.file, file, frame_of(p.start - t.startDate) + s.latencyFrames, frame_of(len),
          frame_of(rotate), m_options.audioFormat,
          {tempo, s.audio->meterNumerator.load(), s.audio->meterDenominator.load(),
           double(len) / ossia::quarter_duration<double>, loops});
    }
    else if(s.midi)
    {
      const auto pn = notesOfPass(notes, p, rotate);
      const auto smf = smfOf(pn, 0, len, tempo);
      QFile f{file};
      ok = f.open(QIODevice::WriteOnly)
           && f.write(smf.data(), qint64(smf.size())) == qint64(smf.size());
    }
    else
    {
      const auto pv = valuesOfPass(s.valueEvents, p, rotate);
      const auto json = valueTakeJson(
          pv, 0, len, s.rate, tempo, s.values->meterNumerator.load(),
          s.values->meterDenominator.load());
      QFile f{file};
      ok = f.open(QIODevice::WriteOnly) && f.write(json) == json.size();
    }
    if(!ok)
      continue;

    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(file)});
    if(loops)
    {
      const auto meta = Process::encode_clip_metadata(
          {file.toStdString()}, halp::clip_stretch::automatic, true);
      mime.setData(
          QString::fromUtf8(
              Process::clip_metadata_mime.data(),
              qsizetype(Process::clip_metadata_mime.size())),
          QByteArray::fromStdString(meta));
    }
    auto drops = handlers.getDrop(mime, m_ctx);
    if(drops.empty())
      continue;
    if(!macro)
      macro.emplace(new PlaceTakes, m_ctx);
    score::Dispatcher_T disp{*macro};
    if(clipEach)
    {
      into = hostedBox(s, macro, p.start, len, len);
      if(!into)
      {
        into = base;
        // All of the sound plays there: once is enough
        if(whole && std::exchange(beside, true))
          continue;
      }
    }
    if(ownBox && into == base)
    {
      const Scenario::ProcessModel* scenario{};
      for(auto& proc : base->processes)
        if(auto* sc = qobject_cast<const Scenario::ProcessModel*>(&proc))
        {
          scenario = sc;
          break;
        }
      if(!scenario)
        scenario = qobject_cast<const Scenario::ProcessModel*>(macro->createProcessInNewSlot(
            *base, Metadata<ConcreteKey_k, Scenario::ProcessModel>::get(), {}));
      if(!scenario)
        continue;
      // To the end of the box, or a loop long if it was recorded past it
      const int64_t start = passes.front().start + shift;
      const int64_t end
          = std::max(base->duration.defaultDuration().impl, start + len);
      // After an interval from the scenario's start, which leads to it; under
      // what the scenario has, takes recorded together one under the other
      double y = 0.1;
      for(const auto& st : scenario->states)
        y = std::max(y, st.heightPercentage() + 0.1);
      y = std::min(0.95, y);
      auto& from = macro->createState(*scenario, scenario->startEvent().id(), y);
      auto& wait = macro->createIntervalAfter(*scenario, from.id(), {TimeVal{start}, y});
      into = &macro->createIntervalAfter(*scenario, wait.endState(), {TimeVal{end}, y});
    }
    if(!s.port && !s.fromPort)
      macro->keepValuesAround(*into, {&s.address, 1});
    for(std::size_t di = 0; di < drops.size(); di++)
    {
      auto& d = drops[di];
      // Alternatives share one slot
      Process::ProcessModel* proc{};
      if(loops && !first)
      {
        // Under the passes before it
        proc = createNode(*macro, s, *into, d.creation);
        if(proc)
          macro->addLayerToLastSlot(*into, *proc);
      }
      else
      {
        proc = createTake(*macro, s, *into, d.creation);
      }
      if(!proc)
        continue;
      const bool inClip = clipEach && into != base;
      if(s.port && (!hosted || (clipEach && !inClip)))
        connectToInlet(*macro, *proc, *s.port);
      setupTake(*macro, *proc, d, file);
      // An address's numbers: its automations send to it, one for each number
      // of a vector or a list, in the range the take made
      if(!s.port && !s.fromPort)
        if(auto* autom = qobject_cast<Automation::ProcessModel*>(proc))
        {
          State::AddressAccessor acc
              = drops.size() == 1
                    ? State::AddressAccessor{s.address, {}, s.unit}
                    : State::AddressAccessor{s.address, {uint8_t(di)}, s.unit};
          macro->submit(new Automation::ChangeAddress{
              *autom, Device::FullAddressAccessorSettings{
                          std::move(acc), autom->min(), autom->max()}});
        }
      setTiming(*macro, *proc, tempo, loops);
      if(loops)
      {
        // From the start of its content
        Process::loop_clip(*proc, TimeVal{len}, disp);
        if(proc->startOffset() != TimeVal::zero())
          macro->submit(new Process::SetStartOffset{*proc, TimeVal::zero()});
        // The last pass plays
        if(k + 1 < passes.size())
          macro->submit(new Process::SetProcessMuted{*proc, true});
      }
      else
      {
        macro->submit(new Process::SetLoop{*proc, false});
        // An unstretched sound is offset in seconds of its file
        const int64_t in_file = frame_of(p.start - t.startDate) + s.latencyFrames;
        const int64_t offset
            = (whole ? int64_t(std::llround(double(in_file) / s.rate * flicks_per_second)) : 0)
              - (inClip ? 0 : p.start + shift);
        macro->submit(new Process::SetStartOffset{*proc, TimeVal{offset}});
      }
      t.placed = proc;
      m_placed.push_back(proc);
      placed = true;
      first = false;
    }
  }
  return placed;
}

Scenario::TakeHostList::Found RecordSession::hostOf(const Source& s) const
{
  if(m_options.target != RecordOptions::Target::ThisBox || m_options.takesInto
     || m_options.takesIn || m_options.takesAfter)
    return {};
  const auto& hosts = m_ctx.app.interfaces<Scenario::TakeHostList>();
  if(const auto* process = m_options.takesHost.data())
    return {hosts.of(*process), process};
  if(!(s.port || s.fromPort))
    return {};
  for(const Scenario::IntervalModel* itv = s.box; itv;
      itv = Scenario::closestParentInterval(itv->parent()))
    if(const auto found = hosts.find(*itv, s.type); found.host)
      return found;
  return {};
}

const Scenario::IntervalModel* RecordSession::hostedBox(
    const Source& s, std::optional<Scenario::Command::Macro>& macro, int64_t start,
    int64_t length, int64_t content)
{
  const auto [host, process] = hostOf(s);
  const auto* itv = host ? Scenario::closestParentInterval(process->parent()) : nullptr;
  if(!itv)
    return nullptr;
  const int64_t shift = dateInDocument(*s.box) - dateInDocument(*itv);
  if(!macro)
    macro.emplace(new PlaceTakes, m_ctx);
  const auto* made = host->makeInterval(
      *macro, *process,
      {TimeVal{std::max<int64_t>(0, start + shift)}, TimeVal{length}, TimeVal{content},
       s.name});
  if(made)
  {
    m_hosted.emplace_back(host, made);
    if(qobject_cast<const Process::Inlet*>(s.port.data()))
      if(const std::pair to{process, s.port.data()}; !ossia::contains(m_hostedInlets, to))
        m_hostedInlets.push_back(to);
  }
  return made;
}

int64_t RecordSession::hostedShift(const Source& s, int64_t start) const
{
  const auto process = hostOf(s).process;
  const auto* itv = Scenario::closestParentInterval(process->parent());
  const int64_t shift = dateInDocument(*s.box) - dateInDocument(*itv);
  return std::min<int64_t>(0, start + shift) - start;
}

const Scenario::IntervalModel* RecordSession::takesBox(Scenario::Command::Macro& macro)
{
  if(m_options.takesInto)
    return m_options.takesInto;
  if(m_takesBox)
    return m_takesBox;
  // What was recorded, in a scenario's time
  const auto recordedIn = [&](const Scenario::ProcessModel& scenario) {
    const auto* parent = Scenario::closestParentInterval(&scenario);
    const int64_t origin = parent ? dateInDocument(*parent) : 0;
    constexpr int64_t none = std::numeric_limits<int64_t>::lowest();
    int64_t start = std::numeric_limits<int64_t>::max(), end = none;
    for(auto& s : m_sources)
    {
      if(!s->box)
        continue;
      const auto* t = s->take();
      const int64_t b = t ? int64_t(t->startDate) : none;
      const int64_t e = t ? int64_t(t->endDate) : none;
      if(b == none || e == none)
        continue;
      start = std::min(start, dateInDocument(*s->box) + b - origin);
      end = std::max(end, dateInDocument(*s->box) + e - origin);
    }
    return std::pair{start, end};
  };
  // Where the menu was opened: for ports, the options; for addresses, the
  // point or the state they are recorded at
  const Scenario::ProcessModel* in = m_options.takesIn.data();
  const Scenario::StateModel* state = m_options.takesAfter.data();
  double y = m_options.takesY;
  if(!in && !state && m_scenario && !m_intoBox)
  {
    if(m_afterState)
      state = m_afterState.data();
    else
    {
      in = m_scenario.data();
      y = m_point.y;
    }
  }
  if(auto* scenario = in)
  {
    // A new box where it was recorded, at the height the menu was opened at
    const auto [start, end] = recordedIn(*scenario);
    if(end <= start)
      return nullptr;
    m_takesBox = &createLinkedBox(
        macro, *scenario, TimeVal{std::max<int64_t>(0, start)}, TimeVal{end}, y);
    m_placedBox = m_takesBox->id();
    if(!m_scenario)
      m_scenario = scenario;
    return m_takesBox;
  }
  if(!state)
    return nullptr;
  auto* scenario = qobject_cast<const Scenario::ProcessModel*>(state->parent());
  if(!scenario)
    return nullptr;
  auto ev = scenario->events.find(state->eventId());
  if(ev == scenario->events.end())
    return nullptr;

  // Up to the end of the last take, in the scenario's time
  const auto* parent = Scenario::closestParentInterval(scenario);
  const int64_t origin = parent ? dateInDocument(*parent) : 0;
  int64_t end = std::numeric_limits<int64_t>::lowest();
  for(auto& s : m_sources)
  {
    if(!s->box)
      continue;
    const auto* t = s->take();
    const int64_t e = t ? int64_t(t->endDate) : std::numeric_limits<int64_t>::lowest();
    if(e != std::numeric_limits<int64_t>::lowest())
      end = std::max(end, dateInDocument(*s->box) + e - origin);
  }
  if(end <= ev->date().impl)
    return nullptr;

  // From the state, or from a new one of its event under its states
  const Scenario::StateModel* first = state;
  if(state->nextInterval())
    first = &macro.createState(*scenario, ev->id(), heightAfter(*scenario, *state));
  m_takesBox = &macro.createIntervalAfter(
      *scenario, first->id(), {TimeVal{end}, first->heightPercentage()});
  m_placedBox = m_takesBox->id();
  if(!m_scenario)
    m_scenario = scenario;
  return m_takesBox;
}

bool RecordSession::placeInHost(
    Scenario::Command::Macro& macro, std::vector<AddressTake>& takes,
    std::vector<FileTake>& files)
{
  const auto* process = m_options.takesHost.data();
  const auto* host = m_ctx.app.interfaces<Scenario::TakeHostList>().of(*process);
  if(!host)
    return false;
  int64_t start = std::numeric_limits<int64_t>::max();
  int64_t end = std::numeric_limits<int64_t>::lowest();
  const auto cover = [&](const auto& take) {
    start = std::min(start, take.startDate);
    end = std::max(end, take.endDate);
  };
  std::ranges::for_each(takes, cover);
  std::ranges::for_each(files, cover);
  start = std::max<int64_t>(start, 0);
  if(end <= start)
    return false;

  const TimeVal length{end - start};
  const auto* itv = host->makeInterval(
      macro, *process,
      {TimeVal{start}, length, length,
       m_sources.size() == 1 ? m_sources.front()->name : QString{}});
  if(!itv)
    return false;
  m_hosted.emplace_back(host, itv);
  for(auto& t : takes)
  {
    t.startDate -= start;
    t.endDate -= start;
    for(auto& e : t.events)
      e.date -= start;
  }
  for(auto& f : files)
  {
    f.startDate -= start;
    f.endDate -= start;
  }
  return placeAddressTakesInBox(macro, *itv, takes, m_placement, m_curves, files);
}

void RecordSession::showPlaced() const
{
  const auto view
      = score::IDocument::get<Scenario::ScenarioDocumentPresenter>(m_ctx.document);
  if(!view)
    return;

  std::vector<Scenario::RevealedPlace> places;
  // A box or a clip made for them is seen whole
  const auto addBox = [&](const Scenario::IntervalModel& box) {
    places.push_back({&box, nullptr, TimeVal::zero(), box.duration.defaultDuration()});
  };
  const auto wasThere = [&](const Scenario::IntervalModel* box) {
    return box == m_intoBox || box == m_options.takesInto
           || ossia::any_of(m_sources, [=](const auto& s) { return s->box == box; });
  };
  const auto add = [&](const Process::ProcessModel& process) {
    const auto box = qobject_cast<const Scenario::IntervalModel*>(process.parent());
    if(!box)
      return;
    if(!wasThere(box))
      return addBox(*box);
    if(process.loops())
    {
      places.push_back({box, &process, TimeVal::zero(), process.loopDuration()});
      return;
    }
    auto start = std::numeric_limits<int64_t>::max();
    auto end = std::numeric_limits<int64_t>::lowest();
    for(const auto& t : m_takes)
      if(t.box == box && (!t.placed || t.placed == &process))
      {
        start = std::min(start, t.startDate);
        end = std::max(end, t.endDate);
      }
    if(end <= start)
      return;
    if(m_options.placement == RecordOptions::Placement::AtStart
       && m_options.target != RecordOptions::Target::Into)
      end -= std::exchange(start, 0);
    places.push_back({box, &process, TimeVal{start}, TimeVal{end}});
  };

  for(const auto& process : m_placed)
    if(process)
      add(*process);
  for(const auto& t : m_takes)
    if(t.placed && !ossia::contains(m_placed, t.placed))
      add(*t.placed);
  if(m_intoBox && !m_options.takesHost)
    for(const auto& process : m_intoBox->processes)
      if(!ossia::contains(m_hadProcesses, process.id())
         && !ossia::contains(m_placed, &process))
        add(process);
  for(const auto& box : m_madeForHosts)
    if(box)
      addBox(*box);
  if(const auto box = placedBox(); box && !wasThere(box))
    addBox(*box);
  if(places.empty())
    return;
  // Once what was made is laid out
  QTimer::singleShot(
      0, view, [view, places = std::move(places)] { view->reveal(places); });
}

void RecordSession::place()
{
  m_hadProcesses.clear();
  if(m_intoBox)
    for(const auto& process : m_intoBox->processes)
      m_hadProcesses.push_back(process.id());
  m_takesBox = nullptr;
  m_takes.clear();
  const auto& handlers = m_ctx.app.interfaces<Process::ProcessDropHandlerList>();
  std::optional<Scenario::Command::Macro> macro;
  bool placed_any = false;

  for(auto& s : m_sources)
  {
    // Addresses are placed by placeAddressTakes; their sounds, their notes
    // and the automations of their numbers in passes or loops of bars, as
    // those of ports
    std::vector<ValueTake::Event> numbers;
    if(!s->fromPort && s->box && s->values && s->type == Process::PortType::Message
       && m_placement == AddressPlacement::Automations && inPasses())
      numbers = addressValues(*s);
    const bool numbersInPasses = !numbers.empty() && numericComponents(numbers) > 0;
    if(!s->fromPort && !(s->box && (s->audio || s->midi) && inPasses()) && !numbersInPasses)
      continue;
    if(numbersInPasses)
      s->valueEvents = std::move(numbers);
    s->placedAsPort = true;
    Take t;
    t.box = s->box;
    t.midi = bool(s->midi);
    t.values = bool(s->values);
    if(s->audio)
    {
      if(s->file.isEmpty() || s->wav.frames() == 0)
        continue;
      t.file = s->file;
      t.startDate = s->audio->startDate;
      t.endDate = s->audio->endDate;
    }
    else if(s->type == Process::PortType::Texture)
    {
#if SCORE_RECORDING_TEXTURES
      if(!s->video || s->video->frames() == 0 || !QFile::exists(s->file))
        continue;
      t.file = s->file;
      t.startDate = s->values->startDate;
      t.endDate = s->values->endDate;
#else
      continue;
#endif
    }
    else if(s->values)
    {
      if(s->valueEvents.empty())
        continue;
      t.startDate = s->values->startDate;
      t.endDate = s->values->endDate;
      t.file = newTakeFile(Process::takesFolder(m_ctx), s->prefix, QStringLiteral("values"));
      const auto json = valueTakeJson(
          s->valueEvents, t.startDate, t.endDate, s->rate, s->values->tempo.load(),
          s->values->meterNumerator.load(), s->values->meterDenominator.load());
      QFile f{t.file};
      if(!f.open(QIODevice::WriteOnly) || f.write(json) != json.size())
        continue;

      // Into an automation: its curve over the span becomes the values
      if(m_options.target == RecordOptions::Target::Into)
      {
        if(auto* into = qobject_cast<const Automation::ProcessModel*>(m_options.into.data()))
        {
          const auto& acc = into->address().qualifiers.get().accessors;
          const int component = acc.empty() ? 0 : acc.front();
          auto c = m_options.touch
                       ? spliceCurve(
                             *into, s->valueEvents, component,
                             touchedSpans(
                                 s->valueEvents, t.startDate, t.endDate,
                                 m_options.touchRelease),
                             m_curves)
                       : spliceCurve(
                             *into, s->valueEvents, component, t.startDate, t.endDate,
                             m_curves);
          if(c)
          {
            if(!macro)
              macro.emplace(new PlaceTakes, m_ctx);
            auto& autom = const_cast<Automation::ProcessModel&>(*into);
            if(auto* box = qobject_cast<const Scenario::IntervalModel*>(autom.parent()))
              macro->keepValuesAround(*box, {&autom.address().address, 1});
            macro->submit(new Automation::SetMin{autom, c->min});
            macro->submit(new Automation::SetMax{autom, c->max});
            macro->submit(new Curve::UpdateCurve{autom.curve(), std::move(c->segments)});
            t.placed = &autom;
            placed_any = true;
          }
        }
        m_takes.push_back(std::move(t));
        continue;
      }
    }
    else
    {
      if(s->events.empty())
        continue;
      t.startDate = s->midi->startDate;
      t.endDate = s->midi->endDate;
      auto notes = notesOf(s->events, t.endDate);
      quantizeNotes(notes, m_options.midiQuantize);
      if(notes.empty())
        continue;
      t.file = newTakeFile(Process::takesFolder(m_ctx), s->prefix, QStringLiteral("mid"));
      const auto smf
          = smfOf(notes, t.startDate, t.endDate - t.startDate, s->midi->tempo.load());
      QFile f{t.file};
      if(!f.open(QIODevice::WriteOnly)
         || f.write(smf.data(), qint64(smf.size())) != qint64(smf.size()))
        continue;

      // Into a piano roll: its notes change, the file stays in Takes
      if(m_options.target == RecordOptions::Target::Into)
      {
        if(auto* into = qobject_cast<const Midi::ProcessModel*>(m_options.into.data()))
        {
          auto od = overdubNotes(*into, notes, t.startDate, t.endDate, m_options.replace);
          if(!macro)
            macro.emplace(new PlaceTakes, m_ctx);
          if(!od.remove.empty())
            macro->submit(new Midi::RemoveNotes{*into, od.remove});
          if(!od.add.empty())
            macro->submit(new Midi::AddNotes{*into, od.add});
          t.placed = const_cast<Midi::ProcessModel*>(into);
          placed_any = true;
        }
        m_takes.push_back(std::move(t));
        continue;
      }
    }

    // Passes: a file and a process for each
    const bool fixed_loop = m_options.passes == RecordOptions::Passes::One
                            && m_options.loopFixedLength && m_options.lengthBars > 0.
                            && m_options.target == RecordOptions::Target::ThisBox;
    if((m_options.passes != RecordOptions::Passes::One || fixed_loop) && s->box
       && m_options.target != RecordOptions::Target::FileOnly
       && s->type != Process::PortType::Texture)
    {
      const double bars = fixed_loop ? m_options.lengthBars : m_options.passBars;
      if(placePasses(*s, t, macro, bars, fixed_loop))
        placed_any = true;
      // Capture keeps the loops cut from what played, not all of it (the
      // sound's file is removed once closed, in finish())
      if(m_options.capture && !s->audio)
        QFile::remove(t.file);
      m_takes.push_back(std::move(t));
      continue;
    }

    if((m_options.target == RecordOptions::Target::ThisBox
        || m_options.target == RecordOptions::Target::Into)
       && s->box)
    {
      QMimeData mime;
      mime.setUrls({QUrl::fromLocalFile(t.file)});
      auto drops = handlers.getDrop(mime, m_ctx);
      if(!drops.empty())
      {
        if(!macro)
          macro.emplace(new PlaceTakes, m_ctx);
        // The box the menu was opened on, or a new one after its state: the
        // take is dated there as it was where it played
        const Scenario::IntervalModel* dest = s->box;
        const auto* hosted = hostedBox(
            *s, macro, t.startDate, t.endDate - t.startDate, t.endDate - t.startDate);
        if(hosted)
          dest = hosted;
        else if(m_options.target == RecordOptions::Target::ThisBox)
          if(auto* other = takesBox(*macro))
            dest = other;
        const int64_t shift = hosted ? hostedShift(*s, t.startDate)
                                     : shiftTo(*s, *dest, m_options);
        t.startDate += shift;
        t.endDate += shift;
        t.box = const_cast<Scenario::IntervalModel*>(dest);
        for(auto& d : drops)
        {
          auto* p = createTake(*macro, *s, *dest, d.creation);
          if(!p)
            continue;
          setupTake(*macro, *p, d, t.file);
          if(s->port && (m_hosted.empty() || m_hosted.back().second != dest))
            connectToInlet(*macro, *p, *s->port);
          if(s->audio)
            setTiming(*macro, *p, s->audio->tempo.load(), false);
          // The take starts where the recording started in the box, or with
          // the box; played late by the sound card, earlier by as much
          macro->submit(new Process::SetLoop{*p, false});
          const int64_t from
              = m_options.placement == RecordOptions::Placement::AtStart ? 0 : t.startDate;
          macro->submit(new Process::SetStartOffset{
              *p, TimeVal{-(from - s->latencyFlicks())}});
          t.placed = p;
          m_placed.push_back(p);
          placed_any = true;
        }
      }
    }
    m_takes.push_back(std::move(t));
  }

  // What was recorded is heard from its takes now
  if(m_options.muteSource && placed_any && macro)
  {
    std::vector<const Process::ProcessModel*> sources;
    // The takes now feed the inlets they were recorded from too: they play
    const auto isTake = [&](const Process::ProcessModel* proc) {
      return ossia::any_of(m_placed, [=](const auto& t) { return t == proc; });
    };
    const auto add = [&](const Process::ProcessModel* proc) {
      if(proc && !proc->muted() && !isTake(proc) && !ossia::contains(sources, proc))
        sources.push_back(proc);
    };
    for(auto& s : m_sources)
    {
      if(!s->port)
        continue;
      // An inlet's take plays into it: what fed it is muted, not the process
      if(qobject_cast<const Process::Inlet*>(s->port.data()))
      {
        for(const auto& path : s->port->cables())
          if(auto* cable = path.try_find(m_ctx))
            if(auto* src = cable->source().try_find(m_ctx))
              add(Process::parentProcess(src));
      }
      else
      {
        add(Process::parentProcess(s->port.data()));
      }
    }
    for(auto* proc : sources)
      macro->submit(new Process::SetProcessMuted{*proc, true});
  }

  if(hasAddresses() && (m_scenario || m_intoBox))
  {
    std::vector<AddressTake> takes;
    std::vector<FileTake> files;
    for(auto& s : m_sources)
    {
      if(s->port || s->placedAsPort)
        continue;
      // A MIDI device: its notes as a MIDI file, in the same box
      if(s->midi)
      {
        auto notes = notesOf(s->events, s->midi->endDate);
        quantizeNotes(notes, m_options.midiQuantize);
        if(notes.empty())
          continue;
        FileTake f;
        f.startDate = s->midi->startDate;
        f.endDate = s->midi->endDate;
        f.file = newTakeFile(Process::takesFolder(m_ctx), s->prefix, QStringLiteral("mid"));
        const auto smf
            = smfOf(notes, f.startDate, f.endDate - f.startDate, s->midi->tempo.load());
        QFile out{f.file};
        if(!out.open(QIODevice::WriteOnly)
           || out.write(smf.data(), qint64(smf.size())) != qint64(smf.size()))
          continue;
        out.close();
        Take r;
        r.box = s->box;
        r.midi = true;
        r.file = f.file;
        r.startDate = f.startDate;
        r.endDate = f.endDate;
        m_takes.push_back(r);
        files.push_back(std::move(f));
        continue;
      }
      // An audio or texture input: its file, in the same box
      if(s->type == Process::PortType::Audio || s->type == Process::PortType::Texture)
      {
        FileTake f;
        if(s->audio)
        {
          if(s->file.isEmpty() || s->wav.frames() == 0)
            continue;
          f.startDate = s->audio->startDate - s->latencyFlicks();
          f.endDate = s->audio->endDate - s->latencyFlicks();
        }
        else
        {
#if SCORE_RECORDING_TEXTURES
          if(!s->video || s->video->frames() == 0 || !QFile::exists(s->file))
            continue;
          f.startDate = s->values->startDate;
          f.endDate = s->values->endDate;
#else
          continue;
#endif
        }
        f.file = s->file;
        Take r;
        r.box = s->box;
        r.file = f.file;
        // When it recorded, as for a port: the file is placed earlier by the
        // latency of the sound card
        r.startDate = f.startDate + (s->audio ? s->latencyFlicks() : 0);
        r.endDate = f.endDate + (s->audio ? s->latencyFlicks() : 0);
        m_takes.push_back(r);
        files.push_back(std::move(f));
        continue;
      }
      AddressTake t;
      t.address = s->address;
      t.unit = s->unit;
      t.startDate = s->values->startDate;
      t.endDate = s->values->endDate;
      t.events = addressValues(*s);
      if(t.events.empty())
        continue;
      Take r;
      r.box = s->box;
      r.values = true;
      r.startDate = t.startDate;
      r.endDate = t.endDate;
      // Only the file: the values, as a port's value take
      if(m_options.target == RecordOptions::Target::FileOnly)
      {
        r.file = newTakeFile(
            Process::takesFolder(m_ctx), s->prefix, QStringLiteral("values"));
        const auto json = valueTakeJson(
            t.events, t.startDate, t.endDate, s->rate, s->values->tempo.load(),
            s->values->meterNumerator.load(), s->values->meterDenominator.load());
        QFile f{r.file};
        if(!f.open(QIODevice::WriteOnly) || f.write(json) != json.size())
        {
          m_warnings.push_back(tr("%1 could not be written").arg(r.file));
          continue;
        }
      }
      m_takes.push_back(r);
      takes.push_back(std::move(t));
    }
    // Only the files: written, not placed
    if(m_options.target == RecordOptions::Target::FileOnly)
    {
      takes.clear();
      files.clear();
    }
    if(!takes.empty() || !files.empty())
    {
      if(!macro)
        macro.emplace(new PlaceTakes, m_ctx);
      if(m_intoBox && m_options.takesHost)
      {
        if(placeInHost(*macro, takes, files))
          placed_any = true;
      }
      else if(m_intoBox)
      {
        if(placeAddressTakesInBox(
               *macro, *m_intoBox, takes, m_placement, m_curves, files,
               m_options.nodePosition,
               m_options.placement == RecordOptions::Placement::AtStart))
          placed_any = true;
      }
      else if(auto* box
              = m_afterState
                    ? placeAddressTakesAfter(
                          *macro, *m_scenario, *m_afterState, takes, m_placement,
                          m_curves, files)
                    : placeAddressTakes(
                          *macro, *m_scenario, m_point.y, takes, m_placement, m_curves,
                          files))
      {
        m_placedBox = box->id();
        placed_any = true;
      }
    }
  }

  const auto hosted = std::exchange(m_hosted, {});
  const auto inlets = std::exchange(m_hostedInlets, {});
  if(macro && placed_any)
  {
    for(const auto& [host, interval] : hosted)
    {
      host->filled(*macro, *interval);
      m_madeForHosts.emplace_back(interval);
    }
    for(const auto& [process, inlet] : inlets)
      connectToInlet(*macro, *process, *inlet);
    macro->commit();
  }
}
}
