#include "Source.hpp"
#include "Catalog.hpp"
#include "Store.hpp"

#include <Library/DiscoverResultList.hpp>
#include <Library/ExternalSettings.hpp>
#include <Library/LibrarySettings.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/tools/Bind.hpp>

#include <QBuffer>
#include <QComboBox>
#include <QDesktopServices>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHideEvent>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMimeData>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPushButton>
#include <QScrollArea>
#include <QSplitter>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrentRun>

#include <algorithm>
#include <functional>
#include <utility>

namespace Library::Photos
{
namespace
{
constexpr QSize thumbSize{80, 60};
constexpr QSize previewSize{512, 256};
constexpr qsizetype metadataLimit = 1024 * 1024;
constexpr qsizetype thumbLimit = 2 * 1024 * 1024;
constexpr qsizetype previewLimit = 8 * 1024 * 1024;

QString providerName(Provider p)
{
  return p == Provider::Unsplash ? QStringLiteral("Unsplash") : QStringLiteral("Pexels");
}

bool validKey(const QByteArray& key)
{
  return !key.isEmpty() && key.size() <= 512
      && std::all_of(key.begin(), key.end(), [](char c) { return c > ' ' && c <= '~'; });
}

QString link(const QUrl& url, const QString& text)
{
  return QStringLiteral("<a href=\"%1\">%2</a>").arg(
      url.toString(QUrl::FullyEncoded).toHtmlEscaped(), text.toHtmlEscaped());
}

bool apiUrl(Provider p, const QUrl& url)
{
  const auto host = p == Provider::Unsplash ? u"api.unsplash.com" : u"api.pexels.com";
  return url.isValid() && url.scheme() == u"https" && url.authority() == host
      && !url.hasFragment();
}

class Work final : public QObject
{
public:
  std::stop_source stop;
  ~Work() override { stop.request_stop(); }
  void cancel()
  {
    stop.request_stop();
    stop = {};
    const auto jobs = children();
    qDeleteAll(jobs);
  }
};

struct Response
{
  QByteArray bytes;
  QString error;
};
using Done = std::function<void(Response)>;

class Transfer final : public QObject
{
public:
  Transfer(Work& group, QNetworkAccessManager& net, QNetworkRequest req, qsizetype cap, Done cb)
      : QObject{&group}, limit{cap}, done{std::move(cb)}
  {
    req.setTransferTimeout(30000);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    req.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
    req.setRawHeader("Accept-Encoding", "identity");
    reply = net.get(req);
    reply->setReadBufferSize(64 * 1024);
    connect(reply, &QIODevice::readyRead, this, [this] { receive(); });
    connect(reply, &QNetworkReply::finished, this, [this] {
      const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
      if(code == 429) return finish(tr("Rate limit reached. Try again later."));
      if(code == 401 || code == 403) return finish(tr("Access denied (HTTP %1). Check your integration key and permissions.").arg(code));
      if(code >= 300 && code < 400) return finish(tr("Redirect refused. No credentials or request were forwarded."));
      if(code != 200 || reply->error() != QNetworkReply::NoError)
        return finish(code ? tr("Request failed (HTTP %1).").arg(code) : reply->errorString());
      if(!receive()) return;
      const auto length = reply->header(QNetworkRequest::ContentLengthHeader);
      if(length.isValid() && length.toLongLong() != bytes.size())
        return finish(tr("Incomplete response."));
      finish({});
    });
    QTimer::singleShot(90000, this, [this] { if(reply) finish(tr("Request timed out.")); });
  }
  ~Transfer() override { release(); }
private:
  bool receive()
  {
    const auto n = reply->bytesAvailable();
    const auto declared = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
    if(n < 0 || n > limit - bytes.size() || declared > limit)
    {
      finish(tr("Response exceeds the %1 MiB limit.").arg(double(limit) / (1024 * 1024)));
      return false;
    }
    if(n == 0) return true;
    if(declared > bytes.capacity()) bytes.reserve(declared);
    auto off = bytes.size();
    bytes.resize(off + n);
    if(reply->read(bytes.data() + off, n) != n)
    {
      finish(tr("Could not read the response."));
      return false;
    }
    return true;
  }
  void release()
  {
    if(auto* r = std::exchange(reply, nullptr))
    {
      r->disconnect(this);
      if(!r->isFinished()) r->abort();
      r->deleteLater();
    }
  }
  void finish(QString error)
  {
    release();
    deleteLater();
    auto cb = std::move(done);
    cb({error.isEmpty() ? std::move(bytes) : QByteArray{}, std::move(error)});
  }
  QNetworkReply* reply{};
  QByteArray bytes;
  qsizetype limit;
  Done done;
};

QImage decode(QByteArray bytes, QSize bounds, std::stop_token stop)
{
  if(stop.stop_requested()) return {};
  QByteArray format;
  if(bytes.startsWith("\xff\xd8\xff")) format = "jpeg";
  else if(bytes.startsWith("\x89PNG\r\n\x1a\n")) format = "png";
  else if(bytes.size() >= 12 && bytes.startsWith("RIFF") && QByteArrayView{bytes}.sliced(8, 4) == "WEBP") format = "webp";
  else return {};
  QBuffer buffer{&bytes};
  buffer.open(QIODevice::ReadOnly);
  QImageReader reader{&buffer, format};
  reader.setAutoDetectImageFormat(false);
  reader.setAutoTransform(true);
  const QSize size = reader.size();
  if(size.isEmpty() || size.width() > 16384 || size.height() > 16384
     || qint64(size.width()) * size.height() > 16 * 1024 * 1024) return {};
  reader.setScaledSize(size.scaled(size.boundedTo(bounds), Qt::KeepAspectRatio));
  auto image = reader.read();
  if(stop.stop_requested()) return {};
  if(image.width() > bounds.width() || image.height() > bounds.height())
    image = image.scaled(bounds, Qt::KeepAspectRatio, Qt::SmoothTransformation);
  return image;
}


class Preview final : public QLabel
{
public:
  using QLabel::QLabel;
  void setPicture(QImage image)
  {
    original = QPixmap::fromImage(std::move(image));
    resizePicture();
  }
private:
  void resizeEvent(QResizeEvent* event) override
  {
    QLabel::resizeEvent(event);
    if(!original.isNull()) resizePicture();
  }
  void resizePicture()
  {
    if(original.isNull()) clear();
    else setPixmap(original.scaled(contentsRect().size().boundedTo(original.size()), Qt::KeepAspectRatio, Qt::SmoothTransformation));
  }
  QPixmap original;
};

class Browser final : public QWidget
{
public:
  Browser(Provider p, const score::GUIApplicationContext& ctx, QWidget* parent, QNetworkAccessManager* manager)
      : QWidget{parent}, provider{p}, settings{ctx.settings<Settings::Model>()}
      , external{ctx.settings<External::Model>()}
      , network{manager ? *manager : *new QNetworkAccessManager{this}}
  {
    setObjectName(unsplash() ? "unsplashBrowser" : "pexelsBrowser");
    auto* layout = new QVBoxLayout{this};
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(3);
    auto* brand = new QLabel{this};
    const QUrl home{unsplash() ? QStringLiteral("https://unsplash.com/?utm_source=ossia_score&utm_medium=referral") : QStringLiteral("https://www.pexels.com/")};
    brand->setText(link(home, providerName(p)));
    enableLinks(brand);

    auto* bar = new QHBoxLayout;
    query.setObjectName("photoQuery");
    query.setAccessibleName(tr("Search %1").arg(providerName(p)));
    query.setPlaceholderText(tr("Search %1…").arg(providerName(p)));
    query.setMaxLength(256);
    search.setText(tr("Search"));
    search.setObjectName("photoSearch");
    bar->addWidget(&query, 1);
    bar->addWidget(&search);
    layout->addLayout(bar);
    type.setObjectName("photoMediaType");
    type.setAccessibleName(tr("Media type"));
    type.addItems({tr("Photos"), tr("Videos")});
    auto* header = new QHBoxLayout;
    header->addWidget(brand, 1); header->addWidget(&type);
    layout->insertLayout(0, header);
    type.setVisible(!unsplash());

    split = new QSplitter{Qt::Vertical, this};
    results.setObjectName("photoResults");
    results.setAccessibleName(tr("Search results and creators"));
    results.setIconSize(thumbSize);
    results.makeMime = [this](const QListWidgetItem&) { return dragMime(); };
    results.setMinimumSize(0, 68);
    results.setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* upper = new QWidget{split};
    auto* resultLayout = new QVBoxLayout{upper};
    resultLayout->setContentsMargins(0, 0, 0, 0);
    resultLayout->addWidget(&results);
    auto* pages = new QHBoxLayout;
    prev.setText(tr("Previous")); prev.setObjectName("photoPrevious");
    next.setText(tr("Next")); next.setObjectName("photoNext");
    pages->addWidget(&prev); pages->addWidget(&next); resultLayout->addLayout(pages);
    scroll = new QScrollArea{split};
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* detail = new QWidget;
    auto* review = new QVBoxLayout{detail};
    review->setContentsMargins(0, 0, 0, 0);
    review->setSpacing(3);
    picture.setObjectName("photoPreview");
    picture.setAccessibleName(tr("Selected media preview"));
    picture.setTextFormat(Qt::PlainText);
    picture.setAlignment(Qt::AlignCenter);
    picture.setWordWrap(true);
    picture.setFixedHeight(132);
    picture.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    review->addWidget(&picture);
    attribution.setObjectName("photoAttribution");
    enableLinks(&attribution);
    rights.setObjectName("photoPermission");
    enableLinks(&rights);
    for(auto* label : {&attribution, &rights})
    {
      label->setWordWrap(true);
      label->setMinimumWidth(1);
    }
    acquire.setObjectName("photoImport");
    review->addWidget(&attribution);
    review->addWidget(&rights);
    auto* actions = new QHBoxLayout;
    actions->addWidget(&acquire);
    local.setObjectName("photoShowLocal");
    local.setText(tr("Show in folder"));
    actions->addWidget(&local);
    review->addLayout(actions);
    review->addStretch();
    scroll->setWidget(detail);
    split->setChildrenCollapsible(false);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 1);
    layout->addWidget(split, 1);

    status.setObjectName("photoStatus");
    status.setTextFormat(Qt::PlainText);
    status.setWordWrap(true);
    status.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(&status);
    layout->addStretch();
    connect(&query, &QLineEdit::textChanged, this, [this] { clearPage(); });
    connect(&external, &External::Model::changed, this, [this] { clearPage(); });
    connect(&type, &QComboBox::currentIndexChanged, this, [this] { clearPage(); });
    connect(&query, &QLineEdit::returnPressed, &search, &QPushButton::click);
    connect(&search, &QPushButton::clicked, this, [this] { find(1); });
    connect(&prev, &QPushButton::clicked, this, [this] { find(pageNumber - 1); });
    connect(&next, &QPushButton::clicked, this, [this] { find(pageNumber + 1); });
    connect(&results, &QListWidget::currentRowChanged, this, [this] { select(); });
    connect(&acquire, &QPushButton::clicked, this, [this] { startImport(); });
    connect(&local, &QPushButton::clicked, this, [this] {
      if(const auto* row = results.currentItem())
      {
        const QFileInfo f{row->data(Qt::UserRole).toString()};
        if(!f.isFile() || !QDesktopServices::openUrl(QUrl::fromLocalFile(f.absolutePath())))
          status.setText(tr("Could not open the imported file’s folder."));
      }
    });
    con(settings, &Settings::Model::RootPathChanged, this, [this] {
      clearPage(); status.setText(tr("User Library changed. Search again."));
    });
    clearPage();
  }
private:
  bool unsplash() const { return provider == Provider::Unsplash; }
  bool video() const { return !unsplash() && type.currentIndex() == 1; }
  QByteArray apiKey() const
  {
    return external.key(unsplash() ? External::Service::Unsplash : External::Service::Pexels);
  }
  bool offlineAllowed() const { return !unsplash() || external.offlineCopiesAllowed(); }
  bool eligible(const Item& item) const
  {
    return offlineAllowed() && !item.file.isEmpty() && (!unsplash() || !item.tracking.isEmpty())
           && !settings.getUserLibraryPath().isEmpty();
  }
  QMimeData* dragMime()
  {
    const auto* item = selected();
    if(!item) return nullptr;
    const auto path = results.currentItem()->data(Qt::UserRole).toString();
    if(!path.isEmpty()) return Library::localFileMime(path);
    if(importing || !eligible(*item)) return nullptr;
    return results.defer(item->video ? QStringLiteral("mp4") : QStringLiteral("jpg"),
        [this, selection = importWork.stop.get_token()](Process::FileDropReady ready) {
          if(selection.stop_requested()) return ready({});
          startImport(std::move(ready));
        });
  }
  const Item* selected() const
  {
    const int row = results.currentRow();
    return row >= 0 && row < items.size() ? &items.at(row) : nullptr;
  }
  void enableLinks(QLabel* label)
  {
    label->setTextFormat(Qt::RichText);
    label->setTextInteractionFlags(Qt::TextBrowserInteraction);
    connect(label, &QLabel::linkActivated, this, [this](const QString& url) {
      if(!QDesktopServices::openUrl(QUrl{url})) status.setText(tr("Could not open the link."));
    });
  }
  void hideEvent(QHideEvent* event) override
  {
    clearPage();
    QWidget::hideEvent(event);
  }
  void clearPage()
  {
    pageWork.cancel();
    detailWork.cancel();
    importWork.cancel();
    pendingDrop = {};
    items.clear();
    results.clear();
    activeThumbs = nextThumb = 0;
    hasNext = importing = searching = false;
    pageNumber = 1;
    picture.setPicture({});
    auto message = apiKey().isEmpty()
        ? tr("Search opens in your browser. For previews here, add a key in Settings → Library → %1.").arg(providerName(provider))
        : !validKey(apiKey()) ? tr("Invalid API key. Check Settings → Library → %1.").arg(providerName(provider)) : QString{};
    status.setText(message);
    refresh();
  }
  void refresh()
  {
    const auto* item = selected();
    const bool installed = item && !results.currentItem()->data(Qt::UserRole).toString().isEmpty();
    const auto credential = apiKey();
    const bool website = credential.isEmpty();
    const bool available = website || validKey(credential);
    split->setVisible(!website && available);
    scroll->setVisible(item);
    prev.setVisible(pageNumber > 1 || hasNext); next.setVisible(pageNumber > 1 || hasNext);
    search.setText(website ? tr("Search website") : tr("Search"));
    search.setEnabled(available && !query.text().trimmed().isEmpty() && !searching);
    prev.setEnabled(pageNumber > 1 && !searching);
    next.setEnabled(hasNext && !searching);
    acquire.setVisible(item && !installed);
    acquire.setEnabled(item && !installed && !importing && eligible(*item));
    if(item)
    {
      auto* row = results.currentItem();
      row->setFlags(row->flags().setFlag(Qt::ItemIsDragEnabled, installed || acquire.isEnabled()));
    }
    acquire.setText(video() ? tr("Import video") : tr("Import photo"));
    local.setVisible(installed);
    picture.setVisible(item);
    attribution.setVisible(item); rights.setVisible(item);
    if(!item) return;
    attribution.setText(tr("%1<br>%2 by %3 on %4").arg(item->title.toHtmlEscaped(),
        item->video ? tr("Video") : tr("Photo"), link(item->profile, item->creator), link(item->page, providerName(provider))));
    QString permission = unsplash()
      ? tr("%1 and %2.")
            .arg(link(QUrl{QStringLiteral("https://unsplash.com/license")}, tr("Unsplash License")),
                 link(QUrl{QStringLiteral("https://unsplash.com/api-terms")}, tr("API terms")))
      : tr("%1 and %2. Do not redistribute unaltered stock.")
            .arg(link(QUrl{QStringLiteral("https://www.pexels.com/license/")}, tr("Pexels License")),
                 link(QUrl{QStringLiteral("https://www.pexels.com/api/terms-of-service/")}, tr("API terms")));
    if(!offlineAllowed()) permission += tr(" Preview only. Offline copies require separate API authorization in Settings → Library → Unsplash.");
    else if(item->file.isEmpty() || (unsplash() && item->tracking.isEmpty())) permission += tr(" No eligible download for this item.");
    else if(settings.getUserLibraryPath().isEmpty()) permission += tr(" Set a User Library folder before importing.");
    else if(unsplash()) permission += tr(" Offline copies authorized. Imports are reported to Unsplash.");
    rights.setText(permission);
  }
  void get(Work& group, const QUrl& url, bool api, qsizetype cap, Done cb)
  {
    if(api ? !apiUrl(provider, url) : !allowedMedia(provider, url))
      return cb({{}, tr("Refused an untrusted provider URL.")});
    QNetworkRequest req{url};
    if(api)
    {
      const auto credential = apiKey();
      if(!validKey(credential)) return cb({{}, tr("An authorized API key is required.")});
      req.setRawHeader("Authorization", unsplash() ? "Client-ID " + credential : credential);
      req.setRawHeader("Accept", "application/json");
      if(unsplash()) req.setRawHeader("Accept-Version", "v1");
    }
    else req.setRawHeader("Accept", "image/jpeg, image/png, image/webp, video/mp4");
    new Transfer{group, network, std::move(req), cap, std::move(cb)};
  }
  void find(int number)
  {
    clearPage();
    if(apiKey().isEmpty())
    {
      QByteArray route = unsplash() ? "https://unsplash.com/s/photos/"
                        : video() ? "https://www.pexels.com/search/videos/" : "https://www.pexels.com/search/";
      route += QUrl::toPercentEncoding(query.text().trimmed());
      const bool opened = QDesktopServices::openUrl(QUrl::fromEncoded(route));
      status.setText(opened ? tr("Search sent to your browser.") : tr("Could not open the search in your browser."));
      return;
    }
    pageNumber = number;
    const auto url = searchUrl(provider, video(), query.text().trimmed(), number);
    searching = true; refresh(); status.setText(tr("Searching…"));
    get(pageWork, url, true, metadataLimit, [this](Response r) {
      searching = false;
      if(!r.error.isEmpty()) { status.setText(r.error); refresh(); return; }
      auto page = parsePage(provider, video(), r.bytes, pageNumber);
      hasNext = page.hasNext;
      if(!page.error.isEmpty()) { status.setText(page.error); refresh(); return; }
      items = std::move(page.items);
      for(const auto& item : std::as_const(items))
      {
        const auto byline = item.video ? tr("Video by %1").arg(item.creator) : tr("Photo by %1").arg(item.creator);
        auto* row = new QListWidgetItem{item.title + u'\n' + byline, &results};
        row->setToolTip(row->text());
        row->setFlags((Qt::ItemIsEnabled | Qt::ItemIsSelectable).setFlag(Qt::ItemIsDragEnabled, eligible(item)));
      }
      status.setText(items.isEmpty() ? tr("No matching results.") : tr("Page %1. Select a result to preview.").arg(pageNumber));
      refresh();
      pumpThumbnails();
    });
  }
  using PictureDone = std::function<void(QImage, QString)>;
  void loadPicture(Work& work, const QUrl& url, bool small, PictureDone done)
  {
    get(work, url, false, small ? thumbLimit : previewLimit, [this, &work, small, done = std::move(done)](Response r) mutable {
      if(!r.error.isEmpty()) return done({}, std::move(r.error));
      auto* w = new QFutureWatcher<QImage>{&work};
      connect(w, &QFutureWatcher<QImage>::finished, this, [w, done = std::move(done)] {
        auto image = w->result();
        auto error = image.isNull() ? tr("Unsupported, damaged or oversized image.") : QString{};
        w->deleteLater(); done(std::move(image), std::move(error));
      });
      w->setFuture(QtConcurrent::run(decode, std::move(r.bytes), small ? thumbSize : previewSize, work.stop.get_token()));
    });
  }
  void pumpThumbnails()
  {
    while(activeThumbs < 3 && nextThumb < items.size())
    {
      const int row = nextThumb++;
      ++activeThumbs;
      loadPicture(pageWork, items.at(row).thumb, true, [this, row](QImage image, QString error) {
        auto* entry = results.item(row);
        if(image.isNull())
        {
          entry->setToolTip(tr("Thumbnail unavailable: %1").arg(error));
          entry->setData(Qt::AccessibleDescriptionRole, entry->toolTip());
        }
        else entry->setIcon(QIcon{QPixmap::fromImage(std::move(image))});
        --activeThumbs;
        pumpThumbnails();
      });
    }
  }
  void select()
  {
    detailWork.cancel(); importWork.cancel(); importing = false;
    pendingDrop = {};
    picture.setPicture({}); refresh();
    const auto* item = selected();
    if(!item) return;
    status.setText(!local.isHidden() ? tr("Imported. Drag this result into score.")
        : acquire.isEnabled() ? tr("Drag this result into score or import it.")
                              : tr("Preview only."));
    picture.setText(item->video ? tr("Loading video poster…") : tr("Loading preview…"));
    loadPicture(detailWork, item->preview, false, [this](QImage image, QString error) {
      if(!error.isEmpty()) picture.setText(tr("Preview unavailable: %1").arg(error));
      else picture.setPicture(std::move(image));
    });
  }
  void importError(QString error)
  {
    auto ready = std::move(pendingDrop);
    importing = false; status.setText(std::move(error)); refresh();
    if(ready) ready({});
  }
  void startImport(Process::FileDropReady ready = {})
  {
    const auto* item = selected();
    if(!item || !acquire.isEnabled() || !eligible(*item))
    {
      if(ready) ready({});
      return;
    }
    pendingDrop = std::move(ready);
    importing = true; refresh();
    if(!unsplash()) return download();
    status.setText(tr("Recording this download with Unsplash…"));
    get(importWork, item->tracking, true, 64 * 1024, [this](Response r) {
      if(!r.error.isEmpty()) return importError(tr("Unsplash could not record the download: %1").arg(r.error));
      const auto url = QUrl{QJsonDocument::fromJson(r.bytes).object().value("url").toString(), QUrl::StrictMode};
      if(!allowedMedia(provider, url)) return importError(tr("Invalid Unsplash download acknowledgement. Nothing was imported."));
      download();
    });
  }
  void download()
  {
    const auto* item = selected();
    if(!item || !offlineAllowed()) return importError(tr("Offline import is not authorized."));
    status.setText(tr("Downloading the selected file…"));
    get(importWork, item->file, false, item->video ? videoLimit : imageLimit, [this](Response r) {
      if(!r.error.isEmpty()) return importError(r.error);
      const auto* item = selected();
      if(!item || !offlineAllowed()) return importError(tr("Offline import is not authorized."));
      using Saved = std::pair<QString, QString>;
      status.setText(tr("Validating the file and saving its credit…"));
      auto* w = new QFutureWatcher<Saved>{&importWork};
      connect(w, &QFutureWatcher<Saved>::finished, this, [this, w] {
        auto [path, error] = w->result(); w->deleteLater();
        if(path.isEmpty()) return importError(error);
        auto* row = results.currentItem();
        row->setData(Qt::UserRole, path);
        importing = false; refresh();
        status.setText(tr("Imported with credit. Drag this result into score."));
        if(auto ready = std::move(pendingDrop)) ready(std::move(path));
      });
      w->setFuture(QtConcurrent::run([p = provider, selectedItem = *item, data = std::move(r.bytes),
                                     root = settings.getUserLibraryPath(), token = importWork.stop.get_token(),
                                     sessionOffline = external.sessionOfflineCopiesAuthorized()] {
        Saved saved;
        saved.first = publish(p, selectedItem, data, root, saved.second, token, sessionOffline);
        return saved;
      }));
    });
  }

  Provider provider;
  Settings::Model& settings;
  External::Model& external;
  QNetworkAccessManager& network;
  QLineEdit query;
  QComboBox type;
  DiscoverResultList results;
  QSplitter* split{};
  QScrollArea* scroll{};
  Preview picture;
  QLabel attribution, rights, status;
  QPushButton search, prev, next, acquire, local;
  QList<Item> items;
  int pageNumber{1}, activeThumbs{}, nextThumb{};
  bool hasNext{}, importing{}, searching{};
  Work pageWork, detailWork, importWork;
  Process::FileDropReady pendingDrop;
};
}

QWidget* makeBrowser(Provider provider, const score::GUIApplicationContext& ctx, QWidget* parent, QNetworkAccessManager* manager)
{
  return new Browser{provider, ctx, parent, manager};
}
}

namespace Library
{
QString UnsplashSource::name() const { return QStringLiteral("Unsplash"); }
QString UnsplashSource::description() const
{
  return QObject::tr("Photographs from Unsplash creators.");
}
QUrl UnsplashSource::homepage() const { return QUrl{QStringLiteral("https://unsplash.com/")}; }
QWidget* UnsplashSource::makeBrowser(const score::GUIApplicationContext& ctx, QWidget* parent) const
{
  return Photos::makeBrowser(Photos::Provider::Unsplash, ctx, parent);
}
MediaCredit UnsplashSource::mediaCreditForFile(const QString& path, const QString& root, std::stop_token stop) const
{
  return Photos::credit(Photos::Provider::Unsplash, path, root, stop);
}
QString PexelsSource::name() const { return QStringLiteral("Pexels"); }
QString PexelsSource::description() const
{
  return QObject::tr("Stock photos and videos.");
}
QUrl PexelsSource::homepage() const { return QUrl{QStringLiteral("https://www.pexels.com/")}; }
QWidget* PexelsSource::makeBrowser(const score::GUIApplicationContext& ctx, QWidget* parent) const
{
  return Photos::makeBrowser(Photos::Provider::Pexels, ctx, parent);
}
MediaCredit PexelsSource::mediaCreditForFile(const QString& path, const QString& root, std::stop_token stop) const
{
  return Photos::credit(Photos::Provider::Pexels, path, root, stop);
}
}
