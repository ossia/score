#pragma once
#include <Recording/Commands/RecordingCommandFactory.hpp>

#include <score/command/AggregateCommand.hpp>

namespace Recording
{
//! Everything a recording session placed in the document: one undoable step.
class PlaceTakes final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(RecordingCommandFactoryName(), PlaceTakes, "Record takes")
};

//! Messages replaced by automations, or the other way
class ConvertMessages final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(
      RecordingCommandFactoryName(), ConvertMessages, "Convert messages")
};

//! The takes of a document saved for the first time, referenced in its folder
class KeepTakes final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(
      RecordingCommandFactoryName(), KeepTakes, "Keep the takes with the project")
};
}
