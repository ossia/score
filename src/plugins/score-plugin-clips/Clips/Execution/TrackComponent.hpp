#pragma once
#include <Process/Execution/ProcessComponent.hpp>

#include <Clips/Track/TrackModel.hpp>

#include <ossia/detail/hash_map.hpp>
#include <ossia/editor/scenario/track.hpp>

#include <nano_observer.hpp>

#include <QPointer>

#include <score_plugin_clips_export.h>

#include <memory>
#include <optional>
#include <vector>

namespace Clips
{
class ClipComponent;
class EndsComponent;
class SharedPortsComponent;
}
namespace Clips::Track
{
//! Executes a track. The clips of a track which has many of them only have
//! nodes when they are about to play.
class SCORE_PLUGIN_CLIPS_TEST_EXPORT Component final
    : public Execution::ProcessComponent_T<Track::Model, ossia::track>
    , public Nano::Observer
{
  COMPONENT_METADATA("0f3b1f7c-8f0c-4d0b-8a53-6d6f0f6c2d11")
public:
  Component(Track::Model& element, const Execution::Context& ctx, QObject* parent);
  ~Component() override;

  void lazy_init() override;
  void stop() override;
  void cleanup() override;
  void aboutToSeek(ossia::time_value date) override;
  void reserveRequests(std::size_t count) override;

  //! How many clips have nodes.
  [[nodiscard]] std::size_t clipsWithNodes() const noexcept;
  //! Whether all that plays at this date of the track does.
  [[nodiscard]] bool hasNodesAt(ossia::time_value date) const;

private:
  class StateValues;
  //! A value written in a control when the playhead gets past this date
  struct Shown
  {
    QPointer<Process::ControlInlet> inlet;
    ossia::value value;
    ossia::time_value date{};
    bool start{};
    bool event{};
  };
  using ShownValues = std::vector<Shown>;
  static void showBefore(
      const Execution::Context& ctx, const ShownValues& shown, ossia::time_value date);
  struct Player
  {
    std::unique_ptr<ClipComponent> component;
    //! What its states send, converted when needed
    std::unique_ptr<StateValues> startState;
    std::unique_ptr<StateValues> endState;
    std::unique_ptr<EndsComponent> ends;
    //! Where the next clip takes its place, for one which has a trigger
    std::optional<TimeVal> until;
    int32_t layer{};
    //! Among those which have nodes, from the bottom to the top
    std::optional<int32_t> order;
  };

  Player& player(const TrackClip& clip);
  void removeNodes(Player& p);
  void on_clipRemoving(const TrackClip& clip);

  //! Makes the nodes of the clips which need some, a few at a time: the others
  //! at the next calls.
  bool makeNodes();
  void findNext();
  void stackClips();
  //! Tells the clips that crossfade of the one that is drawn above them.
  void mixClips();
  [[nodiscard]] bool aboutToPlay(const TrackClip& clip, int64_t lookahead) const;
  void updateReturns();
  void publish();
  void publishContent();
  void publishLater();
  void on_timer();

  ossia::hash_map<int32_t, Player> m_players;
  std::unique_ptr<SharedPortsComponent> m_shared;
  //! Where it can be sent to without a notice, as what it is in loops or starts
  //! again.
  std::vector<ossia::time_value> m_returns;
  //! The last date it was sent to
  ossia::time_value m_sought{};
  bool m_publishing{};
  bool m_mixing{};
  bool m_stopped{};
  bool m_started{};
};

using ComponentFactory = Execution::ProcessComponentFactory_T<Component>;
}
