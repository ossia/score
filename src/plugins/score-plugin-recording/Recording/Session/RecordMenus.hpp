#pragma once
#include <score/selection/Selection.hpp>
#include <Recording/Session/RecordOptions.hpp>
#include <score_plugin_recording_export.h>

#include <Scenario/Palette/ScenarioPoint.hpp>
#include <State/Address.hpp>

#include <QPointF>
#include <QString>

#include <functional>
#include <optional>
#include <vector>

class QMenu;
namespace score
{
struct ApplicationContext;
struct DocumentContext;
}
namespace Process
{
class ProcessModel;
}
namespace Scenario
{
class StateModel;
class IntervalModel;
class ProcessModel;
class ScenarioPresenter;
}
namespace Recording
{
class ApplicationPlugin;

//! What the sources of a menu can do
struct RecordMenuSources
{
  //! MIDI or values: they can wait for their first note or value
  bool events{true};
  //! MIDI: "first note" rather than "first value"
  bool notes{false};
  //! Passes of a number of bars (not for video, one file)
  bool passes{true};
  //! One take of a number of bars placed as a loop (not for video)
  bool loops{true};
  //! The menu was opened at a date: a stopped playback always starts there,
  //! whatever Play from here says
  bool playsHere{false};
  //! The takes go in a new box made for them, from where they were played:
  //! where played and at its start are the same
  bool ownBox{false};
};

//! Where the takes of addresses go: into a box, or into a new box of a
//! scenario at a point
struct RecordMenuTarget
{
  Scenario::IntervalModel* box{};
  //! A process of `box` which can hold takes, opened at the date of `point`
  const Process::ProcessModel* host{};
  //! A new box after this state of `scenario`
  const Scenario::StateModel* after{};
  Scenario::ProcessModel* scenario{};
  Scenario::Point point{};
  //! `point` is where the menu was opened: a stopped playback starts there
  bool dated{};
  //! In the node view of `box`: where the take's node goes
  std::optional<QPointF> nodePosition;
  //! What is recorded, when opening the menu changed what is selected
  std::optional<Selection> selection;
};

//! A process a take can go into, instead of a new one
struct RecordInto
{
  QString label;
  QString tip;
  //! A new take: false for a process whose content the take changes, which
  //! is neither placed as a loop nor in passes
  bool newTake{true};
  //! What it makes can be in passes or a loop: not the states of a scenario,
  //! placed as long as they were recorded
  bool loops{true};
};

/**
 * The choices of a Record menu, the same for every place a recording starts
 * from (a port, a cable, the explorer, a node view): start buttons that record
 * at once (now, on the next beat or bar, on the first note or value, when
 * playback starts), and toggles that stay as set (count in, play from here,
 * mute the source, the length in bars, one take as a loop or passes). The
 * toggles are the Recording settings, which the Record button follows too.
 * Every row is in every menu, greyed out where it cannot apply. `intos`: what
 * the take can go into, the first one chosen; `record` gets the options and
 * the index chosen in it. `root` is the menu closed when recording starts.
 * `section` tells the choices of a menu apart when it has several.
 */
void addRecordChoices(
    QMenu& sub, QMenu& root, ApplicationPlugin& plug,
    std::function<void(RecordOptions, int)> record, RecordMenuSources sources,
    std::vector<RecordInto> intos = {}, const QString& section = {});

/**
 * What a menu opened at `scenePoint` in a scenario records into: the box
 * there; after the state there, or the first one of the event or time sync
 * there; else a new box at that point. Whatever is selected.
 */
SCORE_PLUGIN_RECORDING_EXPORT
RecordMenuTarget targetAt(const Scenario::ScenarioPresenter& pres, QPointF scenePoint);

/**
 * How the metronome and the count-in click, in `menu`: whether they play, the
 * count-in's length in bars (a "Count-in length" submenu), the sound, the
 * volume and the accent of the first beat. They change
 * the Recording settings, and with them every recording counted in.
 */
SCORE_PLUGIN_RECORDING_EXPORT
void addCountInEntries(QMenu& menu, const score::ApplicationContext& ctx);

/**
 * The Record menu of every background a recording starts from: a scenario, a
 * node view, the device explorer. The same entries everywhere: the selected
 * (or armed) processes, the addresses selected in the explorer, each with the
 * timing entries, and Capture. Stop recording instead while one runs.
 */
SCORE_PLUGIN_RECORDING_EXPORT
void addRecordEntries(
    QMenu& menu, ApplicationPlugin& plug, const score::DocumentContext& ctx,
    RecordMenuTarget target);
}
