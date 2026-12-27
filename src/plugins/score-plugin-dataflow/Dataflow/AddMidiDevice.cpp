#include "AddMidiDevice.hpp"

#include <Device/Protocol/ProtocolList.hpp>

#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/Port.hpp>

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>
#include <Explorer/Explorer/Widgets/DeviceEditDialog.hpp>

#include <Protocols/MIDI/MIDIProtocolFactory.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>
#include <score/widgets/MessageBox.hpp>

#include <ossia/network/base/name_validation.hpp>

#include <ossia-qt/name_utils.hpp>

#include <QMainWindow>

namespace Dataflow
{
void addMidiDevice(
    const Process::Port& port, const score::DocumentContext& ctx, QWidget* parent)
{
  const auto& protocols = ctx.app.interfaces<Device::ProtocolFactoryList>();
  const auto protocol = protocols.get(
      qobject_cast<const Process::Inlet*>(&port)
          ? Protocols::MIDIInputProtocolFactory::static_concreteKey()
          : Protocols::MIDIOutputProtocolFactory::static_concreteKey());
  if(!protocol)
    return;

  auto& devices = ctx.plugin<Explorer::DeviceDocumentPlugin>();
  std::vector<std::string> names;
  devices.list().apply([&](Device::DeviceInterface& dev) {
    names.push_back(dev.settings().name.toStdString());
  });
  auto settings = protocol->defaultSettings();
  settings.name = QString::fromStdString(
      ossia::net::sanitize_name(settings.name.toStdString(), names));

  using Explorer::DeviceEditDialog;
  auto dialog = new DeviceEditDialog{
      devices.explorer(), protocols, DeviceEditDialog::Creating, parent};
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->setSettings(settings);
  QObject::connect(
      dialog, &QDialog::accepted, &port, [&port, &ctx, &devices, dialog] {
    auto device = dialog->getDevice();
    auto& added = *device.target<Device::DeviceSettings>();
    if(!devices.explorer().checkDeviceInstantiatable(added))
    {
      score::warning(
          ctx.app.mainWindow, QObject::tr("Error"),
          QObject::tr("Could not create the device"));
      return;
    }
    ossia::net::sanitize_device_name(added.name);
    const State::AddressAccessor address{State::Address{added.name, {}}};

    MacroCommandDispatcher<Process::AddPortDevice> disp{ctx.commandStack};
    disp.submit(new Explorer::Command::LoadDevice{devices, std::move(device)});
    disp.submit(new Process::ChangePortAddress{port, address});
    disp.commit();
  });
  dialog->show();
}
}
