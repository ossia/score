#pragma once
#include <Process/TimeValue.hpp>

#include <State/Address.hpp>
#include <State/Message.hpp>
#include <State/Unit.hpp>

#include <QPointF>
#include <QSizeF>
#include <QString>

#include <ossia/detail/flat_map.hpp>

#include <optional>
#include <span>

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

//! What was recorded of an address, dated in the scenario it is placed in
//! The highest simplification ratio of the settings: as close as can be
inline constexpr double maxSimplificationRatio = 10000.;

//! Messages by date, the dates in order
using MessagesByDate = ossia::flat_map<int64_t, State::MessageList>;

/**
 * Messages recorded at distinct dates (box dates, from 0), merged as the
 * simplification of curves says: at most `simplificationRatio` states a second,
 * what comes in one going in the state at its start with the latest value of
 * each address. Kept as they came at the highest ratio, or not simplified.
 */
SCORE_PLUGIN_RECORDING_EXPORT
MessagesByDate mergeMessages(MessagesByDate by_date, CurveOptions curves);

struct AddressTake
{
  State::Address address;
  State::Unit unit;
  std::vector<ValueTake::Event> events;
  int64_t startDate{};
  int64_t endDate{};
};

//! The values of the takes by date from `start` (what came before at 0); at
//! a date, in the order of the takes, then of their values
SCORE_PLUGIN_RECORDING_TEST_EXPORT
MessagesByDate messagesByDate(std::span<const AddressTake* const> takes, int64_t start);

//! A take written to a file (an audio or a texture input), dated in the
//! scenario it is placed in
struct FileTake
{
  QString file;
  int64_t startDate{};
  int64_t endDate{};
};

enum class AddressPlacement
{
  //! An automation for every number of the addresses; the values an
  //! automation cannot play (strings, impulses...) as messages
  Automations,
  //! A scenario whose states send the values, each at its date
  Messages
};

//! The height of a new box after `state`: its own, or under the states of its
//! event when something follows it
double heightAfter(const Scenario::ProcessModel& scenario, const Scenario::StateModel& state);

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
