#pragma once

#include <QByteArray>
#include <QDeadlineTimer>
#include <QList>
#include <QObject>
#include <QUrl>
#include <QStringView>

#include <array>
#include <functional>

class QJsonObject;
class QNetworkAccessManager;
class QNetworkReply;

namespace Freesound
{
inline constexpr qint64 maxOriginalBytes = 512LL * 1024 * 1024;
inline constexpr std::array<QStringView, 7> fileTypes{
    u"wav", u"aif", u"aiff", u"flac", u"ogg", u"mp3", u"m4a"};

struct SearchFilters
{
  QString license, type;
  int minMilliseconds{}, maxMilliseconds{}; //!< Zero: unbounded.
};

struct Sound
{
  qint64 id{};
  QString name, username, type;
  QUrl license, page, preview;
  qint64 size{};
  double duration{};
  QUrl waveform;
};

struct Page
{
  QList<Sound> sounds;
  bool more{};
};

class Catalog final : public QObject
{
public:
  //! A supplied manager must outlive this catalog and share its thread.
  explicit Catalog(
      QObject* parent = nullptr, QNetworkAccessManager* transport = nullptr);
  ~Catalog() override;

  void search(
      QByteArray token, QString text, const SearchFilters& filters, QString sort, int page,
      std::function<void(Page, QString)> done);
  void resolve(QByteArray token, qint64 id, std::function<void(Sound, QString)> done);
  void cancel();

  static qint64 soundIdFromUrl(const QUrl&);
  static bool matchesSoundUrl(const QUrl&, const Sound&);
  static QString licenseName(const QUrl&);
  static bool mayImport(const Sound&);
  static bool mayShowWaveform(const Sound&, bool noncommercial);

private:
  void request(
      const QByteArray& token, QUrl url,
      std::function<void(const QJsonObject&, QString)> done);
  QNetworkAccessManager& m_network;
  QNetworkReply* m_reply{};
  QDeadlineTimer m_rateLimit{0};
};
}
