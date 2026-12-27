#pragma once
#include <Library/LibrarySettings.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegateView.hpp>

#include <QComboBox>
#include <QGridLayout>
#include <QLabel>
#include <QNetworkAccessManager>
#include <QProgressBar>
#include <QPushButton>
#include <QStorageInfo>
#include <QTabWidget>
#include <QTableView>
#include <QWidget>

#include <PackageManager/PluginItemModel.hpp>

#include <verdigris>
class QObject;

namespace PM
{
class PluginSettingsPresenter;
class PluginSettingsView : public score::GlobalSettingsView
{
  W_OBJECT(PluginSettingsView)
public:
  PluginSettingsView();

  QTableView* localView() { return m_addonsOnSystem; }
  QTableView* remoteView() { return m_remoteAddons; }

  QPushButton& installButton() const { return *m_install; }

  QWidget* getWidget() override;

  // From model
  void on_message(QNetworkReply* rep);
  void set_info();
  void show_progress();
  void update_progress(double);
  void reset_progress();
  void progress_from_bytes(qint64 bytesReceived, qint64 bytesTotal);
  //! How the last download ended, under the list: until another one is started, or
  //! another package selected
  void show_message(const QString& text);
  void hide_message();
  void updateCategoryFilter();

  // To model
  void refresh() W_SIGNAL(refresh);
  void requestInformation(QUrl url) W_SIGNAL(requestInformation, url);
  void installAddon(const Package& addon) W_SIGNAL(installAddon, addon);
  void installLibrary(const Package& addon) W_SIGNAL(installLibrary, addon);
  void installSDK() W_SIGNAL(installSDK);

private:
  PackagesModel* getCurrentModel();
  int getCurrentRow(const QTableView* t);
  Package selectedPackage(const PackagesModel* model, int row);

  void openLink();
  void install();
  void install_package(const Package& addon);
  void uninstall();
  void checkAll();
  void update();
  void updateAll();
  QTableView* getCurrentView();
  void updateCategoryComboBox();
  void applyCategoryFilter();

  QWidget* m_widget{new QWidget};

  QTableView* m_addonsOnSystem{new QTableView};
  QTableView* m_remoteAddons{new QTableView};

  QPushButton* m_link{new QPushButton{tr("Open link")}};
  QPushButton* m_install{new QPushButton{tr("Install")}};
  QPushButton* m_uninstall{new QPushButton{tr("Uninstall")}};
  QPushButton* m_update{new QPushButton{tr("Update")}};
  QPushButton* m_updateAll{new QPushButton{tr("Update all")}};

  QProgressBar* m_progress{new QProgressBar};
  QLabel* m_message{new QLabel};

  QStorageInfo storage;
  QLabel* m_storage{new QLabel};
  QComboBox* m_categoryComboBox = nullptr;
};

}
