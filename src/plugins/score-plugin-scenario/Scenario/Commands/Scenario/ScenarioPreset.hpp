#pragma once
#include <Process/Commands/LoadPresetCommandFactory.hpp>

#include <Scenario/Commands/ScenarioCommandFactory.hpp>
#include <Scenario/Document/ScenarioDocument/SavedBuses.hpp>

#include <Dataflow/Commands/CableHelpers.hpp>

#include <score/command/AggregateCommand.hpp>
#include <score/command/Command.hpp>
#include <score/model/Identifier.hpp>
#include <score/model/path/Path.hpp>

#include <ossia/detail/json.hpp>

#include <QByteArray>

#include <score_plugin_scenario_export.h>

#include <utility>
#include <vector>

namespace Scenario
{
class CommentBlockModel;
class EventModel;
class IntervalModel;
class ProcessModel;
class StateModel;
class TimeSyncModel;
}

namespace Scenario::Command
{
/**
 * @brief The content of a scenario becomes that of a preset.
 *
 * Everything keeps the identifiers of the preset. What is the same on both
 * sides is left alone, and goes on playing; the syncs, events and states that
 * are on both sides are edited in place.
 *
 * Without "Cables" in the preset, only those of the intervals that go away go.
 */
class SCORE_PLUGIN_SCENARIO_EXPORT ReplaceScenarioContent final : public score::Command
{
  SCORE_COMMAND_DECL(
      CommandFactoryName(), ReplaceScenarioContent, "Replace the content of a scenario")
public:
  //! With `cablesOfHost`, the cables are left to the command this is a part of.
  ReplaceScenarioContent(
      const ProcessModel& scenario, const rapidjson::Value& preset,
      bool cablesOfHost = false);

  [[nodiscard]] static bool canLoad(const rapidjson::Value& preset);

  //! What goes away, or is made again
  [[nodiscard]] std::vector<ObjectPath> replaced() const;

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

  //! What is not the same on the other side
  struct Content
  {
    template <typename T>
    using Saved = std::vector<std::pair<Id<T>, QByteArray>>;
    Saved<TimeSyncModel> timeSyncs;
    Saved<EventModel> events;
    Saved<StateModel> states;
    Saved<IntervalModel> intervals;
    Saved<CommentBlockModel> comments;
    Dataflow::SerializedCables cables;
  };

protected:
  void serializeImpl(DataStreamInput&) const override;
  void deserializeImpl(DataStreamOutput&) override;

private:
  Path<ProcessModel> m_path;
  Content m_old, m_new;
  SavedBuses m_buses;
};

//! The ports of the preset, then its content.
class SCORE_PLUGIN_SCENARIO_EXPORT LoadScenarioPreset final
    : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), LoadScenarioPreset, "Load a preset")
};

enum class ScenarioPresetContent
{
  //! Beside what is there, with the ports of the preset
  Load,
  //! Beside what is there, whose ports stay
  Add,
  Replace
};
//! Null if this is not the preset of a scenario
SCORE_PLUGIN_SCENARIO_EXPORT score::Command* loadScenarioPreset(
    const ProcessModel& scenario, Process::Preset preset, ScenarioPresetContent content,
    const score::DocumentContext& ctx);

//! Beside what is there; an empty scenario becomes the one of the preset.
class LoadScenarioPresetFactory final : public Process::LoadPresetCommandFactory
{
  SCORE_CONCRETE("5d1a5b0e-8a8e-4f7c-9a55-1f1f9e0f7c1d")
public:
  bool matches(
      const Process::ProcessModel& obj, unused_t,
      const score::DocumentContext& ctx) const noexcept override;
  score::Command* make(
      const Process::ProcessModel& obj, Process::Preset preset,
      const score::DocumentContext& ctx) const override;
  std::vector<std::string_view> contentKeys() const override;
  Content makeContent(
      const Process::ProcessModel& obj, const Process::Preset& preset,
      const score::DocumentContext& ctx) const override;
};
}
