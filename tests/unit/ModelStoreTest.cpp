#include <Library/Catalog/ModelStore.hpp>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QTemporaryDir>
#include <QTimer>
#include <QtNetwork/qtnetworkglobal.h>
#if QT_CONFIG(ssl)
#include <QNetworkProxy>
#include <QSslKey>
#include <QSslServer>
#endif

#include <catch2/catch_test_macros.hpp>
#include <filesystem>

#if SCORE_MODEL_STORE_LIBARCHIVE
#include <archive.h>
#include <archive_entry.h>
#endif

namespace
{
namespace Store = Library::ModelStore;
QByteArray json(const QJsonObject& o) { return QJsonDocument{o}.toJson(QJsonDocument::Compact); }
QString sha(const QByteArray& b) { return QCryptographicHash::hash(b, QCryptographicHash::Sha256).toHex(); }
void put(const QString& path, const QByteArray& bytes)
{
  REQUIRE(QDir{}.mkpath(QFileInfo{path}.absolutePath()));
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  REQUIRE(f.write(bytes) == bytes.size());
}
QByteArray get(const QString& path)
{
  QFile f{path};
  REQUIRE(f.open(QIODevice::ReadOnly));
  return f.readAll();
}
QJsonObject object(const QString& path) { return QJsonDocument::fromJson(get(path)).object(); }
void good(const Store::Result& r) { INFO(r.error.toStdString()); REQUIRE(r.error.isEmpty()); }
void bad(const Store::Result& r) { REQUIRE_FALSE(r.error.isEmpty()); REQUIRE(r.path.isEmpty()); }
QJsonObject member(const QString& source, const QString& path, const QByteArray& data)
{
  return {{"source", source}, {"path", path}, {"size", data.size()}, {"sha256", sha(data)}};
}
struct Fixture
{
  QTemporaryDir tmp;
  QString root = tmp.path() + "/content", sources = tmp.path() + "/sources";
  QByteArray model = "original model", sidecar = "token list";
  QString external = "<LIBRARY>:packages/voices/vad", control = "ctc_graph=HLG.fst";
  QJsonObject factory{{"Uuid", "b44d484a-86cf-4a4d-9398-ddfda6eafc18"}, {"Effect", ""}};
  QJsonArray rows{QJsonArray{0, QJsonObject{{"Float", 0.5}}, "Threshold"},
                  QJsonArray{7, QJsonObject{{"String", external}}, "Model folder"},
                  QJsonArray{8, QJsonObject{{"String", control}}},
                  QJsonArray{9, QJsonObject{{"String", ""}}},
                  QJsonArray{10, QJsonObject{{"String", "the artist typed a prompt"}}},
                  QJsonArray{11, QJsonObject{{"String", external}}, "Unrelated text with identical spelling"}};
  QJsonObject preset{{"Key", factory}, {"Name", "Test"}, {"Category", "VAD"}, {"Description", "Original envelope"}, {"Preset", rows}};
  QJsonObject binding{{"inlet", 7}, {"value", external}, {"path", "vad"}};
  QJsonObject item{{"id", "voice-one"}, {"kind", "preset"}, {"factory", factory}, {"rights", "Local import only"},
                   {"blockers", QJsonArray{}}, {"preset", preset}, {"presetPath", "voices/presets/vad.scp"}, {"presetSha256", sha(json(preset))},
                   {"bindings", QJsonArray{binding}}, {"members", QJsonArray{member("voices/vad/model.onnx", "vad/model.onnx", model),
                                                                         member("voices/vad/tokens.txt", "vad/tokens.txt", sidecar)}}};
  QString jobs = root + "/library-assets/jobs", pkg = root + "/packages/library-explorer", active = pkg + "/presets/voice-one.scp";
  QString receipt = jobs + "/receipts/voice-one.json", pending = jobs + "/pending/voice-one.json";
  Fixture()
  {
    REQUIRE(tmp.isValid());
    REQUIRE(QDir{}.mkpath(root));
    put(sources + "/voices/vad/model.onnx", model);
    put(sources + "/voices/vad/tokens.txt", sidecar);
    put(sources + "/voices/presets/vad.scp", json(preset));
  }
  QString layout() const { return root + "/library-assets/layouts/" + object(receipt)["layout"].toString(); }
  QString blob(const QByteArray& b) const { auto h = sha(b); return root + "/library-assets/blobs/" + h.left(2) + '/' + h; }
  void install() { auto r = Store::install(item, sources, root); good(r); REQUIRE(r.path == active); }
  QJsonObject changed(const QByteArray& newer)
  {
    auto next = item;
    auto files = item["members"].toArray();
    files[0] = member("voices/vad/revision2.onnx", "vad/model.onnx", newer);
    next["members"] = files;
    return next;
  }
};
}

TEST_CASE("Verified imports relocate only the locked control and keep artist files independent", "[model-store]")
{
  Fixture f;
  auto cold = Store::plan(f.item, f.sources, f.root);
  REQUIRE(cold.error.isEmpty());
  REQUIRE(cold.logicalBytes == f.model.size() + f.sidecar.size());
  REQUIRE(cold.cachedBytes == 0);
  REQUIRE(cold.networkBytes == 0);
  REQUIRE(cold.peakBytes >= 2 * cold.logicalBytes);
  good(Store::existing(f.item, f.sources));
  REQUIRE_FALSE(QFileInfo::exists(f.jobs));
  f.install();
  good(Store::verify(f.item, f.root));
  const auto layout = f.layout();
  auto expected = f.preset;
  auto rows = f.rows;
  auto relocated = rows.at(1).toArray();
  const QString rewritten = "<LIBRARY>:" + QDir{f.root}.relativeFilePath(layout) + "/vad";
  relocated[1] = QJsonObject{{"String", rewritten}};
  rows[1] = relocated;
  expected["Preset"] = rows;
  REQUIRE(object(f.active) == expected);
  REQUIRE(get(f.sources + "/voices/presets/vad.scp") == json(f.preset));
  REQUIRE(get(layout + "/vad/model.onnx") == f.model);
  REQUIRE(get(f.blob(f.model)) == f.model);
  put(f.sources + "/voices/vad/model.onnx", "artist changed original");
  bad(Store::existing(f.item, f.sources));
  REQUIRE(get(layout + "/vad/model.onnx") == f.model);
  REQUIRE(Store::hasReceipt(f.item, f.root));
  REQUIRE(Store::installedPath(f.item, f.root) == f.active);
  auto cosmetic = f.item;
  cosmetic["rights"] = "Edited rights text";
  cosmetic["description"] = "Edited description";
  cosmetic["tags"] = QJsonArray{"vad"};
  REQUIRE(Store::installedPath(cosmetic, f.root) == f.active);
  auto warm = Store::plan(f.item, {}, f.root);
  REQUIRE(warm.error.isEmpty());
  REQUIRE(warm.cachedBytes == cold.logicalBytes);
  REQUIRE(warm.networkBytes == 0);
  auto second = f.item;
  second["id"] = "voice-two";
  auto another = Store::install(second, {}, f.root);
  good(another);
  REQUIRE(another.path != f.active);
  REQUIRE(object(f.jobs + "/receipts/voice-two.json")["layout"] == object(f.receipt)["layout"]);
  good(Store::remove(f.item, f.root));
  REQUIRE_FALSE(QFileInfo::exists(f.active));
  REQUIRE_FALSE(Store::hasReceipt(f.item, f.root));
  REQUIRE(get(layout + "/vad/model.onnx") == f.model);
  REQUIRE(get(f.blob(f.model)) == f.model);
  REQUIRE(get(f.blob(f.sidecar)) == f.sidecar);
  good(Store::verify(second, f.root));
  good(Store::remove(second, f.root));
  REQUIRE_FALSE(QFileInfo::exists(layout));
  REQUIRE_FALSE(QFileInfo::exists(f.blob(f.model)));
  REQUIRE_FALSE(QFileInfo::exists(f.blob(f.sidecar)));
  REQUIRE(QDir{f.jobs + "/manifests"}.isEmpty());
  REQUIRE(get(f.sources + "/voices/vad/tokens.txt") == f.sidecar);
}

TEST_CASE("An update stages separately and repair uses the installed lock, not the latest item", "[model-store]")
{
  Fixture f;
  f.install();
  auto layout = f.layout();
  const auto previous = get(f.active), oldReceipt = get(f.receipt);
  QByteArray newer = "replacement model";
  auto next = f.changed(newer);
  put(f.sources + "/voices/vad/revision2.onnx", QByteArray(newer.size(), 'X'));
  bad(Store::install(next, f.sources, f.root));
  REQUIRE(get(f.active) == previous);
  REQUIRE(get(f.receipt) == oldReceipt);
  REQUIRE_FALSE(QFileInfo::exists(f.blob(newer)));
  put(f.sources + "/voices/vad/revision2.onnx", newer);
  std::stop_source stop;
  stop.request_stop();
  bad(Store::install(next, f.sources, f.root, stop.get_token()));
  REQUIRE(get(f.receipt) == oldReceipt);
  REQUIRE(QFile::remove(layout + "/vad/model.onnx"));
  REQUIRE(QFile::remove(f.active));
  REQUIRE(Store::installedPath(f.item, f.root).isEmpty());
  bad(Store::verify(f.item, f.root));
  good(Store::repair(next, {}, f.root));
  REQUIRE(get(f.active) == previous);
  REQUIRE(get(layout + "/vad/model.onnx") == f.model);
  good(Store::install(next, f.sources, f.root));
  REQUIRE(Store::installedPath(f.item, f.root).isEmpty());
  REQUIRE(Store::installedPath(next, f.root) == f.active);
  REQUIRE(f.layout() != layout);
  REQUIRE(get(layout + "/vad/model.onnx") == f.model);
  REQUIRE(get(f.layout() + "/vad/model.onnx") == newer);
  good(Store::remove(next, f.root));
  REQUIRE_FALSE(QFileInfo::exists(f.blob(newer)));
  REQUIRE_FALSE(QFileInfo::exists(f.blob(f.model)));
  REQUIRE_FALSE(QFileInfo::exists(layout));
  REQUIRE(QDir{f.root + "/library-assets/layouts"}.isEmpty());
}

TEST_CASE("Writable cache inodes are resealed and an existing projection is repaired by verified copy", "[model-store]")
{
  Fixture f;
  REQUIRE(QDir{}.mkpath(QFileInfo{f.blob(f.model)}.absolutePath()));
  std::error_code ec;
  std::filesystem::create_hard_link(QFileInfo{f.sources + "/voices/vad/model.onnx"}.filesystemFilePath(),
                                    QFileInfo{f.blob(f.model)}.filesystemFilePath(), ec);
  if(ec) SKIP("Local filesystem does not support hard links");
  f.install();
  const QString projected = f.layout() + "/vad/model.onnx";
  put(f.sources + "/voices/vad/model.onnx", "artist edit");
  REQUIRE(get(f.blob(f.model)) == f.model);
  REQUIRE(get(projected) == f.model);
  REQUIRE_FALSE(QFileInfo{f.blob(f.model)}.permissions().testFlag(QFile::WriteOwner));
  // An existing projection cannot be hard-linked in place. Exercise the same
  // verified atomic copy used when a blobs -> layouts link fails across volumes.
  REQUIRE(QFile::remove(projected));
  put(projected, "damaged");
  good(Store::repair(f.item, f.sources, f.root));
  REQUIRE(get(f.blob(f.model)) == f.model);
  REQUIRE(get(projected) == f.model);
  REQUIRE_FALSE(std::filesystem::equivalent(QFileInfo{projected}.filesystemFilePath(),
                                            QFileInfo{f.blob(f.model)}.filesystemFilePath()));
}

TEST_CASE("Package-root links are read-only trust boundaries, not permission to traverse nested escapes", "[model-store]")
{
  Fixture f;
  const QString selected = f.tmp.path() + "/chosen";
  REQUIRE(QDir{}.mkpath(selected));
  std::error_code ec;
  auto linkDir = [&](const QString& from, const QString& to) {
    std::filesystem::create_directory_symlink(QFileInfo{from}.filesystemFilePath(), QFileInfo{to}.filesystemFilePath(), ec);
  };
  linkDir(f.sources + "/voices", selected + "/voices");
  if(ec) SKIP("Directory symlinks not supported for this user");
  good(Store::existing(f.item, selected));
  good(Store::install(f.item, selected, f.root));
  REQUIRE(get(f.sources + "/voices/presets/vad.scp") == json(f.preset));
  const QString outside = f.tmp.path() + "/outside";
  REQUIRE(QDir{}.rename(f.sources + "/voices/vad", outside));
  linkDir(outside, f.sources + "/voices/vad");
  REQUIRE_FALSE(ec);
  bad(Store::existing(f.item, selected));
  const QString other = f.tmp.path() + "/other";
  REQUIRE(QDir{}.mkpath(other));
  bad(Store::install(f.item, selected, other));
  REQUIRE(get(outside + "/model.onnx") == f.model);
}

TEST_CASE("Managed publication does not adopt a pack, edited preset, or filesystem escape", "[model-store]")
{
  Fixture f;
  SECTION("pre-existing package")
  {
    put(f.pkg + "/keep", "artist's package");
    bad(Store::install(f.item, f.sources, f.root));
    REQUIRE(get(f.pkg + "/keep") == "artist's package");
    REQUIRE_FALSE(QFileInfo::exists(f.pkg + "/.discover-managed"));
  }
  SECTION("file in owned pack without receipt")
  {
    f.install();
    REQUIRE(QFile::remove(f.receipt));
    bad(Store::install(f.item, f.sources, f.root));
    bad(Store::remove(f.item, f.root));
    REQUIRE(QFileInfo::exists(f.active));
  }
  SECTION("edited managed pointer")
  {
    f.install();
    put(f.active, "artist's edited version");
    bad(Store::remove(f.item, f.root));
    bad(Store::repair(f.item, f.sources, f.root));
    bad(Store::install(f.item, f.sources, f.root));
    REQUIRE(get(f.active) == "artist's edited version");
  }
  SECTION("destination ancestor links")
  {
    int n{};
    for(const auto& ancestor : QStringList{"library-assets", "library-assets/jobs", "library-assets/blobs", "library-assets/layouts", "packages"})
    {
      const QString root = f.root + '/' + QString::number(++n);
      const QString link = root + '/' + ancestor;
      REQUIRE(QDir{}.mkpath(QFileInfo{link}.absolutePath()));
      std::error_code ec;
      std::filesystem::create_directory_symlink(QFileInfo{f.sources}.filesystemFilePath(), QFileInfo{link}.filesystemFilePath(), ec);
      if(ec) SKIP("Directory symlinks not supported for this user");
      bad(Store::install(f.item, f.sources, root));
      REQUIRE(QDir{f.sources}.entryList(QDir::AllEntries | QDir::NoDotAndDotDot) == QStringList{"voices"});
    }
  }
  SECTION("symlink replaces final .scp")
  {
    f.install();
    REQUIRE(QFile::remove(f.active));
    std::error_code ec;
    std::filesystem::create_symlink(QFileInfo{f.sources + "/voices/presets/vad.scp"}.filesystemFilePath(), QFileInfo{f.active}.filesystemFilePath(), ec);
    if(ec) SKIP("Symlinks not supported for this user");
    bad(Store::install(f.item, f.sources, f.root));
    bad(Store::remove(f.item, f.root));
    REQUIRE(get(f.active) == json(f.preset));
    REQUIRE(QFileInfo{f.active}.isSymLink());
  }
  SECTION("another writer holds the root")
  {
    REQUIRE(QDir{}.mkpath(f.jobs));
    QLockFile lock{f.jobs + "/writer.lock"};
    REQUIRE(lock.tryLock());
    bad(Store::install(f.item, f.sources, f.root));
    REQUIRE_FALSE(QFileInfo::exists(f.active));
  }
}

TEST_CASE("Preset journals finish or roll back using published bytes, never the filename", "[model-store]")
{
  Fixture f;
  f.install();
  const auto rec = object(f.receipt);
  auto journal = [&](QJsonObject old, QJsonObject next, QString before) {
    put(f.pending, json({{"schema", 1}, {"id", "voice-one"}, {"old", old}, {"next", next}, {"before", before}}));
  };
  SECTION("preset published but no receipt")
  {
    REQUIRE(QFile::remove(f.receipt));
    journal({}, rec, {});
    good(Store::recover(f.root));
    REQUIRE(object(f.receipt) == rec);
    REQUIRE_FALSE(QFileInfo::exists(f.pending));
  }
  SECTION("removal interrupted before preset unlink")
  {
    journal(rec, {}, rec["presetSha256"].toString());
    good(Store::recover(f.root));
    REQUIRE(object(f.receipt) == rec);
    REQUIRE(get(f.active).size() > 0);
  }
  SECTION("removal interrupted after preset unlink")
  {
    REQUIRE(QFile::remove(f.active));
    journal(rec, {}, rec["presetSha256"].toString());
    good(Store::recover(f.root));
    REQUIRE_FALSE(Store::hasReceipt(f.item, f.root));
    REQUIRE(get(f.blob(f.model)) == f.model);
  }
  SECTION("unrelated bytes during interruption")
  {
    put(f.active, "artist recovered this");
    journal(rec, {}, rec["presetSha256"].toString());
    bad(Store::recover(f.root));
    REQUIRE(QFileInfo::exists(f.pending));
    REQUIRE(get(f.active) == "artist recovered this");
    auto second = f.item;
    second["id"] = "voice-two";
    good(Store::install(second, f.sources, f.root));
    bad(Store::install(f.item, f.sources, f.root));
    REQUIRE(get(f.active) == "artist recovered this");
  }
}

TEST_CASE("A writer sweeps staging directories left by an interrupted process", "[model-store]")
{
  Fixture f;
  f.install();
  const QString stage = f.root + "/library-assets/layouts/.stage-abc123", reserve = f.root + "/packages/.discover-abc123";
  put(stage + "/vad/model.onnx", f.model);
  put(reserve + "/.discover-managed", "partial");
  good(Store::recover(f.root));
  REQUIRE_FALSE(QFileInfo::exists(stage));
  REQUIRE_FALSE(QFileInfo::exists(reserve));
  good(Store::verify(f.item, f.root));
}

TEST_CASE("Datasets publish a managed layout and receipt but no preset", "[model-store]")
{
  Fixture f;
  f.item["kind"] = "dataset";
  bad(Store::existing(f.item, f.sources)); // the sibling presets directory is not part of the split
  auto r = Store::install(f.item, f.sources, f.root);
  good(r);
  REQUIRE(r.path == f.layout());
  REQUIRE_FALSE(QFileInfo::exists(f.pkg));
  good(Store::verify(f.item, f.root));
  good(Store::remove(f.item, f.root));
  REQUIRE_FALSE(QFileInfo::exists(r.path));
  REQUIRE_FALSE(QFileInfo::exists(f.blob(f.sidecar)));
}

TEST_CASE("Unsafe catalog paths and stale control assertions never publish", "[model-store]")
{
  Fixture f;
  SECTION("path safety")
  {
    for(auto path : QStringList{"../x", "a/../x", "/abs", "C:x", "a\\b", "con.txt", "a/LPT2.dat", "x.", "x ", "", "vad", "VAD/n", "vad/model.onnx/n", "vad/model.onnx"})
    {
      auto files = f.item["members"].toArray();
      files.append(member("voices/vad/model.onnx", path, f.model));
      auto malformed = f.item;
      malformed["members"] = files;
      INFO(path.toStdString());
      bad(Store::install(malformed, f.sources, f.root));
    }
  }
  SECTION("path value disagrees with original")
  {
    f.binding["value"] = "not the original";
    f.item["bindings"] = QJsonArray{f.binding};
    bad(Store::install(f.item, f.sources, f.root));
  }
  SECTION("duplicate inlet")
  {
    f.rows.append(f.rows.at(1));
    f.preset["Preset"] = f.rows;
    f.item["preset"] = f.preset;
    bad(Store::install(f.item, f.sources, f.root));
  }
  REQUIRE_FALSE(QFileInfo::exists(f.active));
}

#if SCORE_MODEL_STORE_LIBARCHIVE
TEST_CASE("A locked archive verifies outer and inner bytes before layout publication", "[model-store]")
{
  Fixture f;
  const QString path = f.tmp.path() + "/source.tar.gz";
  auto* writer = archive_write_new();
  REQUIRE(writer);
  REQUIRE(archive_write_add_filter_gzip(writer) == ARCHIVE_OK);
  REQUIRE(archive_write_set_format_pax_restricted(writer) == ARCHIVE_OK);
  REQUIRE(archive_write_open_filename(writer, QFile::encodeName(path).constData()) == ARCHIVE_OK);
  QString first = "model.onnx", second = "tokens.txt";
  bool shouldPass{};
  SECTION("exact member list") { shouldPass = true; }
  SECTION("case collision") { second = "MODEL.onnx"; }
  SECTION("unexpected file") { second = "extra.txt"; }
  SECTION("parent path") { second = "../outside.txt"; }
  for(const auto& name : {first, second})
  {
    auto e = archive_entry_new();
    archive_entry_set_pathname(e, name.toUtf8().constData());
    archive_entry_set_filetype(e, AE_IFREG);
    archive_entry_set_perm(e, 0644);
    const auto& bytes = name == first ? f.model : f.sidecar;
    archive_entry_set_size(e, bytes.size());
    REQUIRE(archive_write_header(writer, e) == ARCHIVE_OK);
    REQUIRE(archive_write_data(writer, bytes.data(), bytes.size()) == bytes.size());
    archive_entry_free(e);
  }
  REQUIRE(archive_write_close(writer) == ARCHIVE_OK);
  archive_write_free(writer);
  const auto transport = get(path);
  auto files = f.item["members"].toArray();
  for(qsizetype i = 0; i < files.size(); ++i)
  {
    auto m = files.at(i).toObject();
    m["archive"] = QJsonObject{{"size", transport.size()}, {"sha256", sha(transport)}, {"format", "tar.gz"},
                               {"url", "https://example.invalid/test.tar.gz"}, {"member", i ? "tokens.txt" : "model.onnx"}};
    files[i] = m;
  }
  f.item["members"] = files;
  auto p = Store::plan(f.item, {}, f.root);
  REQUIRE(p.error.isEmpty());
  REQUIRE(p.networkBytes == transport.size()); // counted once, not per member
  // Completed but not-yet-promoted outer download: no network contact.
  put(f.jobs + "/transfers/" + sha(transport) + ".part", transport);
  auto r = Store::install(f.item, {}, f.root);
  if(shouldPass) { good(r); good(Store::verify(f.item, f.root)); }
  else { bad(r); REQUIRE_FALSE(QFileInfo::exists(f.active)); }
}
#endif

#if QT_CONFIG(ssl)
TEST_CASE("A cancelled HTTPS transfer resumes only on the matching strong validator and range", "[model-store]")
{
  if(!QCoreApplication::instance())
  {
    static int argc = 1;
    static char name[] = "model-store-test";
    static char* argv[] = {name, nullptr};
    static QCoreApplication app{argc, argv};
  }
  if(!QSslSocket::supportsSsl()) SKIP("TLS backend unavailable");
  // Private loopback-only trust root, installed only in this process for this test.
  const QSslCertificate cert{QByteArrayLiteral(
      "-----BEGIN CERTIFICATE-----\n"
      "MIIBYTCCAQagAwIBAgIBATAKBggqhkjOPQQDAjAkMSIwIAYDVQQDDBltb2RlbC1z\n"
      "dG9yZS1sb29wYmFjay50ZXN0MCAXDTIwMDEwMTAwMDAwMFoYDzIxMjAwMTAxMDAw\n"
      "MDAwWjAkMSIwIAYDVQQDDBltb2RlbC1zdG9yZS1sb29wYmFjay50ZXN0MFkwEwYH\n"
      "KoZIzj0CAQYIKoZIzj0DAQcDQgAEt3bDcG6GAbj+KTbvM/aIG4xr5fnPrIkY2SOU\n"
      "Midcu5tBJbY/tDwnGfO4IcJ0rONgpYhzpQzXHFtrrXlU3feQyKMnMCUwEgYDVR0T\n"
      "AQH/BAgwBgEB/wIBADAPBgNVHREECDAGhwR/AAABMAoGCCqGSM49BAMCA0kAMEYC\n"
      "IQD5Bbpn37g8eXN5lGN2IuJAuyZ+ewlmL3wDVgZh3QTYGQIhALr4XPRFM2+LzmCA\n"
      "jUu2fL4kuA/rPNwT82CvDEe/A5bQ\n-----END CERTIFICATE-----\n")};
  const QSslKey key{QByteArrayLiteral(
      "-----BEGIN EC PRIVATE KEY-----\n"
      "MHcCAQEEIOp9wleImfCcIOPH6SBeqSCQAZFL9wSzy33hNyFXrChLoAoGCCqGSM49\n"
      "AwEHoUQDQgAEt3bDcG6GAbj+KTbvM/aIG4xr5fnPrIkY2SOUMidcu5tBJbY/tDwn\n"
      "GfO4IcJ0rONgpYhzpQzXHFtrrXlU3feQyA==\n-----END EC PRIVATE KEY-----\n"), QSsl::Ec};
  struct Restore
  {
    QSslConfiguration ssl = QSslConfiguration::defaultConfiguration();
    QNetworkProxy proxy = QNetworkProxy::applicationProxy();
    ~Restore() { QSslConfiguration::setDefaultConfiguration(ssl); QNetworkProxy::setApplicationProxy(proxy); }
  } previous;
  auto ssl = previous.ssl;
  ssl.addCaCertificate(cert);
  QSslConfiguration::setDefaultConfiguration(ssl);
  QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
  ssl.setPrivateKey(key);
  ssl.setLocalCertificate(cert);
  ssl.setPeerVerifyMode(QSslSocket::VerifyNone);
  QSslServer server;
  server.setSslConfiguration(ssl);
  REQUIRE(server.listen(QHostAddress::LocalHost));
  Fixture f;
  QByteArray payload(128 * 1024, 'x');
  payload.back() = 'y';
  constexpr qsizetype partial = 32 * 1024;
  auto remote = member({}, "audio/example.wav", payload);
  remote["url"] = QStringLiteral("https://127.0.0.1:%1/model").arg(server.serverPort());
  f.item["members"] = QJsonArray{remote};
  f.item["kind"] = "dataset";
  bad(Store::install(f.item, {}, f.root, {}, 0)); // cannot start a transfer outside the reviewed budget
  QByteArrayList requests;
  enum { Resume, Changed, InvalidRange, Oversized } behavior{};
  SECTION("matching validator and Content-Range") { behavior = Resume; }
  SECTION("changed validator forces full request") { behavior = Changed; }
  SECTION("bad Content-Range forces full request") { behavior = InvalidRange; }
  SECTION("over-budget HTTP content length rejected") { behavior = Oversized; }
  QObject::connect(&server, &QTcpServer::pendingConnectionAvailable, &server, [&] {
    auto* s = server.nextPendingConnection();
    auto respond = [&, s] {
      if(!s->peek(s->bytesAvailable()).contains("\r\n\r\n")) return;
      requests.append(s->readAll());
      auto len = QByteArray::number(payload.size());
      if(requests.size() == 1)
      {
        s->write("HTTP/1.1 200 OK\r\nContent-Length: " + len + "\r\nETag: \"rev1\"\r\n\r\n" + payload.left(partial));
        return; // genuine live transfer suspended with a partial on disk
      }
      if(requests.size() == 2 && behavior != Oversized)
      {
        const QByteArray range = QByteArray::number(behavior == InvalidRange ? 1 : partial) + '-' + QByteArray::number(payload.size() - 1) + '/' + len;
        auto tag = behavior == Changed ? "\"rev2\"" : "\"rev1\"";
        s->write("HTTP/1.1 206 Partial Content\r\nContent-Range: bytes " + range
                 + "\r\nETag: " + tag + "\r\nContent-Length: " + QByteArray::number(payload.size() - partial)
                 + "\r\nConnection: close\r\n\r\n" + payload.mid(partial));
      }
      else if(behavior == Oversized)
        s->write("HTTP/1.1 206 Partial Content\r\nContent-Range: bytes " + QByteArray::number(partial) + '-'
                 + QByteArray::number(payload.size() - 1) + '/' + len + "\r\nETag: \"rev1\"\r\nContent-Length: "
                 + QByteArray::number(payload.size() - partial + 1) + "\r\nConnection: close\r\n\r\n");
      else s->write("HTTP/1.1 200 OK\r\nContent-Length: " + len + "\r\nConnection: close\r\n\r\n" + payload);
      s->disconnectFromHost();
    };
    QObject::connect(s, &QIODevice::readyRead, s, respond);
    if(s->bytesAvailable()) respond();
  });
  const QString part = f.jobs + "/transfers/" + sha(payload) + ".part";
  std::stop_source cancel;
  QTimer observe, deadline;
  QObject::connect(&observe, &QTimer::timeout, [&] {
    if(QFileInfo{part}.size() >= partial) cancel.request_stop();
  });
  QObject::connect(&deadline, &QTimer::timeout, [&] { cancel.request_stop(); });
  observe.start(10);
  deadline.start(3000);
  auto first = Store::install(f.item, {}, f.root, cancel.get_token());
  deadline.stop(); observe.stop();
  INFO(first.error.toStdString());
  REQUIRE(first.error == "Cancelled");
  REQUIRE(get(part) == payload.left(partial));
  REQUIRE_FALSE(Store::hasReceipt(f.item, f.root));
  auto next = Store::install(f.item, {}, f.root);
  REQUIRE(requests.size() >= 2);
  REQUIRE(requests.at(1).toLower().contains("range: bytes=32768-\r\n"));
  REQUIRE(requests.at(1).toLower().contains("if-range: \"rev1\"\r\n"));
  if(behavior == Oversized) { bad(next); REQUIRE_FALSE(Store::hasReceipt(f.item, f.root)); }
  else
  {
    good(next);
    REQUIRE(get(next.path + "/audio/example.wav") == payload);
    REQUIRE_FALSE(QFileInfo::exists(part));
    REQUIRE(requests.size() == (behavior == Resume ? 2 : 3));
    if(requests.size() == 3) REQUIRE_FALSE(requests.at(2).toLower().contains("\r\nrange:"));
  }
}
#endif
