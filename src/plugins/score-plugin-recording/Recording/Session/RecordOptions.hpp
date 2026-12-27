#pragma once
#include <ossia/detail/flicks.hpp>
#include <Recording/Takes/WavStreamWriter.hpp>

#include <QPointer>
#include <QPointF>
#include <score_plugin_recording_export.h>
#include <QSize>

#include <Process/TimeValue.hpp>

#include <optional>

#include <cstddef>
#include <cstdint>

namespace Process
{
class ProcessModel;
}
namespace Scenario
{
class IntervalModel;
class StateModel;
class ProcessModel;
}
namespace Recording
{
//! The memory the values of a session's addresses and message ports share
//! by default, between two drains of its writer (see valueTakeCapacity)
inline constexpr std::size_t defaultValueMemory = std::size_t(64) << 20;

//! How a video take is encoded
struct VideoSettings
{
  //! The FFmpeg output device's settings (JSON): its size, rate, muxer,
  //! encoder, pixel format and options. Empty: the first built-in preset.
  QString encoder;

  //! The file extension of the codec's container
  SCORE_PLUGIN_RECORDING_EXPORT QString extension() const;
};

//! How a recording session starts, stops, writes and places its takes.
struct RecordOptions
{
  enum class Start
  {
    //! At once; playback is started if it does not play
    Now,
    //! When the user starts playback
    OnPlay,
    //! On the first message (MIDI); audio starts at once
    FirstEvent
  };
  enum class Target
  {
    //! A new process in the box the source plays in
    ThisBox,
    //! Only the file, in Takes, and nothing placed: for what measures the
    //! takes, not offered in the interface
    FileOnly,
    //! Into an existing process of the box: `into`
    Into
  };

  Start start{Start::Now};
  //! Grid of the start, as a token_request quantification rate: 0 at once,
  //! 1 on the next bar, 4 on the next quarter note.
  double startRate{0.};
  //! Model duration after which the take stops by itself; 0 until stopped.
  int64_t length{0};
  //! Bars after which the take stops by itself, counted in the box's musical
  //! time from where it starts; 0: none. Takes precedence over `length`.
  double lengthBars{0.};
  //! A take of a length in bars is placed as a loop of that length
  bool loopFixedLength{true};
  //! Where a new take starts in the box it goes in
  enum class Placement
  {
    //! At the date it was played: a take placed while playing is heard when
    //! playback comes back there
    WherePlayed,
    //! With the box: a one-shot take from the start of its content, a loop
    //! in time, its content turned so that each moment of the box hears what
    //! was played there
    AtStart
  };
  Placement placement{Placement::WherePlayed};
  //! MIDI takes: the start of each note moves to the nearest multiple of
  //! this many quarter notes in the box; 0: as played
  double midiQuantize{0.};
  //! Video takes
  VideoSettings video;

  //! Where the takes' nodes go in the node view: where the menu was opened;
  //! none, where a new process goes
  std::optional<QPointF> nodePosition;
  //! The metronome clicks the box's beats on the cue output while the takes
  //! wait for their start (with a start on the next bar: a count-in)
  bool countIn{false};
  //! How the count-in clicks
  struct Click
  {
    //! Media::Metro::sound_kind
    int sound{0};
    //! 0 - 1
    float volume{1.f};
    //! The first beat of a bar louder
    bool accent{true};
    //! Whole bars clicked at least before the take starts
    int bars{1};
  } click;
  //! When a take is placed, the process it was recorded from is muted in the
  //! same step, so that the take is not heard twice
  bool muteSource{false};
  //! Started while stopped: playback starts from the box recorded into
  bool playFromHere{false};
  WavStreamWriter::Format audioFormat{WavStreamWriter::Format::Float32};
  Target target{Target::ThisBox};

  //! How a take recorded over several passes of the same length is kept
  enum class Passes
  {
    //! One take, however long
    One,
    //! Each pass a loop of the box, in one slot: the last plays, the others
    //! are muted, to be chosen from
    Alternatives,
    //! Each pass where it was recorded
    SideBySide,
    //! Only the last pass, as a loop
    LastOnly
  };
  Passes passes{Passes::One};
  //! The length of a pass, in bars of the box
  double passBars{1.};

  //! Target::Into: the piano roll a MIDI take, or the automation a value take
  //! is recorded into
  QPointer<const Process::ProcessModel> into;

  //! Target::ThisBox: the takes of ports go into this box instead of the one
  //! their process plays in, at the same time in the document
  QPointer<const Scenario::IntervalModel> takesInto;
  //! Target::ThisBox: they go into a new box after this state instead
  QPointer<const Scenario::StateModel> takesAfter;
  //! Target::ThisBox: they go into a new box of this scenario instead, at the
  //! height `takesY` (0 to 1), over what was recorded
  QPointer<const Scenario::ProcessModel> takesIn;
  double takesY{0.5};
  //! Target::ThisBox: they go in this process, which can hold takes
  //! (Scenario::TakeHost), whether or not it is armed
  QPointer<const Process::ProcessModel> takesHost;
  //! With `takesIn` or `takesHost`: the date, in that scenario or in the
  //! interval of that process, the menu was opened at
  TimeVal takesDate{};
  //! Target::Into: the notes it had over the span recorded are removed first;
  //! else the take's notes are added to them
  bool replace{false};
  //! Target::Into an automation: its curve is replaced only where values
  //! came, each time until `touchRelease` (flicks) after the last one; it plays
  //! meanwhile. Else (latch) from the first value to the end, silent meanwhile.
  bool touch{false};

  //! Free space the disk of the Takes folder needs for a recording to start;
  //! it stops, its takes kept, when less than a quarter of it is left
  int64_t minFreeBytes{int64_t(512) << 20};

  //! Kept in the background while playing: capture() places the last
  //! passBars whole bars of it as loops, else nothing is kept
  bool capture{false};

  //! Sound card inputs reach score late: their audio takes are moved this
  //! much earlier, plus the latency the driver reports when engineLatency
  int inputLatencyMs{0};
  //! Audio takes keep this many channels of their source at most
  int maxChannels{64};
  bool engineLatency{false};
  int64_t touchRelease{ossia::quarter_duration<int64_t>};
  //! Bytes the queues of the values recorded share, allocated when the
  //! session starts; each source keeps at least valueTakeMinCapacity values
  std::size_t valueMemory{defaultValueMemory};
};
}
