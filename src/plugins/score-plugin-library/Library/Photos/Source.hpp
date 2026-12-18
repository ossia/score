#pragma once
#include <Library/ContentSource.hpp>

class QNetworkAccessManager;
namespace Library
{
namespace Photos
{
enum class Provider;
//! A supplied manager is borrowed and must outlive the browser.
SCORE_PLUGIN_LIBRARY_EXPORT QWidget* makeBrowser(
    Provider, const score::GUIApplicationContext&, QWidget*, QNetworkAccessManager* = nullptr);
}

class UnsplashSource final : public ContentSource
{
  SCORE_CONCRETE("5814beab-cf16-437e-9bfb-2b96604a6b50")
public:
  QString name() const override;
  QString description() const override;
  QUrl homepage() const override;
  QWidget* makeBrowser(const score::GUIApplicationContext&, QWidget*) const override;
  MediaCredit mediaCreditForFile(const QString&, const QString&, std::stop_token) const override;
};

class PexelsSource final : public ContentSource
{
  SCORE_CONCRETE("cc09dfed-b3b6-4a2b-ad91-714456ed8f74")
public:
  QString name() const override;
  QString description() const override;
  QUrl homepage() const override;
  QWidget* makeBrowser(const score::GUIApplicationContext&, QWidget*) const override;
  MediaCredit mediaCreditForFile(const QString&, const QString&, std::stop_token) const override;
};
}
