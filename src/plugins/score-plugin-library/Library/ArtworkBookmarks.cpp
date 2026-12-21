#include <Library/ArtworkBookmarks.hpp>

#include <QComboBox>
#include <QDesktopServices>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QUrl>
#include <QVBoxLayout>

namespace Library
{
namespace
{
constexpr auto settingsKey = "Library/Discover/LastMuseumArtworks";

QString artworkLink(const QString& text)
{
  if(text.size() > 2048) return {};
  const QUrl url{text.trimmed(), QUrl::StrictMode};
  static const QRegularExpression path{QStringLiteral("\\A/art/[a-z0-9]+(?:-[a-z0-9]+)*/?\\z")};
  if(!url.isValid() || url.scheme() != QStringLiteral("https")
     || url.authority() != QStringLiteral("lastmuseum.com"))
    return {};
  QString p = url.path(QUrl::FullyEncoded);
  if(!path.match(p).hasMatch()) return {};
  if(p.endsWith(QLatin1Char('/'))) p.chop(1);
  return QStringLiteral("https://lastmuseum.com") + p;
}
}

QWidget* makeArtworkBookmarks(QWidget* parent)
{
  auto* page = new QWidget{parent};
  auto* layout = new QVBoxLayout{page};
  auto* help = new QLabel{QObject::tr("Artwork link"), page};
  help->setWordWrap(true);
  layout->addWidget(help);
  auto* links = new QComboBox{page};
  links->setEditable(true);
  links->setInsertPolicy(QComboBox::NoInsert);
  links->setObjectName(QStringLiteral("museumArtworkLinks"));
  links->setAccessibleName(QObject::tr("Artwork URL or saved bookmark"));
  links->lineEdit()->setPlaceholderText(QStringLiteral("https://lastmuseum.com/art/…"));
  for(const auto& stored : QSettings{}.value(settingsKey).toStringList())
  {
    const auto url = artworkLink(stored);
    if(!url.isEmpty() && links->findText(url) < 0) links->addItem(url);
  }
  layout->addWidget(links);
  auto* save = new QPushButton{QObject::tr("Save"), page};
  auto* remove = new QPushButton{QObject::tr("Remove"), page};
  auto* open = new QPushButton{QObject::tr("Open in browser"), page};
  save->setObjectName(QStringLiteral("saveMuseumArtwork"));
  remove->setObjectName(QStringLiteral("removeMuseumArtwork"));
  open->setObjectName(QStringLiteral("openMuseumArtwork"));
  auto* actions = new QHBoxLayout;
  actions->addWidget(open);
  actions->addWidget(save);
  actions->addWidget(remove);
  layout->addLayout(actions);
  auto* status = new QLabel{page};
  status->setWordWrap(true);
  layout->addWidget(status);
  layout->addStretch(1);
  auto update = [=] {
    const auto url = artworkLink(links->currentText());
    const bool saved = !url.isEmpty() && links->findText(url) >= 0;
    save->setEnabled(!url.isEmpty() && !saved);
    remove->setEnabled(saved);
    open->setEnabled(!url.isEmpty());
    status->setText(!links->currentText().isEmpty() && url.isEmpty()
                        ? QObject::tr("Use an HTTPS link to an artwork at lastmuseum.com/art/.")
                        : QString{});
  };
  auto persist = [links] {
    QStringList items;
    items.reserve(links->count());
    for(int i = 0; i < links->count(); ++i) items.append(links->itemText(i));
    QSettings{}.setValue(settingsKey, items);
  };
  QObject::connect(links, &QComboBox::editTextChanged, page, update);
  QObject::connect(save, &QPushButton::clicked, page, [=] {
    const auto url = artworkLink(links->currentText());
    if(url.isEmpty() || links->findText(url) >= 0) return;
    links->insertItem(0, url);
    links->setCurrentIndex(0);
    persist();
    update();
  });
  QObject::connect(remove, &QPushButton::clicked, page, [=] {
    const int i = links->findText(artworkLink(links->currentText()));
    if(i < 0) return;
    links->removeItem(i);
    persist();
    update();
  });
  QObject::connect(open, &QPushButton::clicked, page, [links, status] {
    const QUrl url{artworkLink(links->currentText())};
    if(url.isEmpty()) return;
    if(!QDesktopServices::openUrl(url)) status->setText(QObject::tr("Could not open your web browser."));
  });
  update();
  return page;
}
}
