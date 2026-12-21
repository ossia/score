#pragma once
#include <QTreeView>
class QFileSystemModel;
class QSortFilterProxyModel;
class QTabWidget;

namespace score
{
struct GUIApplicationContext;
}

namespace Library
{
class FileSystemModel;
class FileSystemRecursiveFilterProxy;
class DiscoverWidget;
class SystemLibraryWidget : public QWidget
{
public:
  SystemLibraryWidget(const score::GUIApplicationContext& ctx, QWidget* parent);
  ~SystemLibraryWidget();

  void setRoot(QString path);
  void openDiscover(const QString& factory, const QString& effect);

private:
  FileSystemModel* m_model{};
  QTabWidget* m_tabs{};
  DiscoverWidget* m_discover{};
  FileSystemRecursiveFilterProxy* m_proxy{};
  QTreeView m_tv;
  QWidget* m_previewChild{};
};

void setupFilesystemContextMenu(
    QTreeView& m_tv, FileSystemModel& model, FileSystemRecursiveFilterProxy& proxy);
}
