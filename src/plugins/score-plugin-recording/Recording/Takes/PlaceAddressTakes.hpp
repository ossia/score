#pragma once
#include <State/Address.hpp>
#include <map>
#include <State/Message.hpp>
#include <State/Unit.hpp>

#include <Recording/Engine/ValueRecorder.hpp>
#include <Recording/Takes/RecordedCurves.hpp>

#include <score_plugin_recording_export.h>

#include <vector>

namespace Scenario
{
class IntervalModel;
class ProcessModel;
namespace Command
{
class Macro;
}
}

namespace Recording
{
//! What was recorded of an address, dated in the scenario it is placed in
//! The highest simplification ratio of the settings: as close as can be
inline constexpr double maxSimplificationRatio = 10000.;

/**
 * Messages recorded at distinct dates (box dates, from 0), merged as the
 * simplification of curves says: at most `simplificationRatio` states a second,
 * what comes in one going in the state at its start with the latest value of
 * each address. Kept as they came at the highest ratio, or not simplified.
 */
SCORE_PLUGIN_RECORDING_EXPORT
std::map<int64_t, State::MessageList>
mergeMessages(std::map<int64_t, State::MessageList> by_date, CurveOptions curves);

struct AddressTake
{
  State::Address address;
  State::Unit unit;
  std::vector<ValueTake::Event> events;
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
    CurveOptions curves);
}
