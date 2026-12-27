#pragma once
#include <State/Address.hpp>
#include <State/Message.hpp>

#include <Process/Process.hpp>
#include <Process/TimeValue.hpp>

#include <LocalTree/ScriptableReference.hpp>

#include <score/serialization/VisitorCommon.hpp>

#include <ossia/detail/flat_map.hpp>
#include <ossia/detail/hash_map.hpp>

#include <Messages/MessagesMetadata.hpp>

#include <score_plugin_automation_export.h>

#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include <verdigris>

namespace Messages
{
enum class Kind : uint8_t
{
  State, //!< Its value holds: a seek sends the latest one
  Event  //!< Happens at its date: a seek skips it
};

//! An address of the process, stored once for all its messages
struct SCORE_PLUGIN_AUTOMATION_EXPORT Lane
{
  State::AddressAccessor address;
  int32_t id{};
  Kind kind{Kind::State};
  bool muted{};
  //! The kind is a guess: the first value decides, unless it is chosen before
  bool provisional{};

  bool operator==(const Lane&) const = default;
};

struct TimedMessage
{
  TimeVal date{};
  ossia::value value;
  int32_t lane{}; //!< Lane::id

  bool operator==(const TimedMessage&) const = default;
};

/**
 * What an edit changes, with the places in the lists of what it removes
 * (before it) and of what it adds (after it), in order. A lane that changes is
 * removed and added.
 */
struct SCORE_PLUGIN_AUTOMATION_EXPORT Change
{
  std::vector<std::pair<int32_t, Lane>> lanesRemoved, lanesAdded;
  std::vector<std::pair<int64_t, TimedMessage>> removed, added;

  bool empty() const noexcept
  {
    return lanesRemoved.empty() && lanesAdded.empty() && removed.empty()
           && added.empty();
  }
};

/**
 * States placed in time: messages sorted by date. The messages of one date are
 * what a State there would hold, and keep their order.
 */
class SCORE_PLUGIN_AUTOMATION_EXPORT ProcessModel final
    : public Process::ProcessModel
    , public LocalTree::AddressHolder
{
  SCORE_SERIALIZE_FRIENDS
  PROCESS_METADATA_IMPL(Messages::ProcessModel)

  W_OBJECT(ProcessModel)

public:
  ProcessModel(
      const TimeVal& duration, const Id<Process::ProcessModel>& id, QObject* parent);
  ~ProcessModel() override;

  template <typename Impl>
  ProcessModel(Impl& vis, QObject* parent)
      : Process::ProcessModel{vis, parent}
  {
    vis.writeTo(*this);
  }

  //! In the order they are shown in
  const std::vector<Lane>& lanes() const noexcept { return m_lanes; }
  //! By date
  const std::vector<TimedMessage>& messages() const noexcept { return m_messages; }

  //! The place of a lane in lanes(), -1 when there is none
  int laneIndex(int32_t id) const noexcept;
  const Lane* lane(int32_t id) const noexcept;
  const Lane* lane(const State::AddressAccessor& addr) const noexcept;
  int32_t freeLaneId() const noexcept;

  //! The place of the first message at `date` or after it
  int64_t firstAt(TimeVal date) const noexcept;
  //! Where it stops playing its messages, in their dates. Infinite when the
  //! interval waits for something to end.
  TimeVal playedEnd() const noexcept;
  //! What is at the end itself is sent when the interval ends. A loop goes back
  //! before.
  bool isPlayed(TimeVal date) const noexcept
  {
    return loops() ? date < playedEnd() : date <= playedEnd();
  }
  //! The dates that have messages
  std::vector<TimeVal> dates() const;
  //! The content of a State which sends what the process sends at `date`
  State::MessageList stateAt(TimeVal date) const;

  void apply(const Change& c);
  void revert(const Change& c);
  void setContent(std::vector<Lane> lanes, std::vector<TimedMessage> messages);

  //! Those being edited, by place in messages(), in order: not saved, and
  //! dropped when the messages change
  const std::vector<int64_t>& selectedMessages() const noexcept { return m_selected; }
  void selectMessages(std::vector<int64_t> places);

  //! The message each address got last while it plays: by lane, its date.
  //! Empty when it does not play. Not saved.
  using Sent = ossia::flat_map<int32_t, TimeVal>;
  const Sent& lastSent() const noexcept { return m_sent; }
  void setLastSent(Sent s);

  void forEachAddress(
      const std::function<void(const State::AddressAccessor&)>& f) const override;
  void mapAddresses(const LocalTree::AddressMapping& map) override;
  score::Command* changeAddresses(const LocalTree::AddressMapping& map) const override;
  QString holderName() const override;
  void onAddressesChanged(QObject& receiver, std::function<void()> f) override;
  void forEachValue(
      const std::function<
          void(int64_t, const State::AddressAccessor&, const ossia::value&)>& f)
      const override;
  void setValues(const PlacedValues& values) override;

  QString prettyName() const noexcept override;
  TimeVal contentDuration() const noexcept override;

  void loadPreset(const Process::Preset& preset) override;
  Process::Preset savePreset() const noexcept override;

  void lanesChanged() E_SIGNAL(SCORE_PLUGIN_AUTOMATION_EXPORT, lanesChanged)
  void messagesChanged() E_SIGNAL(SCORE_PLUGIN_AUTOMATION_EXPORT, messagesChanged)
  void lastSentChanged() E_SIGNAL(SCORE_PLUGIN_AUTOMATION_EXPORT, lastSentChanged)
  void selectedMessagesChanged()
      E_SIGNAL(SCORE_PLUGIN_AUTOMATION_EXPORT, selectedMessagesChanged)

private:
  std::optional<Process::MagneticInfo>
  magneticPosition(const QObject* o, const TimeVal t) const noexcept override;

  void setDurationAndScale(const TimeVal& newDuration) noexcept override;
  void setDurationAndGrow(const TimeVal& newDuration) noexcept override;
  void setDurationAndShrink(const TimeVal& newDuration) noexcept override;

  void exchange(
      const std::vector<std::pair<int32_t, Lane>>& lanesOut,
      const std::vector<std::pair<int32_t, Lane>>& lanesIn,
      const std::vector<std::pair<int64_t, TimedMessage>>& out,
      const std::vector<std::pair<int64_t, TimedMessage>>& in);
  void indexLanes();
  void notifyMessages();

  std::vector<Lane> m_lanes;
  std::vector<TimedMessage> m_messages;
  std::vector<int64_t> m_selected;
  Sent m_sent;
  ossia::hash_map<int32_t, int32_t> m_laneIndex;
};
}

SCORE_SERIALIZE_DATASTREAM_DECLARE(SCORE_PLUGIN_AUTOMATION_EXPORT, Messages::Lane)
SCORE_SERIALIZE_DATASTREAM_DECLARE(SCORE_PLUGIN_AUTOMATION_EXPORT, Messages::TimedMessage)
SCORE_SERIALIZE_DATASTREAM_DECLARE(SCORE_PLUGIN_AUTOMATION_EXPORT, Messages::Change)
