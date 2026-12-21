#include "Source.hpp"

#include "Collection.hpp"

#include <Library/DiscoverResultList.hpp>
#include <Library/LibrarySettings.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/tools/Bind.hpp>

#include <QDesktopServices>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHideEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPushButton>
#include <QScrollArea>
#include <QUrlQuery>
#include <QVBoxLayout>
#include <QIcon>
#include <QPixmap>
#include <QtConcurrent/qtconcurrentrun.h>

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <thread>
#include <utility>

namespace Library
{
namespace
{
constexpr int pageSize = 8;
constexpr qsizetype metadataLimit = 256 * 1024;
QUrl objectApi(int id)
{
  return QUrl{QStringLiteral("https://collectionapi.metmuseum.org/public/collection/v1/objects/%1").arg(id)};
}

class ArtworkView final : public QLabel
{
public:
  using QLabel::QLabel;
  void display(const QPixmap& art, const QString& message)
  {
    picture = art;
    setVisible(!art.isNull() || !message.isEmpty());
    setFixedHeight(132);
    if(art.isNull()) setText(message);
    else fit();
  }
private:
  void resizeEvent(QResizeEvent* event) override
  {
    QLabel::resizeEvent(event);
    if(!picture.isNull()) fit();
  }
  void fit()
  {
    if(!contentsRect().size().isEmpty())
      setPixmap(picture.scaled(contentsRect().size().boundedTo(picture.size()), Qt::KeepAspectRatio, Qt::SmoothTransformation));
  }
  QPixmap picture;
};

struct Artwork
{
  Met::Object record;
  QPixmap pixels;
  bool previewAttempted{};
  PublishedOriginal original;
};

class Browser final : public QScrollArea
{
public:
  Browser(const score::GUIApplicationContext& ctx, QWidget* parent)
      : QScrollArea{parent}, settings{ctx.settings<Settings::Model>()}
  {
    setObjectName(QStringLiteral("metCollectionBrowser"));
    setWidgetResizable(true);
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* content = new QWidget;
    auto* layout = new QVBoxLayout{content};
    layout->setContentsMargins(2, 2, 2, 2);
    auto* searchBar = new QHBoxLayout;
    query = new QLineEdit{this};
    query->setMaxLength(256);
    query->setObjectName(QStringLiteral("metSearchQuery"));
    query->setPlaceholderText(tr("Artwork title, ID or Met link"));
    query->setAccessibleName(tr("Met collection search"));
    searchBar->addWidget(query, 1);
    search = new QPushButton{tr("Search"), this};
    search->setObjectName(QStringLiteral("searchMetCollection"));
    searchBar->addWidget(search);
    layout->addLayout(searchBar);
    list = new DiscoverResultList{this};
    list->setObjectName(QStringLiteral("metArtworkResults"));
    list->setIconSize(QSize{64, 48});
    list->setMinimumHeight(106);
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list->setAccessibleName(tr("Met collection results; drag an Open Access artwork to use its original JPEG"));
    list->makeMime = [this](const QListWidgetItem&) -> QMimeData* {
      const auto* object = selection();
      const auto root = settings.getUserLibraryPath();
      if(!object || busy || saving || root.isEmpty() || !object->blocker().isEmpty()) return nullptr;
      const auto path = objects.at(list->currentRow()).original.localPath();
      if(!path.isEmpty()) return localFileMime(path);
      return list->defer(QStringLiteral("jpg"),
          [this, expected = *object, root](Process::FileDropReady ready) {
        if(root == settings.getUserLibraryPath() && selection() && *selection() == expected)
          import(expected, std::move(ready));
      });
    };
    layout->addWidget(list, 1);
    auto* nav = new QHBoxLayout;
    prev = new QPushButton{tr("Previous"), this};
    next = new QPushButton{tr("Next"), this};
    nav->addWidget(prev); nav->addWidget(next); layout->addLayout(nav);
    preview = new ArtworkView{this};
    preview->setObjectName(QStringLiteral("metArtworkPreview"));
    preview->setAccessibleName(tr("Selected artwork preview"));
    preview->setAlignment(Qt::AlignCenter);
    preview->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    preview->hide();
    layout->addWidget(preview);
    details = new QLabel{this}; status = new QLabel{this};
    details->setObjectName(QStringLiteral("metArtworkCredit"));
    status->setObjectName(QStringLiteral("metStatus"));
    for(auto* label : {details, status})
    {
      label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
      label->setWordWrap(true);
      label->setTextFormat(Qt::PlainText);
      label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    }
    layout->addWidget(details);
    open = new QPushButton{tr("Museum page"), this};
    open->setObjectName(QStringLiteral("openMetArtwork"));
    acquire = new QPushButton{tr("Import JPEG"), this};
    acquire->setObjectName(QStringLiteral("importMetImage"));
    local = new QPushButton{tr("Show in folder"), this};
    cancel = new QPushButton{tr("Cancel"), this};
    auto* actions = new QHBoxLayout;
    actions->addWidget(acquire); actions->addWidget(local); actions->addWidget(open);
    layout->addLayout(actions); layout->addWidget(cancel); layout->addWidget(status);
    layout->addStretch();
    setWidget(content);
    connect(query, &QLineEdit::textChanged, this, [this] { reset(); clearPage(); refresh(); });
    connect(query, &QLineEdit::returnPressed, search, &QPushButton::click);
    connect(search, &QPushButton::clicked, this, [this] { beginSearch(0); });
    connect(prev, &QPushButton::clicked, this, [this] { beginSearch(std::max(0, offset - pageSize), -pageSize); });
    connect(next, &QPushButton::clicked, this, [this] { beginSearch(offset + pageSize); });
    connect(list, &QListWidget::currentRowChanged, this, [this] {
      updateArtwork(); refresh(); loadArtwork();
    });
    connect(cancel, &QPushButton::clicked, this, [this] { reset(); finish(tr("Cancelled.")); });
    connect(open, &QPushButton::clicked, this, [this] {
      if(auto* item = selection(); item && !QDesktopServices::openUrl(Met::objectPage(item->id)))
        status->setText(tr("Could not open the artwork page."));
    });
    connect(acquire, &QPushButton::clicked, this, [this] {
      if(const auto* object = selection()) import(*object);
    });
    connect(local, &QPushButton::clicked, this, [this] {
      if(!selection()) return;
      const auto path = objects.at(list->currentRow()).original.localPath();
      if(!path.isEmpty()) QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo{path}.absolutePath()));
    });
    con(settings, &Settings::Model::RootPathChanged, this, [this] {
      reset();
      for(auto& object : objects) object.original = {};
      finish(tr("User Library changed."));
    });
    refresh();
  }
  ~Browser() override { reset(); }

private:
  void showEvent(QShowEvent* event) override
  {
    QScrollArea::showEvent(event);
    loadArtwork();
  }
  void hideEvent(QHideEvent* event) override
  {
    if(busy || fetchingRow >= 0) { reset(); finish(tr("Request cancelled when leaving The Met.")); }
    QScrollArea::hideEvent(event);
  }
  void release()
  {
    if(auto* old = std::exchange(reply, nullptr))
    {
      old->disconnect(this);
      if(!old->isFinished()) old->abort();
      old->deleteLater();
    }
    bytes.clear();
  }
  void reset()
  {
    ++generation;
    worker.request_stop();
    if(fetchingRow >= 0)
    {
      objects[fetchingRow].previewAttempted = false;
      fetchingRow = -1;
      updateArtwork();
    }
    release(); busy = false;
  }
  Met::Object* selection()
  {
    const auto i = list->currentRow();
    return i >= 0 && i < objects.size() ? &objects[i].record : nullptr;
  }
  void refresh()
  {
    const auto* item = selection();
    const auto refusal = item ? item->blocker() : QString{};
    const bool installed = item && !objects.at(list->currentRow()).original.path.isEmpty();
    details->setText(!item ? QString{} : refusal.isEmpty()
        ? tr("%1\n%2\n%3\nOpen Access (CC0)").arg(item->title, item->artist.isEmpty() ? tr("Artist not recorded") : item->artist, item->creditLine)
        : tr("%1\n%2").arg(item->title, refusal));
    details->setVisible(item);
    const bool single = list->count() == 1;
    list->setMinimumHeight(single ? 0 : 106);
    list->setMaximumHeight(single ? std::max(list->iconSize().height(), list->sizeHintForRow(0)) + 2 * list->frameWidth() + 4 : QWIDGETSIZE_MAX);
    prev->setVisible(offset > 0 || offset + pageSize < total);
    next->setVisible(!prev->isHidden());
    search->setEnabled(!busy && !query->text().trimmed().isEmpty());
    prev->setEnabled(!busy && offset > 0);
    next->setEnabled(!busy && qint64(offset) + pageSize < std::min(total, 10000));
    list->setEnabled(!busy);
    cancel->setVisible(busy || fetchingRow >= 0);
    open->setVisible(item);
    open->setEnabled(!busy);
    acquire->setVisible(item && !installed);
    acquire->setEnabled(!busy && !saving && item && refusal.isEmpty() && !settings.getUserLibraryPath().isEmpty());
    list->setDragEnabled(!busy && !saving && !settings.getUserLibraryPath().isEmpty());
    local->setVisible(installed);
  }
  void finish(const QString& text)
  {
    busy = false; status->setText(text); refresh();
  }
  void clearPage()
  {
    ids.clear(); objects.clear(); list->clear(); offset = total = inspected = 0;
    preview->display({}, {});
    status->clear();
  }
  QString receive(qsizetype limit)
  {
    const auto available = reply->bytesAvailable();
    const auto length = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
    const auto offset = bytes.size();
    if(available < 0 || available > limit - offset || length > limit)
      return tr("The Met response exceeds the size limit.");
    if(!available) return {};
    if(length > bytes.capacity()) bytes.reserve(length);
    bytes.resize(offset + available);
    const auto n = reply->read(bytes.data() + offset, available);
    if(n <= 0)
      return tr("Could not read The Met response.");
    bytes.resize(offset + n);
    return {};
  }
  using Done = std::function<void(QByteArray)>;
  using Failure = std::function<void(QString, int)>;
  void get(const QUrl& url, qsizetype limit, Done done, Failure failure = {})
  {
    release();
    transferError.clear();
    QNetworkRequest request{url};
    request.setTransferTimeout(30000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    request.setRawHeader("Accept-Encoding", "identity");
    const bool jpeg = limit != metadataLimit;
    request.setRawHeader("Accept", jpeg ? "image/jpeg" : "application/json");
    reply = network.get(request);
    reply->setReadBufferSize(64 * 1024);
    connect(reply, &QIODevice::readyRead, this, [this, limit] {
      transferError = receive(limit);
      if(!transferError.isEmpty()) reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, limit, jpeg, done = std::move(done), failure = std::move(failure)] {
      const auto code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
      QString error = std::move(transferError);
      if(error.isEmpty())
      {
        if(reply->error() != QNetworkReply::NoError || code != 200)
          error = code ? tr("The Met returned HTTP %1.").arg(code) : reply->errorString();
        else
          error = receive(limit);
      }
      const auto length = reply->header(QNetworkRequest::ContentLengthHeader);
      if(error.isEmpty() && length.isValid() && length.toLongLong() != bytes.size())
        error = tr("Incomplete response from The Met.");
      if(error.isEmpty() && jpeg && reply->header(QNetworkRequest::ContentTypeHeader)
              .toString().section(';', 0, 0).trimmed().compare(QStringLiteral("image/jpeg"), Qt::CaseInsensitive) != 0)
        error = tr("The image server did not return a JPEG.");
      if(!error.isEmpty())
      {
        release();
        if(failure) failure(std::move(error), code); else finish(error);
        return;
      }
      auto received = std::move(bytes);
      release(); done(std::move(received));
    });
  }
  void beginSearch(int start, int step = pageSize)
  {
    reset(); clearPage();
    const auto text = query->text().trimmed();
    if(text.isEmpty()) return finish({});
    const auto url = QUrl{text, QUrl::StrictMode};
    int id = text.toInt();
    if(!url.scheme().isEmpty())
    {
      id = Met::objectId(url);
      if(!id) return finish(tr("Use an exact https://www.metmuseum.org/art/collection/search/… artwork link."));
    }
    busy = true; refresh(); status->setText(tr("Searching The Met…"));
    if(id > 0) { ids.push_back(id); return loadNext(); }
    searchStart = offset = start;
    pageStep = step;
    fetchCandidates();
  }
  void fetchCandidates()
  {
    ids.clear();
    inspected = 0;
    QUrl searchUrl{QStringLiteral("https://collectionapi.metmuseum.org/public/collection/v1.1/search")};
    QUrlQuery params;
    params.addQueryItem(QStringLiteral("hasImages"), QStringLiteral("true"));
    params.addQueryItem(QStringLiteral("limit"), QString::number(pageSize));
    params.addQueryItem(QStringLiteral("offset"), QString::number(offset));
    params.addQueryItem(QStringLiteral("q"), QString::fromLatin1(QUrl::toPercentEncoding(query->text().trimmed())));
    searchUrl.setQuery(params);
    get(searchUrl, metadataLimit, [this](QByteArray input) {
      const auto page = QJsonDocument::fromJson(input).object();
      total = page["total"].toInt(-1);
      const auto values = page["objectIDs"];
      if(total < 0 || (!values.isArray() && !(total == 0 && values.isNull()))
         || values.toArray().size() > pageSize)
        return finish(tr("Unexpected response from The Met search."));
      for(const auto& value : values.toArray())
      {
        const int id = value.toInt();
        if(id <= 0) return finish(tr("Invalid Met object ID in search results."));
        ids.push_back(id);
      }
      if(ids.empty()) return finish(tr("No artworks found."));
      loadNext();
    });
  }
  void loadNext()
  {
    if(inspected == ids.size())
    {
      const int another = offset + pageStep;
      if(total && objects.isEmpty() && another >= 0 && another < std::min(total, 10000)
         && std::abs(another - searchStart) < 3 * pageSize)
      {
        offset = another;
        status->setText(tr("Checking more matches for Open Access images…"));
        return fetchCandidates();
      }
      list->setCurrentRow(0);
      if(total)
        finish(objects.isEmpty()
                 ? tr("No Open Access images in matches %1 to %2 of %3.")
                       .arg(std::min(searchStart, offset) + 1).arg(std::min(std::max(searchStart, offset) + pageSize, total)).arg(total)
                 : tr("%1 Open Access images in matches %2 to %3 of %4.").arg(objects.size()).arg(offset + 1).arg(offset + inspected).arg(total));
      else
        finish({});
      loadArtwork();
      return;
    }
    const int id = ids.at(inspected++);
    get(objectApi(id), metadataLimit, [this, id](QByteArray data) {
      auto item = Met::review(id, QJsonDocument::fromJson(data).object());
      if(total && !item.blocker().isEmpty()) return loadNext();
      if(!item.id) return finish(tr("The Met returned a different or missing collection record."));
      const auto title = item.title.isEmpty() ? QString::number(id) : item.title;
      const bool eligible = item.blocker().isEmpty();
      const auto label = eligible ? title : tr("%1 (view only)").arg(title);
      objects.push_back(Artwork{std::move(item), {}, false, {}});
      auto* result = new QListWidgetItem{label, list};
      result->setToolTip(label);
      result->setFlags(result->flags().setFlag(Qt::ItemIsDragEnabled, eligible));
      loadNext();
    }, [this](QString error, int code) {
      if(total && code == 404) loadNext(); else finish(error);
    });
  }
  void updateArtwork()
  {
    const int row = list->currentRow();
    if(row < 0 || row >= objects.size()) { preview->display({}, {}); return; }
    const auto& art = objects.at(row);
    const auto message = fetchingRow == row ? tr("Loading artwork preview…")
                        : art.record.preview.isEmpty() || art.previewAttempted ? tr("No artwork preview available.")
                        : tr("Artwork preview not loaded.");
    preview->display(art.pixels, message);
  }
  void loadArtwork()
  {
    if(busy || fetchingRow >= 0) return;
    const auto pending = [](const Artwork& a) { return !a.record.preview.isEmpty() && !a.previewAttempted; };
    int row = list->currentRow();
    if(row < 0 || row >= objects.size() || !pending(objects.at(row)))
    {
      auto it = std::find_if(objects.cbegin(), objects.cend(), pending);
      if(it == objects.cend()) return;
      row = int(it - objects.cbegin());
    }
    fetchingRow = row;
    objects[row].previewAttempted = true;
    cancel->show();
    if(row == list->currentRow()) updateArtwork();
    get(objects.at(row).record.preview, Met::previewLimit, [this, row](QByteArray jpeg) {
      auto* watcher = new QFutureWatcher<QImage>{this};
      connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, row, epoch = generation] {
        watcher->deleteLater();
        if(epoch != generation) return;
        auto image = watcher->result();
        if(!image.isNull())
        {
          auto& pixels = objects[row].pixels;
          pixels = QPixmap::fromImage(std::move(image));
          list->item(row)->setIcon(QIcon{pixels.scaled(list->iconSize(), Qt::KeepAspectRatio, Qt::SmoothTransformation)});
        }
        artworkFinished(row);
      });
      watcher->setFuture(QtConcurrent::run(Met::decodePreview, std::move(jpeg)));
    }, [this, row](QString, int) { artworkFinished(row); });
  }
  void artworkFinished(int row)
  {
    fetchingRow = -1;
    if(list->currentRow() == row) updateArtwork();
    cancel->setVisible(busy);
    loadArtwork();
  }
  void import(Met::Object expected, Process::FileDropReady ready = {})
  {
    if(busy || saving || !expected.blocker().isEmpty() || settings.getUserLibraryPath().isEmpty()) return;
    reset();
    busy = true; refresh(); status->setText(tr("Rechecking the museum record and rights…"));
    const auto row = list->currentRow();
    const auto url = objectApi(expected.id);
    get(url, metadataLimit, [this, row, expected = std::move(expected), ready = std::move(ready)](QByteArray input) mutable {
      auto current = Met::review(expected.id, QJsonDocument::fromJson(input).object());
      if(!Met::stillEligible(expected, current))
      {
        if(current.id)
        {
          objects[row] = Artwork{current, {}, false, {}};
          list->item(row)->setFlags(list->item(row)->flags().setFlag(Qt::ItemIsDragEnabled, current.blocker().isEmpty()));
          list->item(row)->setIcon({});
          updateArtwork();
          const auto title = current.blocker().isEmpty() ? current.title : tr("%1 (view only)").arg(current.title);
          list->item(row)->setText(title);
          list->item(row)->setToolTip(title);
        }
        else clearPage();
        finish(tr("The source record changed. No image was imported. Review the current information."));
        return loadArtwork();
      }
      status->setText(tr("Downloading the original Open Access JPEG…"));
      const auto imageUrl = current.image;
      get(imageUrl, Met::imageLimit, [this, row, current = std::move(current), ready = std::move(ready)](QByteArray jpeg) mutable {
        const auto epoch = generation;
        const auto root = settings.getUserLibraryPath();
        saving = true;
        status->setText(tr("Checking the JPEG and saving its credit…"));
        worker = std::jthread{[this, row, epoch, current = std::move(current), root,
                               jpeg = std::move(jpeg), ready = std::move(ready)](std::stop_token stop) mutable {
          auto result = Met::publish(current, jpeg, root, stop);
          QMetaObject::invokeMethod(this, [this, row, epoch, result = std::move(result), ready = std::move(ready)] {
            saving = false;
            if(epoch != generation) { refresh(); return; }
            if(result.error.isEmpty()) objects[row].original.remember(result.path);
            finish(result.error.isEmpty() ? tr("Imported with museum credit. Drag the artwork into score.") : result.error);
            loadArtwork();
            if(ready && result.error.isEmpty()) ready(result.path);
          }, Qt::QueuedConnection);
        }};
      });
    });
  }

  Settings::Model& settings;
  QNetworkAccessManager network;
  QNetworkReply* reply{};
  QByteArray bytes;
  QString transferError;
  QLineEdit* query{};
  DiscoverResultList* list{};
  QLabel *details{}, *status{};
  ArtworkView* preview{};
  QPushButton *search{}, *open{}, *acquire{}, *prev{}, *next{}, *cancel{};
  QPushButton* local{};
  QList<int> ids;
  QList<Artwork> objects;
  int total{}, offset{}, inspected{}, fetchingRow{-1};
  int searchStart{}, pageStep{pageSize};
  quint64 generation{};
  bool busy{}, saving{};
  std::jthread worker;
};
}

QString MetSource::name() const { return QStringLiteral("The Met"); }
QString MetSource::description() const
{
  return QObject::tr("Open Access images from the museum collection.");
}
QUrl MetSource::homepage() const { return QUrl{QStringLiteral("https://www.metmuseum.org/")}; }
QWidget* MetSource::makeBrowser(const score::GUIApplicationContext& ctx, QWidget* parent) const
{
  return new Browser{ctx, parent};
}
MediaCredit MetSource::mediaCreditForFile(const QString& file, const QString& root, std::stop_token stop) const
{
  const auto evidence = Met::verify(file, root, stop);
  if(evidence.sha256.isEmpty()) return {};
  return {evidence.credit, evidence.sha256, true, {}};
}
}
