#pragma once
#include <score/command/AggregateCommand.hpp>
#include <score/command/Command.hpp>
#include <score/command/PropertyCommand.hpp>

#include <Sync/TimelineSync/Model.hpp>

#include <score_plugin_sync_export.h>

namespace Sync
{
inline const CommandGroupKey& CommandFactoryName()
{
  static const CommandGroupKey key{"Sync"};
  return key;
}

//! What the Clock menu does: the Follow process of the root interval
class SCORE_PLUGIN_SYNC_EXPORT SetClock final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), SetClock, "Set the clock")
public:
  ~SetClock() override;
};

//! What the Clock menu's Send to does: a Lead or Peer process of the root interval
class SCORE_PLUGIN_SYNC_EXPORT SetSending final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), SetSending, "Send the timeline")
public:
  ~SetSending() override;
};
}

PROPERTY_COMMAND_T(
    Sync, SetClockProcess, TimelineSync::Model::p_clockProcess, "Follow a process's clock")
SCORE_COMMAND_DECL_T(Sync::SetClockProcess)
