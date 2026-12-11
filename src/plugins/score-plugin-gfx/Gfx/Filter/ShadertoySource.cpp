#include "ShadertoySource.hpp"
#include "Shadertoy.hpp"

#include <Library/DiscoverResultList.hpp>
#include <Library/ExternalSettings.hpp>
#include <Library/LibrarySettings.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/tools/Bind.hpp>

#include <QBuffer>
#include <QCheckBox>
#include <QDesktopServices>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHideEvent>
#include <QHBoxLayout>
#include <QIcon>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QPlainTextEdit>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <utility>

namespace Gfx::Shadertoy
{
namespace
{
QUrl linkFromMime(const QMimeData& mime)
{
  QUrl url;
  if(mime.hasUrls())
  {
    const auto urls = mime.urls();
    if(urls.size() == 1)
      url = urls.first();
  }
  else if(mime.hasText())
    url = QUrl{mime.text().trimmed(), QUrl::StrictMode};
  return shaderId(url).isEmpty() ? QUrl{} : url;
}

QPixmap thumbnailImage(QByteArray bytes)
{
  QBuffer buffer{&bytes};
  buffer.open(QIODevice::ReadOnly);
  QImageReader reader{&buffer, "jpeg"};
  reader.setAutoDetectImageFormat(false);
  const QSize size = reader.size();
  if(size.isEmpty() || size.width() > 4096 || size.height() > 4096
     || qint64(size.width()) * size.height() > 8 * 1024 * 1024)
    return {};
  if(size.width() > 640 || size.height() > 360)
    reader.setScaledSize(size.scaled(640, 360, Qt::KeepAspectRatio));
  return QPixmap::fromImage(reader.read());
}

class StillPreview final : public QLabel
{
public:
  explicit StillPreview(QWidget* parent) : QLabel{parent}
  {
    setTextFormat(Qt::PlainText);
    setAlignment(Qt::AlignCenter);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    setFixedHeight(120);
    setAccessibleName(tr("Selected Shadertoy still preview"));
  }
  void display(QPixmap pix, const QString& message)
  {
    original = std::move(pix);
    if(original.isNull()) setText(message);
    else fit();
    setVisible(!original.isNull() || !message.isEmpty());
  }
private:
  void fit()
  {
    if(!original.isNull() && !size().isEmpty())
      setPixmap(original.scaled(size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
  }
  void resizeEvent(QResizeEvent* e) override { QLabel::resizeEvent(e); fit(); }
  QPixmap original;
};

struct Result
{
  QUrl page;
  QByteArray source;
  QPixmap still;
  bool metadataReady{}, imageReady{};
};

class ReviewPage final : public QScrollArea
{
public:
  ReviewPage(const score::GUIApplicationContext& ctx, QWidget* parent, QNetworkAccessManager* network)
      : QScrollArea{parent}, library{ctx.settings<Library::Settings::Model>()}
      , external{ctx.settings<Library::External::Model>()}
      , transfer{network}, gallery{network}, thumbnails{network}, manualPreview{network}
  {
    transfer.setParent(this);
    gallery.setParent(this);
    thumbnails.setParent(this);
    manualPreview.setParent(this);
    setAcceptDrops(true);
    setWidgetResizable(true);
    setObjectName(QStringLiteral("shadertoyBrowser"));
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* body = new QWidget{this};
    setWidget(body);
    auto* layout = new QVBoxLayout{body};
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(4);
    auto label = [&](const QString& s) {
      auto* w = new QLabel{s, body};
      w->setTextFormat(Qt::PlainText);
      w->setWordWrap(true);
      w->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
      layout->addWidget(w);
      return w;
    };
    auto* searchBar = new QHBoxLayout;
    query = new QLineEdit{body};
    query->setObjectName(QStringLiteral("shadertoyQuery"));
    query->setAccessibleName(tr("Search Shadertoy shaders"));
    query->setPlaceholderText(tr("Search Shadertoy shaders"));
    query->setMaxLength(128);
    searchBar->addWidget(query, 1);
    search = new QPushButton{tr("Search"), body};
    searchBar->addWidget(search); layout->addLayout(searchBar);
    search->setObjectName(QStringLiteral("shadertoySearch"));
    auto* nav = new QHBoxLayout;
    previous = new QPushButton{tr("Previous"), body};
    next = new QPushButton{tr("Next"), body};
    nav->addWidget(previous);
    nav->addWidget(next);
    searchStatus = label({});
    searchStatus->setObjectName(QStringLiteral("shadertoySearchStatus"));
    results = new Library::DiscoverResultList{body};
    results->makeMime = [this](const QListWidgetItem&) { return dragMime(*results); };
    results->setObjectName(QStringLiteral("shadertoyResults"));
    results->setAccessibleName(tr("Shadertoy search results"));
    results->setIconSize({96, 54});
    results->setMinimumHeight(84);
    results->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    layout->addWidget(results, 1);
    layout->addLayout(nav);
    preview = new StillPreview{body};
    preview->setObjectName(QStringLiteral("shadertoyPreview"));
    layout->addWidget(preview);
    address = new QLineEdit{body};
    address->setObjectName(QStringLiteral("shadertoyItemLink"));
    address->setPlaceholderText(tr("Paste a Shadertoy item link"));
    address->setAccessibleName(tr("Shadertoy item link"));
    address->setMaxLength(256);
    layout->addWidget(address);
    auto* links = new QHBoxLayout;
    previewButton = new QPushButton{tr("Preview image"), body};
    previewButton->setObjectName(QStringLiteral("shadertoyLoadPreview"));
    website = new QPushButton{tr("Shader page"), body};
    terms = new QPushButton{tr("Terms"), body};
    links->addWidget(previewButton); links->addWidget(website); links->addWidget(terms);
    layout->addLayout(links);
    auto* sources = new QHBoxLayout;
    fetch = new QPushButton{tr("Get source"), body};
    fetch->setObjectName(QStringLiteral("shadertoyFetch"));
    local = new QPushButton{tr("Open JSON export…"), body};
    local->setObjectName(QStringLiteral("shadertoyLocalExport"));
    sources->addWidget(fetch); sources->addWidget(local); layout->addLayout(sources);
    status = label({});
    status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    status->setObjectName(QStringLiteral("shadertoyStatus"));
    sourceText = new QPlainTextEdit{body};
    sourceText->setReadOnly(true);
    sourceText->setObjectName(QStringLiteral("shadertoyOriginalSource"));
    sourceText->setMaximumHeight(120);
    sourceText->setLineWrapMode(QPlainTextEdit::NoWrap);
    sourceText->setAccessibleName(tr("Original shader source and notices"));
    layout->addWidget(sourceText);
    permission = new QLineEdit{body};
    permission->setObjectName(QStringLiteral("shadertoyPermission"));
    permission->setPlaceholderText(tr("License URL or permission reference"));
    permission->setAccessibleName(tr("Permission for local use and conversion"));
    permission->setMaxLength(2048);
    layout->addWidget(permission);
    approved = new QCheckBox{tr("I reviewed the code and have permission\nto save and adapt it for local use."), body};
    approved->setObjectName(QStringLiteral("shadertoyApproved"));
    layout->addWidget(approved);
    reviewed = new Library::DiscoverResultList{body};
    reviewed->setObjectName(QStringLiteral("shadertoyReviewedFile"));
    reviewed->setAccessibleName(tr("Reviewed shader to drag into score"));
    reviewed->setFixedHeight(36);
    reviewed->addItem(tr("Drag reviewed shader into score"));
    reviewed->setCurrentRow(0);
    reviewed->makeMime = [this](const QListWidgetItem&) { return dragMime(*reviewed); };
    layout->addWidget(reviewed);
    save = new QPushButton{tr("Compile and import"), body};
    save->setObjectName(QStringLiteral("importShadertoyShader"));
    reveal = new QPushButton{tr("Show in folder"), body};
    layout->addWidget(save); layout->addWidget(reveal);
    layout->addStretch();

    connect(query, &QLineEdit::textChanged, this, [this] { clearGallery(); });
    connect(&external, &Library::External::Model::changed, this, [this] { clearGallery(); reset(); });
    connect(search, &QPushButton::clicked, this, [this] { findPage(0); });
    connect(query, &QLineEdit::returnPressed, this, [this] { findPage(0); });
    connect(previous, &QPushButton::clicked, this, [this] { findPage(currentPage - 1); });
    connect(next, &QPushButton::clicked, this, [this] { findPage(currentPage + 1); });
    connect(results, &QListWidget::currentRowChanged, this, [this](int row) { selectResult(row); });
    connect(address, &QLineEdit::textChanged, this, [this] {
      results->setCurrentRow(-1);
      reset();
    });
    connect(address, &QLineEdit::returnPressed, this, [this] { loadPreview(); });
    connect(previewButton, &QPushButton::clicked, this, [this] { loadPreview(); });
    con(library, &Library::Settings::Model::RootPathChanged, this, [this] { clearGallery(); reset(); });
    connect(website, &QPushButton::clicked, this, [this] {
      if(!shaderId(page()).isEmpty() && !QDesktopServices::openUrl(page()))
        status->setText(tr("Could not open the shader page."));
    });
    connect(terms, &QPushButton::clicked, this, [this] {
      if(!QDesktopServices::openUrl(QUrl{QStringLiteral("https://www.shadertoy.com/terms")}))
        status->setText(tr("Could not open the terms."));
    });
    connect(fetch, &QPushButton::clicked, this, [this] {
      if(transfer.active()) reset(); else get();
    });
    connect(local, &QPushButton::clicked, this, [this] { chooseLocal(); });
    connect(approved, &QCheckBox::toggled, this, [this] { ++reviewRevision; updateSave(); });
    connect(permission, &QLineEdit::textChanged, this, [this] {
      ++reviewRevision;
      approved->setChecked(false);
      updateSave();
    });
    connect(save, &QPushButton::clicked, this, [this] { saveReview(); });
    connect(reveal, &QPushButton::clicked, this, [this] {
      if(!imported.isEmpty()) QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo{imported}.absolutePath()));
    });
    clearGallery();
    reset();
  }

private:
  QUrl page() const { return QUrl{address->text().trimmed(), QUrl::StrictMode}; }
  QString key() const
  {
    return QString::fromLatin1(external.key(Library::External::Service::Shadertoy));
  }
  void clearGallery()
  {
    gallery.cancel();
    thumbnails.cancel();
    if(results->currentRow() >= 0) address->clear();
    results->clear();
    rows.clear();
    previous->setEnabled(false);
    next->setEnabled(false);
    previous->hide(); next->hide(); results->hide();
    search->setEnabled(!query->text().trimmed().isEmpty() && !key().isEmpty());
    searchStatus->setText(key().isEmpty() ? tr("Paste a shader link, or add a search key in Settings → Library → Shadertoy.") : QString{});
  }
  void findPage(int index)
  {
    clearGallery();
    address->clear();
    if(key().isEmpty())
    {
      searchStatus->setText(tr("For API access, open Settings → Library → Shadertoy."));
      return;
    }
    currentPage = index;
    searchStatus->setText(tr("Searching Shadertoy…"));
    if(!gallery.search(query->text(), index, key(), [this](QByteArray bytes, QString error) {
         previous->setEnabled(currentPage > 0);
         previous->setVisible(currentPage > 0);
         if(!error.isEmpty()) { searchStatus->setText(error); return; }
         const auto found = parseSearch(bytes);
         if(!found.error.isEmpty()) { searchStatus->setText(found.error); return; }
         for(const auto& id : found.ids)
         {
           rows.push_back(Result{QUrl{QStringLiteral("https://www.shadertoy.com/view/") + id}});
           auto* item = new QListWidgetItem{id, results};
           item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
         }
         next->setEnabled(found.hasNext);
         results->setVisible(!rows.isEmpty());
         previous->setVisible(currentPage > 0 || found.hasNext); next->setVisible(!previous->isHidden());
         searchStatus->setText(rows.isEmpty() ? tr("No matching shaders.") : tr("Page %1").arg(currentPage + 1));
         loadMetadata();
         loadThumbnail();
       }))
      searchStatus->setText(tr("Enter search words without path separators."));
  }
  int nextPending(bool Result::*ready) const
  {
    const auto selected = results->currentRow();
    if(selected >= 0 && !(rows[selected].*ready)) return selected;
    for(int i = 0; i < rows.size(); ++i)
      if(!(rows[i].*ready)) return i;
    return -1;
  }
  void loadMetadata()
  {
    const int index = nextPending(&Result::metadataReady);
    if(index < 0) return;
    gallery.start(rows[index].page, key(), [this, index](QByteArray bytes, QString error) {
      auto& entry = rows[index];
      const auto info = QJsonDocument::fromJson(bytes).object().value("Shader").toObject().value("info").toObject();
      const auto title = info.value("name").toString();
      const auto author = info.value("username").toString();
      const auto id = shaderId(entry.page);
      if(error.isEmpty() && info.value("id").toString() == id && !title.trimmed().isEmpty() && !author.trimmed().isEmpty())
      {
        results->item(index)->setText(tr("%1\nBy %2").arg(title, author));
        entry.source = std::move(bytes);
      }
      else
        results->item(index)->setText(tr("%1 (details unavailable)").arg(id));
      entry.metadataReady = true;
      if(results->currentRow() == index && awaitingMetadata) displayMetadata(entry);
      loadMetadata();
    });
  }
  void loadThumbnail()
  {
    const int index = nextPending(&Result::imageReady);
    if(index < 0) return;
    thumbnails.thumbnail(rows[index].page, [this, index](QByteArray bytes, QString) {
      auto& entry = rows[index];
      entry.still = thumbnailImage(std::move(bytes));
      entry.imageReady = true;
      if(!entry.still.isNull()) results->item(index)->setIcon(QIcon{entry.still});
      if(results->currentRow() == index) displayThumbnail(entry);
      loadThumbnail();
    });
  }
  void displayThumbnail(const Result& entry)
  {
    preview->display(entry.still, entry.imageReady ? tr("No still preview available.") : tr("Loading still preview…"));
  }
  void displayMetadata(const Result& entry)
  {
    awaitingMetadata = !entry.metadataReady;
    if(awaitingMetadata) status->setText(tr("Loading shader details…"));
    else if(entry.source.isEmpty()) status->setText(tr("Source unavailable. Retry the item lookup or review a licensed local export."));
    else showReview(entry.source, Origin::OfficialApi);
  }
  void selectResult(int row)
  {
    if(row < 0 || row >= rows.size()) return;
    const auto& entry = rows[row];
    const QSignalBlocker block{address};
    address->setText(entry.page.toString());
    reset();
    displayThumbnail(entry);
    displayMetadata(entry);
    imported = results->item(row)->data(Qt::UserRole).toString();
    reveal->setVisible(!imported.isEmpty());
    updateSave();
  }
  void loadPreview()
  {
    if(shaderId(page()).isEmpty()) return;
    const auto selected = results->currentRow();
    if(selected >= 0 && (!rows[selected].imageReady || !rows[selected].still.isNull()))
    {
      displayThumbnail(rows[selected]);
      return;
    }
    preview->display({}, tr("Loading still preview…"));
    manualPreview.thumbnail(page(), [this](QByteArray bytes, QString) {
      preview->display(thumbnailImage(std::move(bytes)), tr("No still preview available."));
    });
  }
  void reset()
  {
    transfer.cancel();
    ++reviewRevision;
    awaitingMetadata = false;
    manualPreview.cancel();
    preview->display({}, {});
    review = {};
    imported.clear();
    const bool valid = !shaderId(page()).isEmpty();
    for(auto* button : {website, previewButton, fetch, local, terms})
      button->setVisible(valid);
    website->setEnabled(valid);
    previewButton->setEnabled(valid);
    fetch->setEnabled(valid);
    fetch->setText(tr("Get source"));
    local->setEnabled(valid);
    status->setText(!valid && !address->text().isEmpty() ? tr("Use a canonical https://www.shadertoy.com/view/ item link.") : QString{});
    sourceText->clear();
    sourceText->hide();
    permission->clear();
    permission->setEnabled(false);
    permission->hide();
    approved->setChecked(false);
    approved->setEnabled(false);
    approved->hide();
    reveal->hide();
    updateSave();
  }
  void updateSave()
  {
    save->setEnabled(!review.original.isEmpty() && review.blocker.isEmpty()
                     && imported.isEmpty() && approved->isChecked() && !permission->text().trimmed().isEmpty()
                     && !library.getUserLibraryPath().isEmpty());
    save->setVisible(!review.original.isEmpty() && review.blocker.isEmpty() && imported.isEmpty());
    const bool draggable = save->isEnabled() || !imported.isEmpty();
    reviewed->setVisible(draggable);
    auto* handle = reviewed->item(0);
    handle->setFlags(handle->flags().setFlag(Qt::ItemIsDragEnabled, draggable));
    for(int i = 0; i < results->count(); ++i)
    {
      auto* item = results->item(i);
      item->setFlags(item->flags().setFlag(Qt::ItemIsDragEnabled,
          i == results->currentRow() ? draggable : !item->data(Qt::UserRole).toString().isEmpty()));
    }
  }
  QMimeData* dragMime(Library::DiscoverResultList& list)
  {
    if(!imported.isEmpty()) return Library::localFileMime(imported);
    if(!save->isEnabled()) return nullptr;
    return list.defer(QStringLiteral("fs"), [this, rev = reviewRevision](Process::FileDropReady ready) {
      ready(rev == reviewRevision ? saveReview() : QString{});
    });
  }
  QString saveReview()
  {
    if(!save->isEnabled()) return {};
    const auto result = importReviewed(review, permission->text().trimmed(), approved->isChecked(),
                                       library.getUserLibraryPath());
    if(result.path.isEmpty())
    {
      status->setText(result.error);
      return {};
    }
    imported = result.path;
    if(auto* item = results->currentItem()) item->setData(Qt::UserRole, imported);
    status->setText(tr("Imported with source and credit. Drag the shader into score."));
    reveal->show();
    updateSave();
    return imported;
  }
  void showReview(QByteArray bytes, Origin origin)
  {
    review = inspect(page(), std::move(bytes), origin);
    fetch->setText(tr("Get source"));
    local->setEnabled(true);
    QStringList details;
    if(!review.title.isEmpty()) details << tr("%1\nBy %2").arg(review.title, review.creator);
    if(!review.description.isEmpty()) details << review.description;
    details << (review.blocker.isEmpty() ? tr("Review the code and license before importing.") : review.blocker);
    status->setText(details.join('\n'));
    if(!review.code.isEmpty())
    {
      sourceText->setPlainText(review.code);
      sourceText->show();
    }
    permission->setEnabled(review.blocker.isEmpty());
    approved->setEnabled(review.blocker.isEmpty());
    permission->setVisible(review.blocker.isEmpty());
    approved->setVisible(review.blocker.isEmpty());
    updateSave();
  }
  void chooseLocal()
  {
    reset();
    auto* dialog = new QFileDialog{this, tr("Open a licensed Shadertoy export"), {}, tr("Shader JSON (*.json)")};
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setFileMode(QFileDialog::ExistingFile);
    dialog->setOption(QFileDialog::DontUseNativeDialog);
    connect(dialog, &QFileDialog::fileSelected, this, [this, revision = reviewRevision](const QString& path) {
      if(reviewRevision != revision) return;
      const QFileInfo info{path};
      QFile file{path};
      if(!info.isFile() || info.size() > maxSourceBytes || !file.open(QIODevice::ReadOnly))
      {
        status->setText(tr("Select a readable local JSON file of at most 512 KiB."));
        return;
      }
      showReview(file.read(maxSourceBytes + 1), Origin::LocalExport);
    });
    dialog->open();
  }
  void get()
  {
    reset();
    if(!transfer.start(page(), key(),
                       [this](QByteArray bytes, QString error) {
      if(error.isEmpty())
        showReview(std::move(bytes), Origin::OfficialApi);
      else
      {
        reset();
        status->setText(error);
      }
    }))
    {
      status->setText(tr("Add a key in Settings → Library → Shadertoy, or open a licensed JSON export."));
      return;
    }
    fetch->setText(tr("Cancel request"));
    local->setEnabled(false);
    status->setText(tr("Requesting this one shader from the official API…"));
  }
  void hideEvent(QHideEvent* event) override
  {
    ++reviewRevision;
    if(gallery.active() || thumbnails.active()) clearGallery();
    if(transfer.active() || manualPreview.active()) reset();
    QScrollArea::hideEvent(event);
  }
  void dragEnterEvent(QDragEnterEvent* event) override
  {
    if(!linkFromMime(*event->mimeData()).isEmpty()) event->acceptProposedAction();
  }
  void dropEvent(QDropEvent* event) override
  {
    if(const auto url = linkFromMime(*event->mimeData()); !url.isEmpty())
    {
      address->setText(url.toString());
      event->acceptProposedAction();
    }
  }
  const Library::Settings::Model& library;
  const Library::External::Model& external;
  Review review;
  QString imported;
  Fetch transfer;
  Fetch gallery, thumbnails, manualPreview;
  QList<Result> rows;
  int currentPage{};
  quint64 reviewRevision{};
  bool awaitingMetadata{};
  QLineEdit* query{};
  QPushButton *search{}, *previous{}, *next{}, *previewButton{};
  QLabel* searchStatus{};
  Library::DiscoverResultList *results{}, *reviewed{};
  StillPreview* preview{};
  QLineEdit *address{}, *permission{};
  QCheckBox* approved{};
  QPushButton *fetch{}, *website{}, *terms{}, *local{}, *save{}, *reveal{};
  QLabel* status{};
  QPlainTextEdit* sourceText{};
};

bool openDropped(const QMimeData& mime)
{
  const auto url = linkFromMime(mime);
  if(url.isEmpty()) return false;
  const auto& ctx = score::GUIAppContext();
  auto* dialog = new QMessageBox{ctx.mainWindow};
  dialog->setObjectName(QStringLiteral("shadertoyDroppedPage"));
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->setWindowTitle(QObject::tr("Shadertoy source link"));
  dialog->setTextFormat(Qt::PlainText);
  dialog->setText(url.toString());
  dialog->setInformativeText(QObject::tr(
      "A link does not add a filter. Open the shader page or review it in Discover."));
  dialog->setStandardButtons(QMessageBox::Close);
  auto* open = dialog->addButton(QObject::tr("Open item on Shadertoy"), QMessageBox::ActionRole);
  QObject::connect(open, &QPushButton::clicked, dialog, [url] { QDesktopServices::openUrl(url); });
  dialog->show();
  return true;
}
}

QString Source::name() const { return QStringLiteral("Shadertoy"); }
QWidget* makeReviewBrowser(const score::GUIApplicationContext& ctx, QWidget* parent, QNetworkAccessManager* network)
{
  return new ReviewPage{ctx, parent, network};
}
QString Source::description() const
{
  return QObject::tr("Fragment shaders and still previews.");
}
QUrl Source::homepage() const { return QUrl{QStringLiteral("https://www.shadertoy.com/")}; }
QWidget* Source::makeBrowser(const score::GUIApplicationContext& ctx, QWidget* parent) const
{
  return makeReviewBrowser(ctx, parent, nullptr);
}
Library::MediaCredit Source::mediaCreditForFile(const QString& file, const QString& root, std::stop_token stop) const
{
  return mediaCredit(file, root, stop);
}
bool LinkDrop::canDrop(const QMimeData& mime) const noexcept { return !linkFromMime(mime).isEmpty(); }
bool LinkDrop::dragEnter(const Scenario::ScenarioPresenter&, QPointF, const QMimeData& mime) { return canDrop(mime); }
bool LinkDrop::dragMove(const Scenario::ScenarioPresenter&, QPointF, const QMimeData& mime) { return canDrop(mime); }
bool LinkDrop::drop(const Scenario::ScenarioPresenter&, QPointF, const QMimeData& mime) { return openDropped(mime); }
bool IntervalLinkDrop::drop(const score::DocumentContext&, const Scenario::IntervalModel&, QPointF, const QMimeData& mime)
{ return openDropped(mime); }
}
