#include "RenameDevice.hpp"

namespace Explorer
{
DeviceAddresses& DeviceAddresses::instance() noexcept
{
  static DeviceAddresses self;
  return self;
}

bool renameDevice(
    const score::DocumentContext& ctx, const QString& before, const QString& after,
    const DeviceAddresses::Edit& rename, const std::function<bool()>& ask)
{
  const auto& addresses = DeviceAddresses::instance();
  if(before == after || !addresses.used || !addresses.replace
     || !addresses.used(ctx, before) || !ask())
    return false;
  addresses.replace(ctx, before, after, rename);
  return true;
}
}
