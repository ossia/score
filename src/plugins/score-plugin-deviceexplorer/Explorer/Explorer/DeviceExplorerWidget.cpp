// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "DeviceExplorerWidget.hpp"

#include <Explorer/Explorer/ExplorerMenuFactory.hpp>
#include <core/view/Window.hpp>
#include <core/view/FixedTabWidget.hpp>

#include "DeviceExplorerFilterProxyModel.hpp"
#include "DeviceExplorerView.hpp"
#include "ExplorationWorkerWrapper.hpp"
#include "QProgressIndicator.h"
#include "Widgets/AddressEditDialog.hpp"
#include "Widgets/DeviceEditDialog.hpp"

#include <State/Address.hpp>
#include <State/Value.hpp>
#include <State/ValueClipboard.hpp>

#include <Device/Address/AddressSettings.hpp>
#include <Device/Loading/JamomaDeviceLoader.hpp>
#include <Device/Loading/ScoreDeviceLoader.hpp>
#include <Device/Protocol/DeviceInterface.hpp>
#include <Device/Protocol/DeviceSettings.hpp>
#include <Device/Protocol/ProtocolList.hpp>

#include <Explorer/Commands/Add/AddAddress.hpp>
#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/Explorer/LearnRollback.hpp>
#include <Explorer/Commands/Remove.hpp>
#include <Explorer/Commands/RemoveNodes.hpp>
#include <Explorer/Commands/ReplaceDevice.hpp>
#include <Explorer/Commands/Update/UpdateAddressSettings.hpp>
#include <Explorer/Commands/Update/RenameDevice.hpp>
#include <Explorer/Commands/Update/UpdateDeviceSettings.hpp>
#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/Explorer/AddressItemModel.hpp>
#include <Explorer/Explorer/DeviceExplorerDelegate.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>
#include <Explorer/Listening/ListeningHandler.hpp>
#include <Explorer/Panel/DeviceExplorerPanelDelegate.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>
#include <score/model/IdentifiedObject.hpp>
#include <score/model/path/Path.hpp>
#include <score/model/tree/InvisibleRootNode.hpp>
#include <score/model/tree/TreeNode.hpp>
#include <score/model/tree/TreeNodeSerialization.hpp>
#include <score/model/tree/TreeViewExpandState.hpp>
#include <score/plugins/application/GUIApplicationPlugin.hpp>
#include <score/serialization/AnySerialization.hpp>
#include <score/serialization/MapSerialization.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/std/Optional.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/MessageBox.hpp>
#include <score/widgets/SearchLineEdit.hpp>
#include <score/widgets/SetIcons.hpp>
#include <score/widgets/SignalUtils.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/ssize.hpp>

#include <ossia-qt/js_utilities.hpp>

#include <score/tools/FilePath.hpp>

#include <QAbstractProxyModel>
#include <QAction>
#include <QClipboard>
#include <QMessageBox>
#include <QMimeData>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QGridLayout>
#include <QHeaderView>
#include <QIcon>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QListWidget>
#include <QMenu>

#include <optional>
#include <QPair>
#include <QRegularExpression>
#include <QSize>
#include <QStackedLayout>
#include <QString>
#include <QStringList>
#include <QTableView>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <qnamespace.h>

#include <wobjectimpl.h>

#include <functional>
#include <set>
#include <stdexcept>
W_OBJECT_IMPL(Explorer::DeviceExplorerWidget)
namespace Explorer
{
static const Device::DeviceSettings* getDevice(const Device::Node& n)
{
  if(n.is<Device::AddressSettings>())
  {
    const Device::Node* p = &n;
    while((p = p->parent()))
    {
      if(p->is<Device::DeviceSettings>())
        return &p->get<Device::DeviceSettings>();
    }
  }
  else if(n.is<Device::DeviceSettings>())
  {
    return &n.get<Device::DeviceSettings>();
  }
  return nullptr;
}

class ExplorerSearchLineEdit final : public score::SearchLineEdit
{
  using ExpandState = score::TreeViewExpandState<Device::Node, Device::NodePath>;
  ExpandState m_expandState;

public:
  ExplorerSearchLineEdit(DeviceExplorerWidget& parent)
      : score::SearchLineEdit{&parent}
      , m_widget{parent}
  {
    connect(this, &QLineEdit::textEdited, this, [this] { search(); });
  }

  void search() override
  {
    auto m = m_widget.proxyModel();
    if(!m)
      return;
    auto v = m_widget.view();
    if(!v)
      return;

    const QString& current_filter = m->filterRegularExpression().pattern();
    const QString& new_filter = text();

    if(current_filter.isEmpty())
    {
      m_expandState.save(m, v);
    }

    if(new_filter != current_filter)
    {
      m->setFilterFixedString(new_filter);
      m->setFilterCaseSensitivity(Qt::CaseInsensitive);
      if(new_filter.isEmpty())
      {
        // Restore the indices
        m_expandState.restore(m, v);
      }
      else
      {
        v->expandAll();
      }
    }
  }

  DeviceExplorerWidget& m_widget;
};

class LearnDialog final : public QDialog
{
public:
  LearnDialog(Device::DeviceInterface& dev, QWidget* w)
      : QDialog{w}
      , m_dev{dev}
  {
    this->setWindowTitle(dev.name() + tr(": learning"));
    auto lay = new QVBoxLayout{this};

    QDialogButtonBox* buttonBox = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, Qt::Horizontal, this);
    connect(buttonBox, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);

    m_list = new QListWidget{this};
    lay->addWidget(m_list);
    lay->addWidget(buttonBox);

    con(dev, &Device::DeviceInterface::pathAdded, this, [this](const State::Address& a) {
      m_list->addItem(a.toString());
      m_list->scrollToBottom();
    });

    m_dev.setLearning(true);
  }

  ~LearnDialog() { m_dev.setLearning(false); }

  Device::DeviceInterface& m_dev;
  QListWidget* m_list{};
};

DeviceExplorerWidget::DeviceExplorerWidget(
    const Device::ProtocolFactoryList& pl, QWidget* parent)
    : QWidget(parent)
    , m_protocolList{pl}
    , m_proxyModel(nullptr)
    , m_deviceDialog(nullptr)
{
  setMinimumWidth(150);
  buildGUI();

  // Set the expansion signals
  connect(
      m_ntView, &DeviceExplorerView::created, this,
      [&](const QModelIndex& parent, int start, int end) {
    // Only what is visible is listened to: rows under a folded parent will
    // be when it is unfolded (QTreeView::expanded below).
    if(m_listeningManager && parent.isValid() && m_ntView->isExpanded(parent))
    {
      for(int i = start; i <= end; i++)
      {
        Device::Node* node{};
        if(m_ntView->hasProxy())
        {
          node = (Device::Node*)sourceIndex(
                     ((QTreeView*)m_ntView)->model()->index(i, 0, parent))
                     .internalPointer();
        }
        else
        {
          node = ((Device::Node*)model()->index(i, 0, parent).internalPointer());
        }

        m_listeningManager->enableListening(*node);
      }
    }
      });
  connect(m_ntView, &QTreeView::expanded, this, [&](const QModelIndex& idx) {
    if(m_listeningManager)
      m_listeningManager->setListening(idx, true);
  });
  connect(m_ntView, &QTreeView::collapsed, this, [&](const QModelIndex& idx) {
    if(m_listeningManager)
      m_listeningManager->setListening(idx, false);
  });
}

void DeviceExplorerWidget::buildGUI()
{
  m_ntView = new DeviceExplorerView(this);
  m_ntView->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::MinimumExpanding);
  m_ntView->setItemDelegate(new DeviceExplorerDelegate{m_ntView});

  m_addressModel = new AddressItemModel{this};
  m_addressView = new QTableView{this};
  {
    auto copy = new QAction{tr("Copy"), m_addressView};
    copy->setShortcut(QKeySequence::Copy);
    copy->setShortcutContext(Qt::WidgetShortcut);
    connect(copy, &QAction::triggered, this, &DeviceExplorerWidget::copyAddressCell);
    auto paste = new QAction{tr("Paste"), m_addressView};
    paste->setShortcut(QKeySequence::Paste);
    paste->setShortcutContext(Qt::WidgetShortcut);
    connect(paste, &QAction::triggered, this, &DeviceExplorerWidget::pasteAddressCell);
    m_addressView->addAction(copy);
    m_addressView->addAction(paste);

    m_addressView->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(
        m_addressView, &QWidget::customContextMenuRequested, this,
        [this, copy, paste](const QPoint& pos) {
      const auto idx = m_addressView->indexAt(pos);
      if(!idx.isValid())
        return;
      m_addressView->setCurrentIndex(idx);
      std::unique_ptr<QMimeData> data{m_addressModel->copyMimeData(idx)};
      copy->setEnabled(bool(data));
      paste->setEnabled(m_addressModel->canPaste(idx, qApp->clipboard()->mimeData()));
      QMenu menu;
      menu.addAction(copy);
      menu.addAction(paste);
      menu.exec(m_addressView->viewport()->mapToGlobal(pos));
      copy->setEnabled(true);
      paste->setEnabled(true);
    });
  }
  auto delegate = new AddressItemDelegate{m_addressView};
  m_addressView->setItemDelegate(delegate);
  m_addressView->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
  m_addressView->setMinimumHeight(100);

  m_addressView->horizontalHeader()->hide();
  m_addressView->verticalHeader()->hide();
  m_addressView->horizontalHeader()->setCascadingSectionResizes(true);
  m_addressView->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
  m_addressView->horizontalHeader()->setStretchLastSection(true);
  m_addressView->horizontalHeader()->setResizeContentsPrecision(-1);
  m_addressView->setAlternatingRowColors(true);
  m_addressView->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
  m_addressView->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  m_addressView->setSizeAdjustPolicy(QAbstractScrollArea::AdjustToContents);
  m_addressView->verticalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
  m_addressView->verticalHeader()->setDefaultSectionSize(14);
  m_addressView->verticalHeader()->setResizeContentsPrecision(-1);
  connect(
      m_addressView->horizontalHeader(), &QHeaderView::sectionResized, m_addressView,
      &QTableView::resizeRowsToContents);

  m_addressView->setModel(m_addressModel);
  connect(
      m_ntView,
      static_cast<void (DeviceExplorerView::*)()>(&DeviceExplorerView::selectionChanged),
      this,
      [this] {
    updateAddressView();
    updateActions();
      },
      Qt::QueuedConnection);

  m_editAction = new QAction(tr("Edit"), this);
  score::setHelp(m_editAction, tr("Edit the device."));

  m_refreshAction = new QAction(tr("Refresh namespace"), this);
  m_refreshAction->setShortcut(QKeySequence::Refresh);

  m_disconnect = new QAction{tr("Disconnect"), this};
  m_reconnect = new QAction{tr("Reconnect"), this};

  m_refreshValueAction = new QAction(tr("Refresh value"), this);

  m_removeNodeAction = new QAction(tr("Remove"), this);
  m_importDeviceAction = new QAction{tr("Import device"), this};
  m_exportDeviceAction = new QAction{tr("Export device"), this};
  m_learnAction = new QAction{tr("Learn"), this};
  m_findUsageAction = new QAction{tr("Find usage"), this};

  m_copyAction = new QAction{tr("Copy address"), m_ntView};
  m_copyAction->setShortcut(QKeySequence::Copy);
  m_copyAction->setShortcutContext(Qt::WidgetShortcut);
  m_copyValueAction = new QAction{tr("Copy value"), m_ntView};
  m_pasteValueAction = new QAction{tr("Paste value"), m_ntView};
  m_pasteValueAction->setShortcut(QKeySequence::Paste);
  m_pasteValueAction->setShortcutContext(Qt::WidgetShortcut);
  m_copyAction->setEnabled(false);
  m_copyValueAction->setEnabled(false);
  m_pasteValueAction->setEnabled(false);
  m_ntView->addAction(m_copyAction);
  m_ntView->addAction(m_pasteValueAction);
  connect(m_copyAction, &QAction::triggered, this, &DeviceExplorerWidget::copyNodes);
  connect(m_copyValueAction, &QAction::triggered, this, &DeviceExplorerWidget::copyValue);
  connect(m_pasteValueAction, &QAction::triggered, this, &DeviceExplorerWidget::pasteValue);
  connect(qApp->clipboard(), &QClipboard::dataChanged, this, [this] { updateActions(); });

#ifdef __APPLE__
  m_removeNodeAction->setShortcut(QKeySequence(tr("Ctrl+Backspace")));
#else
  m_removeNodeAction->setShortcut(QKeySequence::Delete);
#endif

  m_editAction->setEnabled(false);
  m_refreshAction->setEnabled(false);
  m_refreshValueAction->setEnabled(false);
  m_removeNodeAction->setEnabled(false);
  m_disconnect->setEnabled(false);
  m_reconnect->setEnabled(false);
  m_importDeviceAction->setEnabled(true);
  m_exportDeviceAction->setEnabled(false);
  m_learnAction->setEnabled(false);
  m_findUsageAction->setEnabled(false);

  m_editAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
  m_refreshAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
  m_refreshValueAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
  m_removeNodeAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
  m_disconnect->setShortcutContext(Qt::WidgetWithChildrenShortcut);
  m_reconnect->setShortcutContext(Qt::WidgetWithChildrenShortcut);
  m_importDeviceAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
  m_exportDeviceAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
  m_learnAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
  m_findUsageAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);

  connect(m_editAction, &QAction::triggered, this, &DeviceExplorerWidget::edit);
  connect(m_refreshAction, &QAction::triggered, this, &DeviceExplorerWidget::refresh);
  connect(
      m_refreshValueAction, &QAction::triggered, this,
      &DeviceExplorerWidget::refreshValue);
  connect(m_disconnect, &QAction::triggered, this, &DeviceExplorerWidget::disconnect);
  connect(m_reconnect, &QAction::triggered, this, &DeviceExplorerWidget::reconnect);
  connect(
      m_removeNodeAction, &QAction::triggered, this, &DeviceExplorerWidget::removeNodes);
  connect(
      m_importDeviceAction, &QAction::triggered, this,
      &DeviceExplorerWidget::importDevice);
  connect(
      m_exportDeviceAction, &QAction::triggered, this,
      &DeviceExplorerWidget::exportDevice);
  connect(m_learnAction, &QAction::triggered, this, &DeviceExplorerWidget::learn);
  connect(
      m_findUsageAction, &QAction::triggered, this, &DeviceExplorerWidget::findUsage);

  m_openMenu = new QToolButton(this);
  m_openMenu->setIcon(makeIcons(
      QStringLiteral(":/icons/add_on.png"), QStringLiteral(":/icons/add_off.png"),
      QStringLiteral(":/icons/add_disabled.png")));
  m_openMenu->setAutoRaise(true);

  m_addDeviceAction = new QAction(tr("Add device"), this);
  setIcons(
      m_addDeviceAction, QStringLiteral(":/icons/add_device_on.png"),
      QStringLiteral(":/icons/add_device_off.png"),
      QStringLiteral(":/icons/add_device_disabled.png"));
  m_addDeviceAction->setShortcut(tr("Ctrl+B"));

  m_addSiblingAction = new QAction(tr("Add sibling"), this);
  setIcons(
      m_addSiblingAction, QStringLiteral(":/icons/add_sibling_on.png"),
      QStringLiteral(":/icons/add_sibling_off.png"),
      QStringLiteral(":/icons/add_sibling_disabled.png"));

  m_addChildAction = new QAction(tr("Add child"), this);
  setIcons(
      m_addChildAction, QStringLiteral(":/icons/add_child_on.png"),
      QStringLiteral(":/icons/add_child_off.png"),
      QStringLiteral(":/icons/add_child_disabled.png"));
  connect(
      m_addDeviceAction, &QAction::triggered, this, &DeviceExplorerWidget::addDevice);
  connect(
      m_addSiblingAction, &QAction::triggered, this, &DeviceExplorerWidget::addSibling);
  connect(m_addChildAction, &QAction::triggered, this, &DeviceExplorerWidget::addChild);

  m_addSiblingAction->setEnabled(false);
  m_addChildAction->setEnabled(false);

  // Setup menus

  QMenu* addMenu = new QMenu(this);
  addMenu->addAction(m_addDeviceAction);
  addMenu->addAction(m_importDeviceAction);
  addMenu->addAction(m_addSiblingAction);
  addMenu->addAction(m_addChildAction);
  addMenu->addAction(m_exportDeviceAction);
  addMenu->addSeparator();
  addMenu->addAction(m_removeNodeAction);

  connect(m_openMenu, &QToolButton::clicked, addMenu, [addMenu]() {
    addMenu->popup(QCursor::pos());
  });

  // Add actions to the current widget so that shortcuts work
  {
    this->addAction(m_addDeviceAction);
    this->addAction(m_importDeviceAction);
    this->addAction(m_addSiblingAction);
    this->addAction(m_addChildAction);
    this->addAction(m_exportDeviceAction);

    this->addAction(m_refreshAction);
    this->addAction(m_refreshValueAction);
    this->addAction(m_learnAction);
    this->addAction(m_findUsageAction);

    this->addAction(m_removeNodeAction);
  }

  m_columnCBox = new QComboBox(this);
  m_nameLEdit = new ExplorerSearchLineEdit(*this);

  connect(
      m_columnCBox, SignalUtils::QComboBox_currentIndexChanged_int(), m_nameLEdit,
      [this] {
    m_proxyModel->setColumn((Explorer::Column)m_columnCBox->currentIndex());
    m_nameLEdit->search();
      });

  auto hLayout = new score::MarginLess<QHBoxLayout>;
  hLayout->setSpacing(0);
  hLayout->addWidget(m_openMenu);
  hLayout->addWidget(m_columnCBox);
  hLayout->addWidget(m_nameLEdit);

  QWidget* mainWidg = new QWidget;
  mainWidg->setContentsMargins(0, 0, 0, 2);
  auto vLayout = new score::MarginLess<QVBoxLayout>;
  vLayout->addLayout(hLayout);
  vLayout->addWidget(m_ntView);
  vLayout->addWidget(m_addressView);
  mainWidg->setLayout(vLayout);
  mainWidg->setObjectName("DeviceExplorer");

  m_lay = new QStackedLayout;
  m_lay->addWidget(mainWidg);

  auto refreshParent = new QWidget;
  auto refreshLay = new QGridLayout;
  refreshParent->setLayout(refreshLay);
  m_refreshIndicator = new QProgressIndicator{refreshParent};
  QPalette palette;
  palette.setBrush(QPalette::Window, Qt::transparent);
  m_refreshIndicator->setPalette(palette);

  refreshLay->addWidget(m_refreshIndicator);
  m_lay->addWidget(refreshParent);
  setLayout(m_lay);
}

void DeviceExplorerWidget::blockGUI(bool b)
{
  m_ntView->setDisabled(b);
  m_addressView->setDisabled(b);
  if(b)
  {
    // m_ntView to front
    m_lay->setCurrentIndex(1);
    m_refreshIndicator->startAnimation();
  }
  else
  {
    // progress widget to front
    m_lay->setCurrentIndex(0);
    m_refreshIndicator->stopAnimation();
  }
}

void DeviceExplorerWidget::setEditable(bool b)
{
  if(m_openMenu)
    m_openMenu->setEnabled(b);
  m_addressView->setEnabled(b);
}

QModelIndex DeviceExplorerWidget::sourceIndex(QModelIndex index) const
{
  if(m_ntView->hasProxy())
    index = static_cast<const QAbstractProxyModel*>(m_ntView->QTreeView::model())
                ->mapToSource(index);
  return index;
}

QModelIndex DeviceExplorerWidget::proxyIndex(QModelIndex index) const
{
  if(m_ntView->hasProxy())
    index = static_cast<const QAbstractProxyModel*>(m_ntView->QTreeView::model())
                ->mapFromSource(index);
  return index;
}

QSize DeviceExplorerWidget::sizeHint() const
{
  return {200, 800};
}

void DeviceExplorerWidget::contextMenuEvent(QContextMenuEvent* event)
{
  updateActions();
  QMenu* contextMenu = new QMenu{this};

  if(auto m = model())
  {
    if(!m->isEmpty())
    {
      QModelIndexList selection = m_ntView->selectedIndexes();

      if(selection.size() == 1)
      {
        auto& node = m->nodeFromModelIndex(m_ntView->selectedIndex());
        if(node.is<Device::DeviceSettings>())
        {
          auto& lst = m->deviceModel().list();
          auto& dev = lst.device(node.get<Device::DeviceSettings>().name);
          dev.setupContextMenu(*contextMenu);
          contextMenu->addSeparator();
        }
      }
    }
  }

  contextMenu->addAction(m_editAction);
  contextMenu->addAction(m_refreshAction);
  contextMenu->addAction(m_refreshValueAction);

  contextMenu->addAction(m_disconnect);
  contextMenu->addAction(m_reconnect);

  contextMenu->addSeparator();
  contextMenu->addAction(m_copyAction);
  contextMenu->addAction(m_copyValueAction);
  contextMenu->addAction(m_pasteValueAction);

  contextMenu->addSeparator();
  contextMenu->addAction(m_addDeviceAction);
  contextMenu->addAction(m_importDeviceAction);
  contextMenu->addAction(m_addSiblingAction);
  contextMenu->addAction(m_addChildAction);
  contextMenu->addAction(m_exportDeviceAction);
  contextMenu->addAction(m_learnAction);
  contextMenu->addAction(m_findUsageAction);
  contextMenu->addSeparator();
  contextMenu->addAction(m_removeNodeAction);

  // What plug-ins do with the selection (record it, ...)
  if(auto* m = model())
  {
    const auto& ctx = m->deviceModel().context();
    const auto& facs = ctx.app.interfaces<ExplorerMenuFactoryList>();
    if(facs.begin() != facs.end())
      contextMenu->addSeparator();
    for(auto& fac : facs)
      fac.setupMenu(*contextMenu, *m, ctx);
  }

  contextMenu->exec(event->globalPos());
  contextMenu->deleteLater();
}

void DeviceExplorerWidget::setModel(DeviceExplorerModel* model)
{
  delete m_proxyModel; //? will also delete previous model ??
  m_proxyModel = nullptr;
  m_listeningManager.reset();
  QObject::disconnect(m_modelCon);
  QObject::disconnect(m_addressCon);
  for(auto& con : m_listeningCons)
    QObject::disconnect(con);
  m_listeningCons.clear();
  m_savedExpansion.clear();

  if(model)
  {
    m_proxyModel = new DeviceExplorerFilterProxyModel(this);
    m_proxyModel->setSourceModel(model);
    m_ntView->setModel(m_proxyModel);
    model->setView(m_ntView);

    m_listeningManager = std::make_unique<ListeningManager>(*model, *this);
    m_cmdDispatcher = std::make_unique<CommandDispatcher<>>(model->commandStack());

    populateColumnCBox();

    updateActions();

    m_modelCon = connect(
        model, &DeviceExplorerModel::nodeChanged, this, [this](Device::Node* n) {
          bool parent_is_expanded = m_ntView->isExpanded(
              proxyIndex(m_ntView->model()->modelIndexFromNode(*n->parent(), 0)));
          if(parent_is_expanded)
          {
            if(m_listeningManager)
              m_listeningManager->enableListening(*n);
          }
        });

    // What leaves the tree is no longer listened to - whatever the reason
    // (removal of a node or of a device, a device tree being swapped). The
    // device forgets the request so that a later restoreListening() does not
    // bring nodes back that are not shown.
    m_listeningCons.push_back(connect(
        model, &QAbstractItemModel::rowsAboutToBeRemoved, this,
        [this, model](const QModelIndex& parent, int first, int last) {
      if(!m_listeningManager)
        return;
      for(int i = first; i <= last; i++)
      {
        auto idx = model->index(i, 0, parent);
        if(idx.isValid())
          m_listeningManager->disableListening(model->nodeFromModelIndex(idx));
      }
        }));

    // A device tree being swapped in place (after re-exploring its namespace)
    // keeps the unfolding it had: the same addresses end up shown, and
    // expanding them again is what brings the listening back.
    m_listeningCons.push_back(connect(
        model, &DeviceExplorerModel::deviceTreeAboutToChange, this,
        [this, model](Device::Node* device) {
      m_savedExpansion.clear();
      if(!device)
        return;
      auto dev_idx = model->modelIndexFromNode(*device, 0);
      if(!m_ntView->isExpanded(proxyIndex(dev_idx)))
        return;

      // Pre-order, so that parents are expanded before their children
      std::function<void(const QModelIndex&, const QStringList&)> visit
          = [&](const QModelIndex& parent, const QStringList& path) {
        const int n = model->rowCount(parent);
        for(int i = 0; i < n; i++)
        {
          auto idx = model->index(i, 0, parent);
          if(!m_ntView->isExpanded(proxyIndex(idx)))
            continue;
          auto& node = model->nodeFromModelIndex(idx);
          QStringList sub = path;
          sub.push_back(node.displayName());
          m_savedExpansion.push_back(sub);
          visit(idx, sub);
        }
      };
      visit(dev_idx, {});
        }));

    m_listeningCons.push_back(connect(
        model, &DeviceExplorerModel::deviceTreeChanged, this,
        [this, model](Device::Node* device) {
      auto saved = std::move(m_savedExpansion);
      m_savedExpansion.clear();
      if(!device || saved.empty())
        return;

      for(const auto& path : saved)
      {
        // Walk down by name; a path that no longer exists is simply skipped
        Device::Node* node = device;
        for(const auto& name : path)
        {
          auto it = ossia::find_if(
              *node, [&](const Device::Node& c) { return c.displayName() == name; });
          if(it == node->end())
          {
            node = nullptr;
            break;
          }
          node = &*it;
        }
        if(node)
          m_ntView->setExpanded(proxyIndex(model->modelIndexFromNode(*node, 0)), true);
      }
        }));

    connect(
        model, &DeviceExplorerModel::dataChanged, this,
        [this](
            const QModelIndex& topLeft, const QModelIndex& bottomRight,
            const QVector<int>& roles) {
      auto indexes = m_ntView->selectedIndexes();

      if(indexes.size() == 1)
      {
        auto selected = sourceIndex(indexes.first());

        if(selected.parent() == topLeft.parent() && selected.row() == topLeft.row())
          updateAddressView();
      }
        });
  }
  else
  {
    m_ntView->setModel((QAbstractItemModel*)nullptr);
  }

  setEnabled(bool(model));
}

void DeviceExplorerWidget::populateColumnCBox()
{
  SCORE_ASSERT(model());
  SCORE_ASSERT(m_columnCBox);

  QStringList columns = model()->getColumns();
  m_columnCBox->clear();
  m_columnCBox->addItems(columns);
}

// The bool tells whether the node is a device; nullopt outside of the list
std::optional<std::pair<Device::DeviceCapas, bool>>
getCapas(Device::Node* p, const Device::DeviceList& lst)
{
  const bool isDevice = p && p->is<Device::DeviceSettings>();
  while(p && !p->is<Device::DeviceSettings>())
    p = p->parent();
  if(!p)
    return std::nullopt;
  auto dev = lst.findDevice(p->get<Device::DeviceSettings>().name);
  if(!dev)
    return std::nullopt;
  return std::make_pair(dev->capabilities(), isDevice);
}

static bool removable(const Device::Node& n, const DeviceExplorerModel& m)
{
  if(!n.is<Device::AddressSettings>())
    return true;
  const auto addr = Device::address(n).address;
  auto dev = m.deviceModel().list().findDevice(addr.device);
  return !dev || dev->canRemoveNode(addr);
}

void DeviceExplorerWidget::updateActions()
{
  auto m = model();
  if(!m)
    return;

  const bool editable = this->editable();
  m_addDeviceAction->setEnabled(true);
  m_importDeviceAction->setEnabled(true);
  m_exportDeviceAction->setEnabled(false);
  m_learnAction->setEnabled(false);
  m_addSiblingAction->setEnabled(false);
  m_addChildAction->setEnabled(false);
  m_editAction->setEnabled(false);
  m_refreshAction->setEnabled(false);
  m_refreshValueAction->setEnabled(false);
  m_removeNodeAction->setEnabled(false);
  m_findUsageAction->setEnabled(false);
  m_reconnect->setEnabled(false);
  m_disconnect->setEnabled(false);

  {
    const auto sel = selectedSourceIndexes();
    m_copyAction->setEnabled(!sel.isEmpty());
    bool oneValue = false;
    if(sel.size() == 1)
      if(auto* as = m->nodeFromModelIndex(sel.front()).target<Device::AddressSettings>())
        oneValue = as->value.valid();
    m_copyValueAction->setEnabled(oneValue);
    m_pasteValueAction->setEnabled(
        editable && m->canPasteValue(sel, qApp->clipboard()->mimeData()));
  }

  if(!m->isEmpty())
  {
    // TODO: choice for multi selection

    SCORE_ASSERT(m_ntView);

    QModelIndexList selection = m_ntView->selectedIndexes();
    if(!selection.isEmpty())
    {
      m_findUsageAction->setEnabled(true);
    }

    if(selection.size() == 1)
    {
      auto& node = m->nodeFromModelIndex(m_ntView->selectedIndex());
      const auto found = getCapas(&node, m->deviceModel().list());
      if(!found)
        return;
      const auto [capas, aDeviceIsSelected] = *found;
      if(auto dev = m->deviceModel().list().findDevice(Device::deviceName(node)))
        m_addChildAction->setText(dev->addNodeText());

      if(!aDeviceIsSelected)
      {
        m_refreshValueAction->setEnabled(capas.canRefreshValue && editable);
        m_addSiblingAction->setEnabled(capas.canAddNode && editable);
        m_addChildAction->setEnabled(capas.canAddNode && editable);
        m_removeNodeAction->setEnabled(
            capas.canRemoveNode && editable
            && removable(m->nodeFromModelIndex(m_ntView->selectedIndex()), *m));
      }
      else
      {
        m_refreshAction->setEnabled(capas.canRefreshTree && editable);
        m_reconnect->setEnabled(capas.canDisconnect && editable);
        m_disconnect->setEnabled(capas.canDisconnect && editable);
        m_importDeviceAction->setEnabled(false);
        m_exportDeviceAction->setEnabled(true);
        m_addSiblingAction->setEnabled(false);
        m_addChildAction->setEnabled(capas.canAddNode && editable);
        m_removeNodeAction->setEnabled(editable);
        m_learnAction->setEnabled(capas.canLearn && editable);
      }
      const auto device = getDevice(node);
      m_editAction->setEnabled(
          editable && device && m_protocolList.get(device->protocol));
    }
    else if(selection.size() > 1)
    {
      int selectionSize = m_ntView->selectedIndexes().size();
      bool validSelection = true;
      for(int i = 0; i < selectionSize; i++)
      {
        QModelIndex ind = proxyModel()->mapToSource(m_ntView->selectedIndexes().at(i));
        const auto found = getCapas(&m->nodeFromModelIndex(ind), m->deviceModel().list());
        if(!found || !found->second || !found->first.canDisconnect)
        {
          validSelection = false;
          break;
        }
      }
      m_reconnect->setEnabled(validSelection && editable);
      m_disconnect->setEnabled(validSelection && editable);
    }
  }
  else
  {
    m_editAction->setEnabled(false);
    m_refreshAction->setEnabled(false);
    m_refreshValueAction->setEnabled(false);
    m_removeNodeAction->setEnabled(false);
    m_addSiblingAction->setEnabled(false);
    m_addChildAction->setEnabled(false);
    m_findUsageAction->setEnabled(false);
  }
}

Device::FullAddressSettings make(const Device::Node& node)
{
  SCORE_ASSERT(node.is<Device::AddressSettings>());
  auto& other = node.get<Device::AddressSettings>();

  Device::FullAddressSettings as;
  static_cast<Device::AddressSettingsCommon&>(as) = other;
  as.address = Device::address(node).address;

  return as;
}

void DeviceExplorerWidget::updateAddressView()
{
  auto indexes = m_ntView->selectedIndexes();

  if(indexes.size() != 1)
  {
    m_addressModel->clear();
    return;
  }

  auto& n = model()->nodeFromModelIndex(sourceIndex(indexes.first()));
  if(n.is<Device::AddressSettings>())
  {
    m_addressModel->setState(model(), Device::NodePath(n), make(n));
    m_addressView->resizeRowsToContents();
  }
  else
  {
    m_addressModel->clear();
  }
}

bool DeviceExplorerWidget::editable() const noexcept
{
  return m_openMenu ? m_openMenu->isEnabled() : false;
}

DeviceExplorerModel* DeviceExplorerWidget::model() const
{
  return m_ntView->model();
}

DeviceExplorerView* DeviceExplorerWidget::view() const
{
  return m_ntView;
}

DeviceExplorerFilterProxyModel* DeviceExplorerWidget::proxyModel()
{
  return m_proxyModel;
}

void DeviceExplorerWidget::edit()
{
  if(!editable())
    return;

  const auto& select = model()->nodeFromModelIndex(m_ntView->selectedIndex());
  if(select.is<Device::DeviceSettings>())
  {
    auto set = select.get<Device::DeviceSettings>();
    auto proto = m_protocolList.get(set.protocol);
    if(!proto)
      return;
    if(!m_deviceDialog)
    {
      m_deviceDialog = new DeviceEditDialog{
          *model(), m_protocolList, DeviceEditDialog::Editing, this};
    }
    m_deviceDialog->setSettings(set);

    QDialog::DialogCode code = static_cast<QDialog::DialogCode>(m_deviceDialog->exec());

    if(code == QDialog::Accepted)
    {
      const auto next = m_deviceDialog->getSettings();
      auto& devices = model()->deviceModel();
      const bool reloads
          = proto->flags() & Device::ProtocolFactory::EditingReloadsEverything;
      const auto change = [&](const DeviceAddresses::Submit& submit) {
        using namespace Command;
        if(!reloads)
          return submit(new UpdateDeviceSettings{devices, set.name, next});
        // The device is recreated from scratch with the new settings. It gets
        // its current tree back, not just the settings: nodes learned from
        // a MIDI or OSC device are user data that DeviceDocumentPlugin replays
        // into the new device when the protocol keeps them (canSerialize), and
        // discards when it builds the whole tree itself.
        // The device may have replaced its nodes while the dialog was open.
        const auto node
            = Device::try_getNodeFromAddress(devices.rootNode(), {set.name, {}});
        if(!node)
          return;
        Device::Node reloaded = *node;
        reloaded.set(next);
        submit(new Remove(devices, *node));
        submit(new LoadDevice(devices, std::move(reloaded)));
      };
      const auto ask = [&] {
        return score::interactiveSession()
               && score::question(
                      this, tr("Replace addresses"),
                      tr("The score uses addresses of \"%1\". Replace them by those of "
                         "\"%2\"?")
                          .arg(set.name, next.name))
                      == QMessageBox::Yes;
      };

      if(renameDevice(devices.context(), set.name, next.name, change, ask))
      {
        // Submitted with the replacement
      }
      else if(reloads)
      {
        MacroCommandDispatcher<Command::UpdateAndReloadMacro> disp{
            m_cmdDispatcher->stack()};
        change([&](score::Command* cmd) { disp.submit(cmd); });
        disp.commit();
      }
      else
      {
        change([&](score::Command* cmd) { m_cmdDispatcher->submit(cmd); });
      }
    }

    updateActions();

    m_deviceDialog->deleteLater();
    m_deviceDialog = nullptr;
  }
  else
  {
    auto before = select.get<Device::AddressSettings>();

    if(!model())
      return;

    auto dev_s = getDevice(select);
    if(!dev_s)
      return;
    auto proto = m_protocolList.get(dev_s->protocol);
    if(!proto)
      return;
    auto dev = model()->deviceModel().list().findDevice(dev_s->name);
    if(!dev)
      return;

    auto dial = proto->makeEditAddressDialog(
        before, *dev, model()->deviceModel().context(), this);

    if(!dial)
      return;
    const auto address = Device::address(select).address;
    dial->setAddress(address);

    connect(
        dial, &QDialog::accepted, this,
        [this, dial, explorer = QPointer{model()}, address, before] {
      dial->deleteLater();
      // The device may have replaced its nodes while the dialog was open.
      if(!explorer || explorer != model())
        return;
      auto& devplug = explorer->deviceModel();
      auto node = Device::try_getNodeFromAddress(devplug.rootNode(), address);
      if(!node || !node->is<Device::AddressSettings>())
        return;

      auto stgs = dial->getSettings();
      // TODO do like for DeviceSettings
      if(!explorer->checkAddressEditable(*node->parent(), before, stgs))
        return;

      m_cmdDispatcher->submit(Explorer::Command::updateAddress(devplug, *node, stgs));
      updateActions();
        });

    connect(dial, &QDialog::rejected, this, [this, dial] {
      updateActions();
      dial->deleteLater();
    });

    dial->open();
  }
}

void DeviceExplorerWidget::refresh()
{
  if(!editable())
    return;

  auto m = model();
  if(!m)
    return;

  const auto& select = m->nodeFromModelIndex(m_ntView->selectedIndex());
  if(select.is<Device::DeviceSettings>())
  {
    // Create a thread, ask the device, when it is done put a command on the
    // chain.
    auto& dev
        = m->deviceModel().list().device(select.get<Device::DeviceSettings>().name);
    if(!dev.capabilities().canRefreshTree)
      return;

    if(!dev.connected())
      return;
    // Read the row now: the selection may change before the worker finishes
    const int row = m_ntView->selectedIndex().row();
    auto wrkr = make_worker(
        [this, m, row](Device::Node&& node) {
      auto cmd = new Explorer::Command::ReplaceDevice{
          m->deviceModel(), row, std::move(node)};

      m_cmdDispatcher->submit(cmd);
        },
        *this, dev);

    wrkr->start();
  }
}

void DeviceExplorerWidget::refreshValue()
{
  if(!editable())
    return;

  // TODO deprecate this
  QList<QPair<const Device::Node*, ossia::value>> lst;

  auto expl = model();

  const auto& indices = m_ntView->selectedIndexes();
  for(auto index : indices)
  {
    // Model checks
    index = sourceIndex(index);
    Device::Node* node = index.isValid()
                             ? static_cast<Device::Node*>(index.internalPointer())
                             : nullptr;

    if(!node || node->is<Device::DeviceSettings>())
      continue;

    // Device checks
    auto addr = Device::address(*node);
    auto& dev = model()->deviceModel().list().device(addr.address.device);
    if(!dev.capabilities().canRefreshValue)
      return;
    if(!dev.connected())
      return;

    // Getting the new values
    auto val = dev.refresh(addr.address);
    if(val)
    {
      expl->editData(*node, Explorer::Column::Value, *val, Qt::EditRole);
    }
  }
}

QModelIndexList DeviceExplorerWidget::selectedSourceIndexes() const
{
  QModelIndexList res;
  for(const auto& idx : m_ntView->selectedIndexes())
    if(auto src = sourceIndex(idx); src.isValid())
      res.push_back(src);
  return res;
}

void DeviceExplorerWidget::copyNodes()
{
  auto m = model();
  if(!m)
    return;
  if(auto mime = m->copyMimeData(selectedSourceIndexes()))
    qApp->clipboard()->setMimeData(mime);
}

void DeviceExplorerWidget::copyValue()
{
  auto m = model();
  if(!m)
    return;
  const auto sel = selectedSourceIndexes();
  if(sel.size() != 1)
    return;
  if(auto* as = m->nodeFromModelIndex(sel.front()).target<Device::AddressSettings>())
    State::copyValueToClipboard(as->value);
}

void DeviceExplorerWidget::pasteValue()
{
  auto m = model();
  if(!m || !editable())
    return;
  m->pasteValue(selectedSourceIndexes(), qApp->clipboard()->mimeData());
}

void DeviceExplorerWidget::copyAddressCell()
{
  if(auto mime = m_addressModel->copyMimeData(m_addressView->currentIndex()))
    qApp->clipboard()->setMimeData(mime);
}

void DeviceExplorerWidget::pasteAddressCell()
{
  m_addressModel->paste(m_addressView->currentIndex(), qApp->clipboard()->mimeData());
}

void DeviceExplorerWidget::disconnect()
{
  if(!editable())
    return;

  auto m = model();
  if(!m)
    return;
  int selectionSize = m_ntView->selectedIndexes().size();
  for(int i = 0; i < selectionSize; i++)
  {
    const Device::Node& select = m->nodeFromModelIndex(
        proxyModel()->mapToSource(m_ntView->selectedIndexes().at(i)));

    if(select.is<Device::DeviceSettings>())
    {
      auto& dev
          = m->deviceModel().list().device(select.get<Device::DeviceSettings>().name);
      dev.disconnect();
    }
  }
}

void DeviceExplorerWidget::reconnect()
{
  if(!editable())
    return;

  auto m = model();
  if(!m)
    return;
  int selectionSize = m_ntView->selectedIndexes().size();
  for(int i = 0; i < selectionSize; i++)
  {

    const Device::Node& select = m->nodeFromModelIndex(
        proxyModel()->mapToSource(m_ntView->selectedIndexes().at(i)));
    if(select.is<Device::DeviceSettings>())
    {
      auto& dev
          = m->deviceModel().list().device(select.get<Device::DeviceSettings>().name);
      auto con_handle = std::make_shared<QMetaObject::Connection>();
      auto changed = std::make_shared<bool>(false);
      *con_handle = con(
          dev, &Device::DeviceInterface::deviceChanged, this,
          [&dev, con_handle, changed, select](auto oldd, auto newd) {
        *changed = true;
        if(newd)
        {
          dev.recreate(select);
          dev.restoreListening();
          QObject::disconnect(*con_handle);
        }
          });
      // Some had nothing to do: the next change is not an answer to this.
      if(dev.reconnect() && !*changed)
        QObject::disconnect(*con_handle);
    }
  }
}

void DeviceExplorerWidget::addDevice()
{
  if(!m_deviceDialog)
  {
    m_deviceDialog = new DeviceEditDialog{
        *model(), m_protocolList, DeviceEditDialog::Creating, this};
  }

  connect(m_deviceDialog, &QDialog::accepted, this, [this] {
    if(!m_deviceDialog)
      return;

    SCORE_ASSERT(model());
    auto node = m_deviceDialog->getDevice();
    auto& deviceSettings = *node.target<Device::DeviceSettings>();
    if(!model()->checkDeviceInstantiatable(deviceSettings))
    {
      m_deviceDialog->deleteLater();
      m_deviceDialog = nullptr;
      return;
    }
    ossia::net::sanitize_device_name(deviceSettings.name);

    auto& devplug = model()->deviceModel();
    QTimer::singleShot(1, this, [this, n = std::move(node), &devplug]() mutable {
      blockGUI(true);
      m_cmdDispatcher->submit(new Command::LoadDevice{devplug, std::move(n)});
      blockGUI(false);
    });

    updateActions();
    m_deviceDialog->deleteLater();
    m_deviceDialog = nullptr;
  });

  connect(m_deviceDialog, &QDialog::rejected, this, [this] {
    updateActions();
    m_deviceDialog->deleteLater();
    m_deviceDialog = nullptr;
  });

  m_deviceDialog->show();
}

void DeviceExplorerWidget::importDevice()
{
  auto m = model();
  if(!m)
    return;

  auto fileName = QFileDialog::getOpenFileName(
      this, tr("Device file"), score::pickerStartFolder({}, m->deviceModel().context()),
      tr("Device file (*.device)"));
  if(fileName.isEmpty())
    return;

  Device::Node n;
  if(!Device::loadDeviceFromScoreJSON(fileName, n))
    return;

  if(!n.is<Device::DeviceSettings>())
    return;

  auto& deviceSettings = n.get<Device::DeviceSettings>();

  // Check that this protocol is known
  auto prot = m_protocolList.get(deviceSettings.protocol);
  if(!prot)
    return;

  if(!m->checkDeviceInstantiatable(deviceSettings))
    return;

  ossia::net::sanitize_device_name(deviceSettings.name);

  auto& devplug = m->deviceModel();
  blockGUI(true);
  m_cmdDispatcher->submit(new Command::LoadDevice{devplug, std::move(n)});
  blockGUI(false);
}

void DeviceExplorerWidget::exportDevice()
{
  auto indexes = m_ntView->selectedIndexes();

  if(indexes.size() != 1)
    return;
  Device::Node& n = model()->nodeFromModelIndex(sourceIndex(indexes.first()));
  if(!n.is<Device::DeviceSettings>())
    return;

  auto fileName = QFileDialog::getSaveFileName(
      this, tr("Device file"), score::pickerStartFolder({}, model()->deviceModel().context()),
      tr("Device file (*.device)"));
  if(!fileName.endsWith(".device"))
    fileName.append(".device");

  QFile f{fileName};
  if(f.open(QIODevice::WriteOnly))
  {
    f.write(toJson(n));
  }
}

void DeviceExplorerWidget::addChild()
{
  addAddress(InsertMode::AsChild);
}

void DeviceExplorerWidget::addSibling()
{
  addAddress(InsertMode::AsSibling);
}

void DeviceExplorerWidget::removeNodes()
{
  if(!editable())
    return;

  auto indexes = m_ntView->selectedIndexes();

  Device::NodeList nodes;
  for(auto index : indexes)
  {
    auto& n = model()->nodeFromModelIndex(sourceIndex(index));
    if(!n.is<InvisibleRootNode>() && removable(n, *model()))
      nodes.push_back(&n);
  }
  if(nodes.empty())
    return;

  auto cmd = new Command::RemoveNodes;
  const auto& dev_model = model()->deviceModel();

  // If two nodes have the same parent,
  // we should send the commands in reverse order
  // (from the last to the first)
  // so that they are emplaced in correct order afterwards.
  // IMPORTANT ! don't use emplace, only emplace_back in D.E. model
  struct PathComparator
  {
    bool operator()(const Device::NodePath& lhs, const Device::NodePath& rhs) const
    {
      // We iterate on the shorter.
      // The shorter is considered "smaller" : it comes before.
      int l_size = std::ssize(lhs);
      int r_size = std::ssize(rhs);
      if(l_size < r_size)
      {
        // lhs shorter
        for(int i = 0; i < l_size; i++)
        {
          if(lhs[i] < rhs[i])
            return true;
          else if(lhs[i] == rhs[i])
            continue;
          else if(lhs[i] > rhs[i])
            return false;
        }
        return true;
      }
      else if(l_size == r_size)
      {
        for(int i = 0; i < l_size; i++)
        {
          if(lhs[i] < rhs[i])
            return true;
          else if(lhs[i] == rhs[i])
            continue;
          else if(lhs[i] > rhs[i])
            return false;
        }
        SCORE_ABORT;
      }
      else
      {
        // rhs shorter
        for(int i = 0; i < r_size; i++)
        {
          if(lhs[i] < rhs[i])
            return true;
          else if(lhs[i] == rhs[i])
            continue;
          else if(lhs[i] > rhs[i])
            return false;
        }
        return false;
      }

      SCORE_ABORT;
    }
  };

  ossia::flat_set<Device::NodePath, PathComparator> paths;
  for(const auto& n : filterUniqueParents(nodes))
  {
    if(n->is<Device::DeviceSettings>())
    {
      cmd->addCommand(new Explorer::Command::Remove{dev_model, *n});
    }
    else
    {
      paths.insert(*n);
    }
  }
  /*
      for(auto path : paths)
      {
          qDebug() << path;
      }
  */
  for(auto it = paths.rbegin(); it != paths.rend(); ++it)
  {
    cmd->addCommand(new Explorer::Command::Remove{dev_model, Device::NodePath{*it}});
  }

  m_cmdDispatcher->submit(cmd);
}

void DeviceExplorerWidget::learn()
{
  if(!editable())
    return;

  // Get the device
  auto indexes = m_ntView->selectedIndexes();

  if(indexes.size() != 1)
    return;

  auto m = model();
  Device::Node& n = m->nodeFromModelIndex(sourceIndex(indexes.first()));
  if(!n.is<Device::DeviceSettings>())
    return;
  auto di = m->deviceModel().list().findDevice(n.get<Device::DeviceSettings>().name);
  if(!di)
    return;

  if(!di->capabilities().canLearn)
    return;

  if(!di->connected())
    return;

  // Make a copy of the node
  Device::Node oldDevice = n;
  // Show a dialog for as long as there is learn status active
  auto d = new LearnDialog{*di, this};

  auto res = d->exec();
  delete d; // Stops learning

  // Create a command and push it if we agree, undo it and don't push it if we
  // refuse
  Device::Node newDevice = n;
  if(res)
  {
    // Create a command with the current state of the device
    auto cmd = new Explorer::Command::ReloadWholeDevice{
        m->deviceModel(), std::move(oldDevice), std::move(newDevice)};

    // Push it without redoing it since the device already has the nodes
    CommandDispatcher<SendStrategy::Quiet> disp{m_cmdDispatcher->stack()};
    disp.submit(cmd);

    // This way we're able to undo the learn operation
  }
  else
  {
    // Take back what the learn added, one address at a time. Rolling back with
    // ReloadWholeDevice::undo instead removes the device and builds a new one,
    // which drops everything the outside world had attached to it -- with
    // PipeWire, cancelling a learn that added nothing at all still cost the
    // user their MIDI cable.
    rollbackLearnedNodes(
        m->deviceModel(), n.get<Device::DeviceSettings>().name, oldDevice);
  }
}

void DeviceExplorerWidget::findUsage()
{

  auto indexes = m_ntView->selectedIndexes();

  QStringList search_txt;
  for(auto index : indexes)
  {
    auto& n = model()->nodeFromModelIndex(sourceIndex(index));

    State::AddressAccessor address = Device::address(n);

    search_txt.push_back(address.address.toString());
  }
  findAddresses(search_txt);
}

void DeviceExplorerWidget::do_addAddress(
    InsertMode insert, const Device::Node& node, Device::Node& parent,
    const Device::AddressSettings& stgs)
{
  // TODO checking for expansion should not be necessary anymore
  const bool parent_is_expanded = m_ntView->isExpanded(
      proxyIndex(m_ntView->model()->modelIndexFromNode(parent, 0)));

  m_cmdDispatcher->submit(new Explorer::Command::AddAddress{
      model()->deviceModel(), Device::NodePath{node}, insert, stgs});

  // If the node is going to be visible, we have to start listening to it.
  if(parent_is_expanded && m_listeningManager)
  {
    auto child_it = ossia::find_if(parent, [&](const Device::Node& child) {
      return child.get<Device::AddressSettings>().name == stgs.name;
    });
    SCORE_ASSERT(child_it != parent.end());

    m_listeningManager->enableListening(*child_it);
  }
}

void DeviceExplorerWidget::addAddress(InsertMode insert)
{
  if(!editable())
    return;

  SCORE_ASSERT(model());
  QModelIndex index = proxyModel()->mapToSource(m_ntView->currentIndex());

  // If the node is added in sibling mode, we check that no sibling have
  // the same name
  // Else we check that no child of the index has the same name.
  auto& node = model()->nodeFromModelIndex(index);

  // TODO not very elegant.
  if(insert == InsertMode::AsSibling && node.is<Device::DeviceSettings>())
  {
    return;
  }

  auto dev_s = getDevice(node);
  if(!dev_s)
    return;
  auto proto = m_protocolList.get(dev_s->protocol);
  if(!proto)
    return;
  auto dev = model()->deviceModel().list().findDevice(dev_s->name);
  if(!dev)
    return;

  QScopedPointer<Device::AddressDialog> dial{
      proto->makeAddAddressDialog(*dev, model()->deviceModel().context(), this)};

  if(!dial)
    return;

  const auto parentOf = [insert](Device::Node& n) {
    return insert == InsertMode::AsChild ? &n : n.parent();
  };
  const auto address = Device::address(node).address;
  dial->setParentAddress(Device::address(*parentOf(node)).address);
  dial->setParent(this);
  const QPointer explorer{model()};
  auto code = static_cast<QDialog::DialogCode>(dial->exec());

  if(code == QDialog::Accepted)
  {
    // The device may have replaced its nodes while the dialog was open.
    if(!explorer || explorer != model())
      return;
    const auto current = Device::try_getNodeFromAddress(
        explorer->deviceModel().rootNode(), address);
    if(!current)
      return;
    const auto parent = parentOf(*current);

    auto stgs = dial->getSettings();

    // Clean-up the address entered by the user with some common typos
    stgs.name = stgs.name.trimmed();
    if(stgs.name.startsWith('/'))
      stgs.name.remove(0, 1);
    while(stgs.name.contains(QLatin1String("//")))
      stgs.name.remove(QLatin1String("//"));
    stgs.name = stgs.name.trimmed();

    auto addr_request = stgs.name.toStdString();
    auto [names, is_brace_exp] = ossia::net::expand_address(addr_request);
    if(is_brace_exp || stgs.name.contains('/'))
    {
      std::vector<QString> correct_names;
      for(auto& name : names)
      {
        stgs.name = QString::fromStdString(name);
        if(model()->checkAddressInstantiatable(*parent, stgs))
        {
          correct_names.push_back(std::move(stgs.name));
        }
      }

      if(!correct_names.empty())
      {
        // bool parent_is_expanded = m_ntView->isExpanded(
        //     proxyIndex(m_ntView->model()->modelIndexFromNode(*parent, 0)));

        auto cmd = new Explorer::Command::AddAddresses{};
        for(auto& name : correct_names)
        {
          stgs.name = name;
          cmd->addCommand(new Explorer::Command::AddAddress{
              model()->deviceModel(), Device::NodePath{*current}, insert, stgs});
        }
        this->m_cmdDispatcher->submit(cmd);

        // If the node is going to be visible, we have to start listening to it.
        // FIXME
        // if (parent_is_expanded && m_listeningManager)
        // {
        //   for(auto& name : correct_names)
        //   {
        //     auto child_it = ossia::find_if(*parent, [&](const Device::Node& child) {
        //       return child.get<Device::AddressSettings>().name == stgs.name;
        //     });
        //     SCORE_ASSERT(child_it != parent->end());
        //
        //     m_listeningManager->enableListening(*child_it);
        //   }
        // }
      }
    }
    else
    {
      if(!model()->checkAddressInstantiatable(*parent, stgs))
        return;

      do_addAddress(insert, *current, *parent, stgs);
    }
    updateActions();
  }
}

namespace
{
//! A node reached along a path, and how many segments of it led there
struct PathMatch
{
  const Device::Node* node{};
  int depth{-1};
};

bool segmentMatches(const QString& pattern, const QString& name)
{
  if(!pattern.contains(QRegularExpression{QStringLiteral("[*?\\[]")}))
    return pattern == name;
  // A segment has no '/', which the default conversion of Qt before 6.6
  // would not let a '*' match: both read it the same
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
  const QRegularExpression re{QRegularExpression::wildcardToRegularExpression(
      pattern, QRegularExpression::NonPathWildcardConversion)};
#else
  const QRegularExpression re{QRegularExpression::wildcardToRegularExpression(pattern)};
#endif
  return re.match(name).hasMatch();
}

//! The node `path` leads to from `node`: the first full match in the order of
//! the tree, else the deepest partial one
PathMatch
matchPath(const Device::Node& node, const QStringList& path, int depth)
{
  PathMatch best{&node, depth};
  if(depth == path.size())
    return best;
  for(const auto& child : node)
  {
    if(!segmentMatches(path[depth], child.displayName()))
      continue;
    const auto m = matchPath(child, path, depth + 1);
    if(m.depth == path.size())
      return m;
    if(m.depth > best.depth)
      best = m;
  }
  return best;
}
}

const Device::Node* DeviceExplorerWidget::reveal(const State::Address& addr)
{
  auto model = this->model();
  if(!model)
    return nullptr;

  // The explorer's children of the root hold device settings
  const Device::Node* device{};
  for(const auto& n : model->rootNode())
    if(n.is<Device::DeviceSettings>() && n.get<Device::DeviceSettings>().name == addr.device)
      device = &n;
  if(!device)
    return nullptr;

  const auto* node = matchPath(*device, addr.path, 0).node;
  const auto source
      = model->modelIndexFromNode(const_cast<Device::Node&>(*node), 0);
  if(!source.isValid())
    return nullptr;

  // A search that filters it out
  if(!proxyIndex(source).isValid() && m_nameLEdit && !m_nameLEdit->text().isEmpty())
  {
    m_nameLEdit->clear();
    m_nameLEdit->search();
  }
  const auto index = proxyIndex(source);
  if(!index.isValid())
    return node;

  for(auto p = index.parent(); p.isValid(); p = p.parent())
    m_ntView->expand(p);
  m_ntView->setSelectedIndex(source);
  // Shown under the tree, which it shrinks, from a queued connection: now,
  // so that the tree has its final height before it scrolls
  updateAddressView();

  // The rows just unfolded count in the scroll range only once laid out,
  // and the panel settles its height on the next turn of the event loop
  auto scroll = [this, index = QPersistentModelIndex{index}] {
    if(!index.isValid())
      return;
    if(auto l = layout())
      l->activate();
    m_ntView->doItemsLayout();
    m_ntView->scrollTo(index, QAbstractItemView::PositionAtCenter);
  };
  scroll();
  QTimer::singleShot(0, m_ntView, scroll);
  return node;
}

const Device::Node*
revealInDeviceExplorer(const score::GUIApplicationContext& ctx, const State::Address& addr)
{
  auto widget = findDeviceExplorerWidgetInstance(ctx);
  if(!widget)
    return nullptr;
  // Wherever the panel is docked
  if(auto view = qobject_cast<score::View*>(ctx.mainWindow))
    for(auto tabs : {view->leftTabs, view->rightTabs, view->bottomTabs})
      if(tabs && tabs->actionFor(widget))
        tabs->showTab(widget);
  return widget->reveal(addr);
}

DeviceExplorerWidget*
findDeviceExplorerWidgetInstance(const score::GUIApplicationContext& ctx) noexcept
{
  // findPanel tolerates empty slots in the panel list (indirect iteration
  // dereferences unconditionally and asserts on hardened stdlibs).
  if(auto* panel = ctx.components.findPanel<Explorer::PanelDelegate>())
  {
    return static_cast<Explorer::DeviceExplorerWidget*>(panel->widget());
  }
  return nullptr;
}

void showDeviceExplorer()
{
  const auto& ctx = score::GUIAppContext();
  auto view = qobject_cast<score::View*>(ctx.mainWindow);
  if(auto widget = findDeviceExplorerWidgetInstance(ctx); widget && view)
    view->showPanel(widget);
}
}
