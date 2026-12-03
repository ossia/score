// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "DeviceEditDialog.hpp"

#include <Device/Loading/ScoreDeviceLoader.hpp>
#include <Device/Protocol/ProtocolFactoryInterface.hpp>
#include <Device/Protocol/ProtocolList.hpp>
#include <Device/Protocol/ProtocolSettingsWidget.hpp>

#include <Explorer/Explorer/DeviceExplorerModel.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/Skin.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/tools/Environment.hpp>
#include <score/plugins/InterfaceList.hpp>
#include <score/plugins/StringFactoryKey.hpp>
#include <score/tools/File.hpp>
#include <score/widgets/MarginLess.hpp>
#include <score/widgets/SearchLineEdit.hpp>
#include <score/widgets/SignalUtils.hpp>
#include <score/widgets/TextLabel.hpp>

#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QComboBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QShowEvent>
#include <QListWidget>
#include <QPushButton>
#include <QSplitter>
#include <QFileInfo>
#include <QPointer>
#include <QStackedWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QVariant>
#include <QWidget>
#include <qnamespace.h>

#include <rapidfuzz/fuzz.hpp>

#include <wobjectimpl.h>

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
W_OBJECT_IMPL(Explorer::DeviceEditDialog)
namespace Explorer
{
static void setCategoryStyle(QTreeWidgetItem* catItem)
{
  catItem->setFont(0, score::Skin::instance().SectionTitleFont);
  catItem->setExpanded(true);
}

namespace
{
//! Lowercased UTF-8 of the item text, so that a keystroke does not re-case
//! hundreds of strings.
constexpr int SearchKeyRole = Qt::UserRole + 1;
constexpr int SearchScoreRole = Qt::UserRole + 2;

constexpr double FuzzyCutoff = 70.;
//! Under that length partial_ratio matches nearly anything: substrings only.
constexpr std::size_t FuzzyMinLength = 3;

void initSearchKey(QTreeWidgetItem& item)
{
  item.setData(0, SearchKeyRole, item.text(0).toLower().toUtf8());
}

bool isLeaf(const QTreeWidgetItem& item) noexcept
{
  return item.flags() & Qt::ItemIsSelectable;
}
}

//! Sorts on the search score first so that the best matches come up on top;
//! every score is zero when nothing is typed, which leaves the usual
//! alphabetical order.
class SearchableItem final : public QTreeWidgetItem
{
public:
  using QTreeWidgetItem::QTreeWidgetItem;

  bool operator<(const QTreeWidgetItem& other) const override
  {
    const double self = data(0, SearchScoreRole).toDouble();
    const double rhs = other.data(0, SearchScoreRole).toDouble();
    if(self != rhs)
      return self > rhs;
    // localeAwareCompare, as QTreeWidgetItem does: a plain < is a UTF-16 code
    // unit compare, which puts every capitalised name before every lowercase one.
    return text(0).localeAwareCompare(other.text(0)) < 0;
  }
};

class TreeSearchLineEdit final : public score::SearchLineEdit
{
public:
  TreeSearchLineEdit(QTreeWidget& tree, QWidget* parent)
      : score::SearchLineEdit{parent}
      , m_tree{tree}
  {
    setPlaceholderText(tr("Filter"));
    setClearButtonEnabled(true);
    connect(this, &QLineEdit::textChanged, this, [this] { search(); });
  }

  void search() override
  {
    const auto utf8 = text().trimmed().toLower().toUtf8();
    std::string needle(utf8.constData(), utf8.size());
    if(needle == m_needle)
      return;

    m_needle = std::move(needle);
    m_scorer.reset();
    if(m_needle.size() >= FuzzyMinLength)
      m_scorer.emplace(m_needle);

    refilter();
  }

  //! Both the enumerators and the preset scan keep filling the tree long after
  //! the user typed: new items are ranked as they land.
  void itemAdded(QTreeWidgetItem& item)
  {
    if(!isLeaf(item))
    {
      item.setData(0, SearchScoreRole, 0.);
      item.setHidden(!m_needle.empty());
      return;
    }

    const bool matches = rank(item);
    item.setHidden(!matches);
    if(!matches)
      return;

    if(auto* cat = item.parent())
    {
      cat->setHidden(false);
      const double s = item.data(0, SearchScoreRole).toDouble();
      if(s > cat->data(0, SearchScoreRole).toDouble())
        cat->setData(0, SearchScoreRole, s);
    }
  }

  void refilter()
  {
    for(int i = 0; i < m_tree.topLevelItemCount(); i++)
    {
      auto& top = *m_tree.topLevelItem(i);
      if(isLeaf(top))
      {
        top.setHidden(!rank(top));
        continue;
      }

      double best = 0.;
      bool any = false;
      for(int j = 0; j < top.childCount(); j++)
      {
        auto& child = *top.child(j);
        const bool matches = rank(child);
        child.setHidden(!matches);
        if(matches)
        {
          any = true;
          best = std::max(best, child.data(0, SearchScoreRole).toDouble());
        }
      }
      top.setData(0, SearchScoreRole, best);
      top.setHidden(!any);
    }

    m_tree.sortItems(0, Qt::AscendingOrder);
    if(!m_needle.empty())
      m_tree.expandAll();
  }

private:
  //! Stores the ranking score on the item and tells whether it is a match.
  bool rank(QTreeWidgetItem& item) const
  {
    if(m_needle.empty())
    {
      item.setData(0, SearchScoreRole, 0.);
      return true;
    }

    const auto key = item.data(0, SearchKeyRole).toByteArray();
    const std::string_view text{key.constData(), std::size_t(key.size())};

    // Substrings always win over any fuzzy near-miss, and the earlier the
    // better: this is what keeps one- or two-letter queries usable.
    if(const auto pos = text.find(m_needle); pos != std::string_view::npos)
    {
      item.setData(0, SearchScoreRole, 100. + 100. / (1. + pos));
      return true;
    }

    const double fuzzy = m_scorer ? m_scorer->similarity(text, FuzzyCutoff) : 0.;
    item.setData(0, SearchScoreRole, fuzzy);
    return fuzzy >= FuzzyCutoff;
  }

  QTreeWidget& m_tree;
  std::string m_needle;
  std::optional<rapidfuzz::fuzz::CachedPartialRatio<char>> m_scorer;
};

QLineEdit* DeviceEditDialog::protocolsFilter() const noexcept
{
  return m_protocolsSearch;
}

// Adding a device starts with picking its protocol: the filter has the focus,
// so that the protocol can be typed right after the shortcut.
void DeviceEditDialog::showEvent(QShowEvent* ev)
{
  QDialog::showEvent(ev);
  if(m_mode == Mode::Creating && m_protocolsSearch && m_protocolsSearch->isVisible())
    m_protocolsSearch->setFocus(Qt::OtherFocusReason);
}

DeviceEditDialog::DeviceEditDialog(
    const DeviceExplorerModel& model, const Device::ProtocolFactoryList& pl, Mode mode,
    QWidget* parent)
    : QDialog{parent}
    , m_model{model}
    , m_protocolList{pl}
    , m_mode{mode}
    , m_protocolWidget{nullptr}
    , m_index{-1}
{
  setObjectName("DeviceEditDialog");

  const auto& skin = score::Skin::instance();
  const QColor textHeaderColor = QColor("#D5D5D5");
  auto setHeaderTextFormat = [&](QLabel* label) {
    label->setFont(skin.TitleFont);
    auto p = label->palette();
    p.setColor(QPalette::WindowText, textHeaderColor);
    label->setPalette(p);
  };

  setWindowTitle(tr("Add device"));
  auto base_layout = new QHBoxLayout{this};
  setLayout(base_layout);
  setModal(true);
  setWindowModality(Qt::WindowModal);

  m_splitter = new QSplitter{this};
  base_layout->addWidget(m_splitter);

  auto column1 = new QWidget;
  auto column1_layout = new score::MarginLess<QVBoxLayout>{column1};

  // Tab buttons for Protocols / Presets
  {
    auto tabBar = new QWidget{this};
    auto tabLayout = new score::MarginLess<QHBoxLayout>{tabBar};

    m_protocolsTabButton = new QPushButton{tr("Protocols"), this};
    m_presetsTabButton = new QPushButton{tr("Presets"), this};

    m_protocolsTabButton->setCheckable(true);
    m_presetsTabButton->setCheckable(true);
    m_protocolsTabButton->setChecked(true);
    m_protocolsTabButton->setFlat(true);
    m_presetsTabButton->setFlat(true);

    tabLayout->addWidget(m_protocolsTabButton);
    tabLayout->addWidget(m_presetsTabButton);
    tabBar->setLayout(tabLayout);
    column1_layout->addWidget(tabBar);
  }

  // Stacked widget: page 0 = protocols tree, page 1 = presets tree
  m_column1Stack = new QStackedWidget{this};

  auto makeListPage = [this](QTreeWidget*& tree, TreeSearchLineEdit*& search) {
    auto page = new QWidget{m_column1Stack};
    auto layout = new score::MarginLess<QVBoxLayout>{page};
    tree = new QTreeWidget{page};
    tree->header()->hide();
    tree->setSelectionMode(QAbstractItemView::SingleSelection);
    search = new TreeSearchLineEdit{*tree, page};
    layout->addWidget(tree);
    layout->addWidget(search);
    m_column1Stack->addWidget(page);
  };
  makeListPage(m_protocols, m_protocolsSearch);
  makeListPage(m_presets, m_presetsSearch);
  m_presets->setObjectName("PresetList");

  m_column1Stack->setCurrentIndex(0);
  column1_layout->addWidget(m_column1Stack);

  connect(m_protocolsTabButton, &QPushButton::clicked, this, [this] {
    m_protocolsTabButton->setChecked(true);
    m_presetsTabButton->setChecked(false);
    m_column1Stack->setCurrentIndex(0);
  });
  connect(m_presetsTabButton, &QPushButton::clicked, this, [this] {
    m_presetsTabButton->setChecked(true);
    m_protocolsTabButton->setChecked(false);
    m_column1Stack->setCurrentIndex(1);
  });

  column1->setLayout(column1_layout);
  column1->setFixedWidth(200);
  base_layout->addWidget(column1);

  if(m_mode == Mode::Editing)
  {
    column1->setVisible(false);
  }

  base_layout->addWidget(m_splitter);

  // Column 2: Devices
  auto column2 = new QWidget;
  auto column2_layout = new score::MarginLess<QVBoxLayout>{column2};
  m_devicesLabel = new QLabel{tr("Devices"), this};
  setHeaderTextFormat(m_devicesLabel);
  column2_layout->addWidget(m_devicesLabel);
  m_devicesLabel->setAlignment(Qt::AlignTop);
  m_devicesLabel->setAlignment(Qt::AlignHCenter);
  m_devices = new QTreeWidget{this};
  m_devices->setObjectName("DeviceList");
  m_devices->header()->hide();
  m_devices->setSelectionMode(QAbstractItemView::SingleSelection);
  column2_layout->addWidget(m_devices);
  m_devicesSearch = new TreeSearchLineEdit{*m_devices, column2};
  column2_layout->addWidget(m_devicesSearch);
  column2->setLayout(column2_layout);
  m_splitter->addWidget(column2);

  // Column 3: Settings
  auto column3 = new QWidget;
  auto column3_layout = m_column3Layout = new score::MarginLess<QVBoxLayout>{column3};
  m_protocolNameLabel = new QLabel{tr("Settings"), this};
  setHeaderTextFormat(m_protocolNameLabel);
  column3_layout->addWidget(m_protocolNameLabel);
  m_protocolNameLabel->setAlignment(Qt::AlignTop);
  m_protocolNameLabel->setAlignment(Qt::AlignHCenter);
  // m_main = new QWidget{this};
  // m_settingsFormLayout = new QFormLayout;
  // m_settingsFormLayout->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
  // m_main->setLayout(m_settingsFormLayout);
  // column3_layout->addWidget(m_main, 255, Qt::AlignTop);

  m_invalidLabel = new QLabel{
      tr("Cannot add device.\n Try changing the name to make it unique, \nor "
         "check that the ports aren't already used")};
  m_invalidLabel->setAlignment(Qt::AlignRight | Qt::AlignBottom);
  m_invalidLabel->setTextFormat(Qt::PlainText);

  m_buttonBox = new QDialogButtonBox(Qt::Horizontal, this);
  m_helpButton = m_buttonBox->addButton(tr("Help"), QDialogButtonBox::HelpRole);
  m_okButton = m_buttonBox->addButton(tr("Add"), QDialogButtonBox::AcceptRole);
  m_buttonBox->addButton(QDialogButtonBox::Cancel);
  //column3_layout->addStretch(1);
  column3_layout->addWidget(m_invalidLabel, 1, Qt::AlignBottom);
  column3_layout->addWidget(m_buttonBox, 1, Qt::AlignBottom);
  column3->setLayout(column3_layout);
  m_splitter->addWidget(column3);

  m_devices->setMinimumWidth(40);
  // m_main->setMinimumWidth(100);

  m_splitter->setCollapsible(0, false);
  m_splitter->setCollapsible(1, false);

  m_splitter->setStretchFactor(0, 1);
  m_splitter->setStretchFactor(1, 2);

  connect(m_buttonBox, &QDialogButtonBox::accepted, this, [this] {
    flushProtocolChange();
    accept();
  });
  connect(m_buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
  connect(m_buttonBox, &QDialogButtonBox::helpRequested, [this] {
    if(!this->m_protocols)
      return;
    auto selected_item = m_protocols->currentItem();
    auto key = selected_item
                   ? selected_item->data(0, Qt::UserRole)
                         .value<UuidKey<Device::ProtocolFactory>>()
                   : UuidKey<Device::ProtocolFactory>{};
    if(key == UuidKey<Device::ProtocolFactory>{})
    {
      QDesktopServices::openUrl(QUrl("https://ossia.io/score-docs/devices.html"));
      return;
    }

    if(auto* proto = m_protocolList.get(key))
      if(auto manual = proto->manual(); !manual.isEmpty())
        QDesktopServices::openUrl(manual);
  });

  initAvailableProtocols();
  initPresets();

  // Setting up a protocol probes hardware through its enumerators: coalesce the
  // successive selections of a keyboard navigation into a single setup.
  m_protocolChangeTimer = new QTimer{this};
  m_protocolChangeTimer->setSingleShot(true);
  m_protocolChangeTimer->setInterval(100);
  connect(
      m_protocolChangeTimer, &QTimer::timeout, this,
      &DeviceEditDialog::selectedProtocolChanged);

  connect(m_protocols, &QTreeWidget::currentItemChanged, this, [this] {
    m_protocolChangeTimer->start();
  });
  connect(
      m_devices, &QTreeWidget::currentItemChanged, this,
      [this] { selectedDeviceChanged(); });
  connect(
      m_presets, &QTreeWidget::currentItemChanged, this,
      [this] { selectedPresetChanged(); });

  if(m_protocols->topLevelItemCount() > 0)
  {
    selectedProtocolChanged();
  }

  setMinimumWidth(850);
  setMinimumHeight(550);

  setAcceptEnabled(false);
}

DeviceEditDialog::~DeviceEditDialog()
{
  clearEnumerators();
}

void DeviceEditDialog::clearEnumerators()
{
  // Order is load-bearing. The enumerator callbacks capture QTreeWidgetItem*s
  // that the following m_devices->clear() deletes. An enumerator emitting from
  // a worker thread makes the connection queued, and Qt retracts posted events
  // only when their *receiver* dies - not the sender - so with `this` as the
  // context they still ran, on freed items. Each selection therefore gets its
  // own context object, destroyed here, before those items.
  delete m_enumeratorContext;
  m_enumeratorContext = nullptr;

  m_enumerators.clear();
}

void DeviceEditDialog::initAvailableProtocols()
{
  // initialize previous settings
  m_previousSettings.clear();

  // The catalog's protocols when the score runs elsewhere; ours otherwise.
  struct Listed
  {
    UuidKey<Device::ProtocolFactory> key;
    QString name;
    QString category;
    Device::DeviceSettings defaults;
    int priority{};
  };
  std::vector<Listed> listed;

  if(auto* cat = catalog())
  {
    for(const auto& p : cat->protocols())
    {
      Device::DeviceSettings def;
      if(auto* fac = m_protocolList.get(p.key))
        def = fac->defaultSettings();
      else
      {
        def.protocol = p.key;
        def.name = p.name;
      }
      listed.push_back(Listed{p.key, p.name, p.category, def, 0});
    }
  }
  else
  {
    for(auto& prot : m_protocolList)
      listed.push_back(Listed{
          prot.concreteKey(), prot.prettyName(), prot.category(),
          prot.defaultSettings(), prot.visualPriority()});
  }

  ossia::sort(listed, [](const Listed& lhs, const Listed& rhs) {
    return lhs.priority > rhs.priority
           || (lhs.priority == rhs.priority && lhs.name < rhs.name);
  });

  for(const auto& prot : listed)
  {
    auto cat_list = m_protocols->findItems(prot.category, Qt::MatchFixedString);
    QTreeWidgetItem* categoryItem{};
    if(cat_list.size() == 0)
    {
      categoryItem = new SearchableItem;
      categoryItem->setText(0, prot.category);
      categoryItem->setFlags(Qt::ItemIsEnabled);
      m_protocols->addTopLevelItem(categoryItem);
    }
    else
    {
      categoryItem = cat_list.first();
    }

    auto item = new SearchableItem{categoryItem};
    item->setText(0, prot.name);
    item->setData(0, Qt::UserRole, QVariant::fromValue(prot.key));
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    initSearchKey(*item);
    m_previousSettings.append(prot.defaults);
  }

  m_protocols->sortItems(0, Qt::AscendingOrder);

  // A QTreeWidgetItem is no QObject and cannot own a subscription, so the
  // dialog re-styles both trees itself.
  score::onSkinChange(this, [this] {
    for(QTreeWidget* tree : {m_protocols, m_devices})
    {
      if(!tree)
        continue;
      for(int i = 0; i < tree->topLevelItemCount(); i++)
        setCategoryStyle(tree->topLevelItem(i));
    }
  });

  m_protocols->setRootIsDecorated(false);
  m_protocols->setExpandsOnDoubleClick(false);
  m_index = 0;
}

void DeviceEditDialog::initPresets()
{
  m_presets->clear();

  // Through the environment rather than the local library folder: on a terminal
  // the packages are on the other machine, and scanning here found nothing.
  auto& ctx = score::IDocument::documentContext(m_model);
  score::listRecursive(
      ctx.environment(), score::Uri{score::UriScheme::Library, "packages"}, ".device",
      [this, alive = QPointer<DeviceEditDialog>{this}](
          std::vector<score::DirEntry> presets) {
    // The scan outlives setBrowserEnabled(false), which drops the tree.
    if(!alive || !m_presets)
      return;

    for(const score::DirEntry& preset : presets)
    {
      auto item = new SearchableItem;
      item->setText(0, QFileInfo{preset.name}.completeBaseName());
      item->setData(0, Qt::UserRole, preset.uri.toString());
      item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
      initSearchKey(*item);
      m_presets->addTopLevelItem(item);
      m_presetsSearch->itemAdded(*item);
    }
    m_presets->sortItems(0, Qt::AscendingOrder);
      });
}

void DeviceEditDialog::queuePresetSort()
{
  if(m_presetSortQueued)
    return;
  m_presetSortQueued = true;
  QMetaObject::invokeMethod(this, [this] {
    m_presetSortQueued = false;
    if(m_presets)
      m_presets->sortItems(0, Qt::AscendingOrder);
  }, Qt::QueuedConnection);
}

void DeviceEditDialog::selectedPresetChanged()
{
  auto item = m_presets->currentItem();
  if(!item || !(item->flags() & Qt::ItemIsSelectable))
    return;

  const auto stored = item->data(0, Qt::UserRole).toString();
  if(stored.isEmpty())
    return;

  // The preset is a file, and the files are not necessarily here.
  auto& ctx = score::IDocument::documentContext(m_model);
  ctx.environment().read(
      score::Uri::parse(stored),
      [this, alive = QPointer<DeviceEditDialog>{this}](const QByteArray& contents) {
    if(!alive)
      return;

    Device::Node n;
    if(Device::loadDeviceFromScoreJSON(readJson(contents), n))
      applyPreset(std::move(n));
      });
}

void DeviceEditDialog::applyPreset(Device::Node n)
{
  if(!n.is<Device::DeviceSettings>())
    return;

  auto& deviceSettings = n.get<Device::DeviceSettings>();
  m_chosenSettings = deviceSettings;

  // Find the protocol factory for this device
  auto protocol = m_protocolList.get(deviceSettings.protocol);
  if(!protocol)
    return;

  // Clear previous state
  clearEnumerators();
  m_devices->clear();
  if(m_protocolWidget)
  {
    if(m_index >= 0 && m_index < m_previousSettings.count())
      m_previousSettings[m_index] = m_protocolWidget->getSettings();
    m_column3Layout->removeWidget(m_protocolWidget);
    delete m_protocolWidget;
    m_protocolWidget = nullptr;
  }

  // Hide devices column — presets don't use enumerators
  m_devices->setVisible(false);
  m_devicesSearch->setVisible(false);
  m_devicesLabel->setVisible(false);
  if(m_splitter->count() > 0)
    m_splitter->widget(0)->hide();

  // Create the correct settings widget for this protocol
  // No factory, no form: the settings widget lives in the absent plug-in.
  m_protocolNameLabel->setText(
      protocol ? tr("Settings (%1)").arg(protocol->prettyName())
               : tr("Configured on the other machine"));
  m_protocolWidget = protocol ? protocol->makeSettingsWidget() : nullptr;

  if(m_protocolWidget)
  {
    m_protocolWidget->setSettings(deviceSettings);
    connect(
        m_protocolWidget, &Device::ProtocolSettingsWidget::changed, this,
        &DeviceEditDialog::updateValidity);

    m_column3Layout->insertWidget(1, m_protocolWidget);

    QSizePolicy pol{QSizePolicy::MinimumExpanding, QSizePolicy::MinimumExpanding};
    pol.setVerticalStretch(255);
    m_protocolWidget->setSizePolicy(pol);
    m_protocolWidget->setMinimumHeight(200);
    this->setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::MinimumExpanding);
    updateGeometry();
  }

  // Save the full node so getDevice() returns it with the address tree
  m_presetNode = std::move(n);

  updateValidity();
}

void DeviceEditDialog::hideDevicesColumn()
{
  m_devices->setVisible(false);
  m_devicesSearch->setVisible(false);
  m_devicesLabel->setVisible(false);
  if(m_splitter->count() > 0)
    m_splitter->widget(0)->hide();
}

void DeviceEditDialog::showDevicesColumn()
{
  if(m_devices->isVisible())
    return;

  m_devices->setVisible(true);
  m_devicesSearch->setVisible(true);
  m_devicesLabel->setVisible(true);
  m_devices->setRootIsDecorated(false);
  m_devices->setExpandsOnDoubleClick(false);
  if(m_splitter->count() > 0)
  {
    m_splitter->widget(0)->show();
    m_splitter->widget(0)->setMinimumWidth(200);
  }
}

void DeviceEditDialog::selectedDeviceChanged()
{
  if(!m_devices->isVisible())
    return;

  // Keyboard navigation also goes through the enumerator headers
  auto item = m_devices->currentItem();
  if(!item || !(item->flags() & Qt::ItemIsSelectable))
    return;

  auto data = item->data(0, Qt::UserRole).value<Device::DeviceSettings>();

  m_chosenSettings = data;
  if(m_protocolWidget)
  {
    if(m_mode == Mode::Editing)
    {
      // The score refers to the device by its name: picking another physical
      // device (camera, joystick, MIDI port...) for an existing device must
      // only change the device-specific settings, not rename it.
      data.name = editedDeviceName();
    }
    m_protocolWidget->setSettings(data);
  }

  updateValidity();
}

QString DeviceEditDialog::editedDeviceName() const
{
  if(m_protocolWidget)
    if(auto name = m_protocolWidget->getSettings().name; !name.isEmpty())
      return name;
  return m_originalName;
}

void DeviceEditDialog::flushProtocolChange()
{
  if(m_protocolChangeTimer && m_protocolChangeTimer->isActive())
    selectedProtocolChanged();
}

Device::DeviceCatalog* DeviceEditDialog::catalog() const noexcept
{
  return m_model.deviceModel().catalog();
}

void DeviceEditDialog::selectedProtocolChanged()
{
  if(m_protocolChangeTimer)
    m_protocolChangeTimer->stop();
  if(!m_protocols)
    return;

  auto doc = score::GUIAppContext().currentDocument();
  if(!doc)
    return;

  // Recreate
  auto selected_item = m_protocols->currentItem();
  if(!selected_item)
    return;
  auto key
      = selected_item->data(0, Qt::UserRole).value<UuidKey<Device::ProtocolFactory>>();
  if(key == UuidKey<Device::ProtocolFactory>{})
    return;

  m_currentProtocol = key;

  // Clear preset state
  m_presetNode = Device::Node{};
  m_chosenSettings = Device::DeviceSettings{};

  // Clear listener (must happen before the tree items the callbacks captured)
  clearEnumerators();

  // Clear devices. Hidden until something is in it: nothing else hides it, so
  // a protocol with no hardware kept whatever the previous one had shown.
  m_devices->clear();
  m_devicesSearch->clear();
  hideDevicesColumn();

  // Clear protocol widget
  if(m_protocolWidget)
  {
    SCORE_ASSERT(m_index < m_previousSettings.count());
    m_previousSettings[m_index] = m_protocolWidget->getSettings();
    m_column3Layout->removeWidget(m_protocolWidget);
    delete m_protocolWidget;
    m_protocolWidget = nullptr;
  }

  auto protocol = m_protocolList.get(key);

  // The other machine's hardware through the catalog, or this one's.
  auto* remoteCatalog = catalog();
  if(remoteCatalog)
  {
    // The answer may outlive the dialog, or the choice of protocol.
    auto addRemote = [self = QPointer{this}, key](
                         const QString& category, const QString& name,
                         const Device::DeviceSettings& settings) {
      if(!self || self->m_currentProtocol != key)
        return;
      auto* const me = self.data();
      // On the first one: plenty of protocols enumerate nothing, and an empty
      // column claiming a device list is worse than no column.
      me->showDevicesColumn();

      auto item = new SearchableItem;
      item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
      item->setText(0, name);
      item->setData(0, Qt::UserRole, QVariant::fromValue(settings));
      initSearchKey(*item);

      // A heading per enumerator, as for local hardware.
      if(category.isEmpty())
      {
        me->m_devices->addTopLevelItem(item);
        me->m_devicesSearch->itemAdded(*item);
        return;
      }

      QTreeWidgetItem* cat{};
      for(int i = 0; i < me->m_devices->topLevelItemCount() && !cat; i++)
      {
        auto* candidate = me->m_devices->topLevelItem(i);
        if(candidate->text(0) == category)
          cat = candidate;
      }
      if(!cat)
      {
        cat = new SearchableItem;
        setCategoryStyle(cat);
        cat->setText(0, category);
        cat->setFlags(Qt::ItemIsEnabled);
        me->m_devices->addTopLevelItem(cat);
        me->m_devicesSearch->itemAdded(*cat);
      }
      cat->addChild(item);
      cat->setExpanded(true);
      me->m_devicesSearch->itemAdded(*item);
    };

    remoteCatalog->enumerate(key, addRemote);
  }
  else if(protocol)
  {
    for(auto [name, e] : protocol->getEnumerators(*doc))
      m_enumerators.emplace_back(name, e);
  }

  std::sort(m_enumerators.begin(), m_enumerators.end(),
      [](const auto& a, const auto& b) { return a.first < b.first; });
  // This machine's hardware; the catalog path above has shown its own.
  if(!remoteCatalog && !m_enumerators.empty())
  {
    showDevicesColumn();

    // Context object for every connection made below. It is destroyed by
    // clearEnumerators() before the QTreeWidgetItems these lambdas capture, so
    // that Qt drops any queued deviceAdded/deviceRemoved/sort still in flight.
    // See the comment in clearEnumerators().
    SCORE_ASSERT(!m_enumeratorContext);
    m_enumeratorContext = new QObject{this};
    auto* ctx = m_enumeratorContext;

    for(auto& [name, e] : m_enumerators)
    {
      auto cat = new SearchableItem{};
      setCategoryStyle(cat);
      cat->setText(0, name);
      cat->setFlags(Qt::ItemIsEnabled);
      m_devices->addTopLevelItem(cat);
      m_devicesSearch->itemAdded(*cat);

      auto addItem
          = [this, cat](const QString& name, const Device::DeviceSettings& settings) {
        auto item = new SearchableItem;
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        item->setText(0, name);
        item->setData(0, Qt::UserRole, QVariant::fromValue(settings));
        initSearchKey(*item);
        cat->addChild(item);
        cat->setExpanded(true);
        m_devicesSearch->itemAdded(*item);
      };
      auto rmItem = [this, cat](const QString& name) {
        for(int i = 0; i < cat->childCount();)
        {
          auto cld = cat->child(i);
          if(cld->text(0) == name)
          {
            cat->removeChild(cld);
            continue;
          }
          else
          {
            i++;
          }
        }
        m_devicesSearch->refilter();
      };

      connect(e.get(), &Device::DeviceEnumerator::deviceAdded, ctx, addItem);
      connect(e.get(), &Device::DeviceEnumerator::deviceRemoved, ctx, rmItem);
      connect(e.get(), &Device::DeviceEnumerator::sort, ctx, [cat] {
        cat->sortChildren(0, Qt::SortOrder::AscendingOrder);
      });
      e->enumerate(addItem);
    }
  }
  else if(!remoteCatalog)
  {
    m_devices->setVisible(false);
    m_devicesSearch->setVisible(false);
    m_devicesLabel->setVisible(false);
    m_splitter->widget(0)->hide();
  }
  m_protocolNameLabel->setText(
      protocol ? tr("Settings (%1)").arg(protocol->prettyName())
               : tr("Configured on the other machine"));
  m_protocolWidget = protocol ? protocol->makeSettingsWidget() : nullptr;

  if(m_protocolWidget)
  {
    m_protocolWidget->setSettings(protocol->defaultSettings());
    connect(
        m_protocolWidget, &Device::ProtocolSettingsWidget::changed, this,
        &DeviceEditDialog::updateValidity);

    m_column3Layout->insertWidget(1, m_protocolWidget);

    QSizePolicy pol{QSizePolicy::MinimumExpanding, QSizePolicy::MinimumExpanding};
    pol.setVerticalStretch(255);
    m_protocolWidget->setSizePolicy(pol);
    m_protocolWidget->setMinimumHeight(200);
    this->setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::MinimumExpanding);
    updateGeometry();
  }
  updateValidity();
}

Device::DeviceSettings DeviceEditDialog::getSettings() const
{
  if(m_protocolWidget)
    return m_protocolWidget->getSettings();

  // No widget means this build has no such protocol -- the form is C++ in a
  // plug-in we do not have. Such a device can still be added, through what the
  // other machine enumerated or a preset, so what it sent is what we return.
  return m_chosenSettings;
}

Device::Node DeviceEditDialog::getDevice() const
{
  if(!m_protocolWidget)
  {
    // No form for this protocol in this build, so there is nothing to read the
    // device out of but what was chosen -- the other machine's hardware, or a
    // preset. Returning nothing here is what made Add do nothing at all.
    if(m_chosenSettings.protocol == UuidKey<Device::ProtocolFactory>{})
      return {};

    if(m_presetNode.is<Device::DeviceSettings>())
    {
      Device::Node n = m_presetNode;
      if(auto* dev = n.target<Device::DeviceSettings>())
        *dev = m_chosenSettings;
      return n;
    }

    return Device::Node{m_chosenSettings, nullptr};
  }

  // If a preset was loaded, return the full node (with address tree)
  // but re-apply the current widget settings (user may have edited name, ports, etc.)
  if(m_presetNode.is<Device::DeviceSettings>())
  {
    Device::Node n = m_presetNode;
    if(auto dev = n.target<Device::DeviceSettings>())
      *dev = m_protocolWidget->getSettings();
    return n;
  }

  return m_protocolWidget->getDevice();
}

void DeviceEditDialog::setSettings(const Device::DeviceSettings& settings)
{
  m_originalName = settings.name;

  for(int i = 0; i < m_protocols->topLevelItemCount(); i++)
  {
    auto catItem = m_protocols->topLevelItem(i);
    for(int j = 0; j < catItem->childCount(); j++)
    {
      auto item = catItem->child(j);
      if(item->data(0, Qt::UserRole).value<UuidKey<Device::ProtocolFactory>>()
         == settings.protocol)
      {
        m_protocols->setCurrentItem(item);
        selectedProtocolChanged();

        // Kept whether or not a widget can show them: editing a device of a
        // protocol this build lacks must give back what it was handed, not an
        // empty settings.
        m_chosenSettings = settings;
        if(m_protocolWidget)
        {
          m_protocolWidget->setSettings(settings);
        }
        updateValidity();
        return;
      }
    }
  }
}

void DeviceEditDialog::setAcceptEnabled(bool st)
{
  m_okButton->setEnabled(st);
  m_invalidLabel->setVisible(!st && this->m_protocolWidget);
}

void DeviceEditDialog::setBrowserEnabled(bool st)
{
  if(!st)
  {
    clearEnumerators();

    delete m_column1Stack;
    m_column1Stack = nullptr;
    m_protocols = nullptr;
    m_presets = nullptr;
    m_protocolsSearch = nullptr;
    m_presetsSearch = nullptr;
    delete m_protocolsTabButton;
    m_protocolsTabButton = nullptr;
    delete m_presetsTabButton;
    m_presetsTabButton = nullptr;
    delete m_devicesSearch;
    m_devicesSearch = nullptr;
    delete m_devices;
    m_devices = nullptr;
    delete m_devicesLabel;
    m_devicesLabel = nullptr;
  }
}

void DeviceEditDialog::updateValidity()
{
  switch(m_mode)
  {
    case Mode::Creating:
      setAcceptEnabled(m_model.checkDeviceInstantiatable(getSettings()));
      break;
    case Mode::Editing:
      setAcceptEnabled(m_model.checkDeviceEditable(m_originalName, getSettings()));
      break;
  }
}
}
