#pragma once
#include <QMetaObject>

#include <score_lib_process_export.h>

#include <array>

class QObject;
namespace Process
{
class ProcessModel;
}
namespace Execution
{
struct Context;
class ProcessComponent;

/**
 * Mutes and bypasses the process of a component as its model says, now and
 * from then on. What contains the process applies its own mute and bypass
 * apart.
 *
 * Called on the GUI thread, once the node of the process is registered and
 * before it joins the execution. Whatever makes components calls it.
 */
SCORE_LIB_PROCESS_EXPORT
std::array<QMetaObject::Connection, 4> setupNodeStateUpdates(
    Process::ProcessModel& model, ProcessComponent& component, const Context& context,
    QObject* receiver);
}
