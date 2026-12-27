#pragma once
#include <Process/Execution/ProcessComponent.hpp>
#include <Scenario/Execution/WaitedStart.hpp>
#include <Process/ExecutionSetup.hpp>

#include <Scenario/Execution/TriggerMonitor.hpp>

#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/Performance.hpp>

#include <ossia/detail/hash_map.hpp>
#include <ossia/editor/scenario/launcher.hpp>

#include <nano_observer.hpp>

#include <score_plugin_clips_export.h>

#include <chrono>
#include <memory>
#include <optional>
#include <vector>

namespace ossia
{
class scene_clock;
}
namespace ossia::nodes
{
class forward_node;
}
namespace Execution
{
class ForwardedPorts;
}
namespace Clips
{
class ClipComponent;
class EndsComponent;
class SharedPortsComponent;
}
namespace Clips::Launcher
{
//! Executes a launcher, tells its model what plays, and writes down what is
//! launched while it records.
class SCORE_PLUGIN_CLIPS_TEST_EXPORT Component final
    : public Execution::ProcessComponent_T<Launcher::Model, ossia::launcher>
    , public Execution::DirectTargets
    , public Nano::Observer
{
  COMPONENT_METADATA("b7a7b0f1-6a0f-4a5e-a3a4-1f3a0c1b8f57")
public:
  Component(Launcher::Model& element, const Execution::Context& ctx, QObject* parent);
  ~Component() override;

  void lazy_init() override;
  void stop() override;
  void cleanup() override;
  void reserveRequests(std::size_t count) override;

  //! launch and stop of the clips and of the lanes
  std::shared_ptr<ossia::direct_target>
  directTarget(const QObject& object, const QString& member) override;

private:
  struct Trigger
  {
    //! Null without an expression
    std::shared_ptr<ossia::launch_trigger> trigger;
    State::Expression press;
    State::Expression release;
    Execution::TriggerMonitor monitor;
  };
  struct Player : Trigger
  {
    std::unique_ptr<ClipComponent> component;
    std::unique_ptr<EndsComponent> ends;
    //! Never given twice, unlike the one of the model
    int32_t engineId{};
    //! Whose output it is connected to
    int32_t lane{-1};
    int32_t scene{-1};
    //! As they were last published
    ossia::clip_settings settings;
    //! It was moved while it played
    bool carried{};
    //! See Model::returning
    bool returns{};
  };
  //! Where a clip was before a preset
  struct Cell
  {
    //! Of a clip that was removed: it may be held
    Trigger trigger;
    int32_t engineId{};
    int32_t lane{};
    int32_t scene{};
  };
  //! What the clips of a lane go through before the node of the launcher: its
  //! outputs are the outlets of the lane. Only for lanes which have clips or
  //! outlets.
  struct Bus
  {
    std::shared_ptr<ossia::nodes::forward_node> node;
    std::unique_ptr<Execution::ForwardedPorts> ports;
    int32_t order{};
  };
  //! A clip that is not in the document any more. It plays on until the one that came
  //! in its cell can take over: what ends it waits for that.
  struct Outgoing
  {
    std::shared_ptr<ossia::clip> player;
    std::shared_ptr<ossia::clip_ends> ends;
    ossia::clip_settings settings;
    std::vector<Execution::ExecutionCommand> commands;
    //! As long as it is still there
    std::optional<Id<LauncherClip>> model;
    //! Since the one that takes over is complete
    std::optional<std::chrono::steady_clock::time_point> since;
    int32_t engineId{};
    int32_t lane{-1};
    int32_t scene{-1};
    int32_t by{-1};
    //! Of the one that takes over, if it already played there
    std::optional<ossia::clip_place> place;
    bool told{};
    bool asked{};
    //! The one that takes over is what it replaced
    bool back{};
    //! It goes because of an undo or a redo
    bool replayed{};
  };
  struct LaneFeedback
  {
    std::shared_ptr<ossia::lane_feedback> buffer;
    ossia::lane_status last;
  };

  [[nodiscard]] std::shared_ptr<ossia::launcher> engine() const;
  Player& player(const LauncherClip& clip);
  void removeNodes(Player& p);
  void listen(Player& p, bool again);
  void updateTrigger(Player& p, const LauncherClip& clip);
  Bus& bus(const Id<Lane>& lane);
  void connectBus(const Bus& b, bool audio, bool alone = false);
  void removeBus(Bus& b, const Process::Outlets& outlets);
  void on_clipRemoving(const LauncherClip& clip);
  void on_clipLeaving(const LauncherClip& clip);
  void on_clipReturning(const LauncherClip& clip);
  void on_replaying(bool b);
  //! Before it goes: it may come back
  void savePlace(const LauncherClip& clip, const Player& p);
  //! Those which leave their cell to what was there before
  void giveBack();
  void saveRecorded(const LauncherClip& clip, const Player& p);
  Outgoing& detach(Player& p);
  void end(Outgoing& o);
  void endOutgoing(int32_t engineId);
  [[nodiscard]] bool leaves(const LauncherClip& clip) const;
  //! Where this one is when it takes over, if it does
  [[nodiscard]] std::optional<ossia::time_value>
  takeOverDate(const Outgoing& o, const ClipSettings& by) const;
  //! Those whose cell has another clip. `made`: the edit that brought it is over.
  void takeOver(bool made);
  void watchOutgoing();

  void publish();
  void publishLater();
  void updateClock();
  void on_request(const Request& r);
  //! A clip waits for the interval, which starts again for it if it is over.
  void waitFor(
      const LauncherClip& clip, const Request& r, ossia::launcher_request asked,
      bool over);
  //! What waits for that in this lane, or in all of them. If the interval has just started,
  //! the engine gets what was asked.
  void takeBack(
      const std::optional<Id<Lane>>& lane,
      std::optional<ossia::launcher_request> asked = {});
  //! Whether they are to be shown again
  bool pollAsked();
  void showLanes();
  void takePending();
  void on_timer();
  void showTriggers();
  //! What a legato launch in this lane would take up from is ready.
  void prepareLegato(const Lane& lane, const ossia::lane_status& status);
  [[nodiscard]] std::optional<Id<LauncherClip>> modelId(int32_t engineId) const;

  void record(bool b);
  struct Record;
  void readLog(Record& r);
  void readLogs();
  void writeRecord(const std::shared_ptr<Record>& r);

  ossia::hash_map<int32_t, Player> m_players;
  std::unique_ptr<SharedPortsComponent> m_shared;
  ossia::hash_map<int32_t, LaneFeedback> m_lanes;
  ossia::hash_map<int32_t, Bus> m_buses;
  std::shared_ptr<ossia::scene_clock> m_clock;
  int32_t m_lastEngineId{};
  std::vector<Cell> m_replaced;
  std::vector<Outgoing> m_outgoing;
  //! Of the clips that played and went, by the identifier of their model
  ossia::hash_map<int32_t, ossia::clip_place> m_places;

  //! The last one goes on if m_recording, the others wait for the engine.
  std::vector<std::shared_ptr<Record>> m_records;

  bool m_recording{};
  bool m_publishing{};
  bool m_replaying{};
  bool m_stopped{};
  Execution::WaitedStart m_start;
  struct Asked
  {
    Id<Lane> lane;
    Id<LauncherClip> clip;
    //! Below 0: that of the clip
    double rate{};
  };
  //! While the interval does not play
  std::vector<Asked> m_asked;
};

using ComponentFactory = Execution::ProcessComponentFactory_T<Component>;
}
