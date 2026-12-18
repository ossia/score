#include "Source.hpp"
#include "Catalog.hpp"

#include <Library/DiscoverResultList.hpp>
#include <Library/LibrarySettings.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/tools/Bind.hpp>

#include <QComboBox>
#include <QDesktopServices>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHideEvent>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMimeData>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrentRun>

#include <algorithm>
#include <array>
#include <functional>
#include <thread>
#include <utility>

namespace Library
{
namespace ToxSam
{
namespace
{
constexpr int pageSize = 8;
class Browser final : public QScrollArea
{
public:
  Browser(Settings::Model& library, QWidget* parent) : QScrollArea{parent}, settings{library}
  {
    setObjectName(QStringLiteral("toxSamBrowser"));
    setWidgetResizable(true); setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* body = new QWidget;
    auto* layout = new QVBoxLayout{body};
    layout->setContentsMargins(2, 2, 2, 2);
    collection = new QComboBox;
    collection->setObjectName(QStringLiteral("toxSamCollection"));
    collection->setAccessibleName(tr("Model collection"));
    collection->addItem(tr("All collections"));
    for(const auto& p : collections()) collection->addItem(QLatin1String(p.name));
    layout->addWidget(collection);
    auto* bar = new QHBoxLayout;
    query = new QLineEdit;
    query->setObjectName(QStringLiteral("toxSamQuery"));
    query->setAccessibleName(tr("Search ToxSam models"));
    query->setPlaceholderText(tr("Search model names, IDs or tags…"));
    query->setMaxLength(128);
    auto* searchButton = new QPushButton{tr("Search")};
    bar->addWidget(query, 1); bar->addWidget(searchButton); layout->addLayout(bar);
    list = new DiscoverResultList;
    list->setObjectName(QStringLiteral("toxSamResults"));
    list->setAccessibleName(tr("ToxSam model results; drag a licensed model to use it"));
    list->makeMime = [this](const QListWidgetItem&) -> QMimeData* {
      const int index = selected();
      if(index < 0 || saving || importing || !blocker(assets()[index]).isEmpty()) return nullptr;
      if(const auto path = localPath(index); !path.isEmpty()) return localFileMime(path);
      const auto root = settings.getUserLibraryPath();
      if(root.isEmpty()) return nullptr;
      return list->defer(QStringLiteral("glb"), [this, index, root](Process::FileDropReady ready) {
        if(selected() == index && root == settings.getUserLibraryPath())
          acquire(index, std::move(ready));
      });
    };
    list->setIconSize(QSize{72, 54});
    list->setMinimumHeight(124);
    layout->addWidget(list, 1);
    auto* nav = new QHBoxLayout;
    previous = new QPushButton{tr("Previous")}; next = new QPushButton{tr("Next")};
    pageLabel = new QLabel; pageLabel->setAlignment(Qt::AlignCenter);
    nav->addWidget(previous); nav->addWidget(pageLabel, 1); nav->addWidget(next);
    layout->addLayout(nav);
    preview = new QLabel;
    preview->setObjectName(QStringLiteral("toxSamPreview"));
    preview->setAccessibleName(tr("Selected model preview"));
    preview->setAlignment(Qt::AlignCenter);
    preview->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    preview->setFixedHeight(132); layout->addWidget(preview);
    info = new QLabel; status = new QLabel;
    info->setObjectName(QStringLiteral("toxSamModelCredit"));
    for(auto* label : {info, status})
    {
      label->setTextFormat(Qt::PlainText); label->setWordWrap(true);
      label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
      label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    }
    layout->addWidget(info);
    import = new QPushButton{tr("Import GLB")};
    import->setObjectName(QStringLiteral("importToxSamModel"));
    layout->addWidget(import);
    reveal = new QPushButton{tr("Show in folder")}; layout->addWidget(reveal);
    connect(reveal, &QPushButton::clicked, this, [this] {
      const auto path = localPath(selected());
      if(path.isEmpty() || !QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo{path}.absolutePath())))
        status->setText(tr("Could not open the model's folder."));
    });
    cancel = new QPushButton{tr("Cancel")}; layout->addWidget(cancel);
    status->setObjectName(QStringLiteral("toxSamStatus")); layout->addWidget(status);
    layout->addStretch();
    setWidget(body);
    connect(searchButton, &QPushButton::clicked, this, [this] { find(); });
    connect(query, &QLineEdit::returnPressed, searchButton, &QPushButton::click);
    connect(collection, &QComboBox::currentIndexChanged, this, [this] { find(); });
    connect(previous, &QPushButton::clicked, this, [this] { showPage(start - pageSize); });
    connect(next, &QPushButton::clicked, this, [this] { showPage(start + pageSize); });
    connect(list, &QListWidget::currentRowChanged, this, [this] {
      reset(); status->clear(); refresh(); loadPreview();
    });
    connect(import, &QPushButton::clicked, this, [this] { acquire(selected()); });
    connect(cancel, &QPushButton::clicked, this, [this] {
      reset(); status->setText(tr("Cancelled.")); refresh();
    });
    con(settings, &Settings::Model::RootPathChanged, this, [this] {
      reset(); published.clear(); status->setText(tr("User Library changed.")); refresh();
    });
    find();
  }
  ~Browser() override { reset(); }
private:
  struct Artwork { QPixmap image; bool tried{}; };
  void showEvent(QShowEvent* e) override { QScrollArea::showEvent(e); loadPreview(); }
  void hideEvent(QHideEvent* e) override
  {
    if(reply || loading >= 0 || importing) { reset(); status->setText(tr("Request cancelled.")); refresh(); }
    QScrollArea::hideEvent(e);
  }
  void release()
  {
    if(auto* r = std::exchange(reply, nullptr))
    {
      r->disconnect(this);
      if(!r->isFinished()) r->abort();
      r->deleteLater();
    }
    bytes.clear();
  }
  void reset()
  {
    ++epoch; worker.request_stop(); release();
    if(loading >= 0) artworks[loading].tried = false;
    loading = -1; importing = false;
  }
  void find()
  {
    matches = search(collection->currentIndex() - 1, query->text()); showPage(0);
  }
  void showPage(int offset)
  {
    reset(); status->clear();
    start = std::clamp(offset, 0, int(matches.size()));
    artworks = {};
    {
      QSignalBlocker guard{list};
      list->clear();
      for(int i = start; i < std::min(start + pageSize, int(matches.size())); ++i)
      {
        const auto& a = assets()[matches.at(i)];
        auto* item = new QListWidgetItem{QLatin1String(a.name), list};
        item->setToolTip(tr("%1\n%2\nID: %3").arg(QLatin1String(a.name), QLatin1String(a.tags), QLatin1String(a.id)));
        item->setFlags(item->flags().setFlag(Qt::ItemIsDragEnabled, blocker(a).isEmpty()));
      }
      if(list->count()) list->setCurrentRow(0);
    }
    const bool single = list->count() == 1;
    list->setMinimumHeight(single ? 0 : 124);
    list->setMaximumHeight(single ? std::max(list->iconSize().height(), list->sizeHintForRow(0)) + 2 * list->frameWidth() + 4 : QWIDGETSIZE_MAX);
    pageLabel->setText(matches.isEmpty() ? tr("No matching models") : tr("Page %1 of %2").arg(start / pageSize + 1).arg((matches.size() + pageSize - 1) / pageSize));
    previous->setVisible(matches.size() > pageSize); next->setVisible(matches.size() > pageSize);
    pageLabel->setVisible(matches.isEmpty() || matches.size() > pageSize);
    previous->setEnabled(start > 0); next->setEnabled(start + pageSize < matches.size());
    refresh(); loadPreview();
  }
  int selected() const
  {
    const int r = list->currentRow();
    return r >= 0 && start + r < matches.size() ? matches.at(start + r) : -1;
  }
  QString localPath(int index) const
  {
    const auto it = published.constFind(index);
    return it == published.cend() ? QString{} : it->localPath();
  }
  void refresh()
  {
    const int i = selected();
    list->setDragEnabled(!saving && !importing && !settings.getUserLibraryPath().isEmpty());
    const bool installed = published.contains(i);
    reveal->setVisible(installed);
    import->setVisible(i >= 0 && !installed);
    preview->setVisible(i >= 0);
    if(i >= 0)
    {
      const auto& a = assets()[i];
      const auto& art = artworks[list->currentRow()];
      if(!art.image.isNull())
        preview->setPixmap(art.image.scaled(QSize{std::max(64, viewport()->width() - 8), preview->height()}, Qt::KeepAspectRatio, Qt::SmoothTransformation));
      else preview->setText(loading == list->currentRow() ? tr("Loading preview…") : art.tried ? tr("Preview unavailable.") : tr("Preview not loaded."));
      const auto why = blocker(a);
      const auto& p = collections()[a.collection];
      info->setText(tr("%1\n%2 by %3\n%4 (%5)").arg(QLatin1String(a.name), QLatin1String(p.name),
          QLatin1String(p.creator), QLatin1String(p.license), QLocale{}.formattedDataSize(a.size))
          + (why.isEmpty() ? QString{} : u'\n' + why));
      import->setEnabled(!saving && !importing && why.isEmpty() && !settings.getUserLibraryPath().isEmpty());
    }
    else { info->clear(); import->setEnabled(false); }
    cancel->setVisible(importing || loading >= 0);
  }

  using Done = std::function<void(QByteArray, QString)>;
  void get(const QUrl& url, int size, Done done)
  {
    QNetworkRequest request{url};
    request.setTransferTimeout(30000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    request.setRawHeader("Accept-Encoding", "identity");
    reply = network.get(request);
    reply->setReadBufferSize(64 * 1024);
    QTimer::singleShot(60000, reply, [r = reply] { if(!r->isFinished()) r->abort(); });
    bytes.reserve(size);
    oversized = false;
    const auto receive = [this, size]() -> bool {
      const auto pending = reply->bytesAvailable();
      if(pending < 0 || pending > size - bytes.size()
         || reply->header(QNetworkRequest::ContentLengthHeader).toLongLong() > size) return false;
      if(pending)
      {
        const auto pos = bytes.size(); bytes.resize(pos + pending);
        const auto got = reply->read(bytes.data() + pos, pending);
        if(got < 0) return false;
        bytes.resize(pos + got);
      }
      return true;
    };
    connect(reply, &QNetworkReply::readyRead, this, [this, receive] {
      if(!receive())
      {
        oversized = true;
        reply->abort();
      }
    });
    connect(reply, &QNetworkReply::finished, this, [this, size, receive, done = std::move(done)] {
      const auto http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
      QString error;
      if(oversized) error = tr("Response does not match the pinned size.");
      else if(reply->error() != QNetworkReply::NoError) error = reply->errorString();
      else if(http != 200) error = tr("GitHub returned HTTP %1.").arg(http);
      else if(!receive() || bytes.size() != size) error = tr("Response does not match the pinned size.");
      auto result = std::move(bytes); release(); done(std::move(result), std::move(error));
    });
  }
  void loadPreview()
  {
    if(!isVisible() || importing || loading >= 0) return;
    int row = list->currentRow();
    if(row < 0 || artworks[row].tried)
    {
      for(row = 0; row < list->count() && artworks[row].tried; ++row) { }
      if(row == list->count()) return;
    }
    const int index = matches.at(start + row);
    const auto& a = assets()[index];
    artworks[row].tried = true;
    if(QLatin1String(collections()[a.collection].license) != u"CC0"
       || a.previewSize <= 0 || a.previewSize > previewLimit) { refresh(); return loadPreview(); }
    loading = row; refresh();
    get(url(a, true), a.previewSize, [this, row, index](QByteArray data, QString error) {
      if(!error.isEmpty()) { loading = -1; refresh(); return loadPreview(); }
      auto* watcher = new QFutureWatcher<QImage>{this};
      connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, row, current = epoch] {
        watcher->deleteLater();
        if(current != epoch) return;
        auto image = watcher->result();
        if(!image.isNull())
        {
          auto& art = artworks[row].image;
          art = QPixmap::fromImage(std::move(image));
          list->item(row)->setIcon(QIcon{art.scaled(list->iconSize(), Qt::KeepAspectRatio, Qt::SmoothTransformation)});
        }
        loading = -1; refresh(); loadPreview();
      });
      watcher->setFuture(QtConcurrent::run([index, data = std::move(data)] { return previewImage(assets()[index], data); }));
    });
  }
  void acquire(int i, Process::FileDropReady ready = {})
  {
    if(i < 0 || saving || importing || settings.getUserLibraryPath().isEmpty()) return;
    const auto& a = assets()[i];
    if(!blocker(a).isEmpty()) return;
    reset(); importing = true; refresh();
    status->setText(tr("Downloading the model…"));
    get(url(a, false), a.size, [this, i, ready = std::move(ready)](QByteArray data, QString error) mutable {
      if(!error.isEmpty()) { importing = false; status->setText(error); refresh(); return loadPreview(); }
      saving = true;
      status->setText(tr("Checking the model file…"));
      worker = std::jthread{[this, i, current = epoch, root = settings.getUserLibraryPath(),
                             ready = std::move(ready), data = std::move(data)](std::stop_token stop) mutable {
        auto result = publish(i, data, root, stop);
        QMetaObject::invokeMethod(this, [this, i, current, result = std::move(result), ready = std::move(ready)] {
          saving = false;
          if(current != epoch) { refresh(); return; }
          importing = false;
          if(result.error.isEmpty()) published[i].remember(result.path);
          status->setText(result.error.isEmpty() ? tr("Imported with credit. Drag the model into score.") : result.error);
          refresh(); loadPreview();
          if(ready && result.error.isEmpty()) ready(result.path);
        }, Qt::QueuedConnection);
      }};
    });
  }
  Settings::Model& settings;
  QNetworkAccessManager network;
  QNetworkReply* reply{};
  QByteArray bytes;
  bool oversized{};
  QComboBox* collection{};
  QLineEdit* query{};
  DiscoverResultList* list{};
  QPushButton *previous{}, *next{}, *import{}, *cancel{}, *reveal{};
  QLabel *pageLabel{}, *preview{}, *info{}, *status{};
  QHash<int, PublishedOriginal> published;
  QList<int> matches;
  std::array<Artwork, pageSize> artworks;
  int start{}, loading{-1};
  quint64 epoch{};
  bool importing{}, saving{};
  std::jthread worker;
};
}
}
QString ToxSamSource::name() const { return QStringLiteral("ToxSam 3D Assets"); }
QString ToxSamSource::description() const
{
  return QObject::tr("CC0 models from Polygonal Mind collections.");
}
QUrl ToxSamSource::homepage() const { return QUrl{QStringLiteral("https://opensource3dassets.com/")}; }
QWidget* ToxSamSource::makeBrowser(const score::GUIApplicationContext& ctx, QWidget* parent) const
{
  return new ToxSam::Browser{ctx.settings<Settings::Model>(), parent};
}
MediaCredit ToxSamSource::mediaCreditForFile(const QString& file, const QString& root, std::stop_token stop) const
{
  return ToxSam::verify(file, root, stop);
}
}
