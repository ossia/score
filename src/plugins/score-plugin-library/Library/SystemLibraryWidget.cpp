#include "SystemLibraryWidget.hpp"

#include <Library/DiscoverWidget.hpp>
#include <Library/FileSystemModel.hpp>
#include <Library/ItemModelFilterLineEdit.hpp>
#include <Library/LibrarySettings.hpp>
#include <Library/LibraryWidget.hpp>
#include <Library/Preview/LocalPreview.hpp>
#include <Library/RecursiveFilterProxy.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/MarginLess.hpp>

#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QMenu>
#include <QTabWidget>
#include <QVBoxLayout>

namespace Library
{
SystemLibraryWidget::SystemLibraryWidget(
    const score::GUIApplicationContext& ctx, QWidget* parent)
    : QWidget{parent}
    , m_model{new FileSystemModel{ctx, this}}
    , m_proxy{new FileSystemRecursiveFilterProxy{this}}
{
  m_proxy->setRecursiveFilteringEnabled(true);

  setStatusTip(
      QObject::tr("This panel shows the system library.\n"
                  "It is present by default in your user's Documents folder, \n"
                  "in a subfolder named ossia score library."
                  "A user-provided library is available on : \n"
                  "github.com/ossia/score-user-library"));
  auto layout = new score::MarginLess<QVBoxLayout>{this};
  auto* tabs = m_tabs = new QTabWidget{this};
  layout->addWidget(tabs);
  auto* files = new QWidget{tabs};
  auto* discoverPage = new QWidget{tabs};
  tabs->addTab(files, tr("On this machine"));
  tabs->addTab(discoverPage, tr("Discover"));
  connect(tabs, &QTabWidget::currentChanged, discoverPage, [this, tabs, discoverPage, &ctx](int) {
    if(tabs->currentWidget() != discoverPage || discoverPage->layout())
      return;
    auto* discover = m_discover = new DiscoverWidget{ctx, discoverPage};
    auto* pageLayout = new score::MarginLess<QVBoxLayout>{discoverPage};
    pageLayout->addWidget(discover);
  });
  auto lay = new score::MarginLess<QVBoxLayout>{files};

  m_proxy->setSourceModel(m_model);
  m_proxy->setFilterKeyColumn(0);
  auto il = new ItemModelFilterLineEdit{*m_proxy, m_tv, this};
  lay->addWidget(il);
  lay->addWidget(&m_tv, 1);
  m_tv.setModel(m_proxy);
  m_tv.setUniformRowHeights(true);
  setup_treeview(m_tv);

  auto sel = m_tv.selectionModel();

  m_tv.setContextMenuPolicy(Qt::ContextMenuPolicy::CustomContextMenu);
  setupFilesystemContextMenu(m_tv, *m_model, *m_proxy);

  connect(
      sel, &QItemSelectionModel::currentRowChanged, this,
      [this, files, lay](const QModelIndex& idx, const QModelIndex&) {
    delete m_previewChild;
    m_previewChild = nullptr;
    if(!idx.isValid())
      return;
    auto path = m_model->filePath(m_proxy->mapToSource(idx));
    if(!QFileInfo{path}.isFile())
      return;
    m_previewChild = Preview::makeLocalPreview(path, files);
    lay->addWidget(m_previewChild);
  });
  connect(&m_tv, &QTreeView::doubleClicked, this, [&](const QModelIndex& idx) {
    auto doc = ctx.docManager.currentDocument();
    if(!doc)
      return;

    auto path = m_model->filePath(m_proxy->mapToSource(idx));
    for(auto lib : libraryInterface(path))
    {
      if(lib->onDoubleClick(path, doc->context()))
        return;
    }
  });
  m_tv.setAcceptDrops(true);
  m_tv.setSelectionMode(QAbstractItemView::SelectionMode::ExtendedSelection);

  QTimer::singleShot(1000, this, [this, il, &ctx] {
    auto& settings = ctx.settings<Library::Settings::Model>();
    il->reset = [this, &settings] { setRoot(settings.getPackagesPath()); };
    il->reset();
    con(settings, &Library::Settings::Model::RootPathChanged, this, il->reset);
    con(settings, &Library::Settings::Model::rescanLibrary, this, il->reset);
  });
}

void SystemLibraryWidget::openDiscover(const QString& factory, const QString& effect)
{
  m_tabs->setCurrentIndex(1);
  if(factory.isEmpty())
    m_discover->showOverview();
  else
    m_discover->showCatalog(factory, effect);
}

SystemLibraryWidget::~SystemLibraryWidget() { }

void SystemLibraryWidget::setRoot(QString path)
{
  if(m_model->rootPath() != path)
    m_tv.setCurrentIndex({});
  auto idx = m_model->setRootPath(path);
  ((FileSystemRecursiveFilterProxy*)m_proxy)->fixedRootIndex = idx;
  if(idx.isValid())
  {
    m_tv.setRootIndex(m_proxy->mapFromSource(idx));
    for(int i = 1; i < m_model->columnCount(); ++i)
      m_tv.hideColumn(i);

    m_tv.setEnabled(true);
  }
  else
  {
    m_tv.setEnabled(false);
  }
}

}
