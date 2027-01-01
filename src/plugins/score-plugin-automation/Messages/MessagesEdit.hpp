#pragma once
#include <Messages/MessagesModel.hpp>

#include <optional>
#include <span>

class QMimeData;

namespace score::mime
{
inline constexpr const char* timedmessages() noexcept
{
  return "application/x-score-timed-messages";
}
}

//! What the edits of a Messages process change. Messages are named by their
//! places in messages(), in order; nothing is changed here.
namespace Messages
{
struct DatedMessage
{
  TimeVal date{};
  State::Message message;
  //! Of its address, when the process does not have it: from the value if unset
  std::optional<Kind> kind;
  //! Of its address, when the process does not have it
  bool muted{};
  bool operator==(const DatedMessage&) const = default;
};
using DatedMessages = std::vector<DatedMessage>;

//! An impulse happens, anything else holds
SCORE_PLUGIN_AUTOMATION_EXPORT Kind defaultKind(const ossia::value& v) noexcept;

//! Removes messages, and puts others after those of their dates. With
//! `replace`, one takes the place of the messages its address has at its date.
SCORE_PLUGIN_AUTOMATION_EXPORT Change exchangeMessages(
    const ProcessModel& p, std::span<const int64_t> removed,
    std::vector<TimedMessage> added, bool replace);

//! An address without a value is added without messages
SCORE_PLUGIN_AUTOMATION_EXPORT Change
addMessages(const ProcessModel& p, const DatedMessages& messages, bool replace = true);
//! These messages instead of those of the process. The lane of an address that
//! they have stays, muted or not, and so does a lane that had no message.
SCORE_PLUGIN_AUTOMATION_EXPORT Change
replaceMessages(const ProcessModel& p, const DatedMessages& messages);
//! A State's content, all at one date
SCORE_PLUGIN_AUTOMATION_EXPORT Change
addState(const ProcessModel& p, TimeVal date, const State::MessageList& messages);
SCORE_PLUGIN_AUTOMATION_EXPORT Change
addLane(
    const ProcessModel& p, const State::AddressAccessor& addr, Kind kind,
    bool provisional = false);
SCORE_PLUGIN_AUTOMATION_EXPORT Change
removeMessages(const ProcessModel& p, std::span<const int64_t> messages);

//! `delta` such that no message goes before the start
SCORE_PLUGIN_AUTOMATION_EXPORT TimeVal
boundedDelta(const ProcessModel& p, std::span<const int64_t> messages, TimeVal delta);
SCORE_PLUGIN_AUTOMATION_EXPORT Change moveMessages(
    const ProcessModel& p, std::span<const int64_t> messages, TimeVal delta, bool copy);
SCORE_PLUGIN_AUTOMATION_EXPORT Change setValue(
    const ProcessModel& p, std::span<const int64_t> messages, const ossia::value& v);

//! Lanes by id
SCORE_PLUGIN_AUTOMATION_EXPORT Change
setKind(const ProcessModel& p, std::span<const int32_t> lanes, Kind k);
SCORE_PLUGIN_AUTOMATION_EXPORT Change
setMuted(const ProcessModel& p, std::span<const int32_t> lanes, bool muted);
//! Nothing when another lane has that address
SCORE_PLUGIN_AUTOMATION_EXPORT Change
setAddress(const ProcessModel& p, int32_t lane, const State::AddressAccessor& addr);
SCORE_PLUGIN_AUTOMATION_EXPORT Change
removeLanes(const ProcessModel& p, std::span<const int32_t> lanes);

/**
 * Removes what repeats the value a state already has, then keeps at most
 * `rate` messages a second of each state: the last of each period. The last
 * value and the events are always kept.
 */
SCORE_PLUGIN_AUTOMATION_EXPORT Change
thinOut(const ProcessModel& p, std::span<const int32_t> lanes, double rate);

//! Dated from the first one. Those of a single date also go as the content of
//! a State.
SCORE_PLUGIN_AUTOMATION_EXPORT void
toMimeData(const ProcessModel& p, std::span<const int64_t> messages, QMimeData& mime);
//! What toMimeData put, else states (messages, parameters of the explorer,
//! a part of a scenario): dated from the first one
SCORE_PLUGIN_AUTOMATION_EXPORT DatedMessages fromMimeData(const QMimeData& mime);
//! To be put in this document: what comes from another one is found by its
//! address, not by the object that was there
SCORE_PLUGIN_AUTOMATION_EXPORT DatedMessages
fromMimeData(const QMimeData& mime, const score::DocumentContext& to);
SCORE_PLUGIN_AUTOMATION_EXPORT bool canRead(const QMimeData& mime);

//! The messages of an address as a value take file ("score-value-take"),
//! as long as `length`
SCORE_PLUGIN_AUTOMATION_EXPORT QByteArray
toValueTake(const ProcessModel& p, int32_t lane, TimeVal length);
//! The values of such a file, sent to `addr` from `start`
SCORE_PLUGIN_AUTOMATION_EXPORT DatedMessages fromValueTake(
    const QByteArray& json, const State::AddressAccessor& addr, TimeVal start);
}
