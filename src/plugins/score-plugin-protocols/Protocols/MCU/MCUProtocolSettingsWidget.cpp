// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "MCUProtocolSettingsWidget.hpp"

#include "MCUProtocolFactory.hpp"
#include "MCUSpecificSettings.hpp"

#include <State/Widgets/AddressFragmentLineEdit.hpp>

#include <Device/Protocol/ProtocolSettingsWidget.hpp>

#include <Protocols/MIDIDevices/MidiDeviceDatabase.hpp>
#include <Protocols/MIDIUtils.hpp>

#include <score/widgets/ComboBox.hpp>
#include <score/widgets/MarginLess.hpp>

#include <ossia-qt/name_utils.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QDebug>
#include <QFormLayout>
#include <QHash>
#include <QHBoxLayout>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QHeaderView>
#include <QPushButton>
#include <QStringList>
#include <QStyledItemDelegate>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QRadioButton>
#include <QFileInfo>
#include <QHeaderView>
#include <QRegularExpression>
#include <QSortFilterProxyModel>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QString>
#include <QTreeView>
#include <QVBoxLayout>
#include <QVariant>

#include <array>

#include <libremidi/libremidi.hpp>
#if defined(LIBREMIDI_ALSA)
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

//! Index into the port vectors, or -1 for "(none)".
int portIndex(const QComboBox& combo)
{
  const auto data = combo.currentData();
  return data.isValid() ? data.toInt() : -1;
}

//! False when the live ports do not include it, which getSettings must not
//! read as "the user chose none".
bool selectPort(QComboBox& combo, const QString& displayName)
{
  if(displayName.isEmpty())
    return false;

  for(int i = 0; i < combo.count(); i++)
  {
    if(combo.itemText(i) == displayName)
    {
      combo.setCurrentIndex(i);
      return true;
    }
  }
  return false;
}

QString portName(const libremidi::port_information& p)
{
  auto name = QString::fromStdString(p.display_name.empty() ? p.port_name : p.display_name);
#if defined(LIBREMIDI_ALSA) && LIBREMIDI_ALSA_HAS_RAMWIDI
  // VirMIDI can expose dozens of subdevices with exactly the same name.
  if(p.api == libremidi::API::ALSA_RAW)
    name += QStringLiteral(" (%1)").arg(
        QString::fromStdString(libremidi::raw_from_port_handle(p.port).to_string()));
#endif
  return name;
}

//! Position of @p wanted in @p ports, or -1. Identity is the handle plus the
//! names: the handle alone repeats across backends, and the names alone repeat
//! across two identical interfaces.
template <typename Port>
int indexOfPort(const std::vector<Port>& ports, const Port& wanted)
{
  for(std::size_t i = 0; i < ports.size(); i++)
  {
    const auto& p = ports[i];
    if(p.port == wanted.port && p.port_name == wanted.port_name
       && p.device_name == wanted.device_name)
      return int(i);
  }
  return -1;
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

//! Is this port currently offered by @p combo? The port vector keeps entries
//! whose row has been removed, so it cannot answer this.
bool isListed(const QComboBox& combo, int portIdx)
{
  for(int row = 0; row < combo.count(); row++)
    if(combo.itemData(row).isValid() && combo.itemData(row).toInt() == portIdx)
      return true;
  return false;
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
  m_kind->addItem(tr("Mackie Control surface"), int(MCUSpecificSettings::MCU));
  m_kind->addItem(
      tr("Controller or instrument (device map)"),
      int(MCUSpecificSettings::MidiDeviceMap));

  // The device map covers both kinds of hardware and several hundred devices;
  // a Mackie surface is the special case.
  m_kind->setCurrentIndex(
      m_kind->findData(int(MCUSpecificSettings::MidiDeviceMap)));
  checkForChanges(m_kind);

  m_midiin = new QComboBox{this};
  m_midiout = new QComboBox{this};

  // An instrument is usable one-way, so neither port is mandatory.
  m_midiin->addItem(tr("(none)"), -1);
  m_midiout->addItem(tr("(none)"), -1);
  checkForChanges(m_midiin);
  checkForChanges(m_midiout);

  auto lay = new QFormLayout;
  lay->addRow(tr("Name"), m_name);
  lay->addRow(tr("Mode"), m_kind);
  lay->addRow(tr("MIDI input"), m_midiin);
  lay->addRow(tr("MIDI output"), m_midiout);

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

  // The device is named after the hardware it talks to, until the user names it
  // themselves.
  for(auto* combo : {m_midiin, m_midiout})
    connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            &MCUSettingsWidget::refreshAutoName);

  // Enumerated with the API the settings will name: a port handle only means
  // something to the backend that produced it.
  //
  // Every transport group, because the protocol resolves every transport
  // group: a port the picker does not offer is one the user cannot choose but
  // a saved score can still name.
  libremidi::observer_configuration conf;
  conf.track_hardware = true;
  conf.track_virtual = true;
  conf.track_network = true;
  conf.input_added = [this](const libremidi::input_port& p) {
    QMetaObject::invokeMethod(this, [this, p] { addInput(p); });
  };
  conf.output_added = [this](const libremidi::output_port& p) {
    QMetaObject::invokeMethod(this, [this, p] { addOutput(p); });
  };
  conf.input_removed = [this](const libremidi::input_port& p) {
    QMetaObject::invokeMethod(this, [this, p] { removePort(*m_midiin, m_ins, p); });
  };
  conf.output_removed = [this](const libremidi::output_port& p) {
    QMetaObject::invokeMethod(this, [this, p] { removePort(*m_midiout, m_outs, p); });
  };

  /*
   * The initial list is queried, not taken from notify_in_constructor: the
   * PipeWire observer stops reporting through its callbacks once any PipeWire
   * port has been opened and closed in the process, while get_input_ports()
   * keeps answering. Querying is synchronous too, so the lists are filled
   * before the first paint. The callbacks remain for hotplug.
   */
  conf.notify_in_constructor = false;
  // Every transport group: a network peer is as valid a choice as a USB one.
  conf.track_hardware = true;
  conf.track_virtual = true;
  conf.track_network = true;
  m_api = getCurrentAPI();
  m_observer = std::make_unique<libremidi::observer>(
      conf, libremidi::observer_configuration_for(m_api));

  for(const auto& p : m_observer->get_input_ports())
    addInput(p);
  for(const auto& p : m_observer->get_output_ports())
    addOutput(p);

  setLayout(lay);

  updateKind();
  updateAddEnabled();
  updateValidation();
}

MCUSettingsWidget::~MCUSettingsWidget() { }

/**
 * The same port can arrive twice, from the initial query and from a callback
 * already in flight. Item data is the index into the port vector, never the
 * combo row, so removing a row cannot repoint the others.
 */
void MCUSettingsWidget::addInput(const libremidi::input_port& p)
{
  if(const int known = indexOfPort(m_ins, p); known != -1)
  {
    if(!isListed(*m_midiin, known))
      m_midiin->addItem(portName(p), known);
    return;
  }

  m_ins.push_back(p);
  m_midiin->addItem(portName(p), int(m_ins.size()) - 1);
}

void MCUSettingsWidget::addOutput(const libremidi::output_port& p)
{
  if(const int known = indexOfPort(m_outs, p); known != -1)
  {
    if(!isListed(*m_midiout, known))
      m_midiout->addItem(portName(p), known);
    return;
  }

  m_outs.push_back(p);
  m_midiout->addItem(portName(p), int(m_outs.size()) - 1);
}

/**
 * The port vector is deliberately left alone: other rows hold indices into it
 * and compacting it would repoint them. @see isListed
 */
template <typename Port>
void MCUSettingsWidget::removePort(
    QComboBox& combo, const std::vector<Port>& ports, const Port& gone)
{
  const int idx = indexOfPort(ports, gone);
  if(idx == -1)
    return;

  for(int row = 0; row < combo.count(); row++)
  {
    if(combo.itemData(row).isValid() && combo.itemData(row).toInt() == idx)
    {
      combo.removeItem(row);
      return;
    }
  }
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
  const auto midi = getSettings().deviceSpecificSettings.value<MCUSpecificSettings>();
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
  setValidationError(error);
}

QString MCUSettingsWidget::nameFromPorts() const
{
  if(const int in = portIndex(*m_midiin); in >= 0 && in < std::ssize(m_ins))
  {
    const auto& p = m_ins[in];
    return hardwareName(
        QString::fromStdString(p.device_name.empty() ? p.port_name : p.device_name),
        QString::fromStdString(p.manufacturer));
  }
  if(const int out = portIndex(*m_midiout); out >= 0 && out < std::ssize(m_outs))
  {
    const auto& p = m_outs[out];
    return hardwareName(
        QString::fromStdString(p.device_name.empty() ? p.port_name : p.device_name),
        QString::fromStdString(p.manufacturer));
  }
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
  if(!picks)
    return;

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

Device::DeviceSettings MCUSettingsWidget::getSettings() const
{
  Device::DeviceSettings s = m_current;
  MCUSpecificSettings midi = s.deviceSpecificSettings.value<MCUSpecificSettings>();
  s.name = m_name->text();
  s.protocol = MCUProtocolFactory::static_concreteKey();

  midi.mode
      = static_cast<MCUSpecificSettings::Mode>(m_kind->currentData().toInt());

  /*
   * A port is only overwritten when a row names one. setSettings can only
   * select a row when a live port matches what was saved, so an unplugged
   * interface leaves the combo on "(none)" -- and erasing the handle there
   * would leave a device that checkCompatibility refuses, with no way back.
   * Choosing "(none)" deliberately is the only case that should erase.
   */
  bool live = false;
  if(const int in = portIndex(*m_midiin); in >= 0 && in < std::ssize(m_ins))
  {
    midi.input_handle = {m_ins[in]};
    live = true;
  }
  else if(m_midiin->currentIndex() == 0 && m_portsResolved)
    midi.input_handle.clear();

  if(const int out = portIndex(*m_midiout); out >= 0 && out < std::ssize(m_outs))
  {
    midi.output_handle = {m_outs[out]};
    live = true;
  }
  else if(m_midiout->currentIndex() == 0 && m_portsResolved)
    midi.output_handle.clear();

  // The API that produced those handles, which is this widget's only when the
  // handles are: a saved handle kept because its interface is unplugged was
  // produced by whichever backend was in use then, and saying otherwise sends
  // the port lookup after it with the wrong answer.
  if(live || (midi.input_handle.empty() && midi.output_handle.empty()))
    midi.api = m_api;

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

  if(const int idx = m_kind->findData(int(s.mode)); idx >= 0)
    m_kind->setCurrentIndex(idx);

  // Matched by the name the user saw: a USB interface's handle changes between
  // sessions. The lists are already filled, so a name absent from them means
  // the port is absent.

  m_portsResolved = true;
  if(!s.input_handle.empty())
    m_portsResolved &= selectPort(*m_midiin, portName(s.input_handle.front()));
  if(!s.output_handle.empty())
    m_portsResolved &= selectPort(*m_midiout, portName(s.output_handle.front()));

  // Before the selection: the tree has to hold the right library first.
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
