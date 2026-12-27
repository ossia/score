#pragma once
#include <Messages/MessagesEdit.hpp>
#include <Recording/Takes/RecordedCurves.hpp>

#include <score_plugin_recording_export.h>

#include <QStringList>

#include <span>

class QMenu;
namespace Process
{
struct LayerContext;
}
namespace Scenario
{
class IntervalModel;
namespace Command
{
class Macro;
}
}

namespace Recording
{
//! Messages a second a curve that moves is converted to
inline constexpr double convertedRate = 100.;

struct ConvertedMessages
{
  bool any{};
  //! What stays in the process, and why
  QStringList kept;
  explicit operator bool() const noexcept { return any; }
};

/**
 * Lanes of a Messages process of `box` replaced by automations of what they
 * send while the interval plays, one for each number of their values. Lanes
 * with values an automation cannot play stay, and so do the messages which do
 * not play.
 */
SCORE_PLUGIN_RECORDING_EXPORT
ConvertedMessages messagesToAutomations(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& box,
    const Messages::ProcessModel& process, std::span<const int32_t> lanes,
    CurveOptions curves);

//! What an automation sends: one message where it does not move, `rate` a
//! second where it does, and its last value just before its end
SCORE_PLUGIN_RECORDING_EXPORT
Messages::DatedMessages
messagesOf(const Automation::ProcessModel& automation, double rate = convertedRate);

//! Not without an address, nor when its cables or the value that its tween
//! starts from would be lost
SCORE_PLUGIN_RECORDING_EXPORT
bool canBeMessages(const Automation::ProcessModel& automation) noexcept;

//! An automation of `box` replaced by a Messages process, if it can be.
SCORE_PLUGIN_RECORDING_EXPORT
Messages::ProcessModel* automationToMessages(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& box,
    const Automation::ProcessModel& automation, double rate = convertedRate);

//! The entries of the menus of the layers of both processes
void addConvertEntries(QMenu& menu, QPointF scenePos, const Process::LayerContext& ctx);
}
