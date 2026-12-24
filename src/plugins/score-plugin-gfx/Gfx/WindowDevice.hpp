#pragma once
#include <Gfx/GfxDevice.hpp>
#include <Gfx/Window/WindowSettings.hpp>

#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QRectF>

class QComboBox;
class QCheckBox;
class QDoubleSpinBox;
class QGraphicsEllipseItem;
class QGraphicsLineItem;
class QGraphicsPolygonItem;
class QLabel;
class QStackedWidget;
class QSpinBox;
class QGraphicsView;

namespace score::gfx
{
class Window;
class ScreenNode;
}
namespace Gfx
{
class OutputMappingCanvas;
class OutputPreviewWindows;

class WindowProtocolFactory final : public Device::ProtocolFactory
{
  SCORE_CONCRETE("5a181207-7d40-4ad8-814e-879fcdf8cc31")
  QString prettyName() const noexcept override;
  QString category() const noexcept override;
  QUrl manual() const noexcept override;

  Device::DeviceInterface* makeDevice(
      const Device::DeviceSettings& settings,
      const Explorer::DeviceDocumentPlugin& plugin,
      const score::DocumentContext& ctx) override;
  const Device::DeviceSettings& defaultSettings() const noexcept override;
  Device::AddressDialog* makeAddAddressDialog(
      const Device::DeviceInterface& dev, const score::DocumentContext& ctx,
      QWidget* parent) override;
  Device::AddressDialog* makeEditAddressDialog(
      const Device::AddressSettings&, const Device::DeviceInterface& dev,
      const score::DocumentContext& ctx, QWidget*) override;

  Device::ProtocolSettingsWidget* makeSettingsWidget() override;

  QVariant makeProtocolSpecificSettings(const VisitorVariant& visitor) const override;

  void serializeProtocolSpecificSettings(
      const QVariant& data, const VisitorVariant& visitor) const override;

  QVariant relocateExternalFiles(
      const QVariant& settings, const FileMapper& map) const override;
  std::vector<QString> companionFiles(const QString& file) const override;

  bool checkCompatibility(
      const Device::DeviceSettings& a,
      const Device::DeviceSettings& b) const noexcept override;
};

class SCORE_PLUGIN_GFX_TEST_EXPORT WindowDevice final : public GfxOutputDevice
{
  W_OBJECT(WindowDevice)
public:
  WindowDevice(const Device::DeviceSettings& settings, const score::DocumentContext& ctx);
  ~WindowDevice();

  score::gfx::Window* window() const noexcept;
  score::gfx::ScreenNode* screenNode() const noexcept;
  W_SLOT(window)

  void addAddress(const Device::FullAddressSettings& settings) override;
  void setupContextMenu(QMenu&) const override;
  ossia::net::device_base* getDevice() const override { return m_dev.get(); }
  void disconnect() override;
  bool reconnect() override;
  bool settingsHoldValues() const override;
  //! A multi-window device whose windows, screens and canvas stay as they are
  //! takes the rest (maps, colour, blend, warps, quality, source rects,
  //! canvas layout) on its running outputs, without a reconnect.
  void updateSettings(const Device::DeviceSettings& s) override;

  //! Write the current frame to @p path. On an offscreen device this reads the
  //! render target back directly, which is what makes headless pixel testing
  //! possible; on a real window it grabs the window.
  void grabTo(const QString& path) const;
  W_SLOT(grabTo)

  //! Render exactly @p frames times and return. See GfxContext::renderFrames.
  //! Call it repeatedly to step frame by frame: the clock keeps counting across
  //! calls, so renderFrames(1) sixty times is the timeline renderFrames(60) is.
  void renderFrames(int frames) const;
  W_SLOT(renderFrames)

  //! Frames per second the step clock advances by. 60 unless set. Call it
  //! before Score.play() for the execution to be stepped from its first tick;
  //! see GfxContext::setStepRate.
  void setStepRate(double fps) const;
  W_SLOT(setStepRate)

  //! Render @p frames times, then write that frame. The point of naming the
  //! frame rather than sleeping is that frame N is the same picture on every
  //! machine, which is what a stored reference can be compared against.
  void grabFrame(int frames, const QString& path) const;
  W_SLOT(grabFrame)

  //! Set pointer @p slot over this output, as the window's mouse and touch
  //! events do: @p x, @p y in clip space ([-1, 1], y up), @p pressure 0 when
  //! released. Writes the device's touch/points (what touch/history records)
  //! and, for slot 0, the mouse, cursor/clip and cursor/gl, so that a script
  //! can play a gesture into a grab (Window/PointerAddresses.hpp).
  void setPointer(int slot, double x, double y, double pressure) const;
  W_SLOT(setPointer)

private:
  //! Has the explorer take the parameters' current values, once.
  void showCurrentValues();

  gfx_protocol_base* m_protocol{};
  mutable std::unique_ptr<ossia::net::device_base> m_dev;
  bool m_showQueued{};
};

struct WindowSettings
{
  WindowMode mode{WindowMode::Single};
  SwapchainFlag flag{};
  SwapchainFormat format{};
  std::vector<OutputMapping> outputs;
  int inputWidth{1920};
  int inputHeight{1080};
  CanvasLayout canvas;
};

}
