#include "MidiOutletItem.hpp"

#include <Process/Dataflow/PortAddressComboBox.hpp>
#include <Process/Dataflow/PortListWidget.hpp>

#include <Dataflow/AddMidiDevice.hpp>

#include <Inspector/InspectorLayout.hpp>

namespace Dataflow
{
void MidiOutletFactory::setupOutletInspector(
    const Process::Outlet& port, const score::DocumentContext& ctx, QWidget* parent,
    Inspector::Layout& lay, QObject* context)
{
  [[maybe_unused]] auto address
      = Process::PortWidgetSetup::setupAddressPort(port, ctx, lay, parent);
#if defined(SCORE_DATAFLOW_MIDI_DEVICES)
  address->addAction(QObject::tr("Add a MIDI device"), [&port, &ctx, address] {
    addMidiDevice(port, ctx, address->window());
  });
#endif
}
}
