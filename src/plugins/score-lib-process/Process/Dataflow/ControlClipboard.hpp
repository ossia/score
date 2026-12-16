#pragma once
#include <ossia/network/value/value.hpp>

#include <score_lib_process_export.h>

#include <optional>

class QMenu;
class QMimeData;
namespace score
{
struct DocumentContext;
}
namespace Process
{
class Port;
class ControlInlet;

//! The value a control would take from mime, converted to its type and range.
SCORE_LIB_PROCESS_EXPORT std::optional<ossia::value>
pastableControlValue(const Process::ControlInlet& inlet, const QMimeData* mime);

//! Sets the control from mime through the command stack. False if mime has no
//! value the control can take.
SCORE_LIB_PROCESS_EXPORT bool pasteControlValue(
    const Process::ControlInlet& inlet, const QMimeData* mime,
    const score::DocumentContext& ctx);

//! "Copy value" for a control inlet or outlet, "Paste value" for an inlet.
SCORE_LIB_PROCESS_EXPORT void addControlValueActions(
    QMenu& menu, const Process::Port& port, const score::DocumentContext& ctx);
}
