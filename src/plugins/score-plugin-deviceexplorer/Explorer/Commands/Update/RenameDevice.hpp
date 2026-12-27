#pragma once
#include <QString>

#include <score_plugin_deviceexplorer_export.h>

#include <functional>

namespace score
{
class Command;
struct DocumentContext;
}

namespace Explorer
{
//! What uses the addresses of the devices of a document: set by the plug-in
//! which knows it.
struct SCORE_PLUGIN_DEVICEEXPLORER_EXPORT DeviceAddresses
{
  using Submit = std::function<void(score::Command*)>;
  //! Submits the commands of an edit
  using Edit = std::function<void(const Submit&)>;

  std::function<bool(const score::DocumentContext&, const QString& device)> used;
  //! The edit and the replacement, in one undo step
  std::function<void(
      const score::DocumentContext&, const QString& before, const QString& after,
      const Edit&)>
      replace;

  static DeviceAddresses& instance() noexcept;
};

//! `rename` is the edit which gives another name to a device. When something
//! uses its addresses and `ask` agrees, they follow it in the same undo step.
//! False when nothing was submitted.
SCORE_PLUGIN_DEVICEEXPLORER_EXPORT
bool renameDevice(
    const score::DocumentContext& ctx, const QString& before, const QString& after,
    const DeviceAddresses::Edit& rename, const std::function<bool()>& ask);
}
