#pragma once
#include <Automation/Commands/AutomationCommandFactory.hpp>
#include <Messages/MessagesModel.hpp>

#include <score/command/Command.hpp>
#include <score/model/path/Path.hpp>

#include <score_plugin_automation_export.h>

namespace Messages
{
//! Any edit of a Messages process: holds only what it changes
class SCORE_PLUGIN_AUTOMATION_EXPORT EditMessages final : public score::Command
{
  SCORE_COMMAND_DECL(Automation::CommandFactoryName(), EditMessages, "Edit messages")
public:
  EditMessages(const ProcessModel& p, Change change);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

  const Change& change() const noexcept { return m_change; }

protected:
  void serializeImpl(DataStreamInput&) const override;
  void deserializeImpl(DataStreamOutput&) override;

private:
  Path<ProcessModel> m_path;
  Change m_change;
};

//! One undo step, after which the messages it added are selected. False when
//! there is nothing to change.
SCORE_PLUGIN_AUTOMATION_EXPORT bool
submit(const score::DocumentContext& ctx, const ProcessModel& p, Change change);
}
