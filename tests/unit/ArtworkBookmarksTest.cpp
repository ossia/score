#include <Library/ArtworkBookmarks.hpp>

#include <QApplication>
#include <QComboBox>
#include <QDesktopServices>
#include <QPushButton>
#include <QSettings>
#include <QUrl>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QTextBrowser>

#include <catch2/catch_test_macros.hpp>

#include <memory>

TEST_CASE("Museum bookmarks persist only canonical artwork pages", "[discover][bookmarks]")
{
  int argc = 1;
  char name[] = "score-artwork-bookmarks-test";
  char* argv[]{name, nullptr};
  QApplication app{argc, argv};
  QTemporaryDir settings;
  REQUIRE(settings.isValid());
  app.setOrganizationName("ossia-test");
  QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, settings.path());
  const QString pageUrl = "https://lastmuseum.com/art/the-starry-night";
  {
    std::unique_ptr<QWidget> page{Library::makeArtworkBookmarks(nullptr)};
    auto* links = page->findChild<QComboBox*>("museumArtworkLinks");
    auto* save = page->findChild<QPushButton*>("saveMuseumArtwork");
    auto* open = page->findChild<QPushButton*>("openMuseumArtwork");
    REQUIRE(links);
    REQUIRE(save);
    REQUIRE(open);
    for(const auto* invalid : {"file:///etc/hosts", "https://lastmuseum.com.attacker.invalid/art/a", "https://lastmuseum.com@other.invalid/art/a", "https://lastmuseum.com/art/../artist/a", "https://lastmuseum.com/art/a%2Fb"})
    {
      links->setEditText(invalid);
      CHECK_FALSE(save->isEnabled());
      CHECK_FALSE(open->isEnabled());
    }
    links->setEditText(pageUrl + "/?utm_source=test#details");
    REQUIRE(save->isEnabled());
    save->click();
    CHECK(links->currentText() == pageUrl);
    CHECK_FALSE(save->isEnabled());
  }
  {
    QUrl opened;
    QTextBrowser receiver;
    QObject::connect(&receiver, &QTextBrowser::anchorClicked, [&](const QUrl& url) { opened = url; });
    QDesktopServices::setUrlHandler("https", &receiver, "anchorClicked");
    auto restore = qScopeGuard([] { QDesktopServices::unsetUrlHandler("https"); });
    std::unique_ptr<QWidget> page{Library::makeArtworkBookmarks(nullptr)};
    auto* links = page->findChild<QComboBox*>("museumArtworkLinks");
    REQUIRE(links->count() == 1);
    CHECK(links->currentText() == pageUrl);
    page->findChild<QPushButton*>("openMuseumArtwork")->click();
    CHECK(opened.toString() == pageUrl);
    page->findChild<QPushButton*>("removeMuseumArtwork")->click();
  }
  std::unique_ptr<QWidget> page{Library::makeArtworkBookmarks(nullptr)};
  CHECK(page->findChild<QComboBox*>("museumArtworkLinks")->count() == 0);
}
