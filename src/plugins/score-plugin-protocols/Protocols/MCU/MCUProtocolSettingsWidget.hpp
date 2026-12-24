#pragma once
#include <Device/Protocol/DeviceSettings.hpp>
#include <Device/Protocol/ProtocolSettingsWidget.hpp>

#include <Protocols/MCU/MCUSpecificSettings.hpp>

#include <ossia/detail/flat_map.hpp>
#include <ossia/protocols/midi/midi.hpp>

#include <QString>

#include <libremidi/api.hpp>
#include <libremidi/port_information.hpp>

#include <memory>
#include <utility>
#include <vector>
#include <verdigris>

namespace libremidi
{
class observer;
}
namespace State
{
class AddressFragmentLineEdit;
}
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSortFilterProxyModel;
class QStandardItemModel;
class QTreeView;
class QTreeWidget;
class QTreeWidgetItem;
class QWidget;

namespace Protocols
{
/**
 * Settings for the MIDI Controller device: an ordered Mackie Control chain,
 * with one port pair per surface, or the devices on the port, each of which needs
 * picking out of a few hundred descriptions and giving a channel. The picker is
 * a filtered tree because that many devices do not fit a drop-down.
 */
class MCUSettingsWidget final : public Device::ProtocolSettingsWidget
{
  W_OBJECT(MCUSettingsWidget)

public:
  explicit MCUSettingsWidget(QWidget* parent = nullptr);
  ~MCUSettingsWidget();

private:
  void setDocumentContext(const score::DocumentContext&, const QString&) override;
  MCUSpecificSettings m_peers;
  Device::DeviceSettings getSettings() const override;

  void setSettings(const Device::DeviceSettings& settings) override;

  //! Show or hide the instrument picker.
  void updateKind();

  //! A name for the hardware the chosen ports belong to, empty when none is
  //! chosen.
  QString nameFromPorts() const;

  //! Rename the device, unless the user has named it themselves.
  void applyAutoName(const QString& name);

  void updateValidation();

  //! Name the device after the chosen description, or the port when none is
  //! chosen.
  void refreshAutoName();

  //! Fill the picker from the installed device maps.
  void populateDeviceMaps();
  QString selectedMap() const;

  //! What the user picked, which survives the search box filtering it away.
  QString chosenMap() const;

  //! What a raw MIDI channel is called; empty for a description.
  //! @see Protocols/MIDIDevices/MidiDeviceDatabase.hpp
  QString genericLabel(const QString& identity) const;

  //! The devices on the port, as the list holds them.
  MCUSpecificSettings::MapSlot slotAt(int row) const;
  struct InstrumentList;
  bool appendInstrument(const QString& identity);
  QTreeWidgetItem* addChosenDevice(
      const QString& identity, int channel, bool level = true);

  //! The lowest channel no chosen device is on, or -1 when all sixteen are.
  int freeChannel() const;

  //! Offer "Add instrument" only while there is a channel left to put one on.
  void updateAddEnabled();

  //! Fill the preview with the tree the chosen descriptions would build.
  void updatePreview();
  static QTreeWidgetItem* childNamed(QTreeWidgetItem* parent, const QString& name);
  QTreeWidgetItem* topNamed(const QString& name);
  static QString uniqueChild(QTreeWidgetItem* parent, const QString& name);
  void selectMap(const QString& identity);
  void updateDeviceMapSummary();

  void setupChain();
  void refreshChain(int row);
  void editSurface();
  void refreshPorts();
  void choosePorts();
  MCUSpecificSettings chainSettings() const;

  struct Ports
  {
    std::vector<libremidi::input_port> inputs;
    std::vector<libremidi::output_port> outputs;
    std::unique_ptr<libremidi::observer> observer;
    bool scanning{}, rescan{};
  };
  Ports& observePorts(libremidi::API api);
  void scanPorts(libremidi::API api);

  State::AddressFragmentLineEdit* m_name{};
  QComboBox* m_kind{};
  QComboBox* m_midiin{};
  QComboBox* m_midiout{};

  struct Pair
  {
    libremidi::API api{};
    libremidi::input_port input;
    libremidi::output_port output;
  };
  struct Surface
  {
    Pair ports;
    // Session only. Reordering takes the previous choices along with the row.
    ossia::flat_map<libremidi::API, Pair> previous;
  };
  Surface m_map;
  std::vector<Surface> m_surfaces;
  QLabel* m_surfaceLabel{};
  QWidget* m_chainBox{};
  QTreeWidget* m_chain{};
  QComboBox* m_backend{};
  QPushButton* m_removeSurface{};
  QPushButton* m_moveUp{};
  QPushButton* m_moveDown{};

  //! Everything that only concerns an instrument, shown and hidden together.
  QWidget* m_instrumentBox{};
  QLineEdit* m_search{};
  QTreeView* m_instruments{};
  QStandardItemModel* m_instrumentModel{};
  QSortFilterProxyModel* m_instrumentFilter{};
  QTreeWidget* m_chosen{};

  //! The tree the chosen descriptions would build.
  QTreeWidget* m_preview{};
  QLabel* m_summary{};

  Device::DeviceSettings m_current;

  //! Which library the picker currently holds, so that switching kinds
  //! refills it and staying on one does not.
  int m_populated{-1};

  //! @see chosenMap()
  QString m_chosenMap;

  //! The user took the last device off the port, rather than never adding one.
  bool m_listEmptied{};

  QPushButton* m_add{};

  //! The name this widget last filled in by itself: picking an instrument
  //! renames the device only while the user has not named it.
  QString m_autoName;

  // One snapshot per backend, including the backends of unselected rows.
  ossia::flat_map<libremidi::API, Ports> m_ports;
};
}
