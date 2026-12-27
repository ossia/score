#pragma once
#include <Process/Dataflow/Port.hpp>
#include <Process/Scene/SceneFollow.hpp>
#include <Process/Scene/ScenePatterns.hpp>
#include <Process/StepGrid/StepEdits.hpp>

#include <Scenario/Document/Interval/Scenes.hpp>

#include <Midi/Commands/CommandFactory.hpp>

#include <score/command/Command.hpp>
#include <score/command/PropertyCommand.hpp>
#include <score/model/path/PathSerialization.hpp>

#include <Patternist/PatternModel.hpp>
namespace Patternist
{
inline auto& CommandFactoryName()
{
  return Midi::CommandFactoryName();
}
//! The patterns of an edit, with their ids and what the scenes have to be held
//! to for them to play the same.
struct PatternListEdit
{
  PatternListEdit() = default;
  PatternListEdit(const ProcessModel& model, std::vector<Pattern> pat)
      : before{model.patterns()}
      , after{std::move(pat)}
  {
    const auto& inlet = *model.patternSelect;
    const auto follow = inlet.savedSceneFollow();
    Process::setPatternIds(
        after, Process::editedPatternIds(
                   Process::patternRefs(after), Process::patternRefs(before), follow));
    followAfter
        = Scenario::followEditedPatterns(inlet, Process::patternRefs(after));
    if(followAfter)
      followBefore = *follow;
  }

  PatternListEdit(const ProcessModel& model, const Process::PatternsEdit& edit)
      : before{model.patterns()}
      , after{edit.apply(before)}
  {
    if(edit.follow)
    {
      followAfter = edit.follow;
      if(const auto saved = model.patternSelect->savedSceneFollow())
        followBefore = *saved;
    }
  }

  void undo(ProcessModel& m) const
  {
    m.setPatterns(before);
    if(followAfter)
      m.patternSelect->setSceneFollow(followBefore);
  }
  void redo(ProcessModel& m) const
  {
    // First: while the patterns are the same, so is what the scenes play
    if(followAfter)
      m.patternSelect->setSceneFollow(followAfter);
    m.setPatterns(after);
  }

  void write(DataStreamInput& s) const
  {
    s << before << after << followBefore << followAfter;
  }
  void read(DataStreamOutput& s) { s >> before >> after >> followBefore >> followAfter; }

  std::vector<Pattern> before, after;
  std::optional<Process::SceneFollow> followBefore, followAfter;
};

//! Edits patterns, one undo step. Ongoing, it follows the edit from pattern to
//! pattern: the shown one can change in the middle of a drag.
class UpdatePattern final : public score::Command
{
  SCORE_COMMAND_DECL_KEY(Midi::CommandFactoryName(), UpdatePattern)
public:
  QString description() const override { return Process::stepEditsText(m_old, m_new); }
  UpdatePattern(const ProcessModel& model, int p, const Pattern& pat)
      : m_model{model}
      , m_old{model.patterns()}
  {
    update(model, p, pat);
  }

  void undo(const score::DocumentContext& ctx) const override
  {
    m_model.find(ctx).setPatterns(m_old);
  }

  void redo(const score::DocumentContext& ctx) const override
  {
    m_model.find(ctx).setPatterns(m_new);
  }

  void update(const ProcessModel& model, int p, const Pattern& pat)
  {
    // The others as they are now: they may have been edited since
    m_new = model.patterns();
    if(!ossia::valid_index(p, m_new))
      return;
    const auto id = m_new[p].id;
    m_new[p] = pat;
    m_new[p].id = id;
  }

protected:
  void serializeImpl(DataStreamInput& s) const override
  {
    s << m_model << m_old << m_new;
  }

  void deserializeImpl(DataStreamOutput& s) override
  {
    s >> m_model >> m_old >> m_new;
  }

private:
  Path<ProcessModel> m_model;
  std::vector<Pattern> m_old;
  std::vector<Pattern> m_new;
};

class UpdatePatterns final : public score::Command
{
  SCORE_COMMAND_DECL_KEY(Midi::CommandFactoryName(), UpdatePatterns)
public:
  QString description() const override { return Process::stepEditsText(m_edit.before, m_edit.after); }
  UpdatePatterns(const ProcessModel& model, std::vector<Pattern> pat)
      : m_model{model}
      , m_edit{model, std::move(pat)}
  {
  }

  void undo(const score::DocumentContext& ctx) const override
  {
    m_edit.undo(m_model.find(ctx));
  }

  void redo(const score::DocumentContext& ctx) const override
  {
    m_edit.redo(m_model.find(ctx));
  }

protected:
  void serializeImpl(DataStreamInput& s) const override
  {
    s << m_model;
    m_edit.write(s);
  }

  void deserializeImpl(DataStreamOutput& s) override
  {
    s >> m_model;
    m_edit.read(s);
  }

private:
  Path<ProcessModel> m_model;
  PatternListEdit m_edit;
};

//! Changes the pattern list and which one is current together, so that adding
//! or removing a pattern is a single undo step.
class ReplacePatterns final : public score::Command
{
  SCORE_COMMAND_DECL_KEY(Midi::CommandFactoryName(), ReplacePatterns)
public:
  QString description() const override { return Process::stepEditsText(m_edit.before, m_edit.after); }
  ReplacePatterns(const ProcessModel& model, std::vector<Pattern> pat, int current)
      : m_model{model}
      , m_edit{model, std::move(pat)}
      , m_oldCurrent{model.currentPattern()}
      , m_newCurrent{current}
  {
  }
  //! With the ids and the scenes that go with it
  ReplacePatterns(const ProcessModel& model, const Process::PatternsEdit& edit)
      : m_model{model}
      , m_edit{model, edit}
      , m_oldCurrent{model.currentPattern()}
      , m_newCurrent{edit.current}
  {
  }

  void undo(const score::DocumentContext& ctx) const override
  {
    auto& m = m_model.find(ctx);
    m_edit.undo(m);
    m.setCurrentPattern(m_oldCurrent);
  }

  void redo(const score::DocumentContext& ctx) const override
  {
    auto& m = m_model.find(ctx);
    m_edit.redo(m);
    m.setCurrentPattern(m_newCurrent);
  }

protected:
  void serializeImpl(DataStreamInput& s) const override
  {
    s << m_model;
    m_edit.write(s);
    s << m_oldCurrent << m_newCurrent;
  }

  void deserializeImpl(DataStreamOutput& s) override
  {
    s >> m_model;
    m_edit.read(s);
    s >> m_oldCurrent >> m_newCurrent;
  }

private:
  Path<ProcessModel> m_model;
  PatternListEdit m_edit;
  int m_oldCurrent{};
  int m_newCurrent{};
};
}
SCORE_COMMAND_DECL_T(Patternist::UpdatePattern)
SCORE_COMMAND_DECL_T(Patternist::UpdatePatterns)
SCORE_COMMAND_DECL_T(Patternist::ReplacePatterns)
PROPERTY_COMMAND_T(
    Patternist, SetPatternChannel, ProcessModel::p_channel, "Change channel")
SCORE_COMMAND_DECL_T(Patternist::SetPatternChannel)
PROPERTY_COMMAND_T(
    Patternist, SetCurrentPattern, ProcessModel::p_currentPattern, "Change pattern")
SCORE_COMMAND_DECL_T(Patternist::SetCurrentPattern)
PROPERTY_COMMAND_T(
    Patternist, SetLaneLabels, ProcessModel::p_laneLabels, "Change lane labels")
SCORE_COMMAND_DECL_T(Patternist::SetLaneLabels)
