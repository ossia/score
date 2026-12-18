#include <Freesound/Browser.hpp>
#include <Freesound/Audition.hpp>
#include <Freesound/ClientPreferences.hpp>
#include <Audio/AudioApplicationPlugin.hpp>
#include <Audio/AudioPreviewExecutor.hpp>
#include <ossia/audio/audio_engine.hpp>

#include <Library/DiscoverResultList.hpp>
#include <Library/LibrarySettings.hpp>
#include <Library/SaveMediaCredits.hpp>

#include <score/application/GUIApplicationContext.hpp>

#include <QBuffer>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QHideEvent>
#include <QImageReader>
#include <QPixmap>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMimeData>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QTemporaryDir>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrentRun>

#include <initializer_list>
#include <utility>

namespace Freesound
{
namespace
{
QLabel* label(QWidget* parent)
{
  auto* l = new QLabel{parent};
  l->setTextFormat(Qt::PlainText);
  l->setWordWrap(true);
  l->setTextInteractionFlags(Qt::TextSelectableByMouse);
  return l;
}

QString rowTitle(const Sound& s)
{
  const auto license = Catalog::licenseName(s.license);
  return QObject::tr("%1\n%2 (%3)")
      .arg(
          s.name, s.username,
          license.isEmpty() ? QObject::tr("Unrecognized license") : license);
}

qint64 soundLink(const QString& text, QUrl* itemPage = nullptr)
{
  QUrl url;
  if(text.startsWith(u"/s/") || text.startsWith(u"/people/"))
    url = QUrl{QStringLiteral("https://freesound.org") + text, QUrl::StrictMode};
  else
  {
    static const QRegularExpression linkLike{
        QStringLiteral(
            R"((?:^[a-z][a-z0-9+.-]*:|^/|\\\\|://|\bwww\.|\b(?:[a-z0-9-]+\.)+[a-z]{2,}/))"),
        QRegularExpression::CaseInsensitiveOption};
    if(!text.contains(linkLike))
      return 0;
    url = QUrl{text, QUrl::StrictMode};
  }
  const qint64 id = Catalog::soundIdFromUrl(url);
  if(id > 0 && itemPage)
    *itemPage = std::move(url);
  return id > 0 ? id : -1;
}

QString invalidLink()
{
  return QObject::tr("Enter search terms or paste an HTTPS sound page from Freesound.");
}

constexpr qint64 maxWaveformBytes = 256 * 1024;

QImage decodeWaveform(QByteArray bytes)
{
  QBuffer data{&bytes};
  data.open(QIODevice::ReadOnly);
  QImageReader reader{&data, "png"};
  reader.setAutoDetectImageFormat(false);
  const QSize size = reader.size();
  if(size.isEmpty() || size.width() > 2048 || size.height() > 512)
    return {};
  auto image = reader.read();
  if(!image.isNull() && (image.width() > 320 || image.height() > 80))
    return image.scaled(320, 80, Qt::KeepAspectRatio, Qt::SmoothTransformation);
  return image;
}

struct LocalFile
{
  QString path, canonical;
  qint64 size{};
  QDateTime modified;

  static LocalFile inspect(const Sound& s, const QString& root, std::stop_token stop)
  {
    const QString path = Original::installedPath(s, root, stop);
    if(path.isEmpty())
      return {};
    const QFileInfo info{path};
    return {path, info.canonicalFilePath(), info.size(), info.lastModified()};
  }

  bool current() const
  {
    if(canonical.isEmpty())
      return false;
    const QFileInfo info{path};
    return info.isFile() && !info.isSymLink() && info.size() == size
           && info.lastModified() == modified && info.canonicalFilePath() == canonical;
  }
};
}

class Results final : public Library::DiscoverResultList
{
public:
  Page page;
  QString root;
  bool checking{};

  Results(QWidget* parent, std::function<void()> changed)
      : Library::DiscoverResultList{parent}
  {
    setSelectionMode(QAbstractItemView::ExtendedSelection);
    setUniformItemSizes(true);
    setSpacing(2);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    setTextElideMode(Qt::ElideRight);
    connect(
        &m_lookup, &QFutureWatcher<LocalFile>::finished, this,
        [this, changed = std::move(changed)] {
      m_running = false;
      if(m_revision != m_started)
      {
        startLookup();
        return;
      }
      m_local = m_lookup.result();
      checking = false;
      changed();
    });
  }

  ~Results() override
  {
    m_stop.request_stop();
    if(m_running)
      m_lookup.waitForFinished();
  }

  QSize sizeHint() const override
  {
    auto size = QListWidget::sizeHint();
    if(count())
      size.setHeight(2 * frameWidth() + count() * (sizeHintForRow(0) + 2 * spacing()));
    return size;
  }

  int selectedRow() const
  {
    const auto ranges = selectionModel()->selection();
    if(ranges.size() != 1 || ranges.front().top() != ranges.front().bottom())
      return -1;
    return ranges.front().top();
  }

  const Sound* selected() const
  {
    const int i = selectedRow();
    return i >= 0 && i < page.sounds.size() ? &page.sounds[i] : nullptr;
  }

  void lookup(bool visible = true)
  {
    ++m_revision;
    m_stop.request_stop();
    m_local = {};
    checking = visible && selected() && !root.isEmpty();
    if(!m_running)
      startLookup();
  }

  QString installed() const { return m_local.current() ? m_local.path : QString{}; }

  quint64 revision() const { return m_revision; }
private:
  void startLookup()
  {
    if(!checking)
      return;
    const auto* s = selected();
    if(!s)
      return;
    m_running = true;
    m_started = m_revision;
    m_stop = std::stop_source{};
    m_lookup.setFuture(
        QtConcurrent::run(&LocalFile::inspect, *s, root, m_stop.get_token()));
  }


  QFutureWatcher<LocalFile> m_lookup;
  std::stop_source m_stop{std::nostopstate};
  LocalFile m_local;
  quint64 m_revision{}, m_started{};
  bool m_running{};
};

class Preview final : public QObject
{
public:
  Preview(
      QNetworkAccessManager& network, Audio::ApplicationPlugin& audio, QObject* parent,
      std::function<void(QString)> done)
      : QObject{parent}
      , m_dir{std::make_shared<QTemporaryDir>()}
      , m_file{m_dir->filePath(QStringLiteral("preview.ogg"))}
      , m_audio{audio}
      , m_network{network}
      , m_done{std::move(done)}
  {
    m_deadline.setSingleShot(true);
    connect(&audio, &Audio::ApplicationPlugin::engineAboutToChange, this, [this] {
      finish(tr("Preview stopped: score’s audio output changed."));
    });
    connect(&m_deadline, &QTimer::timeout, this, [this] {
      if(m_queued)
      {
        m_queued = false;
        finish(tr("Preview finished."));
      }
      else
        finish(tr("Preview timed out. Try again."));
    });
  }

  void start(const QUrl& url, std::function<void()> playing)
  {
    if(!m_audio.audio || !m_audio.audio->running()
       || m_audio.audio->effective_outputs < 2)
      return finish(
          tr("Open a score with a running stereo audio output to preview sounds."));
    if(!m_dir->isValid() || !m_file.open(QIODevice::ReadWrite))
      return finish(tr("Could not create a temporary preview file."));
    QNetworkRequest req{url};
    req.setAttribute(
        QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    req.setAttribute(
        QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(
        QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(
        QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    req.setRawHeader("Accept", "audio/ogg, application/ogg");
    m_reply = m_network.get(req);
    m_reply->setReadBufferSize(64 * 1024);
    connect(m_reply, &QNetworkReply::metaDataChanged, this, [this] {
      if(m_reply->header(QNetworkRequest::ContentLengthHeader).toLongLong() > MaxBytes)
        finish(tr("Preview exceeds the 8 MiB audition limit."));
    });
    connect(m_reply, &QIODevice::readyRead, this, [this] { readAvailable(); });
    connect(
        m_reply, &QNetworkReply::finished, this, [this, playing = std::move(playing)] {
      if(m_reply->error() != QNetworkReply::NoError
         || m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200)
        return finish(tr(
            "Could not fetch this preview. Try again or open the sound on Freesound."));
      if(!readAvailable())
        return;
      m_reply->disconnect(this);
      m_reply->deleteLater();
      m_reply = nullptr;
      if(!m_file.flush() || !m_file.seek(0))
        return finish(tr("Could not read the temporary preview."));
      const QByteArray header = m_file.read(512);
      const qsizetype first = header.size() >= 27 ? 27 + quint8(header[26]) : 0;
      if(!first || !QByteArrayView{header}.startsWith(QByteArrayView{"OggS\0", 5})
         || header.size() < first + 8
         || !(
             QByteArrayView{header}.sliced(first).startsWith("\x01vorbis")
             || QByteArrayView{header}.sliced(first).startsWith("OpusHead")))
        return finish(tr("The preview is not a supported Ogg audio stream."));
      const auto rate = m_audio.audio->effective_sample_rate;
      m_file.close();
      auto* watcher = new QFutureWatcher<ossia::audio_handle>{this};
      connect(
          watcher, &QFutureWatcherBase::finished, this, [this, watcher, rate, playing] {
        if(!m_done)
          return;
        auto sound = watcher->result();
        if(!sound || !m_audio.audio || !m_audio.audio->running()
           || rate != m_audio.audio->effective_sample_rate)
          return finish(
              tr("Could not audition this recording through score’s audio output."));
        const auto frames = sound->data.front().size();
        const auto channels = static_cast<int>(sound->data.size());
        Audio::AudioPreviewExecutor::instance().queue.enqueue(
            {std::move(sound), channels, rate});
        m_queued = true;
        playing();
        m_deadline.start(
            static_cast<int>((1000LL * frames + rate - 1) / rate) + 1
            + (1000 * m_audio.audio->effective_buffer_size / rate));
      });
      watcher->setFuture(
          QtConcurrent::run([dir = m_dir, stop = m_stop.get_token(), rate] {
        return decodeAudition(dir->filePath(QStringLiteral("preview.ogg")), rate, stop);
      }));
    });
    m_deadline.start(20'000);
  }

  void stop()
  {
    m_done = {};
    m_deadline.stop();
    if(m_reply)
    {
      m_reply->disconnect(this);
      m_reply->abort();
      m_reply->deleteLater();
      m_reply = nullptr;
    }
    m_stop.request_stop();
    if(std::exchange(m_queued, false))
      Audio::AudioPreviewExecutor::instance().queue.enqueue({});
  }

private:
  void finish(const QString& text)
  {
    if(auto done = std::move(m_done))
      done(text);
  }

  bool readAvailable()
  {
    char buf[32 * 1024];
    while(m_reply->bytesAvailable() > 0)
    {
      const auto n = m_reply->read(buf, sizeof(buf));
      if(n <= 0 || n > MaxBytes - m_file.pos() || m_file.write(buf, n) != n)
      {
        finish(
            tr("Preview exceeded the 8 MiB limit or could not be saved temporarily."));
        return false;
      }
    }
    return true;
  }

  static constexpr qint64 MaxBytes = 8 * 1024 * 1024;
  std::shared_ptr<QTemporaryDir> m_dir;
  QFile m_file;
  Audio::ApplicationPlugin& m_audio;
  QNetworkAccessManager& m_network;
  QNetworkReply* m_reply{};
  std::stop_source m_stop;
  bool m_queued{};
  QTimer m_deadline;
  std::function<void(QString)> m_done;
};

Browser::Browser(
    const score::GUIApplicationContext& ctx, QWidget* parent,
    QNetworkAccessManager* transport)
    : QWidget{parent}
    , m_library{ctx.settings<Library::Settings::Model>()}
    , m_network{transport ? *transport : *new QNetworkAccessManager{this}}
    , m_auth{this, transport}
    , m_catalog{this, &m_network}
    , m_original{this, &m_network}
{
  observeAccount(m_auth);
  auto* outer = new QVBoxLayout{this};
  outer->setContentsMargins(0, 0, 0, 0);
  auto* scroll = new QScrollArea{this};
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setWidgetResizable(true);
  outer->addWidget(scroll);
  auto* content = new QWidget{scroll};
  auto* layout = new QVBoxLayout{content};
  layout->setContentsMargins(2, 2, 2, 2);
  scroll->setWidget(content);

  m_account = label(content);
  m_connect = new QPushButton{content};
  m_query = new QLineEdit{content};
  m_query->setPlaceholderText(tr("Search sounds or paste a link"));
  m_query->setAccessibleName(tr("Freesound search query"));
  m_query->setToolTip(tr("Enter search terms or paste a Freesound sound page URL."));
  m_query->setClearButtonEnabled(true);
  m_query->setMaxLength(256);
  m_license = new QComboBox{content};
  m_license->setAccessibleName(tr("Filter by license"));
  m_license->addItem(tr("All licenses"), QString{});
  for(const char* name : {"CC0", "CC BY", "CC BY-NC"})
    m_license->addItem(QString::fromLatin1(name), QString::fromLatin1(name));
  m_type = new QComboBox{content};
  m_type->setAccessibleName(tr("Filter by original file type"));
  m_type->addItem(tr("All file types"), QString{});
  for(QStringView type : fileTypes)
  {
    const auto value = type.toString();
    m_type->addItem(value.toUpper(), value);
  }
  const auto duration = [&](const QString& name, const QString& prefix) {
    auto* spin = new QDoubleSpinBox{content};
    spin->setAccessibleName(name);
    spin->setRange(0., 86400.);
    spin->setDecimals(3);
    spin->setSpecialValueText(name);
    spin->setPrefix(prefix);
    spin->setSuffix(tr(" s"));
    return spin;
  };
  m_minDuration = duration(tr("No minimum"), tr("Min: "));
  m_maxDuration = duration(tr("No maximum"), tr("Max: "));
  m_minDuration->setAccessibleName(tr("Minimum duration in seconds"));
  m_maxDuration->setAccessibleName(tr("Maximum duration in seconds"));
  m_sort = new QComboBox{content};
  m_sort->setAccessibleName(tr("Sort results"));
  m_sort->addItem(tr("Relevance"), QStringLiteral("score"));
  m_sort->addItem(tr("Newest"), QStringLiteral("created_desc"));
  m_sort->addItem(tr("Most downloaded"), QStringLiteral("downloads_desc"));
  m_sort->addItem(tr("Highest rated"), QStringLiteral("rating_desc"));
  m_sort->addItem(tr("Shortest"), QStringLiteral("duration_asc"));
  m_sort->addItem(tr("Longest"), QStringLiteral("duration_desc"));
  m_search = new QPushButton{tr("Search"), content};
  m_web = new QPushButton{tr("Open website"), content};
  m_web->setToolTip(tr("Open this search or sound page in your web browser."));
  m_results = new Results{content, [this] { refresh(); }};
  m_results->root = m_library.getUserLibraryPath();
  m_results->makeMime = [this](const QListWidgetItem&) -> QMimeData* {
    const Sound* s = m_results->selected();
    if(!s)
      return nullptr;
    if(auto local = m_results->installed(); !local.isEmpty())
      return Library::localFileMime(local);
    if(!mayAcquire(*s))
      return nullptr;
    return m_results->defer(s->type, [this, rev = m_results->revision(),
                                      gen = m_generation](Process::FileDropReady ready) {
      const Sound* selected = m_results->selected();
      if(rev != m_results->revision() || gen != m_generation || !selected
         || !mayAcquire(*selected))
        return ready({});
      getOriginal(std::move(ready));
    });
  };
  m_results->setAccessibleName(tr("Freesound results"));
  m_prev = new QPushButton{tr("Previous"), content};
  m_next = new QPushButton{tr("Next"), content};
  m_page = label(content);
  m_details = label(content);
  m_showWaveform = new QPushButton{tr("Show waveform"), content};
  m_showWaveform->setToolTip(tr("View the waveform without saving it."));
  m_waveform = new QLabel{content};
  m_waveform->setAlignment(Qt::AlignCenter);
  m_waveform->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  m_waveform->setAccessibleName(tr("Waveform of the selected Freesound recording"));
  m_waveform->hide();
  m_nc = new QCheckBox{tr("My use is noncommercial"), content};
  m_listen = new QPushButton{content};
  m_get = new QPushButton{content};
  m_source = new QPushButton{tr("Sound page"), content};
  m_licenseLink = new QPushButton{tr("Read license"), content};
  m_credits = new QPushButton{tr("Save credits…"), content};
  m_status = label(content);
  m_cancel = new QPushButton{tr("Cancel"), content};
  auto* terms = new QLabel{content};
  terms->setWordWrap(true);
  terms->setTextFormat(Qt::RichText);
  terms->setTextInteractionFlags(Qt::TextBrowserInteraction);
  terms->setOpenExternalLinks(true);
  terms->setText(
      tr("Commercial API use needs separate permission. "
         "<a href=\"https://freesound.org/help/tos_api/\">Freesound API terms</a>"));

  m_connect->setObjectName(QStringLiteral("freesoundConnect"));
  m_account->setObjectName(QStringLiteral("freesoundAccountStatus"));
  m_details->setObjectName(QStringLiteral("freesoundDetails"));
  m_source->setObjectName(QStringLiteral("freesoundSoundPage"));
  m_licenseLink->setObjectName(QStringLiteral("freesoundLicenseLink"));
  m_query->setObjectName(QStringLiteral("freesoundQuery"));
  m_license->setObjectName(QStringLiteral("freesoundLicenseFilter"));
  m_type->setObjectName(QStringLiteral("freesoundTypeFilter"));
  m_minDuration->setObjectName(QStringLiteral("freesoundMinDuration"));
  m_maxDuration->setObjectName(QStringLiteral("freesoundMaxDuration"));
  m_showWaveform->setObjectName(QStringLiteral("freesoundShowWaveform"));
  m_waveform->setObjectName(QStringLiteral("freesoundWaveform"));
  m_sort->setObjectName(QStringLiteral("freesoundSort"));
  m_search->setObjectName(QStringLiteral("freesoundSearch"));
  m_web->setObjectName(QStringLiteral("freesoundWebsite"));
  m_results->setObjectName(QStringLiteral("freesoundResults"));
  m_prev->setObjectName(QStringLiteral("freesoundPrevious"));
  m_next->setObjectName(QStringLiteral("freesoundNext"));
  m_nc->setObjectName(QStringLiteral("freesoundNC"));
  m_listen->setObjectName(QStringLiteral("freesoundListen"));
  m_get->setObjectName(QStringLiteral("freesoundGet"));
  m_credits->setObjectName(QStringLiteral("freesoundSaveCredits"));
  m_status->setObjectName(QStringLiteral("freesoundStatus"));
  m_cancel->setObjectName(QStringLiteral("freesoundCancel"));

  const auto disclosure = [&](const QString& text, const QString& name) {
    auto* button = new QPushButton{text, content};
    button->setObjectName(name);
    button->setCheckable(true);
    connect(button, &QPushButton::toggled, this, &Browser::refresh);
    return button;
  };
  m_filters = disclosure(tr("Filters"), QStringLiteral("freesoundFilters"));
  m_accountOptions = disclosure(tr("Account"), QStringLiteral("freesoundAccountOptions"));
  m_links = disclosure(tr("Links and credits"), QStringLiteral("freesoundLinks"));
  const auto row = [&](std::initializer_list<QWidget*> widgets) {
    auto* line = new QHBoxLayout;
    for(auto* w : widgets)
      line->addWidget(w);
    layout->addLayout(line);
  };
  m_query->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  row({m_query, m_search});
  row({m_filters, m_accountOptions});
  m_filterFields = new QWidget{content};
  auto* fields = new QGridLayout{m_filterFields};
  fields->setContentsMargins(0, 0, 0, 0);
  fields->addWidget(m_license, 0, 0);
  fields->addWidget(m_type, 0, 1);
  fields->addWidget(m_minDuration, 1, 0);
  fields->addWidget(m_maxDuration, 1, 1);
  fields->addWidget(m_sort, 2, 0, 1, 2);
  layout->addWidget(m_filterFields);
  layout->addWidget(m_account);
  row({m_connect, m_web});
  layout->addWidget(m_results);
  row({m_prev, m_page, m_next});
  layout->addWidget(m_details);
  layout->addWidget(m_nc);
  row({m_listen, m_get});
  row({m_showWaveform, m_links});
  layout->addWidget(m_waveform);
  row({m_source, m_licenseLink, m_credits});
  layout->addWidget(m_status);
  layout->addWidget(m_cancel);
  layout->addWidget(terms);
  layout->addStretch();

  connect(m_connect, &QPushButton::clicked, this, &Browser::accountAction);
  connect(&m_auth, &Auth::changed, this, &Browser::accountChanged);
  connect(m_query, &QLineEdit::textChanged, this, &Browser::queryChanged);
  connect(m_license, &QComboBox::currentIndexChanged, this, &Browser::queryChanged);
  connect(m_type, &QComboBox::currentIndexChanged, this, &Browser::queryChanged);
  connect(m_minDuration, &QDoubleSpinBox::valueChanged, this, &Browser::queryChanged);
  connect(m_maxDuration, &QDoubleSpinBox::valueChanged, this, &Browser::queryChanged);
  connect(m_sort, &QComboBox::currentIndexChanged, this, &Browser::queryChanged);
  connect(m_query, &QLineEdit::returnPressed, this, [this] {
    if(m_auth.connected())
      search(1);
    else
      openWebsite();
  });
  connect(m_search, &QPushButton::clicked, this, [this] { search(1); });
  connect(m_web, &QPushButton::clicked, this, &Browser::openWebsite);
  connect(m_prev, &QPushButton::clicked, this, [this] { search(m_pageNumber - 1); });
  connect(m_next, &QPushButton::clicked, this, [this] { search(m_pageNumber + 1); });
  connect(
      m_results, &QListWidget::itemSelectionChanged, this, &Browser::selectionChanged);
  connect(m_nc, &QCheckBox::clicked, this, [this](bool checked) {
    if(!checked)
    {
      if(m_job == Job::Waveform || m_job == Job::Resolve || m_job == Job::Download)
      {
        cancel();
        return finish({});
      }
      clearWaveform();
    }
    refresh();
  });
  connect(m_showWaveform, &QPushButton::clicked, this, &Browser::showWaveform);
  connect(m_listen, &QPushButton::clicked, this, &Browser::listen);
  connect(m_get, &QPushButton::clicked, this, [this] { getOriginal(); });
  connect(m_cancel, &QPushButton::clicked, this, [this] {
    cancel();
    finish(tr("Cancelled."));
  });
  connect(m_source, &QPushButton::clicked, this, [this] {
    const auto* s = m_results->selected();
    if(s && !s->page.isEmpty() && !QDesktopServices::openUrl(s->page))
      finish(tr("Could not open the sound page."));
  });
  connect(m_licenseLink, &QPushButton::clicked, this, [this] {
    const auto* s = m_results->selected();
    if(s && !Catalog::licenseName(s->license).isEmpty()
       && !QDesktopServices::openUrl(s->license))
      finish(tr("Could not open the license."));
  });
  connect(m_credits, &QPushButton::clicked, this, &Browser::exportCredits);
  connect(&m_library, &Library::Settings::Model::RootPathChanged, this, [this] {
    cancel();
    m_results->root = m_library.getUserLibraryPath();
    selectionChanged();
    finish(tr("User Library changed. Showing files in the new location."));
  });
  accountChanged();
}

Browser::~Browser()
{
  m_auth.disconnect(this);
  m_results->disconnect(this);
  cancel();
}

void Browser::hideEvent(QHideEvent* e)
{
  m_results->lookup(false);
  if(m_job != Job::None || m_preview)
  {
    cancel();
    finish(tr("Cancelled."));
  }
  else
    clearWaveform();
  QWidget::hideEvent(e);
}

void Browser::showEvent(QShowEvent* e)
{
  QWidget::showEvent(e);
  m_results->lookup();
  refresh();
}

void Browser::refresh()
{
  const bool connected = m_auth.connected();
  const bool idle = m_job == Job::None;
  const bool accountOpen = !connected || m_accountOptions->isChecked();
  m_accountOptions->setVisible(connected);
  m_account->setVisible(accountOpen);
  m_account->setText(
      !connected ? tr("Search the website without an account. Connect to preview and import sounds here.")
      : m_auth.persistent() ? tr("Connected. Sign-in saved in your system credential store.")
                            : tr("Connected for this session only."));
  m_connect->setText(connected ? tr("Disconnect") : tr("Connect…"));
  m_connect->setVisible(accountOpen);
  m_web->setVisible(accountOpen);
  m_connect->setEnabled(connected || idle);
  m_search->setVisible(connected);
  const bool textSearch = connected && soundLink(m_query->text().trimmed()) == 0;
  m_filters->setVisible(textSearch);
  const int activeFilters = (m_license->currentIndex() != 0) + (m_type->currentIndex() != 0)
                            + (m_minDuration->value() > 0) + (m_maxDuration->value() > 0)
                            + (m_sort->currentIndex() != 0);
  m_filters->setText(activeFilters ? tr("Filters (%1)").arg(activeFilters) : tr("Filters"));
  m_filterFields->setVisible(textSearch && m_filters->isChecked());
  m_search->setEnabled(idle);
  m_cancel->setVisible(!idle);
  m_status->setVisible(!m_status->text().isEmpty());
  const bool havePage = m_pageNumber > 0;
  m_results->setVisible(havePage && !m_results->page.sounds.isEmpty());
  const bool paging = connected && havePage && (m_pageNumber > 1 || m_results->page.more);
  m_prev->setVisible(paging);
  m_next->setVisible(paging);
  m_prev->setEnabled(idle && m_pageNumber > 1);
  m_next->setEnabled(idle && m_results->page.more);
  m_page->setVisible(paging);
  m_page->setText(tr("Page %1").arg(m_pageNumber));
  m_page->setAlignment(Qt::AlignCenter);

  const Sound* s = m_results->selected();
  const bool hasSelection = m_results->selectionModel()->hasSelection();
  m_links->setVisible(s != nullptr);
  const bool linksOpen = s && m_links->isChecked();
  m_credits->setVisible(hasSelection && (!s || linksOpen));
  m_source->setVisible(linksOpen);
  m_licenseLink->setVisible(linksOpen);
  m_listen->setVisible(s != nullptr);
  m_get->setVisible(s != nullptr);
  m_details->setVisible(hasSelection);
  const QString license = s ? Catalog::licenseName(s->license) : QString{};
  const bool nc = license.startsWith(QLatin1StringView{"CC BY-NC"});
  m_nc->setVisible(nc && connected);
  m_showWaveform->setVisible(connected && s && !s->waveform.isEmpty());
  m_showWaveform->setEnabled(
      idle && connected && s && Catalog::mayShowWaveform(*s, m_nc->isChecked()));
  if(!s)
  {
    m_details->setText(hasSelection ? tr("Save credits for all selected sounds.") : QString{});
    return;
  }
  const bool local = !m_results->installed().isEmpty();
  const bool allowed = Catalog::mayImport(*s);
  QString details = tr("%1, %2 s, %3\n%4")
                        .arg(s->type.toUpper(), QLocale().toString(s->duration, 'f', 1),
                             QLocale().formattedDataSize(s->size),
                             license.isEmpty() ? tr("Unknown license") : license);
  if(nc)
    details += tr(": Credit %1. Noncommercial use only.").arg(s->username);
  else if(license.startsWith(QLatin1StringView{"CC BY"}))
    details += tr(": Credit %1.").arg(s->username);
  if(local)
    details += tr("\nIn your User Library. Drag into your score.");
  else if(mayAcquire(*s))
    details += tr("\nDrag into your score to import the original.");
  else if(nc && connected && allowed && !m_nc->isChecked())
    details += tr("\nConfirm your use for the waveform or original.");
  else if(!allowed)
    details += tr("\nCannot import this original. Check the rights and file details on its sound page.");
  m_details->setText(details);
  m_source->setEnabled(idle && !s->page.isEmpty());
  m_licenseLink->setEnabled(idle && !license.isEmpty());
  m_listen->setText(m_preview ? tr("Stop preview") : tr("Play preview"));
  m_listen->setToolTip(tr("Play the lossy Ogg preview for up to 30 seconds without importing it."));
  m_listen->setEnabled(idle && connected && !s->preview.isEmpty() && !license.isEmpty());
  m_get->setText(
      local                 ? tr("Show in folder")
      : m_results->checking ? tr("Checking library…")
                            : tr("Get original"));
  const bool canAcquire = mayAcquire(*s);
  m_get->setEnabled((idle && local) || canAcquire);
  auto* it = m_results->item(m_results->selectedRow());
  it->setFlags(it->flags().setFlag(Qt::ItemIsDragEnabled, local || canAcquire));
}

void Browser::cancel()
{
  ++m_generation;
  const auto job = std::exchange(m_job, Job::None);
  stopPreview();
  clearWaveform();
  m_catalog.cancel();
  m_original.cancel();
  if(job != Job::None)
    m_auth.cancel();
  if(auto ready = std::exchange(m_dropReady, {}))
    ready({});
}

void Browser::finish(const QString& message, QString original)
{
  m_job = Job::None;
  m_status->setText(message);
  refresh();
  if(auto ready = std::exchange(m_dropReady, {}))
    ready(std::move(original));
}

void Browser::queryChanged()
{
  cancel();
  showPage({}, 0);
  finish({});
}

void Browser::accountChanged()
{
  const bool connected = m_auth.connected();
  if(std::exchange(m_connected, connected) && !connected)
  {
    cancel();
    m_nc->setChecked(false);
    m_status->setText(
        tr("Disconnected. Imported originals remain in your User Library."));
  }
  refresh();
}

void Browser::accountAction()
{
  cancel();
  if(m_auth.connected())
  {
    m_auth.logout();
    accountChanged();
    return;
  }
  if(m_auth.clientId().isEmpty())
    return finish(tr("Add a public client ID in Settings → Library → Freesound."));
  m_job = Job::Login;
  m_status->setText(tr("Complete sign-in in your web browser."));
  refresh();
  m_auth.login([this, gen = m_generation](QString error) {
    if(gen != m_generation)
      return;
    if(!error.isEmpty())
      return finish(error);
    finish(
        Auth::hasLegacyCredentials()
            ? tr("Signed in. To remove old saved credentials, open Settings → Library → Freesound.")
            : tr("Signed in."));
  });
}


void Browser::openWebsite()
{
  const auto text = m_query->text().trimmed();
  const auto id = soundLink(text);
  if(id < 0)
  {
    m_status->setText(invalidLink());
    refresh();
    return;
  }
  QUrl url{QStringLiteral("https://freesound.org/")};
  if(id > 0)
    url.setPath(QStringLiteral("/s/%1/").arg(id));
  else if(!text.isEmpty())
  {
    const QByteArray encoded
        = "https://freesound.org/search/?q=" + QUrl::toPercentEncoding(text);
    url = QUrl::fromEncoded(encoded);
  }
  if(!QDesktopServices::openUrl(url))
  {
    m_status->setText(tr("Could not open Freesound in your web browser."));
    refresh();
  }
}

void Browser::search(int number)
{
  if(!m_auth.connected() || number < 1)
    return;
  cancel();
  const auto query = m_query->text().trimmed();
  QUrl itemPage;
  const auto id = soundLink(query, &itemPage);
  if(id < 0)
    return finish(invalidLink());
  const auto gen = m_generation;
  m_job = Job::Search;
  m_status->setText(
      id ? tr("Looking up this Freesound sound…") : tr("Searching Freesound…"));
  refresh();
  m_auth.token([this, gen, number, id, query, itemPage](QByteArray access, QString error) {
    if(gen != m_generation)
      return;
    if(!error.isEmpty())
      return finish(error);
    auto done = [this, gen, number](Page page, QString err) {
      if(gen != m_generation)
        return;
      if(!err.isEmpty())
        return finish(err);
      const bool empty = page.sounds.isEmpty();
      m_job = Job::None;
      showPage(std::move(page), number);
      finish(empty ? tr("No matches. Try another query or filter.") : QString{});
    };
    if(id > 0)
    {
      m_catalog.resolve(std::move(access), id, [done, itemPage](Sound s, QString err) {
        if(err.isEmpty() && !Catalog::matchesSoundUrl(itemPage, s))
          err = tr("The sound returned by Freesound does not match this item URL.");
        Page page;
        if(err.isEmpty())
          page.sounds.push_back(std::move(s));
        done(std::move(page), std::move(err));
      });
    }
    else
    {
      m_catalog.search(
          std::move(access), query,
          {m_license->currentData().toString(), m_type->currentData().toString(),
           qRound(m_minDuration->value() * 1000), qRound(m_maxDuration->value() * 1000)},
          m_sort->currentData().toString(), number, std::move(done));
    }
  });
}

void Browser::showPage(Page page, int number)
{
  {
    QSignalBlocker block{m_results};
    m_results->clear();
    m_results->page = std::move(page);
    for(const Sound& s : std::as_const(m_results->page.sounds))
    {
      auto* item = new QListWidgetItem{rowTitle(s), m_results};
      item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    }
    m_pageNumber = number;
    if(m_results->count())
      m_results->setCurrentRow(0);
  }
  m_results->updateGeometry();
  selectionChanged();
}

void Browser::selectionChanged()
{
  if(m_job == Job::Resolve || m_job == Job::Download || m_job == Job::Search
     || m_job == Job::Waveform)
    cancel();
  else
  {
    stopPreview();
    clearWaveform();
  }
  m_nc->setChecked(false);
  m_results->lookup(isVisible());
  if(m_job == Job::None)
    m_status->clear();
  refresh();
}

void Browser::listen()
{
  if(m_preview)
  {
    stopPreview();
    return finish(tr("Preview stopped."));
  }
  const Sound* s = m_results->selected();
  if(!s || s->preview.isEmpty() || !m_auth.connected()
     || Catalog::licenseName(s->license).isEmpty())
    return;
  auto& audio = score::GUIAppContext().guiApplicationPlugin<Audio::ApplicationPlugin>();
  m_preview = new Preview{m_network, audio, this, [this](QString message) {
    stopPreview();
    finish(message);
  }};
  m_status->setText(tr("Loading the audio preview…"));
  refresh();
  m_preview->start(s->preview, [this] {
    m_status->setText(tr("Playing the lossy preview (up to 30 seconds)."));
  });
}

void Browser::stopPreview()
{
  if(auto* preview = std::exchange(m_preview, nullptr))
  {
    preview->stop();
    preview->deleteLater();
  }
}

void Browser::clearWaveform()
{
  if(auto* reply = std::exchange(m_waveReply, nullptr))
  {
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
  }
  m_waveform->clear();
  m_waveform->hide();
  m_showWaveform->setText(tr("Show waveform"));
}

void Browser::showWaveform()
{
  const auto* sound = m_results->selected();
  if(m_job != Job::None || !isVisible() || !m_auth.connected() || !sound
     || !Catalog::mayShowWaveform(*sound, m_nc->isChecked()))
    return;
  if(!m_waveform->isHidden())
    return clearWaveform();

  stopPreview();
  QNetworkRequest req{sound->waveform};
  req.setRawHeader("Accept", "image/png");
  req.setAttribute(
      QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
  req.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
  req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
  req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
  req.setAttribute(
      QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
  req.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
  m_job = Job::Waveform;
  m_status->setText(tr("Loading the selected waveform…"));
  refresh();
  auto* reply = m_waveReply = m_network.get(req);
  reply->setReadBufferSize(maxWaveformBytes + 1);
  QTimer::singleShot(15000, reply, [reply] {
    if(!reply->isFinished())
      reply->abort();
  });
  const auto bound = [this, reply] {
    if(reply->bytesAvailable() > maxWaveformBytes
       || reply->header(QNetworkRequest::ContentLengthHeader).toLongLong()
              > maxWaveformBytes)
    {
      clearWaveform();
      finish(tr("Waveform exceeds the 256 KiB preview limit."));
    }
  };
  connect(reply, &QNetworkReply::metaDataChanged, this, bound);
  connect(reply, &QIODevice::readyRead, this, bound);
  connect(reply, &QNetworkReply::finished, this, [this, reply] {
    m_waveReply = nullptr;
    reply->deleteLater();
    if(reply->error() != QNetworkReply::NoError
       || reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200
       || reply->header(QNetworkRequest::ContentTypeHeader).toString().section(';', 0, 0)
                  .trimmed().compare(u"image/png", Qt::CaseInsensitive) != 0
       || reply->bytesAvailable() > maxWaveformBytes)
      return finish(tr("No supported waveform is available for this sound."));
    auto* watcher = new QFutureWatcher<QImage>{this};
    connect(watcher, &QFutureWatcherBase::finished, this,
            [this, watcher, gen = m_generation] {
      watcher->deleteLater();
      if(gen != m_generation)
        return;
      QImage image = watcher->result();
      if(image.isNull())
        return finish(tr("The waveform image is invalid or too large."));
      m_waveform->setPixmap(QPixmap::fromImage(std::move(image)));
      m_waveform->show();
      m_showWaveform->setText(tr("Hide waveform"));
      finish({});
    });
    watcher->setFuture(QtConcurrent::run(decodeWaveform, reply->readAll()));
  });
}

bool Browser::mayAcquire(const Sound& s) const
{
  return isVisible() && m_job == Job::None && m_auth.connected() && !m_results->checking
         && !m_results->root.isEmpty() && Catalog::mayImport(s)
         && (m_nc->isChecked() || !Catalog::licenseName(s.license).startsWith(u"CC BY-NC"));
}

void Browser::getOriginal(Process::FileDropReady ready)
{
  const auto* s = m_results->selected();
  if(!s || m_job != Job::None)
  {
    if(ready)
      ready({});
    return;
  }
  if(const auto path = m_results->installed(); !path.isEmpty())
  {
    if(ready)
      return ready(path);
    if(!QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo{path}.absolutePath())))
      finish(tr("Could not open the library folder: %1").arg(path));
    return;
  }
  if(!mayAcquire(*s))
  {
    if(ready)
      ready({});
    return;
  }
  cancel();
  m_dropReady = std::move(ready);
  const auto gen = m_generation;
  const auto id = s->id;
  m_job = Job::Resolve;
  m_status->setText(tr("Checking current sound details and license…"));
  refresh();
  m_auth.token([this, gen, id](QByteArray access, QString err) {
    if(gen != m_generation)
      return;
    if(!err.isEmpty())
      return finish(err);
    m_catalog.resolve(
        std::move(access), id, [this, gen, id](Sound fresh, QString error) {
      if(gen != m_generation)
        return;
      if(!error.isEmpty())
        return finish(error);
      const auto* shown = m_results->selected();
      if(!shown || shown->id != id || fresh.id != id)
        return finish(tr("Sound selection changed. Select the sound and try again."));
      const bool changed = fresh.name != shown->name || fresh.username != shown->username
                           || fresh.type != shown->type || fresh.size != shown->size
                           || fresh.license != shown->license
                           || fresh.page != shown->page
                           || fresh.duration != shown->duration;
      const bool allowed = Catalog::mayImport(fresh);
      const auto row = m_results->selectedRow();
      m_results->page.sounds[row] = std::move(fresh);
      const auto& resolved = m_results->page.sounds[row];
      m_results->item(row)->setText(rowTitle(resolved));
      if(changed || !allowed)
      {
        m_nc->setChecked(false);
        m_results->lookup();
        return finish(
            allowed ? tr("Sound details changed. Review the updated license and choose "
                         "Get original again.")
                    : tr("The current rights or file details do not permit this import. "
                         "Open the sound page."));
      }
      m_job = Job::Download;
      m_status->setText(tr("Importing the uploader’s original to your User Library…"));
      refresh();
      m_auth.token([this, gen, id](QByteArray token, QString tokenError) {
        if(gen != m_generation)
          return;
        if(!tokenError.isEmpty())
          return finish(tokenError);
        const auto* sound = m_results->selected();
        if(!sound || sound->id != id)
          return finish(tr("Selection changed. Import cancelled."));
        m_original.start(
            std::move(token), *sound, m_results->root,
            [this, gen](QString path, QString err) {
          if(gen != m_generation)
            return;
          if(!err.isEmpty())
            return finish(err);
          m_results->lookup();
          finish(tr("Saved %1 to your User Library.")
                     .arg(QFileInfo{path}.fileName()), path);
        });
      });
    });
  });
}

void Browser::exportCredits()
{
  QStringList entries;
  for(int row = 0; row < m_results->count(); ++row)
    if(m_results->item(row)->isSelected())
      entries.push_back(Original::credits(m_results->page.sounds[row]));
  if(entries.isEmpty())
    return;
  Library::saveMediaCredits(
      this, QStringLiteral("Freesound credits.txt"),
      entries.join(QStringLiteral("\n\n")), [this](QString path, QString error) {
    m_status->setText(
        error.isEmpty() ? tr("Saved credits: %1").arg(path)
                        : tr("Could not save credits: %1").arg(error));
    refresh();
  });
}
}
