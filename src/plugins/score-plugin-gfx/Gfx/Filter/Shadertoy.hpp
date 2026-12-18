#pragma once

#include <Library/MediaCredit.hpp>

#include <QNetworkRequest>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <score_plugin_gfx_export.h>

#include <functional>
#include <optional>
#include <stop_token>

class QNetworkAccessManager;
class QNetworkReply;

namespace Gfx::Shadertoy
{
inline constexpr qsizetype maxSourceBytes = 512 * 1024;
enum class Origin { OfficialApi, LocalExport };

SCORE_PLUGIN_GFX_TEST_EXPORT QString shaderId(const QUrl& page);
SCORE_PLUGIN_GFX_TEST_EXPORT std::optional<QNetworkRequest>
reviewRequest(const QUrl& page, const QString& authorizedKey);

inline constexpr int pageSize = 6;
struct SearchPage { QStringList ids; bool hasNext{}; QString error; };
SCORE_PLUGIN_GFX_TEST_EXPORT SearchPage parseSearch(const QByteArray&);

//! One bounded lookup at a time; cancel() discards the callback.
class SCORE_PLUGIN_GFX_TEST_EXPORT Fetch final : public QObject
{
public:
  using Completed = std::function<void(QByteArray, QString)>;
  explicit Fetch(QNetworkAccessManager* transport = nullptr);
  ~Fetch() override;
  bool start(const QUrl& page, const QString& authorizedKey, Completed);
  bool search(const QString& text, int pageNumber, const QString& authorizedKey, Completed);
  bool thumbnail(const QUrl& page, Completed);
  void cancel();
  bool active() const noexcept { return m_reply != nullptr; }

private:
  bool request(const QNetworkRequest&, Completed);
  bool consume();
  void finish(QString error);
  QNetworkAccessManager* m_network{};
  QNetworkReply* m_reply{};
  QByteArray m_bytes;
  Completed m_done;
};

struct Review
{
  QUrl page;
  Origin origin{};
  QString title, creator, description, code, blocker;
  QByteArray original;
};
//! Parses the source as data; does not compile or touch disk.
SCORE_PLUGIN_GFX_TEST_EXPORT Review inspect(const QUrl&, QByteArray bytes, Origin);

struct ImportResult { QString path, error; };
//! Compiles the conversion, then publishes the original, conversion and receipt together.
SCORE_PLUGIN_GFX_TEST_EXPORT ImportResult importReviewed(
    const Review&, const QString& permission, bool acknowledged, const QString& libraryRoot);
SCORE_PLUGIN_GFX_TEST_EXPORT Library::MediaCredit
mediaCredit(const QString& file, const QString& libraryRoot, std::stop_token stop);
}
