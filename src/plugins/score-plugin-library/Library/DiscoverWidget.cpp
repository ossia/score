#include "DiscoverWidget.hpp"

#include <Library/ArtworkBookmarks.hpp>
#include <Library/Catalog/ModelBrowser.hpp>
#include <Library/ContentSource.hpp>

#include <score/application/GUIApplicationContext.hpp>

#include <QCoreApplication>
#include <QDesktopServices>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QScrollArea>
#include <QSplitter>
#include <QStackedWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace Library
{
namespace
{
struct Website
{
  const char* name;
  const char* description;
  const char* url;
  const char* searchPrefix{};
  bool artworkBookmarks{};
};
constexpr Website websites[]{
    {"Freesound", QT_TRANSLATE_NOOP("Discover", "Sound recordings and samples"),
     "https://freesound.org/", "https://freesound.org/search/?q="},
    {"Unsplash", QT_TRANSLATE_NOOP("Discover", "Photography"), "https://unsplash.com/",
     "https://unsplash.com/s/photos/"},
    {"Pexels", QT_TRANSLATE_NOOP("Discover", "Stock photos and video"),
     "https://www.pexels.com/", "https://www.pexels.com/search/"},
    {"Shadertoy", QT_TRANSLATE_NOOP("Discover", "Shaders and visual effects"),
     "https://www.shadertoy.com/"},
    {"Objaverse", QT_TRANSLATE_NOOP("Discover", "3D objects and datasets"),
     "https://objaverse.allenai.org/"},
    {"The Last Museum", QT_TRANSLATE_NOOP("Discover", "Museum artworks"),
     "https://lastmuseum.com/", nullptr, true}};

struct Entry final : QListWidgetItem
{
  using QListWidgetItem::QListWidgetItem;
  const Website* site{};
  const ContentSource* source{};
  bool websiteOnly{};
  QWidget* browserPage{};
};

}


DiscoverWidget::DiscoverWidget(const score::GUIApplicationContext& ctx, QWidget* parent)
    : QWidget{parent}
    , m_ctx{ctx}
    , m_list{new QListWidget}
    , m_panels{new QStackedWidget}
    , m_empty{new QLabel{tr("Select a source")}}
    , m_status{new QLabel{this}}
    , m_search{new QLineEdit{this}}
{
  auto* lay = new QVBoxLayout{this};
  m_search->setPlaceholderText(tr("Filter sources"));
  m_search->setClearButtonEnabled(true);
  m_search->setAccessibleName(tr("Filter Discover"));
  auto* tools = new QHBoxLayout;
  tools->addWidget(m_search, 1);
  auto* credits = new QPushButton{tr("Credits…"), this};
  credits->setFlat(true);
  credits->setAccessibleName(tr("Project media credits"));
  credits->setToolTip(tr("Credits for media used in this project"));
  credits->setObjectName(QStringLiteral("discoverProjectCredits"));
  tools->addWidget(credits);
  lay->addLayout(tools);
  m_list->setAccessibleName(tr("Content sources"));
  m_list->setObjectName(QStringLiteral("discoverResults"));
  m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  auto* split = new QSplitter{Qt::Vertical, this};
  split->setObjectName(QStringLiteral("discoverSourceSplitter"));
  split->setChildrenCollapsible(false);
  split->addWidget(m_list);
  split->addWidget(m_panels);
  split->setStretchFactor(1, 1);
  m_panels->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
  m_panels->setMinimumHeight(72);
  m_empty->setAlignment(Qt::AlignCenter);
  m_panels->addWidget(m_empty);
  lay->addWidget(split, 1);
  m_status->setWordWrap(true);
  m_status->setTextFormat(Qt::PlainText);
  m_status->hide();
  lay->addWidget(m_status);
  connect(credits, &QPushButton::clicked, this, &DiscoverWidget::showProjectCredits);

  auto add = [&](QString title, QString keywords) {
    auto* item = new Entry{title, m_list};
    item->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
    const QString searchable = title + QLatin1Char(' ') + keywords;
    item->setData(Qt::UserRole, searchable);
    return item;
  };
  m_catalogEntry = add(tr("Model presets and datasets"),
      tr("offline catalog AI models ONNX Sherpa diffusion pose speech model zoo"));
  const auto websiteHosts = qEnvironmentVariable("SCORE_DISCOVER_WEBSITE_ONLY").split(
      QLatin1Char(','), Qt::SkipEmptyParts);
  const auto websiteOnly = [&websiteHosts](const QUrl& page) {
    return websiteHosts.contains(page.host(), Qt::CaseInsensitive);
  };
  const auto& providers = ctx.interfaces<ContentSourceList>();
  for(const auto& provider : providers)
  {
    const bool disabled = websiteOnly(provider.homepage());
    auto* row = add(provider.name(), provider.description());
    row->source = &provider;
    row->websiteOnly = disabled;
  }
  for(const auto& site : websites)
  {
    const QUrl home{QString::fromLatin1(site.url)};
    if(std::any_of(providers.begin(), providers.end(), [&](const auto& p) {
      return p.homepage() == home;
    }))
      continue;
    auto* row = add(QString::fromLatin1(site.name), QCoreApplication::translate("Discover", site.description));
    row->site = &site;
  }
  m_list->sortItems();
  const int listHeight = m_list->sizeHintForRow(0) * m_list->count() + 2 * m_list->frameWidth();
  split->setSizes({listHeight, 440});
  connect(m_search, &QLineEdit::textChanged, this, &DiscoverWidget::filter);
  connect(m_search, &QLineEdit::returnPressed, this, [this] {
    for(int row = 0; row < m_list->count(); ++row)
      if(!m_list->item(row)->isHidden())
      {
        m_list->setCurrentRow(row);
        m_list->setFocus();
        break;
      }
  });
  connect(m_list, &QListWidget::currentRowChanged, this, &DiscoverWidget::updateSelection);
  m_list->setCurrentRow(-1);
}

void DiscoverWidget::showOverview()
{
  m_search->clear();
  m_search->setFocus();
}

void DiscoverWidget::filter(const QString& text)
{
  int first = -1;
  const auto query = text.trimmed();
  for(int row = 0; row < m_list->count(); ++row)
  {
    auto* item = static_cast<Entry*>(m_list->item(row));
    const bool match
        = item->data(Qt::UserRole).toString().contains(query, Qt::CaseInsensitive);
    item->setHidden(!match);
    if(match && first < 0)
      first = row;
  }
  if(m_list->currentItem() && m_list->currentItem()->isHidden())
    m_list->setCurrentRow(-1);
  m_empty->setText(first < 0 ? tr("No matching sources") : tr("Select a source"));
}

void DiscoverWidget::updateSelection()
{
  m_status->hide();
  auto* entry = static_cast<Entry*>(m_list->currentItem());
  if(!entry) { m_panels->setCurrentWidget(m_empty); return; }
  if(!entry->browserPage)
  {
    if(entry == m_catalogEntry)
    {
      auto* scroll = new QScrollArea{m_panels};
      scroll->setWidgetResizable(true);
      scroll->setFrameShape(QFrame::NoFrame);
      m_catalogBrowser = makeModelBrowser(m_ctx, scroll);
      scroll->setWidget(m_catalogBrowser);
      entry->browserPage = scroll;
    }
    else if(entry->source && !entry->websiteOnly)
      entry->browserPage = entry->source->makeBrowser(m_ctx, m_panels);
    else if(entry->site)
      entry->browserPage = makeWebsitePanel(QUrl{QString::fromLatin1(entry->site->url)},
          entry->site->searchPrefix, entry->site->artworkBookmarks);
    else
      entry->browserPage = makeWebsitePanel(entry->source->homepage(), nullptr, false);
    m_panels->addWidget(entry->browserPage);
  }
  m_panels->setCurrentWidget(entry->browserPage);
}

QWidget* DiscoverWidget::makeWebsitePanel(const QUrl& homepage, const char* searchPrefix, bool bookmarks)
{
  auto* page = new QWidget{m_panels};
  auto* layout = new QVBoxLayout{page};
  layout->setContentsMargins(0, 0, 0, 0);
  if(static_cast<Entry*>(m_list->currentItem())->websiteOnly)
    layout->addWidget(new QLabel{tr("Website only"), page});
  QLineEdit* query{};
  if(searchPrefix)
  {
    query = new QLineEdit{page};
    query->setClearButtonEnabled(true);
    const auto prompt = tr("Search %1").arg(m_list->currentItem()->text());
    query->setPlaceholderText(prompt);
    query->setAccessibleName(prompt);
    layout->addWidget(query);
  }
  auto* open = new QPushButton{tr("Open website"), page};
  open->setObjectName(QStringLiteral("browseDiscoverSelection"));
  layout->addWidget(open, 0, Qt::AlignLeft);
  if(bookmarks) layout->addWidget(makeArtworkBookmarks(page));
  layout->addStretch();
  connect(open, &QPushButton::clicked, page, [this, homepage, searchPrefix, query] {
    const auto term = query ? query->text().trimmed() : QString{};
    QUrl url = homepage;
    if(!term.isEmpty())
    {
      const QByteArray encoded = QByteArrayView{searchPrefix} + QUrl::toPercentEncoding(term);
      url = QUrl::fromEncoded(encoded);
    }
    if(!QDesktopServices::openUrl(url))
    {
      m_status->setText(tr("Could not open the website."));
      m_status->show();
    }
  });
  if(query) connect(query, &QLineEdit::returnPressed, open, &QPushButton::click);
  return page;
}

void DiscoverWidget::showCatalog(const QString& factory, const QString& effect)
{
  m_search->clear();
  m_list->setCurrentItem(m_catalogEntry);
  m_catalogBrowser->setProperty("discoverEffectFilter", effect);
  m_catalogBrowser->setProperty("discoverFactoryFilter", factory);
}

}
