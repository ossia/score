// The only fake is Freesound's side of the HTTP exchange. The browser callback,
// User Library, original on disk, native file drop and .score round trip are real.
#include "LibrarySettingsDialog.hpp"
#include <score_test/App.hpp>
#include <score_test/Project.hpp>

#include <Freesound/Browser.hpp>
#include <Library/LibrarySettings.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <ossia/audio/sdl_protocol.hpp>
#include <cmath>
#include <cstring>

#include <QBuffer>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QDialogButtonBox>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDialog>
#include <QFileDialog>
#include <QElapsedTimer>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QTabWidget>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QUrlQuery>

#include <catch2/catch_test_macros.hpp>
#include <wobjectimpl.h>

namespace
{
class Consent final : public QObject
{
  W_OBJECT(Consent)
public:
  Consent() { QDesktopServices::setUrlHandler("https", this, "authorize"); }
  ~Consent() override { QDesktopServices::unsetUrlHandler("https"); }
  void authorize(const QUrl& url)
  {
    if(url.host() != "freesound.org" || url.path() != "/apiv2/oauth2/authorize/")
      return;
    const QUrlQuery form{url};
    challenge = form.queryItemValue("code_challenge").toLatin1();
    const QUrl redirect{form.queryItemValue("redirect_uri", QUrl::FullyDecoded)};
    if(redirect.host() != "127.0.0.1" || redirect.port() < 1)
      return;
    QUrlQuery callback;
    callback.addQueryItem("state", form.queryItemValue("state"));
    callback.addQueryItem("code", "artist-consent");
    const QByteArray request = "GET " + redirect.path().toLatin1() + '?'
                               + callback.toString(QUrl::FullyEncoded).toLatin1()
                               + " HTTP/1.1\r\nHost: " + redirect.authority().toLatin1()
                               + "\r\nConnection: close\r\n\r\n";
    connect(&socket, &QTcpSocket::connected, this, [this, request] {
      socket.write(request);
    });
    socket.connectToHost(redirect.host(), quint16(redirect.port()));
  }
  W_SLOT(authorize)
  QByteArray challenge;

private:
  QTcpSocket socket;
};
W_OBJECT_IMPL(Consent)

class Response final : public QNetworkReply
{
public:
  Response(
      const QNetworkRequest& req, int status, QByteArray body, QByteArray type,
      QUrl redirect, QObject* parent)
      : QNetworkReply{parent}
  {
    setRequest(req);
    setUrl(req.url());
    setAttribute(QNetworkRequest::HttpStatusCodeAttribute, status);
    if(!redirect.isEmpty())
      setAttribute(QNetworkRequest::RedirectionTargetAttribute, redirect);
    setHeader(QNetworkRequest::ContentTypeHeader, type);
    setHeader(QNetworkRequest::ContentLengthHeader, body.size());
    data.setData(std::move(body));
    data.open(ReadOnly);
    open(ReadOnly | Unbuffered);
    QTimer::singleShot(0, this, [this] {
      if(isFinished())
        return;
      Q_EMIT metaDataChanged();
      if(!isFinished())
        Q_EMIT readyRead();
      if(!isFinished())
      {
        setFinished(true);
        Q_EMIT finished();
      }
    });
  }
  qint64 bytesAvailable() const override { return data.bytesAvailable(); }
  void abort() override
  {
    if(isFinished())
      return;
    setFinished(true);
    setError(OperationCanceledError, "Cancelled");
    Q_EMIT finished();
  }

private:
  qint64 readData(char* dest, qint64 len) override { return data.read(dest, len); }
  QBuffer data;
};

class FreesoundApi final : public QNetworkAccessManager
{
public:
  Consent consent;
  QByteArray wave, ogg;
  int searches{}, previews{}, originals{}, requests{};
  int waveforms{}, resolves{};
  QString license{QStringLiteral("https://creativecommons.org/licenses/by/4.0/")};
  QByteArray waveformPng;
  QString searchFilter;
  bool unexpected{}, leaked{}, pkce{};

private:
  QNetworkReply*
  createRequest(Operation op, const QNetworkRequest& req, QIODevice* post) override
  {
    ++requests;
    const auto url = req.url();
    const auto path = url.path();
    const auto auth = req.rawHeader("Authorization");
    const auto respond = [&](QByteArray bytes, QByteArray type = "application/json",
                             int code = 200, QUrl redirect = {}) {
      return new Response{req, code, std::move(bytes), type, redirect, this};
    };
    if(url.host() == "cdn.freesound.org" && auth.isEmpty() && op == GetOperation)
    {
      if(path == "/displays/0/42_7_wave_bw_M.png")
      {
        ++waveforms;
        CHECK(req.rawHeader("Cookie").isEmpty());
        CHECK(req.attribute(QNetworkRequest::AuthenticationReuseAttribute).toInt()
              == QNetworkRequest::Manual);
        CHECK(req.attribute(QNetworkRequest::CookieLoadControlAttribute).toInt()
              == QNetworkRequest::Manual);
        CHECK(req.attribute(QNetworkRequest::CacheSaveControlAttribute).isValid());
        CHECK_FALSE(req.attribute(QNetworkRequest::CacheSaveControlAttribute).toBool());
        CHECK(req.attribute(QNetworkRequest::RedirectPolicyAttribute).toInt()
              == QNetworkRequest::ManualRedirectPolicy);
        return respond(waveformPng, "image/png");
      }
      if(path == "/previews/0/42_7-hq.ogg")
      {
        ++previews;
        return respond(ogg, "audio/ogg");
      }
      if(path == "/downloads/42.wav")
      {
        ++originals;
        return respond(wave, "audio/wav");
      }
    }
    if(url.host() != "freesound.org" && !auth.isEmpty())
      leaked = true;
    if(url.host() == "freesound.org" && post && op == PostOperation
       && path == "/apiv2/oauth2/access_token/")
    {
      const QUrlQuery form{QString::fromLatin1(post->readAll())};
      const auto verifier = form.queryItemValue("code_verifier").toLatin1();
      pkce = !verifier.isEmpty()
             && QCryptographicHash::hash(verifier, QCryptographicHash::Sha256)
                        .toBase64(
                            QByteArray::Base64UrlEncoding
                            | QByteArray::OmitTrailingEquals)
                    == consent.challenge;
      if(pkce && form.queryItemValue("code") == "artist-consent")
        return respond(
            R"({"access_token":"replay-access","refresh_token":"replay-refresh","expires_in":3600,"token_type":"Bearer"})");
    }
    if(url.host() == "freesound.org" && auth == "Bearer replay-access"
       && op == GetOperation)
    {
      const QJsonObject sound{
          {"id", 42},
          {"name", "Rain.wav"},
          {"username", "Recordist"},
          {"type", "wav"},
          {"filesize", wave.size()},
          {"duration", 0.05},
          {"url", "https://freesound.org/people/Recordist/sounds/42/"},
          {"license", license},
          {"images", QJsonObject{
               {"waveform_m", "https://cdn.freesound.org/displays/0/42_7_wave_bw_M.png"}}},
          {"previews",
           QJsonObject{
               {"preview-hq-ogg", "https://cdn.freesound.org/previews/0/42_7-hq.ogg"}}}};
      if(path == "/apiv2/search/" && QUrlQuery{url}.queryItemValue("query") == "rain")
      {
        ++searches;
        searchFilter = QUrlQuery{url}.queryItemValue("filter", QUrl::FullyDecoded);
        return respond(
            QJsonDocument{QJsonObject{
                              {"results", QJsonArray{sound}},
                              {"count", 1},
                              {"next", QJsonValue::Null}}}
                .toJson());
      }
      if(path == "/apiv2/sounds/42/")
      {
        ++resolves;
        return respond(QJsonDocument{sound}.toJson());
      }
      if(path == "/apiv2/sounds/42/download/")
        return respond(
            {}, "application/octet-stream", 302,
            QUrl{"https://cdn.freesound.org/downloads/42.wav"});
    }
    unexpected = true;
    return respond({}, "text/plain", 403);
  }
};

template <typename F>
bool until(F&& predicate)
{
  QElapsedTimer timer;
  timer.start();
  do
  {
    QApplication::processEvents();
    if(predicate())
      return true;
    QThread::msleep(5);
  } while(timer.elapsed() < 4000);
  return false;
}

QByteArray contents(const QString& path)
{
  QFile file{path};
  REQUIRE(file.open(QIODevice::ReadOnly));
  return file.readAll();
}

struct SettingsScope
{
  Library::Settings::Model& settings;
  QString oldRoot = settings.getRootPath();
  QVariant oldClient = QSettings{}.value("Freesound/ClientId");
  ~SettingsScope()
  {
    settings.setRootPath(oldRoot);
    if(oldClient.isValid())
      QSettings{}.setValue("Freesound/ClientId", oldClient);
    else
      QSettings{}.remove("Freesound/ClientId");
  }
};
}

TEST_CASE(
    "Freesound preview, original file drop, credits and offline score reopen",
    "[integration][freesound][gui]")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
#if defined(OSSIA_AUDIO_SDL)
  // Render to a file through score's real stereo device, never a hardware speaker.
  const auto captured = tmp.filePath("audition.raw");
  qputenv("SCORE_AUDIO_BACKEND", "sdl");
  qputenv("SDL_AUDIODRIVER", "disk");
  qputenv("SDL_DISKAUDIOFILE", QFile::encodeName(captured));
  qputenv("SDL_AUDIO_DISK_OUTPUT_FILE", QFile::encodeName(captured));
#else
  qputenv("SCORE_AUDIO_BACKEND", "dummy");
#endif
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    SettingsScope config{ctx.settings<Library::Settings::Model>()};
    config.settings.setRootPath(tmp.filePath("Library"));

    // Obtain the actual Discover host, not a standalone copy of its UI.
    QTabWidget* tabs{};
    for(auto* widget : QApplication::allWidgets())
      if(auto* t = qobject_cast<QTabWidget*>(widget);
         t && t->count() == 2 && t->tabText(1) == "Discover")
        tabs = t;
    REQUIRE(tabs);
    tabs->setCurrentIndex(1);
    auto* host = tabs->currentWidget();
    auto* sources = host->findChild<QListWidget*>("discoverResults");
    REQUIRE(sources);
    const auto rows = sources->findItems("Freesound", Qt::MatchStartsWith);
    REQUIRE(rows.size() == 1);
    sources->setCurrentItem(rows.front());
    REQUIRE(host->findChild<QLineEdit*>("freesoundQuery"));
    CHECK_FALSE(sources->isHidden());
    auto* doc = score::test::project_document(ctx, tmp.path());

    FreesoundApi api;
    const auto sample = tmp.filePath("source.wav");
    score::test::write_wav(sample, 0.05);
    api.wave = contents(sample);
    api.ogg = contents(QString::fromUtf8(SCORE_TEST_FREESOUND_PREVIEW));
    Freesound::Browser browser{ctx, nullptr, &api};
    browser.resize(340, 700);
    browser.show();
    const auto control = [&]<typename T>(const char* name) {
      auto* w = browser.findChild<T*>(QString::fromLatin1(name));
      REQUIRE(w);
      return w;
    };
    auto* account = control.operator()<QPushButton>("freesoundConnect");
    auto* search = control.operator()<QPushButton>("freesoundSearch");
    auto* query = control.operator()<QLineEdit>("freesoundQuery");
    auto* list = control.operator()<QListWidget>("freesoundResults");
    auto* noncommercial = control.operator()<QCheckBox>("freesoundNC");
    auto* get = control.operator()<QPushButton>("freesoundGet");
    auto* listen = control.operator()<QPushButton>("freesoundListen");
    auto* status = control.operator()<QLabel>("freesoundStatus");
    auto* fileType = control.operator()<QComboBox>("freesoundTypeFilter");
    auto* minDuration = control.operator()<QDoubleSpinBox>("freesoundMinDuration");
    auto* maxDuration = control.operator()<QDoubleSpinBox>("freesoundMaxDuration");
    auto* showWaveform = control.operator()<QPushButton>("freesoundShowWaveform");
    auto* waveform = control.operator()<QLabel>("freesoundWaveform");
    auto* filters = control.operator()<QPushButton>("freesoundFilters");
    auto* accountOptions = control.operator()<QPushButton>("freesoundAccountOptions");
    auto* links = control.operator()<QPushButton>("freesoundLinks");
    auto* credits = control.operator()<QPushButton>("freesoundSaveCredits");
    CHECK_FALSE(filters->isVisible());
    CHECK(account->isVisible());
    CHECK_FALSE(browser.findChild<QLineEdit*>("freesoundClientId"));
    CHECK_FALSE(browser.findChild<QPushButton*>("freesoundSetup"));
    score::test::LibrarySettingsDialog settings{ctx};
    auto* client = settings.select("Freesound")->findChild<QLineEdit*>("freesoundClientId");
    REQUIRE(client);
    CHECK(client->accessibleName() == "Freesound public client ID");
    client->setText("discarded-public-id");
    settings.buttons->button(QDialogButtonBox::Cancel)->click();
    settings.window.show();
    CHECK(client->text() == config.oldClient.toString());
    client->setText("test-public-client");
    settings.buttons->button(QDialogButtonBox::Ok)->click();
    CHECK(QSettings{}.value("Freesound/ClientId").toString() == "test-public-client");
    account->click();
    REQUIRE(until([&] { return api.pkce && account->text().contains("Disconnect"); }));
    CHECK(filters->isVisible());
    CHECK_FALSE(fileType->isVisible());
    CHECK_FALSE(account->isVisible());
    settings.window.show();
    CHECK(client->isReadOnly());
    settings.buttons->button(QDialogButtonBox::Cancel)->click();
    const auto afterLogin = api.requests;
    query->setText("https://unrelated.invalid/private/query");
    search->click();
    QApplication::processEvents();
    CHECK(api.requests == afterLogin);
    query->setText("https://freesound.org/people/Other/sounds/42/");
    search->click();
    REQUIRE(until([&] { return status->text().contains("does not match"); }));
    CHECK(list->count() == 0);
    CHECK(api.resolves == 1);
    query->setText("https://freesound.org/people/Recordist/sounds/42/");
    QApplication::processEvents();
    CHECK(api.resolves == 1);
    search->click();
    REQUIRE(until([&] { return list->count() == 1; }));
    CHECK(api.searches == 0);
    CHECK(api.resolves == 2);
    REQUIRE(until([&] { return get->isEnabled(); }));
    api.license = "https://example.invalid/unknown-license";
    get->click();
    REQUIRE(until([&] { return status->text().contains("do not permit"); }));
    CHECK(api.resolves == 3);
    CHECK(api.originals == 0);
    CHECK_FALSE(get->isEnabled());
    CHECK_FALSE(list->currentItem()->flags().testFlag(Qt::ItemIsDragEnabled));
    api.license = "https://creativecommons.org/licenses/by-nc/4.0/";
    query->setText("rain");
    filters->click();
    REQUIRE(fileType->isVisible());
    fileType->setCurrentIndex(fileType->findData("wav"));
    minDuration->setValue(.025);
    maxDuration->setValue(1.);
    filters->click();
    CHECK(filters->text().contains("3"));
    CHECK_FALSE(fileType->isVisible());
    CHECK(api.searches == 0);
    search->click();
    REQUIRE(until([&] { return api.searches == 1 && list->count() == 1; }));
    CHECK(api.searchFilter == "type:wav duration:[0.025 TO 1.000]");
    list->setCurrentRow(0);
    CHECK(!list->currentItem()->flags().testFlag(Qt::ItemIsDragEnabled));
    REQUIRE(noncommercial->isVisible());
    CHECK_FALSE(credits->isVisible());
    links->click();
    CHECK(credits->isVisible());
    links->click();
    noncommercial->click();
    REQUIRE(until([&] { return list->currentItem()->flags().testFlag(Qt::ItemIsDragEnabled); }));
    CHECK(api.waveforms == 0); // Metadata alone never downloads a page of thumbnails.
    REQUIRE(showWaveform->isEnabled());
    CHECK(waveform->isHidden());
    api.waveformPng = QByteArray(256 * 1024 + 1, 'x');
    showWaveform->click();
    REQUIRE(until([&] { return status->text().contains("256 KiB"); }));
    CHECK(waveform->isHidden());
    const auto encodePng = [&](int width) {
      api.waveformPng.clear();
      QBuffer buffer{&api.waveformPng};
      REQUIRE(buffer.open(QIODevice::WriteOnly));
      QImage image{width, 32, QImage::Format_RGB32};
      image.fill(Qt::black);
      REQUIRE(image.save(&buffer, "PNG"));
    };
    encodePng(2049);
    showWaveform->click();
    REQUIRE(until([&] { return status->text().contains("invalid or too large"); }));
    CHECK(waveform->isHidden());
    encodePng(160);
    showWaveform->click();
    REQUIRE(until([&] { return !waveform->isHidden(); }));
    CHECK(!waveform->pixmap().isNull());
    CHECK(api.waveforms == 3);
    showWaveform->click();
    CHECK(waveform->isHidden());
    CHECK(waveform->pixmap().isNull());
    CHECK(api.waveforms == 3);
    showWaveform->click();
    list->clearSelection(); // Cancel before the CDN reply signals completion.
    QApplication::processEvents();
    CHECK(api.waveforms == 4);
    CHECK(waveform->isHidden());
    list->item(0)->setSelected(true);
    CHECK_FALSE(noncommercial->isChecked());
    CHECK_FALSE(list->currentItem()->flags().testFlag(Qt::ItemIsDragEnabled));
    noncommercial->click();
    listen->click();
#if defined(OSSIA_AUDIO_SDL)
    REQUIRE(until([&] { return api.previews == 1; }));
    REQUIRE(until([&] {
      return status->text().startsWith("Playing")
             || status->text() == "Preview finished.";
    }));
    QFile capture{captured};
    REQUIRE(capture.open(QIODevice::ReadOnly));
    REQUIRE(until([&] {
      const auto bytes = capture.readAll();
      for(qsizetype i = 0; i + sizeof(float) <= size_t(bytes.size()); i += sizeof(float))
      {
        float sample{};
        std::memcpy(&sample, bytes.constData() + i, sizeof(sample));
        if(std::abs(sample) > 0.001f)
          return true;
      }
      return false;
    }));
#else
    CHECK(status->text().contains("stereo audio output"));
    CHECK(api.previews == 0);
#endif
    REQUIRE(until([&] { return list->currentItem()->flags().testFlag(Qt::ItemIsDragEnabled); }));
    const auto makeDrag = [&] {
      return std::unique_ptr<QMimeData>{list->model()->mimeData({list->currentIndex()})};
    };
    const auto requestsBeforeDrag = api.requests;
    {
      auto abandoned = makeDrag();
      REQUIRE(abandoned);
      CHECK_FALSE(abandoned->hasUrls());
    }
    QApplication::processEvents();
    CHECK(api.requests == requestsBeforeDrag);
    const auto& drop = ctx.interfaces<Scenario::IntervalDropHandlerList>();
    const auto commitDrop = [&](const QMimeData& mime) {
      return drop.drop(doc->context(), score::test::base_interval(*doc), {}, mime);
    };
    {
      auto stale = makeDrag();
      REQUIRE(stale);
      list->clearSelection();
      list->item(0)->setSelected(true);
      REQUIRE_FALSE(noncommercial->isChecked());
      noncommercial->click();
      REQUIRE(until([&] { return get->isEnabled(); }));
      // Re-selecting the same sound cannot revive an earlier drag.
      commitDrop(*stale);
      QApplication::processEvents();
      CHECK(api.requests == requestsBeforeDrag);
    }
    {
      auto cancelled = makeDrag();
      REQUIRE(cancelled);
      REQUIRE(commitDrop(*cancelled));
      control.operator()<QPushButton>("freesoundCancel")->click();
      QApplication::processEvents();
      CHECK(api.originals == 0);
      CHECK_FALSE(doc->model().findChild<Media::Sound::ProcessModel*>());
    }
    {
      // CC BY-NC permits the explicitly confirmed import, not collecting copies.
      // Move to a collectable license and require a fresh gesture after the
      // resolver discovers that the license displayed on the row has changed.
      auto changedRights = makeDrag();
      REQUIRE(changedRights);
      api.license = "https://creativecommons.org/licenses/by/4.0/";
      REQUIRE(commitDrop(*changedRights));
      REQUIRE(until([&] { return status->text().contains("details changed") && get->isEnabled(); }));
      CHECK_FALSE(noncommercial->isVisible());
      CHECK(api.originals == 0);
      CHECK_FALSE(doc->model().findChild<Media::Sound::ProcessModel*>());
    }
    {
      auto pending = makeDrag();
      REQUIRE(pending);
      REQUIRE_FALSE(pending->hasUrls());
      REQUIRE(commitDrop(*pending));
    } // Native drag data goes away as soon as the drop returns.
    REQUIRE(until([&] { return doc->model().findChild<Media::Sound::ProcessModel*>() != nullptr; }));
    doc->commandStack().undo();
    CHECK_FALSE(doc->model().findChild<Media::Sound::ProcessModel*>());
    doc->commandStack().redo();
    REQUIRE(doc->model().findChild<Media::Sound::ProcessModel*>());
    CHECK(api.originals == 1);
    CHECK_FALSE(api.leaked);
    CHECK_FALSE(api.unexpected);
    accountOptions->click();
    REQUIRE(account->isVisible());
    account->click();
    REQUIRE(until([&] { return !account->text().contains("Disconnect"); }));
    const auto requestCount = api.requests;
    auto* model = list->model();
    REQUIRE(until([&] {
      const std::unique_ptr<QMimeData> data{model->mimeData({list->currentIndex()})};
      return data && data->hasUrls();
    }));
    std::unique_ptr<QMimeData> mime{model->mimeData({list->currentIndex()})};
    REQUIRE(mime);
    REQUIRE(mime->urls().size() == 1);
    REQUIRE(mime->urls().front().isLocalFile());
    const auto original = mime->urls().front().toLocalFile();
    CHECK(contents(original) == api.wave);
    browser.hide();

    REQUIRE(ctx.docManager.saveDocument(*doc));
    ctx.docManager.forceCloseDocument(ctx, *doc);
    auto* reopened = ctx.docManager.loadFile(ctx, tmp.filePath("project.score"));
    REQUIRE(reopened);
    auto sound = reopened->model().findChild<Media::Sound::ProcessModel*>();
    REQUIRE(sound);
    CHECK(
        score::locateFilePath(
            sound->userFilePath(), score::pathRoots(reopened->context()))
        == original);

    auto* projectCredits = host->findChild<QPushButton*>("discoverProjectCredits");
    REQUIRE(projectCredits);
    projectCredits->click();
    auto* report = host->findChild<QPlainTextEdit*>();
    REQUIRE(report);
    REQUIRE(until([&] { return report->toPlainText().contains("Recordist"); }));
    CHECK(
        report->toPlainText().contains("https://creativecommons.org/licenses/by/4.0/"));
    CHECK(report->toPlainText().contains(
        "https://freesound.org/people/Recordist/sounds/42/"));
    auto* save = host->findChild<QPushButton*>("saveProjectMediaCredits");
    REQUIRE(save);
    save->click();
    auto* chooser = host->findChild<QFileDialog*>();
    REQUIRE(chooser);
    const auto output = tmp.filePath("credits.txt");
    auto* name = chooser->findChild<QLineEdit*>("fileNameEdit");
    auto* buttons = chooser->findChild<QDialogButtonBox*>();
    REQUIRE(name);
    REQUIRE(buttons);
    name->setText(output);
    auto* write = buttons->button(QDialogButtonBox::Save);
    REQUIRE(write);
    REQUIRE(write->isEnabled());
    write->click();
    REQUIRE(until([&] { return QFileInfo::exists(output); }));
    const auto exported = contents(output);
    CHECK(exported.contains("Recordist"));
    CHECK_FALSE(exported.contains("replay-access"));
    CHECK_FALSE(exported.contains(tmp.path().toUtf8()));
    CHECK(api.requests == requestCount);

    // Collect only this score's verified original, including its credit.
    // The native relocation is one undoable edit. After saving the edit
    // neither listening nor attribution may depend on the account or library.
    auto* collect = host->findChild<QPushButton*>("collectDiscoverMedia");
    REQUIRE(collect);
    REQUIRE(collect->isEnabled());
    const auto resolve = [&] {
      return score::locateFilePath(sound->userFilePath(), score::pathRoots(reopened->context()));
    };
    collect->click();
    REQUIRE(until([&] { return resolve() != original; }));
    const auto portable = resolve();
    CHECK(portable.startsWith(tmp.filePath("Discover Media/")));
    REQUIRE(contents(portable) == api.wave);
    reopened->commandStack().undo();
    CHECK(resolve() == original);
    reopened->commandStack().redo();
    CHECK(resolve() == portable);
    REQUIRE(ctx.docManager.saveDocument(*reopened));
    ctx.docManager.forceCloseDocument(ctx, *reopened);
    REQUIRE(QFile::rename(original, original + ".unavailable"));
    auto* offline = ctx.docManager.loadFile(ctx, tmp.filePath("project.score"));
    REQUIRE(offline);
    auto* localSound = offline->model().findChild<Media::Sound::ProcessModel*>();
    REQUIRE(localSound);
    CHECK(score::locateFilePath(localSound->userFilePath(), score::pathRoots(offline->context())) == portable);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    REQUIRE(until([&] { return !host->findChild<QPushButton*>("collectDiscoverMedia"); }));
    projectCredits->click();
    auto* offlineReport = host->findChild<QPlainTextEdit*>();
    REQUIRE(offlineReport);
    REQUIRE(until([&] { return offlineReport->toPlainText().contains("Recordist"); }));
    CHECK(offlineReport->toPlainText().contains("https://creativecommons.org/licenses/by/4.0/"));
    CHECK(api.requests == requestCount);
  });
}
