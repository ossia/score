#pragma once

namespace Process
{
class Port;
}
namespace score
{
struct DocumentContext;
}
class QWidget;

namespace Dataflow
{
//! Asks for a MIDI input or output, and gives it to the port.
void addMidiDevice(
    const Process::Port& port, const score::DocumentContext& ctx, QWidget* parent);
}
