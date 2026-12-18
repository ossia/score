#pragma once

#include <QWidget>

class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QStackedWidget;
class QUrl;
namespace score
{
struct GUIApplicationContext;
}

namespace Library
{
class DiscoverWidget final : public QWidget
{
public:
  DiscoverWidget(const score::GUIApplicationContext& ctx, QWidget* parent);
  void showCatalog(const QString& factory, const QString& effect);
  void showOverview();

private:
  QWidget* makeWebsitePanel(const QUrl& url, const char* searchPrefix, bool bookmarks);
  void filter(const QString& text);
  void updateSelection();
  void showProjectCredits();

  const score::GUIApplicationContext& m_ctx;
  QListWidget* m_list{};
  QListWidgetItem* m_catalogEntry{};
  QStackedWidget* m_panels{};
  QWidget* m_catalogBrowser{};
  QLabel* m_empty{};
  QLabel* m_status{};
  QLineEdit* m_search{};
};
}
