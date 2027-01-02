#pragma once
#include <State/Address.hpp>

#include <Device/Protocol/DeviceInterface.hpp>

#include <Process/Dataflow/PortType.hpp>

#include <score/document/DocumentContext.hpp>

#include <QComboBox>
#include <QPointer>

#include <score_lib_process_export.h>

#include <functional>
#include <vector>
#include <verdigris>

namespace Device
{
class DeviceList;
}
namespace Process
{
class Port;

/**
 * @brief The kind of device node a port of that type binds to.
 *
 * An inlet reads what a device produces, an outlet feeds what it consumes.
 */
SCORE_LIB_PROCESS_EXPORT
Device::NodeKind nodeKindOf(PortType type, bool inlet) noexcept;

/**
 * @brief The addresses of a device that a port of that type can bind to.
 *
 * The device is only walked when its capabilities say it carries nodes of
 * that kind (Device::NodeKind), so an OSC tree is never visited for textures.
 * Audio, texture and geometry nodes are recognized by their parameter type;
 * the audio device's mapped ports by their direction. A MIDI stream is the
 * device or one of its channel nodes: the note / CC leaves are values.
 */
SCORE_LIB_PROCESS_EXPORT
std::vector<State::Address>
listPortAddresses(Device::DeviceInterface& device, PortType type, bool inlet);

SCORE_LIB_PROCESS_EXPORT
std::vector<State::Address>
listPortAddresses(Device::DeviceList& devices, PortType type, bool inlet);

/**
 * @brief False for a channel of the sound card that goes the other way: an
 * output for an inlet, an input for an outlet.
 */
SCORE_LIB_PROCESS_EXPORT
bool acceptsAudioAddress(
    Device::DeviceList& devices, const State::Address& address, bool inlet);

/**
 * @brief Address picker for the audio / midi / texture / geometry ports.
 *
 * An editable combo box: the drop-down lists the addresses of
 * listPortAddresses(), kept up to date with the devices; an address that is
 * not listed (device not connected yet, node created at run time...) can be
 * typed or dropped from the device explorer.
 */
class SCORE_LIB_PROCESS_EXPORT PortAddressComboBox final : public QComboBox
{
  W_OBJECT(PortAddressComboBox)
public:
  PortAddressComboBox(
      Device::DeviceList& devices, PortType type, bool inlet, QWidget* parent);
  ~PortAddressComboBox() override;

  void setAddress(const State::AddressAccessor& addr);
  const State::AddressAccessor& address() const noexcept { return m_address; }

  //! One more entry at the end of the drop-down, that does something else than set
  //! an address: only a click on it does, not the wheel nor the keyboard. It is there
  //! while `available` is true.
  void addAction(
      const QString& name, std::function<void()> action,
      std::function<bool()> available = {});

  //! Rebuilds the drop-down from the devices.
  void reload();

  void showPopup() override;
  void hidePopup() override;

  void addressChanged(const State::AddressAccessor& arg_1)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, addressChanged, arg_1)

  //! Without the device, unless it is being edited: for narrow places.
  void setShort(bool b);

private:
  bool eventFilter(QObject* obj, QEvent* event) override;
  struct Action
  {
    QString name;
    std::function<void()> run;
    std::function<bool()> available;
  };
  std::vector<int> availableActions() const;
  //! In the entries that are shown, or -1
  int actionAt(int row) const;
  void enableActions(bool enabled);
  void dragEnterEvent(QDragEnterEvent* event) override;
  void dropEvent(QDropEvent* event) override;

  void watch(Device::DeviceInterface& dev);
  void scheduleReload();
  void showAddress();
  QString shownText() const;
  bool event(QEvent* e) override;
  bool accepts(const State::AddressAccessor& addr) const;
  void commitText();
  void commit(State::AddressAccessor addr);

  QPointer<Device::DeviceList> m_devices;
  State::AddressAccessor m_address;
  std::vector<Action> m_actions;
  //! Those which are entries
  std::vector<int> m_shownActions;
  int m_clickedAction{-1};
  PortType m_type{};
  bool m_inlet{};
  bool m_reloadPending{};
  bool m_short{};
};

/**
 * @brief A PortAddressComboBox bound to a port: follows the port's address and
 * submits a ChangePortAddress command when the user picks another one.
 */
SCORE_LIB_PROCESS_EXPORT
PortAddressComboBox* makePortAddressCombo(
    const Process::Port& port, const score::DocumentContext& ctx, QWidget* parent);
}
