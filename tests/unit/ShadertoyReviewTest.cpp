#include <Gfx/Filter/Process.hpp>
#include <Gfx/Filter/Shadertoy.hpp>
#include <Gfx/Filter/ShadertoySource.hpp>
#include <Library/ContentSource.hpp>
#include <Library/ExternalSettings.hpp>
#include <Library/LibrarySettings.hpp>
#include <Process/Drop/DeferredFileDrop.hpp>
#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>

#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QCryptographicHash>
#include <QEventLoop>
#include <QFile>
#include <QIcon>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrlQuery>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Project.hpp>

#include <memory>

namespace
{
using namespace Gfx::Shadertoy;
const QUrl page{QStringLiteral("https://www.shadertoy.com/view/Ab12Cd")};
// Original test code; this fixture is not an upstream item or a license claim.
const QString code = QStringLiteral("// Test notice: iChannel0 is not used.\n"
    "void mainImage(out vec4 c, in vec2 xy) { c = vec4(xy / iResolution.xy, sin(iTime), 1.); }\n");
QJsonObject image()
{
  return {{"type", "image"}, {"name", "Image"}, {"inputs", QJsonArray{}},
          {"outputs", QJsonArray{QJsonObject{{"id", "4dfGRr"}, {"channel", 0}}}}, {"code", code}};
}
QJsonObject item(QJsonArray passes)
{
  return {{"info", QJsonObject{{"id", "Ab12Cd"}, {"username", "Test author"}, {"name", "Unit gradient"},
                               {"description", "Test fixture; see source notice"}}}, {"renderpass", passes}};
}
QByteArray api(QJsonArray passes)
{
  return QJsonDocument{QJsonObject{{"Shader", item(passes)}}}.toJson();
}
QByteArray readFile(const QString& path)
{
  QFile file{path};
  REQUIRE(file.open(QIODevice::ReadOnly));
  return file.readAll();
}

QByteArray http(const QByteArray& body, const QByteArray& type = "application/json")
{
  return "HTTP/1.1 200 OK\r\nContent-Type: " + type + "\r\nContent-Length: "
       + QByteArray::number(body.size()) + "\r\n\r\n" + body;
}

// Exercise production redirect, cap, completion and cancellation handling. Only
// the actual transport is rerouted; never consult a real key or contact Shadertoy.
class Loopback final : public QNetworkAccessManager
{
public:
  QTcpServer server;
  QByteArray response;
  QHash<QByteArray, QByteArray> byPath;
  int requests{};
  QNetworkRequest sent;
  Loopback()
  {
    setProxy(QNetworkProxy::NoProxy);
    REQUIRE(server.listen(QHostAddress::LocalHost));
    connect(&server, &QTcpServer::newConnection, this, [this] {
      auto* socket = server.nextPendingConnection();
      connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
        if(!socket->peek(socket->bytesAvailable()).contains("\r\n\r\n")) return;
        const auto path = socket->readAll().split(' ').value(1);
        socket->write(byPath.isEmpty() ? response : byPath.value(path));
        socket->disconnectFromHost();
      });
    });
  }
private:
  QNetworkReply* createRequest(Operation op, const QNetworkRequest& request, QIODevice* data) override
  {
    ++requests;
    sent = request;
    auto local = request;
    QUrl url{QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort())};
    url.setPath(request.url().path());
    local.setUrl(url);
    return QNetworkAccessManager::createRequest(op, local, data);
  }
};
}

TEST_CASE("Only a specific canonical shader can become an official one-item request", "[gfx][shadertoy]")
{
  CHECK(shaderId(page) == "Ab12Cd");
  CHECK_FALSE(reviewRequest(page, " "));
  for(const auto* url : {"http://www.shadertoy.com/view/Ab12Cd", "https://evilshadertoy.com/view/Ab12Cd",
                         "https://www.shadertoy.com.evil.test/view/Ab12Cd", "https://user@www.shadertoy.com/view/Ab12Cd",
                         "https://www.shadertoy.com:8443/view/Ab12Cd", "https://www.shadertoy.com/view/Ab12Cd/",
                         "https://www.shadertoy.com/view/Ab12Cd?key=anything", "https://www.shadertoy.com/view/Ab12Cd#frag",
                         "https://www.shadertoy.com/view/Ab%2fCDe", "https://www.shadertoy.com/view/Ab1_Cd",
                         "https://www.shadertoy.com/view/Ab12C", "https://www.shadertoy.com/api/v1/shaders/query"})
  {
    CAPTURE(url);
    CHECK_FALSE(reviewRequest(QUrl{QString::fromLatin1(url)}, "test-key"));
  }
  const auto request = reviewRequest(page, "test-key");
  REQUIRE(request);
  CHECK(request->url().adjusted(QUrl::RemoveQuery).toString() == "https://www.shadertoy.com/api/v1/shaders/Ab12Cd");
  CHECK(QUrlQuery{request->url()}.queryItemValue("key") == "test-key");
  CHECK(request->attribute(QNetworkRequest::RedirectPolicyAttribute).toInt() == QNetworkRequest::ManualRedirectPolicy);
}

TEST_CASE("Shadertoy search consumes only one bounded page of canonical IDs", "[gfx][shadertoy]")
{
  const auto ids = parseSearch(R"({"Shaders":7,"Results":["A00001","A00002","A00003","A00004","A00005","A00006","A00007"]})");
  REQUIRE(ids.error.isEmpty());
  CHECK(ids.hasNext);
  REQUIRE(ids.ids.size() == pageSize);
  CHECK(ids.ids.last() == "A00006");
  CHECK_FALSE(parseSearch(R"({"Results":["Ab12Cd"]})").hasNext);
  CHECK(parseSearch(R"({"Results":[]})").error.isEmpty());
  for(const QByteArray bad : {"null", R"({"Error":"secret"})", R"({"Results":[{}]})",
                              R"({"Results":["Ab12/C"]})", R"({"Results":["A00001","A00001"]})"})
  {
    const auto invalid = parseSearch(bad);
    CHECK(invalid.ids.isEmpty());
    CHECK_FALSE(invalid.error.isEmpty());
    CHECK_FALSE(invalid.error.contains("secret"));
  }
}

TEST_CASE("Shader search and still preview separate keyed API URLs from media", "[gfx][shadertoy]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    Loopback net;
    Fetch t{&net};
    CHECK_FALSE(t.search("gradient", 0, {}, {}));
    CHECK_FALSE(t.search("../foo", 0, "test-key", {}));
    CHECK_FALSE(t.search("gradient", -1, "test-key", {}));
    CHECK_FALSE(t.thumbnail(QUrl{"https://example.org/view/Ab12Cd"}, {}));
    CHECK(net.requests == 0);
    REQUIRE(t.search("gradient #1?", 1, "test-key", {}));
    CHECK(net.sent.url().host() == "www.shadertoy.com");
    CHECK(net.sent.url().path() == "/api/v1/shaders/query/gradient #1?");
    CHECK_FALSE(net.sent.url().hasFragment());
    const QUrlQuery q{net.sent.url()};
    CHECK(q.queryItemValue("from").toInt() == pageSize);
    CHECK(q.queryItemValue("num").toInt() == pageSize + 1);
    CHECK(q.queryItemValue("key") == "test-key");
    REQUIRE(t.thumbnail(page, {}));
    CHECK(net.sent.url() == QUrl{"https://www.shadertoy.com/media/shaders/Ab12Cd.jpg"});
    CHECK(net.sent.rawHeader("Accept") == "image/jpeg");
    CHECK(net.sent.attribute(QNetworkRequest::RedirectPolicyAttribute).toInt() == QNetworkRequest::ManualRedirectPolicy);
    t.cancel();
  });
}

TEST_CASE("Review preserves the supplied source and never selects a partial shader", "[gfx][shadertoy]")
{
  const auto bytes = api({image()});
  const auto r = inspect(page, bytes, Origin::OfficialApi);
  REQUIRE(r.blocker.isEmpty());
  CHECK(r.code == code);
  CHECK(r.original == bytes);
  CHECK(r.creator == "Test author");
  CHECK(r.title == "Unit gradient");
  CHECK_FALSE(inspect(QUrl{"https://www.shadertoy.com/view/Cd12Ab"}, bytes, Origin::OfficialApi).blocker.isEmpty());
  for(auto bad : {QByteArray{"<html>"}, QByteArray{"{\"Error\":\"not found\"}"}, QByteArray(maxSourceBytes + 1, 'a')})
    CHECK_FALSE(inspect(page, bad, Origin::OfficialApi).blocker.isEmpty());
  auto exportBytes = QJsonDocument{QJsonArray{item({image()})}}.toJson();
  CHECK(inspect(page, exportBytes, Origin::LocalExport).blocker.isEmpty());
  CHECK_FALSE(inspect(page, exportBytes, Origin::OfficialApi).blocker.isEmpty());
  CHECK_FALSE(inspect(page, api({image(), image()}), Origin::OfficialApi).blocker.isEmpty());
  auto pass = image();
  for(const auto* type : {"common", "buffer", "sound", "cubemap", "new-pass"})
  {
    pass["type"] = type;
    CHECK_FALSE(inspect(page, api({pass}), Origin::OfficialApi).blocker.isEmpty());
  }
  pass = image();
  for(const auto* type : {"texture", "music", "buffer", "keyboard", "webcam", "volume", "new-channel"})
  {
    pass["inputs"] = QJsonArray{QJsonObject{{"channel", 2}, {"ctype", type}}};
    CHECK(inspect(page, api({pass}), Origin::OfficialApi).blocker.contains(QString::fromLatin1(type)));
  }
  pass = image();
  pass.remove("inputs");
  CHECK_FALSE(inspect(page, api({pass}), Origin::OfficialApi).blocker.isEmpty());
  pass = image();
  pass["outputs"] = QJsonArray{QJsonObject{{"channel", 1}}};
  CHECK_FALSE(inspect(page, api({pass}), Origin::OfficialApi).blocker.isEmpty());
  pass = image();
  for(const auto* token : {"iChannel3", "iChannelTime", "iMouse", "mainVR", "#include \"companion\""})
  {
    pass["code"] = QString{code + QString::fromLatin1(token)};
    CHECK_FALSE(inspect(page, api({pass}), Origin::OfficialApi).blocker.isEmpty());
  }
}

TEST_CASE("Shader review fetch is explicit, bounded, cancellable and does not follow redirects", "[gfx][shadertoy]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    Loopback net;
    Fetch transfer{&net};
    auto run = [&](QByteArray response) {
      net.response = std::move(response);
      QEventLoop loop;
      bool completed{};
      std::pair<QByteArray, QString> result;
      REQUIRE(transfer.start(page, "test-key", [&](QByteArray b, QString e) {
        completed = true;
        result = {std::move(b), std::move(e)};
        loop.quit();
      }));
      REQUIRE_FALSE(completed);
      QTimer::singleShot(2500, &loop, &QEventLoop::quit);
      loop.exec();
      REQUIRE(completed);
      CHECK_FALSE(result.second.contains("test-key"));
      CHECK_FALSE(transfer.active());
      return result;
    };
    CHECK_FALSE(transfer.start(page, {}, {}));
    CHECK(net.requests == 0);
    bool stale{};
    REQUIRE(transfer.start(page, "test-key", [&](QByteArray, QString) { stale = true; }));
    transfer.cancel();
    const auto body = api({image()});
    const auto good = run(http(body));
    CHECK_FALSE(stale);
    CHECK(good.first == body);
    CHECK(good.second.isEmpty());
    auto count = net.requests;
    const auto redirect = run("HTTP/1.1 302 Found\r\nLocation: https://example.invalid/leak\r\nContent-Length: 0\r\n\r\n");
    CHECK(redirect.first.isEmpty());
    CHECK_FALSE(redirect.second.isEmpty());
    CHECK(net.requests == count + 1);
    const auto large = run(http(QByteArray(maxSourceBytes + 1, 'x')));
    CHECK(large.first.isEmpty());
    CHECK_FALSE(large.second.isEmpty());
    CHECK(net.sent.url().path() == "/api/v1/shaders/Ab12Cd");
  });
}

TEST_CASE("Selecting a Shadertoy search result previews a still and reviews only that item", "[gfx][shadertoy]")
{
  const auto previousKey = qgetenv("SCORE_SHADERTOY_API_KEY");
  qunsetenv("SCORE_SHADERTOY_API_KEY");
  const auto restoreKey = qScopeGuard([&] {
    if(!previousKey.isNull()) qputenv("SCORE_SHADERTOY_API_KEY", previousKey);
  });
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Loopback net;
    QByteArray jpeg;
    QBuffer buffer{&jpeg};
    REQUIRE(buffer.open(QIODevice::WriteOnly));
    QImage still{32, 18, QImage::Format_RGB32};
    still.fill(Qt::red);
    REQUIRE(still.save(&buffer, "JPEG"));
    buffer.close();
    net.byPath["/api/v1/shaders/query/gradient"] = http(R"({"Results":["Ab12Cd","Ef34Gh"]})");
    net.byPath["/api/v1/shaders/Ab12Cd"] = http(api({image()}));
    auto other = item({image()});
    other["info"] = QJsonObject{{"id", "Ef34Gh"}, {"name", "Second gradient"}, {"username", "Second author"}};
    net.byPath["/api/v1/shaders/Ef34Gh"] = http(QJsonDocument{QJsonObject{{"Shader", other}}}.toJson());
    net.byPath["/media/shaders/Ab12Cd.jpg"] = http(jpeg, "image/jpeg");
    net.byPath["/media/shaders/Ef34Gh.jpg"] = http(jpeg, "image/jpeg");
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    auto& library = ctx.settings<Library::Settings::Model>();
    const auto previousRoot = library.getRootPath();
    const auto restore = qScopeGuard([&] { library.setRootPath(previousRoot); });
    library.setRootPath(tmp.path());
    auto& prefs = ctx.settings<Library::External::Model>();
    std::unique_ptr<QWidget> browser{makeReviewBrowser(ctx, nullptr, &net)};
    CHECK_FALSE(browser->findChild<QLineEdit*>("shadertoySessionKey"));
    auto* permission = browser->findChild<QLineEdit*>("shadertoyPermission");
    auto* query = browser->findChild<QLineEdit*>("shadertoyQuery");
    auto* search = browser->findChild<QPushButton*>("shadertoySearch");
    auto* results = browser->findChild<QListWidget*>("shadertoyResults");
    auto* preview = browser->findChild<QLabel*>("shadertoyPreview");
    auto* address = browser->findChild<QLineEdit*>("shadertoyItemLink");
    auto* approved = browser->findChild<QCheckBox*>();
    auto* source = browser->findChild<QPlainTextEdit*>();
    REQUIRE((permission && query && search && results && preview && address && approved && source));
    browser->show();
    CHECK_FALSE(permission->isVisible());
    CHECK_FALSE(approved->isVisible());
    prefs.setSessionKey(Library::External::Service::Shadertoy, "session-test-key");
    query->setText("gradient");
    CHECK(net.requests == 0);
    search->click();
    CHECK(QUrlQuery{net.sent.url()}.queryItemValue("key") == "session-test-key");
    QEventLoop loop;
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
      if(results->count() == 2 && !results->item(1)->icon().isNull()
         && results->item(1)->text().contains("Second author")) loop.quit();
    });
    poll.start(5);
    QTimer::singleShot(2500, &loop, &QEventLoop::quit);
    loop.exec();
    REQUIRE(results->count() == 2);
    CHECK(results->item(0)->text().contains("Unit gradient"));
    CHECK_FALSE(results->item(0)->icon().isNull());
    results->setCurrentRow(0);
    CHECK(address->text() == page.toString());
    CHECK_FALSE(preview->pixmap().isNull());
    CHECK(source->toPlainText() == code);
    REQUIRE(approved->isEnabled());
    CHECK(permission->isVisible());
    CHECK(approved->isVisible());
    CHECK_FALSE(approved->isChecked());
    auto mime = [&] {
      return std::unique_ptr<QMimeData>{results->model()->mimeData({results->currentIndex()})};
    };
    CHECK_FALSE(mime());
    permission->setText("Author permits local use and conversion");
    approved->setChecked(true);
    auto stale = mime();
    REQUIRE(stale);
    results->setCurrentRow(1);
    CHECK(address->text().endsWith("/Ef34Gh"));
    CHECK_FALSE(approved->isChecked());
    CHECK_FALSE(mime());
    bool staleUsed{};
    REQUIRE(Process::commitDeferredFileDrop(*stale, *browser, [&](const QMimeData&) { staleUsed = true; }));
    results->setCurrentRow(0);
    permission->setText("Author permits local use and conversion");
    approved->setChecked(true);
    auto drag = mime();
    REQUIRE(drag);
    CHECK_FALSE(drag->hasUrls());
    CHECK(Process::deferredFileDropSuffix(*drag) == "fs");
    CHECK_FALSE(QFileInfo::exists(library.getUserLibraryPath() + "/shaders/Shadertoy"));
    QString file;
    REQUIRE(Process::commitDeferredFileDrop(*drag, *browser, [&](const QMimeData& local) {
      REQUIRE(local.urls().size() == 1);
      file = local.urls().front().toLocalFile();
    }));
    QCoreApplication::processEvents();
    CHECK_FALSE(staleUsed);
    REQUIRE(file.endsWith(".fs"));
    CHECK(readFile(file).contains(code.toUtf8()));
    CHECK(mediaCredit(file, library.getUserLibraryPath(), {}).credit.contains("Test author"));
    auto reused = mime();
    REQUIRE(reused);
    CHECK(reused->urls() == QList<QUrl>{QUrl::fromLocalFile(file)});
    CHECK(net.requests == 5);
    prefs.setSessionKey(Library::External::Service::Shadertoy, {});
    CHECK(results->count() == 0);
    CHECK(address->text().isEmpty());
    CHECK(source->toPlainText().isEmpty());
    CHECK_FALSE(approved->isEnabled());
  });
}

TEST_CASE("The registered provider displays a pasted link without fetching or granting rights", "[gfx][shadertoy]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    const Library::ContentSource* provider{};
    for(const auto& source : ctx.interfaces<Library::ContentSourceList>())
      if(source.name() == "Shadertoy") provider = &source;
    REQUIRE(provider);
    std::unique_ptr<QWidget> browser{provider->makeBrowser(ctx, nullptr)};
    auto* address = browser->findChild<QLineEdit*>("shadertoyItemLink");
    auto* approved = browser->findChild<QCheckBox*>();
    REQUIRE(address);
    REQUIRE(approved);
    browser->show();
    address->setText(page.toString());
    CHECK_FALSE(approved->isEnabled());
    CHECK_FALSE(approved->isChecked());
    CHECK_FALSE(browser->findChild<QNetworkAccessManager*>());
  });
}

TEST_CASE("A document URL drop offers only a source handoff and leaves the score alone", "[gfx][shadertoy]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& interval = score::test::base_interval(*doc);
    const auto count = interval.processes.size();
    QMimeData mime;
    mime.setUrls({page});
    const auto& handlers = ctx.interfaces<Scenario::IntervalDropHandlerList>();
    REQUIRE(handlers.drop(doc->context(), interval, {}, mime));
    QMessageBox* handoff{};
    for(auto* w : QApplication::topLevelWidgets())
      if(w->objectName() == "shadertoyDroppedPage") handoff = qobject_cast<QMessageBox*>(w);
    REQUIRE(handoff);
    CHECK(handoff->text() == page.toString());
    CHECK(handoff->buttons().size() == 2);
    CHECK_FALSE(handoff->findChild<QNetworkAccessManager*>());
    CHECK_FALSE(handoff->findChild<QLineEdit*>());
    CHECK(interval.processes.size() == count);
    handoff->close();
  });
}

TEST_CASE("Explicit shader use preserves original notices, source and limited permission offline", "[gfx][shadertoy]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir root;
    REQUIRE(root.isValid());
    const auto bytes = api({image()});
    auto r = inspect(page, bytes, Origin::LocalExport);
    const QString permission = "Test fixture: local use and conversion only";
    CHECK(importReviewed(r, permission, false, root.path()).path.isEmpty());
    CHECK(importReviewed(r, {}, true, root.path()).path.isEmpty());
    CHECK(QDir{root.path()}.isEmpty());
    const auto result = importReviewed(r, permission, true, root.path());
    INFO(result.error.toStdString());
    REQUIRE_FALSE(result.path.isEmpty());
    QDir bundle = QFileInfo{result.path}.dir();
    CHECK(readFile(bundle.filePath("original.json")) == bytes);
    const auto fs = readFile(result.path);
    CHECK(fs.contains(code.toUtf8()));
    CHECK(fs.contains(r.creator.toUtf8()));
    CHECK(fs.contains(page.toEncoded()));
    CHECK(fs.contains(permission.toUtf8()));
    const auto receipt = QJsonDocument::fromJson(readFile(bundle.filePath("receipt.json"))).object();
    CHECK(receipt.value("originalSha256").toString().toLatin1() == QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    CHECK(receipt.value("obtainedVia").toString() == "local-export");
    CHECK_FALSE(receipt.value("redistribution").toBool(true));
    auto credit = mediaCredit(result.path, root.path(), {});
    CHECK(credit.credit.contains(r.creator));
    CHECK(credit.sha256 == QCryptographicHash::hash(fs, QCryptographicHash::Sha256).toHex());
    CHECK_FALSE(credit.projectCopy);
#ifdef Q_OS_UNIX
    QTemporaryDir links;
    REQUIRE(links.isValid());
    const auto linkedRoot = links.filePath("library");
    REQUIRE(QFile::link(root.path(), linkedRoot));
    const auto linkedPath = linkedRoot + "/shaders/Shadertoy/" + bundle.dirName() + '/' + QFileInfo{result.path}.fileName();
    CHECK(mediaCredit(linkedPath, linkedRoot, {}).sha256 == credit.sha256);
    CHECK(mediaCredit(result.path, linkedRoot, {}).sha256 == credit.sha256);
#endif
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = score::test::add_process(*doc, QStringLiteral("74ca45ff-92c9-44a0-8f1a-754dea05ee1b"), result.path);
    REQUIRE(proc);
    CHECK(static_cast<Gfx::Filter::Model&>(*proc).fragment().contains(page.toString()));
    score::test::write_file(result.path, "local edits");
    CHECK(mediaCredit(result.path, root.path(), {}).credit.isEmpty());
    const auto next = importReviewed(r, permission, true, root.path());
    REQUIRE_FALSE(next.path.isEmpty());
    CHECK(next.path != result.path);
    CHECK(readFile(result.path) == "local edits");
  });
}
