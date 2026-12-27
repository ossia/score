#include <Scenario/Application/ProcessAddedHandler.hpp>

namespace Scenario
{
ProcessAddedHandler::~ProcessAddedHandler() = default;

void ProcessAddedHandler::added(
    Command::Macro&, const IntervalModel&,
    std::span<const Process::ProcessModel* const>) const
{
}

void ProcessAddedHandler::created(
    Command::Macro&, const IntervalModel&,
    std::span<const Process::ProcessModel* const>) const
{
}

ProcessAddedHandlerList::~ProcessAddedHandlerList() = default;
}
