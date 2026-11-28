#pragma once
#include <Device/Protocol/DeviceSettings.hpp>

#include <score/plugins/Interface.hpp>
#include <score/plugins/InterfaceList.hpp>

#include <QWidget>

#include <score_lib_device_export.h>

#include <functional>
#include <vector>

namespace Device
{
class ProtocolFactory;

//! Edits the sync protocols a device takes part in, in its settings dialog.
class SCORE_LIB_DEVICE_EXPORT SyncSettingsWidget : public QWidget
{
public:
  using QWidget::QWidget;
  ~SyncSettingsWidget() override;

  virtual std::vector<SyncEndpointSettings> settings() const = 0;
  virtual void setSettings(const std::vector<SyncEndpointSettings>& s) = 0;

  //! Shows what the device, as it is set now, can carry
  virtual void setDirections(SyncDirections d) = 0;
  virtual int shownRows() const noexcept = 0;
  virtual int enabledRows() const noexcept = 0;

  //! Called when a row is turned on or off
  std::function<void()> rowsChanged;
};

class SCORE_LIB_DEVICE_EXPORT SyncSettingsFactory : public score::InterfaceBase
{
  SCORE_INTERFACE(SyncSettingsFactory, "0b5c3f5e-2e57-4d2d-8f3f-0c8a6f0e9d11")
public:
  ~SyncSettingsFactory() override;

  //! Null when devices of this protocol take part in no sync protocol.
  virtual SyncSettingsWidget*
  make(const UuidKey<ProtocolFactory>& protocol, QWidget* parent) const = 0;
};

class SCORE_LIB_DEVICE_EXPORT SyncSettingsFactoryList final
    : public score::InterfaceList<SyncSettingsFactory>
{
public:
  ~SyncSettingsFactoryList() override;
};
}
