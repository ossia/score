#pragma once

#include <Freesound/Auth.hpp>
#include <Freesound/Catalog.hpp>
#include <Freesound/Original.hpp>
#include <Process/Drop/DeferredFileDrop.hpp>

#include <QWidget>

#include <score_plugin_freesound_export.h>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QNetworkAccessManager;
class QPushButton;

namespace score
{
struct GUIApplicationContext;
}
namespace Library::Settings
{
class Model;
}
namespace Freesound
{
class Preview;
class Results;

class SCORE_PLUGIN_FREESOUND_TEST_EXPORT Browser final : public QWidget
{
public:
  Browser(
      const score::GUIApplicationContext&, QWidget* parent,
      QNetworkAccessManager* transport = nullptr);
  ~Browser() override;

private:
  enum class Job
  {
    None,
    Login,
    Search,
    Resolve,
    Waveform,
    Download
  };
  void hideEvent(QHideEvent*) override;
  void showEvent(QShowEvent*) override;
  void refresh();
  void cancel();
  void finish(const QString& message, QString original = {});
  void queryChanged();
  void accountChanged();
  void accountAction();
  void search(int page);
  void showPage(Page page, int number);
  void openWebsite();
  void selectionChanged();
  void listen();
  void stopPreview();
  void showWaveform();
  void clearWaveform();
  bool mayAcquire(const Sound&) const;
  void getOriginal(Process::FileDropReady ready = {});
  void exportCredits();

  Library::Settings::Model& m_library;
  QNetworkAccessManager& m_network;
  Auth m_auth;
  Catalog m_catalog;
  Original m_original;
  Process::FileDropReady m_dropReady;
  Results* m_results{};
  Preview* m_preview{};
  QLineEdit* m_query{};
  QComboBox *m_license{}, *m_sort{}, *m_type{};
  QDoubleSpinBox *m_minDuration{}, *m_maxDuration{};
  QPushButton* m_showWaveform{};
  QPushButton *m_filters{}, *m_accountOptions{}, *m_links{};
  QWidget* m_filterFields{};
  QLabel* m_waveform{};
  QNetworkReply* m_waveReply{};
  QLabel *m_account{}, *m_page{}, *m_details{}, *m_status{};
  QPushButton *m_connect{}, *m_search{}, *m_web{}, *m_prev{}, *m_next{},
      *m_listen{}, *m_get{}, *m_licenseLink{}, *m_source{}, *m_credits{}, *m_cancel{};
  QCheckBox* m_nc{};
  Job m_job{Job::None};
  quint64 m_generation{};
  int m_pageNumber{};
  bool m_connected{};
};
}
