// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "MCUProtocolSettingsWidget.hpp"

#include "MCUDevice.hpp"
#include "MCUProtocolFactory.hpp"
#include "MCUSpecificSettings.hpp"

#include <State/Widgets/AddressFragmentLineEdit.hpp>

#include <Device/Protocol/ProtocolSettingsWidget.hpp>

#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Protocols/MIDIDevices/MidiDeviceDatabase.hpp>
#include <Protocols/MIDIDevices/MidiPortResolve.hpp>
#include <Protocols/MIDIUtils.hpp>
#include <Protocols/Settings/MidiApis.hpp>

#include <score/model/Skin.hpp>
#include <score/tools/ThreadPool.hpp>
#include <score/widgets/MarginLess.hpp>

#include <ossia-qt/name_utils.hpp>

#include <QComboBox>
#include <QCoreApplication>
#include <QDebug>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QSortFilterProxyModel>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QString>
#include <QStringList>
#include <QStyleOptionComboBox>
#include <QStyledItemDelegate>
#include <QTreeView>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>
#include <QVariant>

#include <libremidi/libremidi.hpp>

#include <algorithm>
#include <array>
#if defined(LIBREMIDI_ALSA)
#include <libremidi/backends/alsa_seq/helpers.hpp>
#include <libremidi/backends/linux/alsa.hpp>
#if LIBREMIDI_ALSA_HAS_RAMWIDI
#include <libremidi/backends/alsa_raw/helpers.hpp>
#endif
#endif

#include <wobjectimpl.h>
W_OBJECT_IMPL(Protocols::MCUSettingsWidget)

namespace Protocols
{
namespace
{
// Keep the address and offline suffix visible without shortening the actual
// choice (including its accessible name and popup text).
class PortComboBox final : public QComboBox
{
public:
  using QComboBox::QComboBox;
  void initStyleOption(QStyleOptionComboBox* option) const override
  {
    QComboBox::initStyleOption(option);
    const auto rect = style()->subControlRect(
        QStyle::CC_ComboBox, option, QStyle::SC_ComboBoxEditField, this);
    option->currentText = option->fontMetrics.elidedText(
        option->currentText, Qt::ElideMiddle, std::max(0, rect.width() - 6));
  }
};

enum SurfaceColumn
{
  NumberColumn,
  BankSlotsColumn,
  BackendColumn,
  InputPortColumn,
  OutputPortColumn,
  StatusColumn
};

enum InstrumentRole
{
  //! "Moog Matriarch" on a device row, "Moog" on a manufacturer row, so that
  //! either half of the name matches.
  SearchRole = Qt::UserRole + 1,
  //! A description's identity, as `<source>/<file>.midimap.json`.
  MapRole
};

const auto instrumentMimeType = QStringLiteral("application/x-ossia-midi-device-map");

struct InstrumentFilter final : QSortFilterProxyModel
{
  using QSortFilterProxyModel::QSortFilterProxyModel;

  QStringList mimeTypes() const override { return {instrumentMimeType}; }
  Qt::DropActions supportedDragActions() const override { return Qt::CopyAction; }

  QMimeData* mimeData(const QModelIndexList& indexes) const override
  {
    if(indexes.isEmpty())
      return nullptr;

    // Both cells of one selected row describe the same map.
    const auto id = indexes.front().siblingAtColumn(0).data(MapRole).toString();
    if(id.isEmpty())
      return nullptr;

    auto* data = new QMimeData;
    data->setData(instrumentMimeType, id.toUtf8());
    return data;
  }
};

// A saved port not offered by the current observer. Unlike "(none)",
// keeping this entry selected must not erase the port from a chain.
constexpr int keepSavedPort = -2;

//! Index into the port vectors, -1 for "(none)", or keepSavedPort.
int portIndex(const QComboBox& combo)
{
  const auto data = combo.currentData();
  return data.isValid() ? data.toInt() : -1;
}

QString portName(const libremidi::port_information& p)
{
  if(p.port == libremidi::port_information{}.port)
    return QObject::tr("(none)");
  auto name = QString::fromStdString(p.display_name.empty() ? p.port_name : p.display_name);
#if defined(LIBREMIDI_ALSA)
  if(p.api == libremidi::API::ALSA_SEQ)
  {
    const auto [client, port] = libremidi::alsa_seq::seq_from_port_handle(p.port);
    name += QStringLiteral(" (%1:%2)").arg(client).arg(port);
  }
#endif
#if defined(LIBREMIDI_ALSA) && LIBREMIDI_ALSA_HAS_RAMWIDI
  // VirMIDI can expose dozens of subdevices with exactly the same name.
  if(p.api == libremidi::API::ALSA_RAW)
    name += QStringLiteral(" (%1)").arg(
        QString::fromStdString(libremidi::raw_from_port_handle(p.port).to_string()));
#endif
  return name;
}

/**
 * A node-address name for a piece of hardware, from what a driver calls one of
 * its ports.
 *
 * A port name carries three things an address should not: which of the device's
 * ports this is ("MIDI 1", "Port-0"), the brand, and punctuation. `M-Audio
 * Keystation Pro 88 MIDI 1` is `KeystationPro88`.
 */
QString hardwareName(QString raw, const QString& manufacturer)
{
  static const QRegularExpression tail{
      R"([ _-]*(MIDI|Port)[ _-]*\d*$)", QRegularExpression::CaseInsensitiveOption};
  raw.remove(tail);

  raw = MIDIDevices::withoutBrand(raw, manufacturer);

  // A brand the port names but the manufacturer field does not.
  static const QRegularExpression brand{
      R"(^\s*(M[ _-]?Audio|Akai( Professional)?|Arturia|Novation|Korg|Roland|Yamaha|Behringer|Native Instruments|Focusrite|PreSonus|Nektar|Alesis|Icon|Steinberg|Denon|Numark|Pioneer( DJ)?|Hercules|Elektron|Moog|Teenage Engineering)\b)",
      QRegularExpression::CaseInsensitiveOption};
  raw.remove(brand);

  raw = raw.trimmed();
  ossia::net::sanitize_name(raw);
  return raw;
}

/**
 * What two spellings of one brand have in common.
 *
 * Each source writes a brand however it feels like -- "Korg" and "KORG",
 * "Allen & Heath" and "Allen&Heath" -- and a tree grouped on the text shows
 * one brand as many times as its documents change their mind.
 */
QString brandKey(const QString& manufacturer)
{
  QString key;
  key.reserve(manufacturer.size());
  for(const QChar c : manufacturer)
    if(!c.isSpace())
      key += c.toCaseFolded();
  return key;
}

//! A channel is 1-16 and nothing else, so it is edited by something that
//! cannot say otherwise.
struct ChannelDelegate final : QStyledItemDelegate
{
  using QStyledItemDelegate::QStyledItemDelegate;

  QWidget* createEditor(
      QWidget* parent, const QStyleOptionViewItem&, const QModelIndex&) const override
  {
    auto* box = new QSpinBox{parent};
    box->setRange(1, 16);
    return box;
  }
};

/**
 * A name as the device tree would spell it.
 *
 * Through the std::string overload, which is the one the protocol uses: the
 * QString one walks QChars rather than bytes, so the two disagree on every
 * name outside ASCII and the preview would show a tree that is not built.
 */
QString sanitized(std::string name)
{
  ossia::net::sanitize_name(name);
  return QString::fromStdString(name);
}

//! A column that shows but does not take dictation.
struct ReadOnlyDelegate final : QStyledItemDelegate
{
  using QStyledItemDelegate::QStyledItemDelegate;

  QWidget* createEditor(
      QWidget*, const QStyleOptionViewItem&, const QModelIndex&) const override
  {
    return nullptr;
  }
};

QString backendLabel(libremidi::API api)
{
  if(api == libremidi::API::ALSA_SEQ)
    return QObject::tr("ALSA seq.");
  if(api == libremidi::API::ALSA_RAW)
    return QObject::tr("ALSA raw");
  return Settings::midiApiName(api);
}

template <typename Port>
void showPorts(
    QComboBox& combo, const std::vector<Port>& live, const Port& saved, int index)
{
  const QSignalBlocker block{combo};
  combo.clear();
  combo.addItem(QObject::tr("(none)"), -1);
  for(int i = 0; i < std::ssize(live); ++i)
  {
    combo.addItem(portName(live[i]), i);
    combo.setItemData(i + 1, combo.itemText(i + 1), Qt::ToolTipRole);
  }
  if(index < 0 && saved.port != Port{}.port)
  {
    combo.addItem(QObject::tr("%1 (offline)").arg(portName(saved)), keepSavedPort);
    combo.setCurrentIndex(combo.count() - 1);
  }
  else
    combo.setCurrentIndex(index + 1);
  combo.setToolTip(combo.currentText());
}
}

struct MCUSettingsWidget::InstrumentList final : QTreeWidget
{
  MCUSettingsWidget& editor;

  InstrumentList(MCUSettingsWidget& owner, QWidget* parent)
      : QTreeWidget{parent}
      , editor{owner}
  {
    setDragDropMode(DropOnly);
    setDropIndicatorShown(false);
  }

  QStringList mimeTypes() const override { return {instrumentMimeType}; }
  Qt::DropActions supportedDropActions() const override { return Qt::CopyAction; }

  bool dropMimeData(
      QTreeWidgetItem*, int, const QMimeData* data, Qt::DropAction action) override
  {
    if(action != Qt::CopyAction)
      return false;
    const auto id = QString::fromUtf8(data->data(instrumentMimeType));
    if(!MIDIDevices::genericChannel(id) && !MIDIDevices::Database::instance().find(id))
      return false;
    return editor.appendInstrument(id);
  }
};

MCUSettingsWidget::MCUSettingsWidget(QWidget* parent)
    : ProtocolSettingsWidget(parent)
{
  connect(
      this, &Device::ProtocolSettingsWidget::changed, this,
      &MCUSettingsWidget::updateValidation);
  m_name = new State::AddressFragmentLineEdit{this};
  connect(m_name, &QLineEdit::textEdited, this, [this] { m_autoName.clear(); });
  checkForChanges(m_name);

  m_kind = new QComboBox{this};
  m_kind->setObjectName("controllerKind");
  m_kind->addItem(tr("Mackie Control (MCU)"), int(MCUSpecificSettings::MCU));
  m_kind->addItem(
      tr("Controller or instrument (device map)"),
      int(MCUSpecificSettings::MidiDeviceMap));

  // The device map covers both kinds of hardware and several hundred devices;
  // a Mackie surface is the special case.
  m_kind->setCurrentIndex(
      m_kind->findData(int(MCUSpecificSettings::MidiDeviceMap)));

  auto* lay = new QFormLayout;
  lay->setFormAlignment(Qt::AlignTop);
  lay->addRow(tr("Name"), m_name);
  lay->addRow(tr("Mode"), m_kind);

  m_surfaceLabel = new QLabel{this};
  m_surfaceLabel->setObjectName("mcuSurfaceLabel");
  m_surfaceLabel->setFont(score::Skin::instance().SectionTitleFont);
  lay->addRow(m_surfaceLabel);
  m_backend = new QComboBox{this};
  m_backend->setObjectName("mcuBackend");
  for(auto api : Settings::selectableMidiApis())
    m_backend->addItem(Settings::midiApiName(api), int(api));
  lay->addRow(tr("MIDI backend"), m_backend);
  m_midiin = new PortComboBox{this};
  m_midiout = new PortComboBox{this};
  m_midiin->setObjectName("midiInput");
  m_midiout->setObjectName("midiOutput");
  for(auto* combo : {m_midiin, m_midiout})
  {
    combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    combo->setMinimumContentsLength(12);
    combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  }
  lay->addRow(tr("MIDI input"), m_midiin);
  lay->addRow(tr("MIDI output"), m_midiout);
  setupChain();
  lay->addRow(m_chainBox);

  /// The instrument picker ///
  m_instrumentBox = new QWidget{this};
  {
    auto panes = new score::MarginLess<QHBoxLayout>{m_instrumentBox};
    auto* left = new QWidget{m_instrumentBox};
    panes->addWidget(left, 4);

    auto box = new score::MarginLess<QVBoxLayout>{left};

    m_search = new QLineEdit{left};
    m_search->setPlaceholderText(tr("Search an instrument..."));
    m_search->setClearButtonEnabled(true);
    box->addWidget(m_search);

    m_instrumentModel = new QStandardItemModel{left};
    m_instrumentModel->setHorizontalHeaderLabels({tr("Device"), tr("Configuration")});

    m_instrumentFilter = new InstrumentFilter{left};
    m_instrumentFilter->setSourceModel(m_instrumentModel);
    m_instrumentFilter->setFilterRole(SearchRole);
    m_instrumentFilter->setFilterCaseSensitivity(Qt::CaseInsensitive);
    // So that a manufacturer stays in the tree while one of its instruments
    // matches: the search is on the leaves.
    m_instrumentFilter->setRecursiveFilteringEnabled(true);

    m_instruments = new QTreeView{left};
    m_instruments->setObjectName("picker");
    m_instruments->setModel(m_instrumentFilter);
    m_instruments->setDragDropMode(QAbstractItemView::DragOnly);

    // Visible: it is what the user drags to widen the name column.
    auto* header = m_instruments->header();
    header->setSectionResizeMode(QHeaderView::Interactive);
    header->setStretchLastSection(true);
    header->setMinimumSectionSize(60);
    m_instruments->setHeaderHidden(false);
    m_instruments->setUniformRowHeights(true);
    m_instruments->setAllColumnsShowFocus(true);
    m_instruments->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_instruments->setSelectionMode(QAbstractItemView::SingleSelection);
    m_instruments->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_instruments->setMinimumHeight(160);
    box->addWidget(m_instruments, 1);

    auto sub = new QFormLayout;
    /*
     * A MIDI cable carries sixteen channels, so one port can reach several
     * instruments at once. Each row is one of them, with the channel it is set
     * to edited where it is read.
     */
    m_chosen = new InstrumentList{*this, left};
    m_chosen->setObjectName("chosen");
    m_chosen->setHeaderLabels({tr("Device"), tr("Channel"), tr("Own level")});
    m_chosen->setRootIsDecorated(false);
    m_chosen->setUniformRowHeights(true);
    m_chosen->setSelectionMode(QAbstractItemView::SingleSelection);
    m_chosen->setEditTriggers(
        QAbstractItemView::DoubleClicked | QAbstractItemView::SelectedClicked
        | QAbstractItemView::EditKeyPressed);
    m_chosen->setItemDelegateForColumn(1, new ChannelDelegate{m_chosen});
    // The name is the description's, and an edit of it would be dropped on the
    // next read; the level is a checkbox and needs no editor either.
    m_chosen->setItemDelegateForColumn(0, new ReadOnlyDelegate{m_chosen});
    m_chosen->setItemDelegateForColumn(2, new ReadOnlyDelegate{m_chosen});
    m_chosen->setMaximumHeight(120);
    m_chosen->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_chosen->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_chosen->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_chosen->header()->setStretchLastSection(false);

    m_add = new QPushButton{tr("Add instrument"), left};
    auto* add = m_add;
    auto* remove = new QPushButton{tr("Remove"), left};
    remove->setObjectName("removeInstrument");
    remove->setEnabled(false);

    auto* row = new QHBoxLayout;
    row->addWidget(add);
    row->addWidget(remove);
    row->addStretch(1);

    sub->addRow(m_chosen);
    sub->addRow(QString{}, row);

    connect(add, &QPushButton::clicked, this, [this] { appendInstrument(chosenMap()); });
    connect(remove, &QPushButton::clicked, this, [this] {
      if(auto* item = m_chosen->currentItem())
      {
        delete item;
        m_listEmptied = m_chosen->topLevelItemCount() == 0;
        updateAddEnabled();
        updatePreview();
        changed();
      }
    });
    connect(
        m_chosen, &QTreeWidget::currentItemChanged, this,
        [this, remove](QTreeWidgetItem* item) {
      remove->setEnabled(item != nullptr);
      if(item)
        selectMap(item->data(0, MapRole).toString());
      updatePreview();
    });
    connect(m_chosen, &QTreeWidget::itemChanged, this, [this] {
      updateAddEnabled();
      changed();
    });

    box->addLayout(sub);

    m_summary = new QLabel{left};
    m_summary->setTextFormat(Qt::PlainText);
    m_summary->setWordWrap(true);
    box->addWidget(m_summary);
  }
  {
    /*
     * What the device will look like once connected. The names come from the
     * same rules the protocol builds with, so the two cannot drift; nothing
     * here is editable, and a description too large to show in full is cut
     * short rather than making the dialog wait for it.
     */
    auto* panes = qobject_cast<QHBoxLayout*>(m_instrumentBox->layout());
    m_preview = new QTreeWidget{m_instrumentBox};
    m_preview->setObjectName("preview");
    m_preview->setHeaderLabels({tr("Preview")});
    m_preview->setSelectionMode(QAbstractItemView::NoSelection);
    m_preview->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_preview->setUniformRowHeights(true);
    m_preview->setFocusPolicy(Qt::NoFocus);
    m_preview->setMinimumWidth(150);
    m_preview->hide();
    panes->addWidget(m_preview, 2);
  }

  lay->addRow(m_instrumentBox);

  connect(m_search, &QLineEdit::textChanged, this, [this](const QString& text) {
    m_instrumentFilter->setFilterFixedString(text);
    if(text.isEmpty())
      m_instruments->collapseAll();
    else
      m_instruments->expandAll();
  });

  connect(
      m_instruments, &QTreeView::doubleClicked, this, [this](const QModelIndex& idx) {
    appendInstrument(idx.siblingAtColumn(0).data(MapRole).toString());
  });

  connect(
      m_instruments->selectionModel(), &QItemSelectionModel::selectionChanged, this,
      [this] {
    if(const auto live = selectedMap(); !live.isEmpty())
      m_chosenMap = live;
    refreshAutoName();
    updateAddEnabled();
    updateDeviceMapSummary();
    updatePreview();
    changed();
  });

  connect(
      m_kind, qOverload<int>(&QComboBox::currentIndexChanged), this,
      &MCUSettingsWidget::updateKind);

  checkForChanges(m_kind);
  for(auto* combo : {m_midiin, m_midiout})
    connect(
        combo, &QComboBox::currentIndexChanged, this, &MCUSettingsWidget::choosePorts);
  setLayout(lay);
  m_map.ports.api = getCurrentAPI();
  updateKind();
  updateAddEnabled();
  updateValidation();
}

void MCUSettingsWidget::setupChain()
{
  m_chainBox = new QWidget{this};
  auto* box = new score::MarginLess<QVBoxLayout>{m_chainBox};
  m_chain = new QTreeWidget{m_chainBox};
  m_chain->setObjectName("mcuChain");
  m_chain->setAccessibleName(tr("Surface order (left to right)"));
  m_chain->setHeaderLabels(
      {tr("Surface"), tr("Bank slots"), tr("MIDI backend"), tr("MIDI input"),
       tr("MIDI output"), tr("Port status")});
  auto* header = m_chain->headerItem();
  header->setToolTip(NumberColumn, tr("Select a surface to edit its MIDI ports above."));
  header->setToolTip(BankSlotsColumn, tr("An offline surface keeps its eight slots."));
  header->setToolTip(InputPortColumn, tr("Receives controls from the surface."));
  header->setToolTip(OutputPortColumn, tr("Sends feedback to the surface."));
  m_chain->setRootIsDecorated(false);
  m_chain->setSelectionMode(QAbstractItemView::SingleSelection);
  m_chain->setTextElideMode(Qt::ElideMiddle);
  m_chain->header()->setStretchLastSection(false);
  m_chain->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
  for(int col : {InputPortColumn, OutputPortColumn})
    m_chain->header()->setSectionResizeMode(col, QHeaderView::Stretch);
  m_chain->setMaximumHeight(m_chain->fontMetrics().lineSpacing() * 7);
  box->addWidget(m_chain);
  auto* buttons = new QHBoxLayout;
  auto* add = new QPushButton{tr("Add surface"), m_chainBox};
  add->setToolTip(tr("For independent banks, add a separate MIDI Controller device."));
  m_removeSurface = new QPushButton{tr("Remove"), m_chainBox};
  m_moveUp = new QPushButton{tr("Move up"), m_chainBox};
  m_moveDown = new QPushButton{tr("Move down"), m_chainBox};
  m_removeSurface->setObjectName("mcuRemoveSurface");
  m_moveUp->setObjectName("mcuMoveUp");
  m_moveDown->setObjectName("mcuMoveDown");
  for(auto* b : {add, m_removeSurface, m_moveUp, m_moveDown})
    buttons->addWidget(b);
  buttons->addStretch(1);
  box->addLayout(buttons);
  auto* hint = new QLabel{
      tr("Arrange surfaces from left to right. All surfaces in this list share a bank."),
      m_chainBox};
  hint->setWordWrap(true);
  box->addWidget(hint);
  box->addStretch(1);
  connect(add, &QPushButton::clicked, this, [this] {
    m_surfaces.push_back(
        {{libremidi::API(m_backend->currentData().toInt()), {}, {}}, {}});
    refreshChain(int(m_surfaces.size()) - 1);
    m_backend->setFocus();
  });
  connect(m_removeSurface, &QPushButton::clicked, this, [this] {
    const int row = m_chain->currentIndex().row();
    m_surfaces.erase(m_surfaces.begin() + row);
    refreshChain(std::min(row, int(m_surfaces.size()) - 1));
    m_chain->setFocus();
  });
  auto move = [this](int step) {
    const int row = m_chain->currentIndex().row();
    std::swap(m_surfaces[row], m_surfaces[row + step]);
    refreshChain(row + step);
    m_chain->setFocus();
  };
  connect(m_moveUp, &QPushButton::clicked, this, [move] { move(-1); });
  connect(m_moveDown, &QPushButton::clicked, this, [move] { move(1); });
  connect(
      m_chain, &QTreeWidget::currentItemChanged, this, &MCUSettingsWidget::editSurface);
  connect(m_backend, &QComboBox::currentIndexChanged, this, [this] {
    const int row = m_chain->currentIndex().row();
    const bool mcu = m_kind->currentData().toInt() == MCUSpecificSettings::MCU;
    if(mcu && row < 0)
      return;
    auto& surface = mcu ? m_surfaces[row] : m_map;
    const auto api = libremidi::API(m_backend->currentData().toInt());
    surface.previous[surface.ports.api] = std::move(surface.ports);
    surface.ports = std::move(surface.previous[api]);
    surface.ports.api = api;
    surface.ports.input.api = surface.ports.output.api = api;
    refreshPorts();
    changed();
  });
}

void MCUSettingsWidget::refreshChain(int row)
{
  const QSignalBlocker block{m_chain};
  m_chain->clear();
  for(int i = 0; i < std::ssize(m_surfaces); ++i)
    new QTreeWidgetItem{
        m_chain, {QString::number(i + 1), tr("%1-%2").arg(8 * i + 1).arg(8 * i + 8)}};
  m_chain->setCurrentItem(m_chain->topLevelItem(row));
  editSurface();
  changed();
}

void MCUSettingsWidget::editSurface()
{
  const int row = m_chain->currentIndex().row();
  const bool selected = row >= 0 && row < std::ssize(m_surfaces);
  m_removeSurface->setEnabled(selected && m_surfaces.size() > 1);
  m_moveUp->setEnabled(selected && row > 0);
  m_moveDown->setEnabled(selected && row + 1 < std::ssize(m_surfaces));
  if(!selected)
    return;
  m_surfaceLabel->setText(tr("Surface %1").arg(row + 1));
  refreshPorts();
}

namespace
{
void runMidiScan(auto task)
{
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
  score::TaskPool::instance().post(std::move(task));
#else
  // Some native APIs require an observer on the application thread.
  task();
#endif
}
}

MCUSettingsWidget::Ports& MCUSettingsWidget::observePorts(libremidi::API api)
{
  auto [it, inserted] = m_ports.try_emplace(api);
  if(inserted)
  {
    const auto apis = Settings::selectableMidiApis();
    if(std::find(apis.begin(), apis.end(), api) != apis.end())
      scanPorts(api);
  }
  return it->second;
}

void MCUSettingsWidget::scanPorts(libremidi::API api)
{
  auto& state = m_ports.at(api);
  if(state.scanning)
  {
    state.rescan = true;
    return;
  }
  state.scanning = true;
  // Move the observer, not references into the flat_map. Hotplug notifications
  // during a scan request one follow-up snapshot on the GUI thread.
  runMidiScan([widget = QPointer{this}, api, obs = std::move(state.observer)]() mutable {
    Ports snapshot;
    try
    {
      if(!obs)
      {
        libremidi::observer_configuration conf;
        conf.track_hardware = conf.track_virtual = conf.track_network = true;
        conf.notify_in_constructor = false;
        auto rescan = [widget, api](const auto&) {
          QMetaObject::invokeMethod(QCoreApplication::instance(), [widget, api] {
            if(widget)
              widget->scanPorts(api);
          }, Qt::QueuedConnection);
        };
        conf.input_added = conf.input_removed = rescan;
        conf.output_added = conf.output_removed = rescan;
        obs = std::make_unique<libremidi::observer>(
            conf, libremidi::observer_configuration_for(api));
      }
      snapshot.inputs = obs->get_input_ports();
      snapshot.outputs = obs->get_output_ports();
    }
    catch(const std::exception& e)
    {
      qWarning() << "MIDI observer unavailable:" << e.what();
    }
    snapshot.observer = std::move(obs);
    QMetaObject::invokeMethod(
        QCoreApplication::instance(),
        [widget, api, ports = std::move(snapshot)]() mutable {
      if(!widget)
      {
        if(ports.observer)
          runMidiScan([obs = std::move(ports.observer)]() mutable { obs.reset(); });
        return;
      }
      auto& current = widget->m_ports.at(api);
      const bool again = current.rescan;
      current = std::move(ports);
      if(again)
        widget->scanPorts(api);
      widget->refreshPorts();
      widget->changed();
    }, Qt::QueuedConnection);
  });
}

void MCUSettingsWidget::choosePorts()
{
  const bool mcu = m_kind->currentData().toInt() == MCUSpecificSettings::MCU;
  const int row = m_chain->currentIndex().row();
  if(mcu && row < 0)
    return;
  auto& pair = mcu ? m_surfaces[row].ports : m_map.ports;
  const auto& ports = observePorts(pair.api);
  const int in = portIndex(*m_midiin), out = portIndex(*m_midiout);
  if(in != keepSavedPort)
    pair.input = in >= 0 ? ports.inputs[in] : libremidi::input_port{};
  if(out != keepSavedPort)
    pair.output = out >= 0 ? ports.outputs[out] : libremidi::output_port{};
  pair.input.api = pair.output.api = pair.api;
  refreshPorts();
  if(!mcu || m_surfaces.size() == 1)
    refreshAutoName();
  changed();
}

void MCUSettingsWidget::setDocumentContext(
    const score::DocumentContext& doc, const QString& originalName)
{
  m_peers = {};
  m_peers.mode = MCUSpecificSettings::MCU;
  if(auto* devices = doc.findPlugin<Explorer::DeviceDocumentPlugin>())
    MCUDevice::appendPeerClaims(m_peers, *devices, originalName);
}

void MCUSettingsWidget::refreshPorts()
{
  const bool mcu = m_kind->currentData().toInt() == MCUSpecificSettings::MCU;
  const int selected = mcu ? m_chain->currentIndex().row() : 0;
  if(selected < 0)
    return;
  const auto api = mcu ? m_surfaces[selected].ports.api : m_map.ports.api;
  const QSignalBlocker backend{m_backend};
  if(m_backend->findData(int(api)) < 0)
  {
    const auto name = QString::fromStdString(MIDIPorts::apiName(api));
    m_backend->addItem(
        tr("Unavailable (%1)").arg(name.isEmpty() ? QString::number(int(api)) : name),
        int(api));
  }
  m_backend->setCurrentIndex(m_backend->findData(int(api)));
  if(!mcu)
  {
    // Use the device-map runtime's matching policy, including its legacy
    // fallback, but never invent a port for an unconfigured direction.
    const auto& ports = observePorts(api);
    auto show = [api](QComboBox& combo, auto& port, const auto& live) {
      int index = -1;
      if(port.port != libremidi::port_information{}.port)
        index = MIDIPorts::resolvePortIndex(port, api, live);
      showPorts(combo, live, port, index);
      if(index < 0)
        return;
      const auto& matched = live[index];
      if(!MCUPorts::sameEndpoint(port, matched) || !MCUPorts::matches(port, matched))
      {
        // The runtime can make a best guess. Show which port it picked but
        // don't silently commit that guess on an unrelated settings edit.
        const QSignalBlocker block{combo};
        combo.addItem(tr("%1 (automatic match)").arg(portName(matched)), keepSavedPort);
        combo.setCurrentIndex(combo.count() - 1);
        combo.setToolTip(
            tr("Saved: %1. Select the live port to confirm the new assignment.")
                .arg(portName(port)));
      }
      else
        port = matched;
    };
    show(*m_midiin, m_map.ports.input, ports.inputs);
    show(*m_midiout, m_map.ports.output, ports.outputs);
    return;
  }

  // Resolve the whole layout against the same snapshot before displaying it.
  auto saved = chainSettings();
  saved.includeClaims(m_peers);
  const auto listed = [](int) { return true; };
  for(int row = 0; row < std::ssize(m_surfaces); ++row)
  {
    auto& pair = m_surfaces[row].ports;
    const auto& ports = observePorts(pair.api);
    const int in = MCUPorts::resolve(saved.input_handle, row, ports.inputs, listed);
    const int out = MCUPorts::resolve(saved.output_handle, row, ports.outputs, listed);
    if(in >= 0)
      pair.input = ports.inputs[in];
    if(out >= 0)
      pair.output = ports.outputs[out];
    if(row == selected)
    {
      showPorts(*m_midiin, ports.inputs, pair.input, in);
      showPorts(*m_midiout, ports.outputs, pair.output, out);
    }

    auto* item = m_chain->topLevelItem(row);
    item->setText(BackendColumn, backendLabel(pair.api));
    item->setText(InputPortColumn, portName(pair.input));
    item->setText(OutputPortColumn, portName(pair.output));
    for(int col : {BackendColumn, InputPortColumn, OutputPortColumn})
      item->setToolTip(col, item->text(col));

    using Issue = MCUSpecificSettings::SurfaceIssue;
    QString status;
    QString tip;
    switch(saved.surfaceIssue(row).kind)
    {
      case Issue::NoPorts:
        status = tr("No ports");
        break;
      case Issue::NoInput:
        status = tr("No input");
        break;
      case Issue::NoOutput:
        status = tr("No output");
        break;
      case Issue::None:
        if(m_peers.claims(pair.input, pair.output))
          status = tr("Conflict");
        else if(in < 0 || out < 0)
        {
          tip = tr(
              "After plugging in the surface, use Reconnect in the Device Explorer.");
          if(in < 0 && out < 0)
            status = tr("Offline");
          else
            status = in < 0 ? tr("Input offline") : tr("Output offline");
        }
        else
          status = tr("Available");
        break;
      default:
        status = tr("Conflict");
        break;
    }
    item->setText(StatusColumn, status);
    item->setToolTip(StatusColumn, tip);
  }
}

MCUSettingsWidget::~MCUSettingsWidget()
{
  for(auto& [api, ports] : m_ports)
    if(ports.observer)
      runMidiScan([obs = std::move(ports.observer)]() mutable { obs.reset(); });
}

/**
 * Name the device after what it talks to: the hardware a chosen description
 * names, and the port otherwise.
 *
 * The description wins because it names one piece of hardware, while a port
 * may carry several devices on different channels and its name would then
 * describe none of them in particular.
 */
void MCUSettingsWidget::refreshAutoName()
{
  // The model, not the label: the preset belongs in the picker, not in every
  // address under the device.
  if(m_kind->currentData().toInt() == MCUSpecificSettings::MCU)
    return applyAutoName(nameFromPorts());
  if(const auto* e = MIDIDevices::Database::instance().find(chosenMap()))
  {
    applyAutoName(hardwareName(
        QString::fromStdString(e->header.model),
        QString::fromStdString(e->header.manufacturer)));
    return;
  }

  applyAutoName(nameFromPorts());
}

void MCUSettingsWidget::updateValidation()
{
  const auto settings = getSettings();
  const auto& midi = *MCUSpecificSettings::from(settings.deviceSpecificSettings);
  QString error;
  if(midi.mode == MCUSpecificSettings::MidiDeviceMap)
  {
    const int conflict = midi.conflictingChannel();
    if(conflict < 0)
      error = tr("Choose a MIDI channel from 1 to 16.");
    else if(conflict)
      error = tr("MIDI channel %1 is already in use. Choose a different channel.")
                  .arg(conflict);
    else if(midi.input_handle.empty() && midi.output_handle.empty())
      error = tr("Select a MIDI input, a MIDI output, or both.");
    else if(midi.maps.empty())
      error = tr("Choose an instrument or a generic MIDI channel.");
  }
  else
  {
    using Issue = MCUSpecificSettings::SurfaceIssue;
    for(std::size_t i = 0; i < midi.input_handle.size() && error.isEmpty(); ++i)
    {
      const auto issue = midi.surfaceIssue(i);
      switch(issue.kind)
      {
        case Issue::None:
          if(m_peers.claims(midi.input_handle[i], midi.output_handle[i]))
            error = tr("Surface %1 uses a port assigned to another controller.")
                        .arg(i + 1);
          break;
        case Issue::NoPorts:
          error = tr("Select a MIDI input and output for surface %1.").arg(i + 1);
          break;
        case Issue::NoInput:
          error = tr("Select a MIDI input for surface %1.").arg(i + 1);
          break;
        case Issue::NoOutput:
          error = tr("Select a MIDI output for surface %1.").arg(i + 1);
          break;
        case Issue::WrongBackend:
          error = tr("Use one MIDI backend for both ports of surface %1.").arg(i + 1);
          break;
        case Issue::DuplicateInput:
          error = tr("Surface %1 uses the same MIDI input as surface %2.")
                      .arg(i + 1)
                      .arg(issue.other + 1);
          break;
        case Issue::DuplicateOutput:
          error = tr("Surface %1 uses the same MIDI output as surface %2.")
                      .arg(i + 1)
                      .arg(issue.other + 1);
          break;
      }
    }
  }
  setValidationError(error);
}

QString MCUSettingsWidget::nameFromPorts() const
{
  const auto& pair = m_kind->currentData().toInt() == MCUSpecificSettings::MCU
                         ? m_surfaces.front().ports
                         : m_map.ports;
  auto name = [](const auto& p) {
    return hardwareName(
        QString::fromStdString(p.device_name.empty() ? p.port_name : p.device_name),
        QString::fromStdString(p.manufacturer));
  };
  if(pair.input.port != libremidi::input_port{}.port)
    return name(pair.input);
  if(pair.output.port != libremidi::output_port{}.port)
    return name(pair.output);
  return {};
}

void MCUSettingsWidget::applyAutoName(const QString& name)
{
  if(name.isEmpty())
    return;

  if(!m_name->text().isEmpty() && m_name->text() != m_autoName)
    return;

  m_autoName = name;
  m_name->setText(name);
}

/**
 * Grouped by manufacturer, and by the source the description came from where
 * the manufacturer is unknown -- some sources describe only the control labels
 * a user gave their own hardware. Several hundred rows called "(unnamed)" would
 * be worse than one group saying where they came from.
 */
void MCUSettingsWidget::populateDeviceMaps()
{
  // The package holding the descriptions is installed from inside a running
  // score, into the folder the scan reads, so the list this fills has to be
  // built from what is on disk now rather than from the first scan of the run.
  MIDIDevices::Database::instance().refreshIfStale();

  m_instrumentModel->clear();
  m_instrumentModel->setHorizontalHeaderLabels({tr("Device"), tr("Configuration")});

  // clear() takes the columns and their widths with it.
  m_instruments->header()->resizeSection(
      0, m_instruments->fontMetrics().horizontalAdvance(QLatin1Char('M')) * 20);

  const auto& devices = MIDIDevices::Database::instance().devices();

  // One spelling per brand: the one most of its documents use.
  QHash<QString, QHash<QString, int>> spellings;
  spellings.reserve(devices.size());
  for(const auto& entry : devices)
    if(const auto brand = QString::fromStdString(entry.header.manufacturer);
       !brand.isEmpty())
      spellings[brandKey(brand)][brand]++;

  QHash<QString, QString> shown;
  shown.reserve(spellings.size());
  for(auto brand = spellings.cbegin(); brand != spellings.cend(); ++brand)
  {
    QString best;
    int most = 0;
    for(auto it = brand->cbegin(); it != brand->cend(); ++it)
      if(it.value() > most || (it.value() == most && it.key() < best))
      {
        best = it.key();
        most = it.value();
      }
    shown[brand.key()] = best;
  }

  /*
   * Raw MIDI, for hardware nothing in the library describes: a channel of note
   * on and off, control change, program change and pitch bend. First in the
   * tree, being the one row that is not a brand.
   */
  {
    auto* generic = new QStandardItem{tr("Generic")};
    generic->setData(generic->text(), SearchRole);
    generic->setSelectable(false);
    m_instrumentModel->appendRow(generic);

    const auto add = [&](const char* identity, const QString& detail, const QString& explanation) {
      const auto id = QString::fromLatin1(identity);
      auto* item = new QStandardItem{genericLabel(id)};
      item->setData(
          QString{generic->text() + " " + item->text() + " " + detail}, SearchRole);
      item->setData(id, MapRole);
      auto* configuration = new QStandardItem{detail};
      item->setToolTip(explanation);
      configuration->setToolTip(explanation);
      item->setData(QString{item->data(SearchRole).toString() + " " + explanation}, SearchRole);
      generic->appendRow({item, configuration});
    };

    add(MIDIDevices::genericChannelId, tr("By message type"),
        tr("Note on/off, control change, program change and pitch bend"));
    add(MIDIDevices::genericExpandedChannelId,
        tr("Per note, CC and program"),
        tr("MIDI channel with a separate node for each note, control and program"));
  }

  QHash<QString, QStandardItem*> groups;
  groups.reserve(shown.size());

  // Already sorted by manufacturer, then model, then preset.
  for(const auto& entry : devices)
  {
    const auto brand = QString::fromStdString(entry.header.manufacturer);
    auto key = brandKey(brand);
    auto group = shown.value(key, brand);
    if(group.isEmpty())
    {
      group = tr("Unnamed (%1)").arg(entry.source);
      key = brandKey(group);
    }

    auto*& groupItem = groups[key];
    if(!groupItem)
    {
      groupItem = new QStandardItem{group};
      groupItem->setData(group, SearchRole);
      groupItem->setSelectable(false);
      m_instrumentModel->appendRow(groupItem);
    }

    auto* item = new QStandardItem{entry.name()};
    // Searchable by the full name, not only by what the row shows.
    item->setData(QString{group + " " + entry.label() + " " + entry.source}, SearchRole);
    item->setData(entry.identity, MapRole);

    /*
     * What tells two documents of the same device apart. Several sources ship
     * one model under many configurations -- the E-mu P2000 has eighteen
     * documents all calling themselves "Audity 2000", one per ROM card, and
     * none of them states a preset -- so without this the picker offers
     * eighteen identical rows.
     */
    auto detail = QString::fromStdString(entry.header.description);
    if(detail.isEmpty())
      detail = QFileInfo{entry.file}.fileName();
    detail.remove(QLatin1String{".midimap.json"});
    auto* configuration = new QStandardItem{detail};
    item->setToolTip(item->text());
    configuration->setToolTip(detail);
    groupItem->appendRow({item, configuration});
  }
}

QString MCUSettingsWidget::selectedMap() const
{
  const auto rows = m_instruments->selectionModel()->selectedRows();
  if(rows.empty())
    return {};
  return rows.front().data(MapRole).toString();
}

/**
 * The map the user picked, which is not the same as the row the view happens to
 * be showing: typing in the search box filters the selected row out and clears
 * the selection, and that must not read as unpicking the device.
 */
MCUSpecificSettings::MapSlot MCUSettingsWidget::slotAt(int row) const
{
  MCUSpecificSettings::MapSlot slot;
  if(auto* item = m_chosen->topLevelItem(row))
  {
    slot.map = item->data(0, MapRole).toString();
    slot.channel = std::clamp(item->text(1).toInt(), 1, 16);
    slot.level = item->checkState(2) == Qt::Checked;
  }
  return slot;
}


bool MCUSettingsWidget::appendInstrument(const QString& identity)
{
  auto* item = addChosenDevice(identity, 0);
  if(!item)
    return false;
  m_chosen->scrollToItem(item);
  updateAddEnabled();
  updatePreview();
  changed();
  return true;
}

QTreeWidgetItem* MCUSettingsWidget::addChosenDevice(
    const QString& identity, int channel, bool level)
{
  if(identity.isEmpty())
    return nullptr;

  // Repeating a description is a rack of identical modules; repeating a
  // channel would be two subtrees listening to the same messages, whether or
  // not they are the same description.
  channel = channel < 1 ? freeChannel() : std::clamp(channel, 1, 16);
  if(channel < 1)
    return nullptr;

  for(int i = 0; i < m_chosen->topLevelItemCount(); i++)
    if(slotAt(i).channel == channel)
      return nullptr;

  auto name = genericLabel(identity);
  if(name.isEmpty())
  {
    name = identity;
    if(const auto* e = MIDIDevices::Database::instance().find(identity))
      name = e->name();
  }

  auto* item = new QTreeWidgetItem{m_chosen, {name, QString::number(channel)}};
  item->setData(0, MapRole, identity);
  item->setFlags(item->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsEditable);
  item->setToolTip(1, tr("Double-click or press F2 to change the MIDI channel."));
  item->setCheckState(2, level ? Qt::Checked : Qt::Unchecked);
  item->setToolTip(
      2, tr("Group this device's controls under its name."));
  m_listEmptied = false;
  return item;
}

/**
 * A cable carries sixteen channels, and the seventeenth device on it would be
 * indistinguishable from one of the others -- which is worth saying where the
 * user would otherwise press a button that does nothing.
 */
void MCUSettingsWidget::updateAddEnabled()
{
  if(!m_add)
    return;

  const bool room = freeChannel() >= 1;
  m_chosen->setAcceptDrops(room);
  m_add->setEnabled(room && !selectedMap().isEmpty());
  m_add->setToolTip(
      room ? QString{}
           : tr("All sixteen channels of this port already carry a device."));
}

int MCUSettingsWidget::freeChannel() const
{
  std::array<bool, 17> taken{};
  for(int i = 0; i < m_chosen->topLevelItemCount(); i++)
    if(const auto slot = slotAt(i); slot.channel >= 1 && slot.channel <= 16)
      taken[slot.channel] = true;

  for(int ch = 1; ch <= 16; ch++)
    if(!taken[ch])
      return ch;

  // A cable carries sixteen channels, and the seventeenth device on it would
  // be indistinguishable from one of the others.
  return -1;
}

QString MCUSettingsWidget::genericLabel(const QString& identity) const
{
  const auto expanded = MIDIDevices::genericChannel(identity);
  if(!expanded)
    return {};
  return *expanded ? tr("MIDI channel (expanded)") : tr("MIDI channel");
}

QString MCUSettingsWidget::chosenMap() const
{
  if(const auto live = selectedMap(); !live.isEmpty())
    return live;
  return m_chosenMap;
}

void MCUSettingsWidget::selectMap(const QString& identity)
{
  m_chosenMap = identity;
  m_instruments->setCurrentIndex(QModelIndex{});
  m_instruments->clearSelection();

  if(identity.isEmpty())
    return;

  for(int g = 0; g < m_instrumentModel->rowCount(); g++)
  {
    auto* groupItem = m_instrumentModel->item(g);
    for(int d = 0; d < groupItem->rowCount(); d++)
    {
      auto* item = groupItem->child(d);
      if(item->data(MapRole).toString() != identity)
        continue;

      if(const auto idx = m_instrumentFilter->mapFromSource(item->index());
         idx.isValid())
      {
        m_instruments->setCurrentIndex(idx);
        m_instruments->scrollTo(idx);
      }
      return;
    }
  }
}

/**
 * Show the tree the chosen descriptions would build.
 *
 * The names are the protocol's -- sanitized, and uniquified where two levels
 * would otherwise collide -- so that a preview is worth reading. A device with
 * thousands of controls is cut short: a patch list of that size says nothing a
 * reader cannot already see in the first hundred, and building it would make
 * the dialog wait.
 */
void MCUSettingsWidget::updatePreview()
{
  m_preview->clear();
  m_preview->setVisible(!chosenMap().isEmpty());

  // One description, starting at its groups: the level naming the device is
  // what the tree adds around it, and would be the same word on every row.
  const auto identity = chosenMap();

  if(const auto expanded = MIDIDevices::genericChannel(identity))
  {
    for(const auto* name : {"on", "off", "control", "program"})
    {
      auto* node = new QTreeWidgetItem{m_preview, {QString::fromLatin1(name)}};
      if(*expanded)
        new QTreeWidgetItem{node, {tr("0 ... 127")}};
    }
    new QTreeWidgetItem{m_preview, {QStringLiteral("pitchbend")}};
    m_preview->expandAll();
    return;
  }

  const auto* entry = MIDIDevices::Database::instance().find(identity);
  if(!entry)
    return;

  const auto map = MIDIDevices::Database::load(*entry);
  if(!map)
    return;

  //! Enough to show the shape of a device without paying for all of it.
  constexpr int maxControls = 200;

  int shown = 0;
  for(const auto& c : map->controls)
  {
    if(MIDIDevices::isNoteName(c))
      continue;

    if(shown++ >= maxControls)
    {
      new QTreeWidgetItem{m_preview, {tr("... and more")}};
      break;
    }

    QTreeWidgetItem* parent{};
    for(const auto& level : c.group)
    {
      const auto lvl = sanitized(level);
      parent = parent ? childNamed(parent, lvl) : topNamed(lvl);
    }

    const auto leaf = sanitized(c.name);

    auto* node = parent
                     ? new QTreeWidgetItem{parent, {uniqueChild(parent, leaf)}}
                     : new QTreeWidgetItem{
                           m_preview, {uniqueChild(m_preview->invisibleRootItem(), leaf)}};

    if(!c.value.labels.empty())
      new QTreeWidgetItem{node, {QStringLiteral("choice")}};
  }
  m_preview->expandAll();
}

//! A top-level level of that name, or a new one.
QTreeWidgetItem* MCUSettingsWidget::topNamed(const QString& name)
{
  for(int i = 0; i < m_preview->topLevelItemCount(); i++)
    if(m_preview->topLevelItem(i)->text(0) == name)
      return m_preview->topLevelItem(i);
  return new QTreeWidgetItem{m_preview, {name}};
}

//! An existing level of that name, or a new one: a group is shared by every
//! control that names it.
QTreeWidgetItem* MCUSettingsWidget::childNamed(QTreeWidgetItem* parent, const QString& name)
{
  for(int i = 0; i < parent->childCount(); i++)
    if(parent->child(i)->text(0) == name)
      return parent->child(i);

  auto* item = new QTreeWidgetItem{parent, {name}};
  item->setExpanded(true);
  return item;
}

//! What the tree will call a second node of the same name under one parent.
QString MCUSettingsWidget::uniqueChild(QTreeWidgetItem* parent, const QString& name)
{
  int n = 0;
  for(int i = 0; i < parent->childCount(); i++)
    if(parent->child(i)->text(0).section('.', 0, 0) == name)
      n++;
  return n == 0 ? name : name + "." + QString::number(n);
}

void MCUSettingsWidget::updateDeviceMapSummary()
{
  auto& db = MIDIDevices::Database::instance();

  const auto identity = chosenMap();

  if(const auto expanded = MIDIDevices::genericChannel(identity))
  {
    auto text = tr("One MIDI channel: notes, control changes, program changes and "
                   "pitch bend.");
    if(*expanded)
      text += " " + tr("Each note, control and program also has a node of its own.");
    m_summary->setText(text);
    return;
  }

  if(identity.isEmpty())
  {
    if(db.devices().empty())
      m_summary->setText(
          tr("Generic MIDI channels are available. Install MIDI device maps in the "
             "Package Manager for named instruments and controllers."));
    else
      m_summary->clear();
    return;
  }

  const auto* entry = db.find(identity);
  if(!entry)
  {
    m_summary->setText(tr("%1 is no longer in the library.").arg(identity));
    return;
  }

  const auto map = MIDIDevices::Database::load(*entry);
  if(!map)
  {
    m_summary->setText(tr("%1 could not be read.").arg(identity));
    return;
  }

  int controls = 0;
  for(const auto& c : map->controls)
    controls += MIDIDevices::isNoteName(c) ? 0 : 1;

  auto text = tr("%n control(s).", "", controls);
  if(const int names = int(map->controls.size()) - controls; names > 0)
    text += " " + tr("%n note name(s), which the tree leaves out.", "", names);

  // A map is only true for the configuration it describes, so anything the
  // description asks of the user belongs in front of them before they connect.
  if(!map->preset.name.empty())
    text += " " + tr("Set the device to: %1.")
                      .arg(QString::fromStdString(map->preset.name));
  if(!map->requirement.empty())
    text += " " + QString::fromStdString(map->requirement);

  /*
   * Where the description came from and who wrote it. Attribution is a
   * condition of redistributing most of these, so it belongs where someone
   * choosing one can see it rather than only in the file.
   */
  const auto& src = map->source;
  QStringList origin;
  if(!src.project.empty())
    origin << QString::fromStdString(src.project);
  if(!src.format.empty())
    origin << QString::fromStdString(src.format);
  if(!origin.isEmpty())
    text += "\n" + tr("From: %1").arg(origin.join(", "));

  if(!src.authors.empty())
  {
    QStringList who;
    for(const auto& a : src.authors)
      who << QString::fromStdString(a);

    // A description touched by a dozen people credits all of them; the summary
    // is not the place for the whole list.
    constexpr int shown = 4;
    const int extra = who.size() - shown;
    if(extra > 0)
      who = who.mid(0, shown) << tr("and %n other(s)", "", extra);
    text += "\n" + tr("By: %1").arg(who.join("; "));
  }

  if(!src.license.empty())
  {
    auto lic = QString::fromStdString(src.license);
    if(src.license == "NOASSERTION")
      lic = src.redistribution == "factual-documentation"
                ? tr("no licence: factual documentation of the hardware")
                : tr("no licence established");
    text += "\n" + tr("Licence: %1").arg(lic);
  }

  m_summary->setText(text);
}

void MCUSettingsWidget::updateKind()
{
  const auto mode
      = static_cast<MCUSpecificSettings::Mode>(m_kind->currentData().toInt());
  const bool picks = mode != MCUSpecificSettings::MCU;

  m_instrumentBox->setVisible(picks);
  m_surfaceLabel->setVisible(!picks);
  m_chainBox->setVisible(!picks);
  m_chainBox->setEnabled(!picks);
  if(!picks)
  {
    if(m_surfaces.empty())
      m_surfaces.push_back({m_map.ports, {}});
    refreshChain(std::max(0, m_chain->currentIndex().row()));
    return;
  }
  refreshPorts();

  // Filled the first time the tree is shown, not on construction: the scan
  // reads every description in the library, and a Mackie Control device never
  // looks at one.
  if(mode != m_populated)
  {
    m_populated = mode;
    populateDeviceMaps();
  }
  updateDeviceMapSummary();
}

MCUSpecificSettings MCUSettingsWidget::chainSettings() const
{
  MCUSpecificSettings midi;
  midi.mode = MCUSpecificSettings::MCU;
  if(!m_surfaces.empty())
    midi.api = m_surfaces.front().ports.api;
  midi.input_handle.reserve(m_surfaces.size());
  midi.output_handle.reserve(m_surfaces.size());
  for(const auto& surface : m_surfaces)
  {
    midi.input_handle.push_back(surface.ports.input);
    midi.output_handle.push_back(surface.ports.output);
  }
  return midi;
}

Device::DeviceSettings MCUSettingsWidget::getSettings() const
{
  Device::DeviceSettings s = m_current;
  s.name = m_name->text();
  s.protocol = MCUProtocolFactory::static_concreteKey();
  if(m_kind->currentData().toInt() == MCUSpecificSettings::MCU)
  {
    s.deviceSpecificSettings = QVariant::fromValue(chainSettings());
    return s;
  }

  auto midi = s.deviceSpecificSettings.value<MCUSpecificSettings>();
  midi.mode = MCUSpecificSettings::MidiDeviceMap;
  midi.api = m_map.ports.api;
  midi.input_handle.clear();
  midi.output_handle.clear();
  if(m_map.ports.input.port != libremidi::input_port{}.port)
    midi.input_handle.push_back(m_map.ports.input);
  if(m_map.ports.output.port != libremidi::output_port{}.port)
    midi.output_handle.push_back(m_map.ports.output);

  // Likewise the devices: a missing package must not empty the list.
  if(m_chosen->topLevelItemCount() > 0)
  {
    midi.maps.clear();
    midi.maps.reserve(m_chosen->topLevelItemCount());
    for(int i = 0; i < m_chosen->topLevelItemCount(); i++)
      midi.maps.push_back(slotAt(i));
  }
  else if(m_listEmptied)
  {
    // Taking the last device off the port is something the user did, not a
    // list that was never filled in.
    midi.maps.clear();
  }
  else if(const auto picked = chosenMap(); !picked.isEmpty())
  {
    // Only a chain needs the list; picking one device is enough.
    midi.maps = {{picked, 1}};
  }

  s.deviceSpecificSettings = QVariant::fromValue(midi);

  return s;
}

void MCUSettingsWidget::setSettings(const Device::DeviceSettings& settings)
{
  const QSignalBlocker block{this};
  m_current = settings;
  m_listEmptied = false;
  const auto& s = m_current.deviceSpecificSettings.value<MCUSpecificSettings>();

  // Clean up the name a bit
  auto pretty_name = settings.name;
  if(!pretty_name.isEmpty())
  {
    pretty_name = pretty_name.split(':').front();
    ossia::net::sanitize_device_name(pretty_name);
  }

  // Only a new, empty configuration has a placeholder name. A saved name,
  // even one spelled like the placeholder, belongs to the document.
  m_autoName = s.input_handle.empty() && s.output_handle.empty() && s.maps.empty()
                       && pretty_name == QStringLiteral("Controller")
                   ? pretty_name
                   : QString{};
  m_name->setText(pretty_name);

  const QSignalBlocker kind{m_kind};
  if(const int idx = m_kind->findData(int(s.mode)); idx >= 0)
    m_kind->setCurrentIndex(idx);
  m_surfaces.clear();
  m_chain->clear();
  m_map = {{getCurrentAPI(), {}, {}}, {}};
  if(s.mode == MCUSpecificSettings::MCU)
  {
    const auto count = std::max(s.input_handle.size(), s.output_handle.size());
    m_surfaces.reserve(count);
    for(std::size_t i = 0; i < count; ++i)
    {
      Pair surface{s.api, {}, {}};
      if(i < s.input_handle.size())
      {
        surface.input = s.input_handle[i];
        surface.api = s.surfaceApi(i);
      }
      if(i < s.output_handle.size())
        surface.output = s.output_handle[i];
      if(surface.api == libremidi::API::UNSPECIFIED)
        surface.api = getCurrentAPI();
      surface.input.api = surface.output.api = surface.api;
      m_surfaces.push_back({std::move(surface), {}});
    }
  }
  else
  {
    if(!s.input_handle.empty())
      m_map.ports.input = s.input_handle.front();
    if(!s.output_handle.empty())
      m_map.ports.output = s.output_handle.front();
    if((!s.input_handle.empty() || !s.output_handle.empty())
       && s.api != libremidi::API::UNSPECIFIED)
      m_map.ports.api = s.api;
  }
  m_chosenMap.clear();
  m_instruments->clearSelection();
  updateKind();

  m_chosen->clear();
  for(const auto& slot : s.maps)
    addChosenDevice(slot.map, slot.channel, slot.level);
  m_listEmptied = false;
  updateAddEnabled();

  if(!s.maps.empty())
    selectMap(s.maps.front().map);

  updateDeviceMapSummary();
  updatePreview();
  updateValidation();
}
}
