#include "Shadertoy.hpp"

#include <Gfx/ShaderProgram.hpp>
#include <Library/LocalMediaFile.hpp>

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrlQuery>

#include <utility>

namespace Gfx::Shadertoy
{
namespace
{
auto tr(const char* s) { return QObject::tr(s); }
bool validId(QStringView id)
{
  if(id.size() != 6) return false;
  for(auto c : id)
    if(!(c >= u'A' && c <= u'Z') && !(c >= u'a' && c <= u'z') && !(c >= u'0' && c <= u'9'))
      return false;
  return true;
}

QNetworkRequest providerRequest(const QUrl& url, const QByteArray& accept)
{
  QNetworkRequest req{url};
  req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
  req.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
  req.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
  req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
  req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
  req.setTransferTimeout(15000);
  req.setRawHeader("Accept", accept);
  return req;
}
QByteArray sha(const QByteArray& b)
{
  return QCryptographicHash::hash(b, QCryptographicHash::Sha256).toHex();
}

QString sourceFolder(const QString& root, bool create)
{
  QString path = Library::canonicalLibraryRoot(root, create);
  for(const auto* part : {"shaders", "Shadertoy"})
    path = Library::libraryChildFolder(path, QString::fromLatin1(part), create);
  return path;
}

QString creditText(const Review& r, const QString& permission)
{
  return QStringLiteral("%1 by %2\n%3\n%4\nPermission recorded by the importer: %5\n"
                        "Converted from a single Shadertoy Image pass by ossia score. "
                        "Project copying and redistribution have not been approved.")
      .arg(r.title, r.creator, r.page.toString(), r.description, permission);
}

QByteArray convert(const Review& r, const QString& permission)
{
  QJsonObject header{{"ISFVSN", "2"}, {"INPUTS", QJsonArray{}}, {"CREDIT", r.creator},
                     {"DESCRIPTION", creditText(r, permission)}};
  auto json = QJsonDocument{header}.toJson(QJsonDocument::Compact);
  json.replace("*/", "*\\u002f");
  return "/*" + json + "*/\n"
         "#define iResolution vec3(RENDERSIZE, 1.0)\n"
         "#define iTime TIME\n#define iTimeDelta TIMEDELTA\n#define iFrame FRAMEINDEX\n"
         "#define iGlobalTime iTime\n#define iDate DATE\n"
         + r.code.toUtf8()
         + "\nvoid main() { vec4 color = vec4(0.0); mainImage(color, gl_FragCoord.xy); gl_FragColor = color; }\n";
}

bool writeNew(const QString& path, const QByteArray& bytes)
{
  QFile f{path};
  return f.open(QIODevice::WriteOnly | QIODevice::NewOnly)
         && f.write(bytes) == bytes.size() && f.flush();
}
QByteArray boundedFile(const QString& path, qsizetype max)
{
  QFileInfo info{path};
  if(!info.isFile() || info.isSymLink() || info.isJunction() || info.size() > max)
    return {};
  QFile f{path};
  if(!f.open(QIODevice::ReadOnly))
    return {};
  auto b = f.read(max + 1);
  return b.size() <= max && f.atEnd() ? b : QByteArray{};
}
}

QString shaderId(const QUrl& page)
{
  if(!page.isValid() || page.scheme() != QStringLiteral("https")
     || page.authority(QUrl::FullyEncoded) != QStringLiteral("www.shadertoy.com")
     || page.hasQuery() || page.hasFragment())
    return {};
  const auto path = page.path(QUrl::FullyEncoded);
  if(path.size() != 12 || !path.startsWith(QLatin1String("/view/")))
    return {};
  const auto id = QStringView{path}.sliced(6);
  return validId(id) ? id.toString() : QString{};
}

std::optional<QNetworkRequest> reviewRequest(const QUrl& page, const QString& key)
{
  const auto id = shaderId(page);
  if(id.isEmpty() || key.trimmed().isEmpty())
    return {};
  QUrl url{QStringLiteral("https://www.shadertoy.com/api/v1/shaders/") + id};
  QUrlQuery query;
  query.addQueryItem(QStringLiteral("key"), key);
  url.setQuery(query);
  return providerRequest(url, "application/json");
}

SearchPage parseSearch(const QByteArray& bytes)
{
  SearchPage page;
  const auto fail = [] { return SearchPage{{}, false, tr("Invalid Shadertoy search response or API access denied.")}; };
  if(bytes.isEmpty() || bytes.size() > maxSourceBytes) return fail();
  const auto obj = QJsonDocument::fromJson(bytes).object();
  const auto results = obj.value("Results");
  if(obj.contains("Error") || !results.isArray()) return fail();
  const auto array = results.toArray();
  if(array.size() > pageSize + 1) return fail();
  for(const auto& entry : array)
  {
    const auto id = entry.toString();
    if(!validId(id) || page.ids.contains(id)) return fail();
    if(page.ids.size() == pageSize) page.hasNext = true;
    else page.ids.push_back(id);
  }
  return page;
}

Fetch::Fetch(QNetworkAccessManager* transport) : m_network{transport} { }
Fetch::~Fetch() { cancel(); }

void Fetch::cancel()
{
  m_done = {};
  m_bytes.clear();
  if(auto* r = std::exchange(m_reply, nullptr))
  {
    r->disconnect(this);
    if(!r->isFinished())
      r->abort();
    r->deleteLater();
  }
}

void Fetch::finish(QString error)
{
  auto cb = std::move(m_done);
  auto bytes = error.isEmpty() ? std::move(m_bytes) : QByteArray{};
  cancel();
  if(cb)
    cb(std::move(bytes), std::move(error));
}

bool Fetch::consume()
{
  m_bytes += m_reply->read(maxSourceBytes - m_bytes.size() + 1);
  if(m_bytes.size() <= maxSourceBytes)
    return true;
  finish(tr("The Shadertoy response exceeds 512 KiB."));
  return false;
}

bool Fetch::start(const QUrl& page, const QString& key, Completed cb)
{
  cancel();
  const auto req = reviewRequest(page, key);
  if(!req)
    return false;
  return request(*req, std::move(cb));
}

bool Fetch::search(const QString& text, int pageNumber, const QString& key, Completed cb)
{
  cancel();
  const auto term = text.trimmed();
  if(key.trimmed().isEmpty() || pageNumber < 0 || pageNumber > 10000 || term.isEmpty()
     || term.size() > 128 || term == "." || term == ".." || term.contains('/') || term.contains('\\'))
    return false;
  const QByteArray encoded = "https://www.shadertoy.com/api/v1/shaders/query/" + QUrl::toPercentEncoding(term);
  auto url = QUrl::fromEncoded(encoded);
  QUrlQuery q;
  q.addQueryItem(QStringLiteral("key"), key);
  q.addQueryItem(QStringLiteral("from"), QString::number(pageNumber * pageSize));
  q.addQueryItem(QStringLiteral("num"), QString::number(pageSize + 1));
  url.setQuery(q);
  return request(providerRequest(url, "application/json"), std::move(cb));
}

bool Fetch::thumbnail(const QUrl& page, Completed cb)
{
  cancel();
  const auto id = shaderId(page);
  if(id.isEmpty()) return false;
  const QUrl url{QStringLiteral("https://www.shadertoy.com/media/shaders/") + id + QStringLiteral(".jpg")};
  return request(providerRequest(url, "image/jpeg"), std::move(cb));
}

bool Fetch::request(const QNetworkRequest& req, Completed cb)
{
  if(!m_network)
    m_network = new QNetworkAccessManager{this};
  m_done = std::move(cb);
  auto* r = m_reply = m_network->get(req);
  r->setReadBufferSize(maxSourceBytes + 1);
  connect(r, &QIODevice::readyRead, this, [this] { consume(); });
  connect(r, &QNetworkReply::finished, this, [this, r] {
    if(r != m_reply || !consume())
      return;
    const auto http = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    // Not errorString(): it can contain the API key.
    if(r->error() != QNetworkReply::NoError || http != 200)
      finish(tr("Shadertoy request unavailable or access denied (HTTP %1).").arg(http));
    else
      finish({});
  });
  auto* deadline = new QTimer{r};
  deadline->setSingleShot(true);
  connect(deadline, &QTimer::timeout, this, [this, r] {
    if(r == m_reply)
      finish(tr("The Shadertoy request timed out."));
  });
  deadline->start(30000);
  return true;
}

Review inspect(const QUrl& page, QByteArray bytes, Origin origin)
{
  Review r{.page = page, .origin = origin};
  const auto id = shaderId(page);
  if(id.isEmpty() || bytes.isEmpty() || bytes.size() > maxSourceBytes)
  {
    r.blocker = tr("A canonical item link and a JSON shader of at most 512 KiB are required.");
    return r;
  }
  const auto doc = QJsonDocument::fromJson(bytes);
  QJsonObject shader = doc.object().value("Shader").toObject();
  if(origin == Origin::LocalExport && shader.isEmpty())
    shader = doc.isArray() && doc.array().size() == 1 ? doc.array().first().toObject() : doc.object();
  const auto info = shader.value("info").toObject();
  r.title = info.value("name").toString();
  r.creator = info.value("username").toString();
  r.description = info.value("description").toString();
  if(info.value("id").toString() != id || r.creator.trimmed().isEmpty() || r.title.trimmed().isEmpty())
  {
    r.blocker = tr("The source must identify this exact shader, its title and author.");
    return r;
  }
  r.original = std::move(bytes);
  const auto passes = shader.value("renderpass").toArray();
  if(passes.size() != 1 || passes.first().toObject().value("type").toString() != QStringLiteral("image"))
  {
    r.blocker = tr("Only one Image pass is supported. Buffer, Common, cubemap and sound passes cannot be imported.");
    return r;
  }
  const auto pass = passes.first().toObject();
  r.code = pass.value("code").toString();
  const auto inputs = pass.value("inputs");
  const auto outputs = pass.value("outputs");
  if(!inputs.isArray())
    r.blocker = tr("Channel declarations are missing or malformed.");
  else if(!outputs.isArray() || outputs.toArray().size() > 1
          || (!outputs.toArray().isEmpty() && (!outputs.toArray().first().isObject()
              || outputs.toArray().first().toObject().value("channel").toInt(-1) != 0)))
    r.blocker = tr("The converter supports only the primary Image output.");
  else if(!inputs.toArray().isEmpty())
  {
    QStringList channels;
    for(const auto& input : inputs.toArray())
    {
      const auto o = input.toObject();
      auto type = o.value("ctype").toString(o.value("type").toString());
      channels << tr("channel %1 (%2)").arg(o.value("channel").toInt(-1))
                     .arg(type.isEmpty() ? tr("unknown input") : type);
    }
    r.blocker = tr("This shader depends on %1. No channel assets or permissions are imported.")
                    .arg(channels.join(QStringLiteral(", ")));
  }
  else
  {
    static const QRegularExpression comments{R"(//[^\r\n]*|/\*[\s\S]*?(?:\*/|\z))"};
    auto code = r.code;
    code.replace(comments, QStringLiteral(" "));
    static const QRegularExpression unsupported{
        R"(\b(iChannel\w*|iMouse|iSampleRate|mainSound|mainVR)\b|#\s*include\b)"};
    static const QRegularExpression mainImage{R"(\bvoid\s+mainImage\s*\()"};
    if(code.contains(QChar::Null) || !code.contains(mainImage))
      r.blocker = tr("No valid Image entry point was supplied.");
    else if(const auto m = unsupported.match(code); m.hasMatch())
      r.blocker = tr("This converter cannot reproduce %1. Use the source page instead.").arg(m.captured());
  }
  return r;
}

ImportResult importReviewed(const Review& r, const QString& permission, bool acknowledged, const QString& root)
{
  if(!r.blocker.isEmpty() || r.original.isEmpty() || !acknowledged
     || permission.trimmed().isEmpty() || permission.size() > 2048)
    return {{}, tr("Review the author's terms and record permission for local use and conversion first.")};
  const auto id = shaderId(r.page);
  if(id.isEmpty())
    return {{}, tr("Invalid Shadertoy item link.")};
  const auto fs = convert(r, permission);
  const auto [processed, error] = ProgramCache::instance().get(ShaderSource{{}, QString::fromUtf8(fs)});
  if(!processed)
    return {{}, tr("The conversion does not compile for the active graphics backend: %1").arg(error)};

  const auto folder = sourceFolder(root, true);
  if(folder.isEmpty())
    return {{}, tr("Cannot open a safe Shadertoy folder in the User Library.")};
  QTemporaryDir stage{folder + QStringLiteral("/.import-XXXXXX")};
  if(!stage.isValid())
    return {{}, stage.errorString()};
  const QString filename = id + QStringLiteral(".fs");
  const QJsonObject receipt{
      {"version", 1}, {"provider", "Shadertoy"}, {"id", id}, {"variant", "single-image-isf-v1"},
      {"name", r.title}, {"creator", r.creator}, {"sourceUrl", r.page.toString()},
      {"obtainedVia", r.origin == Origin::OfficialApi ? "official-api" : "local-export"},
      {"termsUrl", "https://www.shadertoy.com/terms"}, {"permission", permission},
      {"reviewedAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
      {"projectCopy", false}, {"redistribution", false}, {"original", "original.json"},
      {"originalSha256", QString::fromLatin1(sha(r.original))}, {"originalSize", r.original.size()},
      {"path", filename}, {"sha256", QString::fromLatin1(sha(fs))}, {"size", fs.size()}};
  const auto receiptBytes = QJsonDocument{receipt}.toJson();
  if(!writeNew(stage.filePath("original.json"), r.original)
     || !writeNew(stage.filePath("receipt.json"), receiptBytes)
     || !writeNew(stage.filePath(filename), fs))
    return {{}, tr("Could not write the shader, original and permission receipt.")};
  QDir parent{folder};
  const auto stageName = QFileInfo{stage.path()}.fileName();
  const QString name = id + '-' + stageName.mid(8);
  if(!parent.rename(stageName, name))
    return {{}, tr("Could not publish the reviewed shader. Existing files were not replaced.")};
  stage.setAutoRemove(false);
  return {QDir{parent.filePath(name)}.filePath(filename), {}};
}

Library::MediaCredit mediaCredit(const QString& path, const QString& root, std::stop_token stop)
{
  if(stop.stop_requested() || !path.endsWith(QLatin1String(".fs"), Qt::CaseInsensitive))
    return {};
  QFileInfo file{path};
  const QFileInfo bundle{file.absolutePath()};
  const auto folder = sourceFolder(root, false);
  const auto selected = QDir::cleanPath(QDir{QDir::fromNativeSeparators(root)}.filePath(QStringLiteral("shaders/Shadertoy")));
  if(folder.isEmpty() || (bundle.absolutePath() != folder && bundle.absolutePath() != selected)
     || Library::isLinkedEntry(bundle) || Library::isLinkedEntry(file))
    return {};
  QDir dir{bundle.absoluteFilePath()};
  const auto receipt = QJsonDocument::fromJson(boundedFile(dir.filePath("receipt.json"), maxSourceBytes)).object();
  const QUrl page{receipt.value("sourceUrl").toString()};
  const auto id = shaderId(page);
  const auto permission = receipt.value("permission").toString();
  if(id.isEmpty() || file.fileName() != id + ".fs" || stop.stop_requested()
     || receipt.value("version") != 1 || receipt.value("provider") != "Shadertoy"
     || receipt.value("id") != id || receipt.value("variant") != "single-image-isf-v1"
     || receipt.value("path") != file.fileName() || permission.trimmed().isEmpty())
    return {};
  const auto original = boundedFile(dir.filePath("original.json"), maxSourceBytes);
  if(original.isEmpty() || sha(original) != receipt.value("originalSha256").toString().toLatin1() || stop.stop_requested())
    return {};
  const auto review = inspect(page, original, Origin::LocalExport);
  if(!review.blocker.isEmpty())
    return {};
  const auto bytes = boundedFile(path, maxSourceBytes * 4);
  const auto digest = sha(bytes);
  if(bytes.isEmpty() || digest != receipt.value("sha256").toString().toLatin1()
     || bytes != convert(review, permission) || stop.stop_requested())
    return {};
  return {.credit = creditText(review, permission), .sha256 = digest, .projectCopy = false, .companions = {}};
}
}
