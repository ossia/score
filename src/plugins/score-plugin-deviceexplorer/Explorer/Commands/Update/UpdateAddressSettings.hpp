#pragma once
#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>

#include <Explorer/Commands/DeviceExplorerCommandFactory.hpp>

#include <score/command/Command.hpp>
#include <score/model/path/Path.hpp>

#include <score_plugin_deviceexplorer_export.h>

struct DataStreamInput;
struct DataStreamOutput;

namespace Explorer
{
class DeviceDocumentPlugin;
namespace Command
{
//! Edits a node: with the command of its protocol when what uses the node has to
//! follow, or with the one below.
SCORE_PLUGIN_DEVICEEXPLORER_EXPORT
score::Command* updateAddress(
    const DeviceDocumentPlugin& devplug, const Device::Node& node,
    const Device::AddressSettings& after);

class SCORE_PLUGIN_DEVICEEXPLORER_EXPORT UpdateAddressSettings final
    : public score::Command
{
  SCORE_COMMAND_DECL(
      DeviceExplorerCommandFactoryName(), UpdateAddressSettings, "Update an address")
public:
  UpdateAddressSettings(
      const DeviceDocumentPlugin& devplug, const Device::NodePath& node,
      const Device::AddressSettings& parameters);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

protected:
  void serializeImpl(DataStreamInput&) const override;
  void deserializeImpl(DataStreamOutput&) override;

private:
  void apply(
      const score::DocumentContext& ctx, const QString& current,
      const Device::AddressSettings& settings) const;

  State::Address m_address;

  Device::AddressSettings m_oldParameters;
  Device::AddressSettings m_newParameters;
};
}
}
