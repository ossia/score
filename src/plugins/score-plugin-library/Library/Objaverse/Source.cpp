#include "Source.hpp"
#include "Catalog.hpp"

#include <Library/DiscoverImport.hpp>
#include <Library/DiscoverResultList.hpp>
#include <Library/LibrarySettings.hpp>
#include <Library/PortableMedia.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/tools/Bind.hpp>

#include <QBuffer>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHideEvent>
#include <QIcon>
#include <QImageReader>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMimeData>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <array>
#include <optional>
#include <utility>

namespace Library
{
namespace Objaverse
{
namespace
{

class Preview final : public QLabel
{
public:
  using QLabel::QLabel;
  void display(const QPixmap& picture, const QString& message)
  {
    pix = picture;
    if(pix.isNull()) setText(message);
    else fit();
  }
private:
  void resizeEvent(QResizeEvent* event) override { QLabel::resizeEvent(event); if(!pix.isNull()) fit(); }
  void fit() { setPixmap(pix.scaled(contentsRect().size().boundedTo(pix.size()), Qt::KeepAspectRatio, Qt::SmoothTransformation)); }
  QPixmap pix;
};

QPixmap decodePreview(QByteArray& bytes)
{
  QBuffer buffer{&bytes};
  if(!buffer.open(QIODevice::ReadOnly)) return {};
  QImageReader reader{&buffer, "JPEG"};
  reader.setAutoDetectImageFormat(false);
  const auto size = reader.size();
  if(size.isEmpty() || size.width() > 720 || size.height() > 720) return {};
  return QPixmap::fromImage(reader.read());
}

class Browser final : public QScrollArea
{
public:
  Browser(const score::GUIApplicationContext& ctx, QWidget* parent)
      : QScrollArea{parent}, settings{ctx.settings<Settings::Model>()}
  {
    setObjectName(QStringLiteral("objaverseBrowser"));
    setWidgetResizable(true);
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* content = new QWidget;
    auto* layout = new QVBoxLayout{content};
    layout->setContentsMargins(2, 2, 2, 2);
    category = new QComboBox{content};
    category->setObjectName(QStringLiteral("objaverseCategory"));
    category->setAccessibleName(tr("LVIS category"));
    category->addItem(tr("All LVIS categories"));
    layout->addWidget(category);
    auto* bar = new QHBoxLayout;
    query = new QLineEdit{content};
    query->setObjectName(QStringLiteral("objaverseQuery"));
    query->setAccessibleName(tr("Search Objaverse models"));
    query->setPlaceholderText(tr("Title, category, creator or model ID…"));
    query->setClearButtonEnabled(true);
    query->setMaxLength(200);
    auto* search = new QPushButton{tr("Search"), content};
    bar->addWidget(query, 1); bar->addWidget(search); layout->addLayout(bar);
    list = new DiscoverResultList{content};
    list->setObjectName(QStringLiteral("objaverseResults"));
    list->setAccessibleName(tr("Objaverse models; drag a result to import and use it"));
    list->makeMime = [this](const QListWidgetItem&) -> QMimeData* {
      if(!publication || importing) return nullptr;
      const auto root = settings.getUserLibraryPath();
      const auto path = DiscoverImport::installedPath(publication->asset, root);
      if(!path.isEmpty()) return localFileMime(path);
      if(root.isEmpty()) return nullptr;
      return list->defer(QStringLiteral("glb"),
          [this, record = matches[offset + list->currentRow()], root](Process::FileDropReady ready) {
        if(root == settings.getUserLibraryPath() && record == matches[offset + list->currentRow()])
          startImport(std::move(ready));
      });
    };
    list->setIconSize({80, 48});
    list->setMinimumHeight(110);
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    layout->addWidget(list, 1);
    range = new QLabel{content}; range->setAlignment(Qt::AlignCenter);
    auto* nav = new QHBoxLayout;
    prev = new QPushButton{tr("Previous"), content}; next = new QPushButton{tr("Next"), content};
    nav->addWidget(prev); nav->addWidget(range, 1); nav->addWidget(next); layout->addLayout(nav);
    preview = new Preview{content};
    preview->setObjectName(QStringLiteral("objaversePreview"));
    preview->setAccessibleName(tr("Selected model preview"));
    preview->setAlignment(Qt::AlignCenter); preview->setFixedHeight(132);
    preview->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    layout->addWidget(preview);
    retry = new QPushButton{tr("Retry preview"), content};
    retry->setObjectName(QStringLiteral("retryObjaversePreview"));
    layout->addWidget(retry);
    details = new QLabel{content}; status = new QLabel{content};
    details->setObjectName(QStringLiteral("objaverseModelCredit"));
    status->setObjectName(QStringLiteral("objaverseStatus"));
    for(auto* label : {details, status})
    {
      label->setTextFormat(Qt::PlainText); label->setWordWrap(true);
      label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
      label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    }
    layout->addWidget(details);
    acquire = new QPushButton{tr("Import GLB"), content};
    acquire->setObjectName(QStringLiteral("importObjaverseModel"));
    cancel = new QPushButton{tr("Cancel import"), content};
    reveal = new QPushButton{tr("Show in folder"), content};
    reveal->setObjectName(QStringLiteral("revealObjaverseModel"));
    source = new QPushButton{tr("Model page"), content};
    auto* actionBar = new QHBoxLayout;
    actionBar->addWidget(acquire); actionBar->addWidget(cancel); actionBar->addWidget(source);
    layout->addLayout(actionBar); layout->addWidget(reveal); layout->addWidget(status);
    auto* credit = new QLabel{tr("Catalog: Objaverse 1.0 (ODC-By 1.0)"), content};
    credit->setWordWrap(true); layout->addWidget(credit);
    layout->addStretch();
    setWidget(content);
    connect(query, &QLineEdit::textChanged, this, [this] {
      matches.clear(); page(0); status->setText(tr("Press Enter to search the catalog."));
    });
    connect(query, &QLineEdit::returnPressed, search, &QPushButton::click);
    connect(search, &QPushButton::clicked, this, [this] { filter(); });
    connect(category, &QComboBox::currentIndexChanged, this, [this] { filter(); });
    connect(prev, &QPushButton::clicked, this, [this] { page(offset - pageSize); });
    connect(next, &QPushButton::clicked, this, [this] { page(offset + pageSize); });
    connect(list, &QListWidget::currentRowChanged, this, [this] { select(); });
    connect(retry, &QPushButton::clicked, this, [this] {
      const int i = list->currentRow();
      if(i < 0 || i >= list->count()) return;
      cancelPreview();
      cards[i].state = Loading;
      const auto uid = matches[offset + i]->uid;
      fetch(i, QUrl{QStringLiteral("https://api.sketchfab.com/v3/models/%1").arg(QString::fromLatin1(uid))}, true);
      showPreview();
    });
    connect(acquire, &QPushButton::clicked, this, [this] { startImport(); });
    connect(cancel, &QPushButton::clicked, this, [this] { stopImport(); status->setText(tr("Import cancelled.")); actions(); });
    connect(reveal, &QPushButton::clicked, this, [this] {
      const auto installed = installedPath();
      if(!installed.isEmpty() && !QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo{installed}.absolutePath())))
        status->setText(tr("Could not open the imported model's folder."));
    });
    connect(source, &QPushButton::clicked, this, [this] {
      if(publication && !QDesktopServices::openUrl(QUrl{QString::fromUtf8(publication->asset.sourceUrl)}))
        status->setText(tr("Could not open the model page."));
    });
    con(settings, &Settings::Model::RootPathChanged, this, [this] {
      stopImport(); actions(); status->setText(tr("User Library changed."));
    });
    page(0);
    status->setText(tr("Opening the bundled Objaverse LVIS index…"));
    connect(&loader, &QFutureWatcher<const Catalog*>::finished, this, [this] {
      catalog = loader.result();
      { const QSignalBlocker block{category}; category->addItems(catalog->categories()); }
      filter();
      if(!catalog->count()) status->setText(tr("The bundled Objaverse index could not be loaded."));
    });
    loader.setFuture(QtConcurrent::run([] { return &Catalog::get(); }));
  }

  ~Browser() override { stopImport(); cancelPreview(); loader.waitForFinished(); }

private:
  enum State { Pending, Loading, Ready, Unavailable };
  struct Card { State state{Pending}; QPixmap pixels; };

  void hideEvent(QHideEvent* event) override
  {
    cancelPreview();
    if(importing) { stopImport(); status->setText(tr("Import cancelled when leaving Objaverse.")); actions(); }
    QScrollArea::hideEvent(event);
  }
  void showEvent(QShowEvent* event) override { QScrollArea::showEvent(event); loadNext(); }
  void filter()
  {
    if(!catalog) return;
    matches = catalog->search(query->text().simplified(), category->currentIndex() > 0 ? category->currentText() : QString{});
    page(0);
  }
  void page(qsizetype first)
  {
    cancelPreview(); stopImport(); publication.reset();
    offset = std::max<qsizetype>(0, first);
    cards = {};
    {
      const QSignalBlocker block{list};
      list->clear();
      for(auto i = offset; i < std::min(offset + pageSize, matches.size()); ++i)
      {
        const auto& r = *matches[i];
        auto* item = new QListWidgetItem{r.title + "\n" + r.categories, list};
        item->setToolTip(tr("%1 by %2\nID: %3").arg(r.title, r.creator, QString::fromLatin1(r.uid)));
        item->setSizeHint({0, 52});
      }
      if(list->count()) list->setCurrentRow(0);
    }
    const bool single = list->count() == 1;
    list->setMinimumHeight(single ? 0 : 110);
    list->setMaximumHeight(single ? std::max(list->iconSize().height(), list->sizeHintForRow(0)) + 2 * list->frameWidth() + 4 : QWIDGETSIZE_MAX);
    range->setText(list->count() ? tr("Page %1 of %2").arg(offset / pageSize + 1).arg((matches.size() + pageSize - 1) / pageSize)
                                 : tr("No matching models"));
    prev->setVisible(matches.size() > pageSize); next->setVisible(matches.size() > pageSize);
    range->setVisible(matches.isEmpty() || matches.size() > pageSize);
    prev->setEnabled(offset > 0); next->setEnabled(offset + list->count() < matches.size());
    select();
  }
  void select()
  {
    stopImport(); publication.reset(); status->clear(); details->clear();
    const int i = list->currentRow();
    if(i >= 0 && i < list->count())
    {
      const auto& row = *matches[offset + i];
      publication.emplace(row);
      const auto& a = publication->asset;
      details->setText(tr("%1\nBy %2\n%3 (%4)")
          .arg(row.title, row.creator, QString::fromLatin1(a.licenseName), QLocale{}.formattedDataSize(a.size)));
    }
    actions(); showPreview(); loadNext();
  }
  void actions()
  {
    const bool installed = !installedPath().isEmpty();
    const bool available = !importing && !settings.getUserLibraryPath().isEmpty();
    list->setDragEnabled(available);
    acquire->setEnabled(available && publication.has_value());
    acquire->setVisible(publication.has_value() && !importing);
    acquire->setText(installed ? tr("Verify GLB") : tr("Import GLB"));
    cancel->setVisible(importing); reveal->setVisible(installed);
    source->setVisible(publication.has_value());
  }
  QString installedPath() const
  {
    return publication ? DiscoverImport::installedPath(publication->asset, settings.getUserLibraryPath()) : QString{};
  }
  void stopImport() { importer.cancel(); importing = false; }
  void startImport(Process::FileDropReady ready = {})
  {
    if(!publication || importing) return;
    importing = true; actions(); status->setText(tr("Importing and checking the selected GLB…"));
    importer.start(publication->asset, settings.getUserLibraryPath(), [this, ready = std::move(ready)](QString path, QString error) {
      importing = false; actions();
      status->setText(error.isEmpty() ? tr("Model verified. Drag it into score.") : error);
      if(ready && error.isEmpty()) ready(std::move(path));
    });
  }
  void cancelPreview()
  {
    if(auto* old = std::exchange(reply, nullptr))
    {
      old->disconnect(this); old->abort(); old->deleteLater();
      if(loading >= 0) cards[loading].state = Pending;
    }
    loading = -1;
  }
  void showPreview()
  {
    const int i = list->currentRow();
    const bool selected = i >= 0 && i < list->count();
    preview->setVisible(selected); retry->setVisible(selected && cards[i].state == Unavailable);
    if(selected) preview->display(cards[i].pixels, cards[i].state == Unavailable ? tr("Preview unavailable.") : tr("Loading preview…"));
  }
  void loadNext()
  {
    if(!isVisible() || reply || !list) return;
    const int selected = list->currentRow();
    for(int n = -1; n < list->count(); ++n)
    {
      const int i = n < 0 ? selected : n;
      if(i < 0 || cards[i].state != Pending) continue;
      const auto url = matches[offset + i]->thumbnail();
      if(url.isEmpty()) { cards[i].state = Unavailable; continue; }
      cards[i].state = Loading; fetch(i, url, false); break;
    }
    showPreview();
  }
  void fetch(int row, const QUrl& url, bool metadata)
  {
    loading = row;
    QNetworkRequest req{url};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    req.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    req.setTransferTimeout(12000);
    req.setRawHeader("Accept", metadata ? "application/json" : "image/jpeg");
    req.setRawHeader("Accept-Encoding", "identity");
    reply = previews.get(req);
    reply->setReadBufferSize(previewLimit + 1);
    auto overLimit = [this] {
      if(reply->bytesAvailable() > previewLimit || reply->header(QNetworkRequest::ContentLengthHeader).toLongLong() > previewLimit)
        reply->abort();
    };
    connect(reply, &QNetworkReply::metaDataChanged, this, overLimit);
    connect(reply, &QIODevice::readyRead, this, overLimit);
    QTimer::singleShot(15000, reply, [r = reply] { if(!r->isFinished()) r->abort(); });
    connect(reply, &QNetworkReply::finished, this, [this, row, metadata] {
      auto* done = std::exchange(reply, nullptr); loading = -1;
      done->disconnect(this); done->deleteLater();
      const auto mime = done->header(QNetworkRequest::ContentTypeHeader).toByteArray().split(';').value(0).trimmed().toLower();
      const auto length = done->header(QNetworkRequest::ContentLengthHeader);
      if(done->error() == QNetworkReply::NoError && done->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200
         && done->bytesAvailable() <= previewLimit && (!length.isValid() || length.toLongLong() == done->bytesAvailable())
         && mime == (metadata ? "application/json" : "image/jpeg"))
      {
        auto bytes = done->readAll();
        if(metadata)
        {
          const auto url = refreshedThumbnail(matches[offset + row]->uid, bytes);
          if(!url.isEmpty()) { fetch(row, url, false); return; }
        }
        else cards[row].pixels = decodePreview(bytes);
      }
      auto& card = cards[row];
      card.state = card.pixels.isNull() ? Unavailable : Ready;
      if(card.state == Ready) list->item(row)->setIcon(QIcon{card.pixels.scaled(list->iconSize(), Qt::KeepAspectRatio, Qt::SmoothTransformation)});
      loadNext();
    });
  }

  Settings::Model& settings;
  QComboBox* category{}; QLineEdit* query{}; DiscoverResultList* list{}; Preview* preview{};
  QLabel *details{}, *status{}, *range{};
  QPushButton *acquire{}, *cancel{}, *retry{}, *reveal{}, *source{}, *prev{}, *next{};
  const Catalog* catalog{};
  QFutureWatcher<const Catalog*> loader;
  QVector<const Record*> matches;
  qsizetype offset{};
  std::array<Card, pageSize> cards;
  std::optional<Publication> publication;
  DiscoverImport importer;
  bool importing{};
  QNetworkAccessManager previews;
  QNetworkReply* reply{};
  int loading{-1};
};
}
}

QString ObjaverseSource::name() const { return QObject::tr("Objaverse"); }
QString ObjaverseSource::description() const
{
  return QObject::tr("Licensed 3D models from the Objaverse LVIS collection.");
}
QUrl ObjaverseSource::homepage() const { return QUrl{QStringLiteral("https://objaverse.allenai.org/")}; }
QWidget* ObjaverseSource::makeBrowser(const score::GUIApplicationContext& ctx, QWidget* parent) const
{
  return new Objaverse::Browser{ctx, parent};
}
MediaCredit ObjaverseSource::mediaCreditForFile(const QString& path, const QString& root, std::stop_token stop) const
{
  const QFileInfo info{path};
  if(stop.stop_requested() || info.suffix() != QStringLiteral("glb")) return {};
  const auto uid = info.dir().dirName().toLatin1();
  if(QFileInfo{info.path()}.dir().dirName() != QStringLiteral("Objaverse") || (uid.size() != 32 && uid.size() != 27))
    return {};
  const auto* r = Objaverse::Catalog::get().find(uid);
  if(!r || stop.stop_requested()) return {};
  const Objaverse::Publication pub{*r};
  const auto& a = pub.asset;
  const auto installed = DiscoverImport::installedPath(a, root);
  if(installed.isEmpty() || installed != info.canonicalFilePath() || PortableMedia::digest(installed, stop) != r->sha256)
    return {};
  return {QStringLiteral("%1\n%2\n%3: %4").arg(QString::fromUtf8(a.attribution), QString::fromUtf8(a.sourceUrl),
           QString::fromLatin1(a.licenseName), QString::fromUtf8(a.licenseUrl)),
          r->sha256.toByteArray(), true, {}};
}
}
