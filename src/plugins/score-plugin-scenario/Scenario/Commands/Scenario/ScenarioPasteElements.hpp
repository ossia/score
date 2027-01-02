#pragma once
#include <State/Expression.hpp>

#include <Process/Dataflow/Cable.hpp>

#include <Scenario/Application/Menus/ScenarioCopy.hpp>
#include <Scenario/Commands/ScenarioCommandFactory.hpp>

#include <score/command/Command.hpp>
#include <score/model/Identifier.hpp>
#include <score/model/path/Path.hpp>
#include <score/selection/Selection.hpp>
#include <score/tools/std/Optional.hpp>

#include <ossia/detail/flat_map.hpp>
#include <ossia/detail/json.hpp>

namespace Scenario
{
struct Point;
class EventModel;
class StateModel;
class TimeSyncModel;
class IntervalModel;
namespace Command
{
class SCORE_PLUGIN_SCENARIO_EXPORT ScenarioPasteElements final : public score::Command
{
  SCORE_COMMAND_DECL(
      CommandFactoryName(), ScenarioPasteElements, "Paste elements in scenario")
public:
  //! What becomes of the start of a whole scenario that is pasted
  enum class Start
  {
    Separate,
    //! What is on it goes on the start of this one, with its trigger
    Merge
  };
  ScenarioPasteElements(
      const Scenario::ProcessModel& path, const rapidjson::Value& obj,
      const Scenario::Point& pt, Start start = Start::Separate);

  //! The time syncs it makes
  const std::vector<Id<TimeSyncModel>>& pastedTimeSyncs() const noexcept
  {
    return m_ids_timesyncs;
  }

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

protected:
  void serializeImpl(DataStreamInput&) const override;
  void deserializeImpl(DataStreamOutput&) override;

private:
  Path<Scenario::ProcessModel> m_ts;

  std::vector<Id<TimeSyncModel>> m_ids_timesyncs;
  std::vector<Id<IntervalModel>> m_ids_intervals;
  std::vector<Id<EventModel>> m_ids_events;
  std::vector<Id<StateModel>> m_ids_states;

  std::vector<QByteArray> m_json_timesyncs;
  std::vector<QByteArray> m_json_intervals;
  std::vector<QByteArray> m_json_events;
  std::vector<QByteArray> m_json_states;

  CopiedCables m_cables;

  //! Pasted on the start of the scenario
  std::vector<Id<EventModel>> m_startEvents;
  //! Of the start, when what is pasted has a trigger there
  std::optional<State::Expression> m_startTrigger;
  State::Expression m_oldStartTrigger;
  bool m_startWasActive{};
};
}
}
