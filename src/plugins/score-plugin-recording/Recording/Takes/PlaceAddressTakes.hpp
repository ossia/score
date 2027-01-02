#pragma once
#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/TimeValue.hpp>

#include <State/Address.hpp>
#include <State/Unit.hpp>

#include <QPointF>
#include <QSizeF>
#include <QString>

#include <optional>

#include <Recording/Engine/ValueRecorder.hpp>
#include <Recording/Takes/RecordedCurves.hpp>

#include <score_plugin_recording_export.h>

#include <vector>

namespace Process
{
class ProcessModel;
}
namespace Scenario
{
class StateModel;
class IntervalModel;
class ProcessModel;
namespace Command
{
class Macro;
}
}

namespace Recording
{
//! Room a take's node takes in the node view
constexpr QSizeF takeNodeSize{320., 160.};

//! The first place from `wanted` down where a take's node, its title included,
//! covers no node of the box but `ignore`
SCORE_PLUGIN_RECORDING_EXPORT
QPointF freeNodePosition(
    const Scenario::IntervalModel& box, QPointF wanted, QSizeF size = takeNodeSize,
    const Process::ProcessModel* ignore = nullptr);

//! Where a take's node goes when no place was asked: in a column from the
//! top left of the box's nodes, under them, one take under the other
SCORE_PLUGIN_RECORDING_EXPORT
QPointF takeNodePosition(
    const Scenario::IntervalModel& box, std::optional<QPointF> asked = {});

//! The highest simplification ratio of the settings: as close as can be
inline constexpr double maxSimplificationRatio = 10000.;

//! What was recorded of an address, dated in the scenario it is placed in
struct AddressTake
{
  State::Address address;
  State::Unit unit;
  std::vector<ValueTake::Event> events;
  int64_t startDate{};
  int64_t endDate{};
};

//! A take written to a file (an audio or a texture input), dated in the
//! scenario it is placed in
struct FileTake
{
  QString file;
  int64_t startDate{};
  int64_t endDate{};
};

//! What the drop of the file of a take does to the new process `take`. The box
//! that it is in keeps its length.
void setupTake(
    Scenario::Command::Macro& macro, Process::ProcessModel& take,
    const Process::ProcessDropHandler::ProcessDrop& drop, const QString& file);

enum class AddressPlacement
{
  //! An automation for every number of the addresses; the values an
  //! automation cannot play (strings, impulses...) as messages
  Automations,
  //! One process which sends every value at its date
  Messages
};

//! The height of a new box after `state`: its own, or under the states of its
//! event when something follows it
double heightAfter(const Scenario::ProcessModel& scenario, const Scenario::StateModel& state);

/**
 * A new box that playing `scenario` gets to, as that of a dropped process:
 * after the state before `start` that is the nearest in time, from a new state
 * of its event. What is there does not move.
 */
SCORE_PLUGIN_RECORDING_EXPORT
Scenario::IntervalModel& createLinkedBox(
    Scenario::Command::Macro& macro, const Scenario::ProcessModel& scenario,
    TimeVal start, TimeVal end, double y);

/**
 * Places takes of addresses in a new box of `scenario`, from the first take's
 * start to the last one's end, at height `y`: the "Record automations / messages
 * from here" entries. Everything goes through `macro`; nothing when no take
 * has a value.
 */
SCORE_PLUGIN_RECORDING_EXPORT
Scenario::IntervalModel* placeAddressTakes(
    Scenario::Command::Macro& macro, const Scenario::ProcessModel& scenario, double y,
    const std::vector<AddressTake>& takes, AddressPlacement placement,
    CurveOptions curves, const std::vector<FileTake>& files = {});

/**
 * Places takes of addresses in a new box after `state`, from its date to the
 * end of the last take: the box follows the state when nothing does yet, else
 * starts from a new state of its event. The takes are dated in the
 * scenario's time.
 */
SCORE_PLUGIN_RECORDING_EXPORT
Scenario::IntervalModel* placeAddressTakesAfter(
    Scenario::Command::Macro& macro, const Scenario::ProcessModel& scenario,
    const Scenario::StateModel& state, const std::vector<AddressTake>& takes,
    AddressPlacement placement, CurveOptions curves,
    const std::vector<FileTake>& files = {});

/**
 * The same in a box that is there, whose time the takes are dated in: their
 * processes start where the takes started (a negative start offset), or with
 * the box when `atStart` (the takes keeping their dates from one another),
 * and play the takes' last values up to the end of the box. False when no
 * take has a value.
 */
SCORE_PLUGIN_RECORDING_EXPORT
bool placeAddressTakesInBox(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& box,
    const std::vector<AddressTake>& takes, AddressPlacement placement,
    CurveOptions curves, const std::vector<FileTake>& files = {},
    std::optional<QPointF> nodePosition = {}, bool atStart = false);
}
