#pragma once
#include <QByteArray>
#include <QDeadlineTimer>
#include <QObject>
#include <QString>
#include <QUrl>

#include <verdigris>

#include <functional>
#include <vector>

class QNetworkAccessManager;
class QNetworkReply;
class QTcpServer;

namespace Freesound
{
namespace OAuth
{
struct Attempt
{
  QByteArray state, verifier;
  static Attempt create();
  QUrl authorizeUrl(const QString& clientId) const;
  QByteArray exchangeForm(const QString& clientId, const QString& code) const;
};
QByteArray refreshForm(const QString& clientId, const QByteArray& refresh);

struct Callback
{
  bool atRedirect{}, stateMatches{};
  QString code, error;
};
Callback parseCallback(const QByteArray& headers, const QByteArray& state);

struct Tokens
{
  QByteArray access, refresh;
  QDeadlineTimer expiry;
};
Tokens parseTokens(const QByteArray& body);
}

class Auth final : public QObject
{
  W_OBJECT(Auth)
public:
  using LoginCallback = std::function<void(QString)>;
  using TokenCallback = std::function<void(QByteArray, QString)>;
  //! A borrowed transport must outlive Auth and gets a memory-only session.
  enum class Restore { No, Yes };
  explicit Auth(QObject* parent = nullptr, QNetworkAccessManager* transport = nullptr,
                Restore restore = Restore::Yes);
  ~Auth() override;
  QString clientId() const;
  static QString configuredClientId();
  static QString deploymentClientId();
  void setClientId(const QString&);
  bool connected() const;
  bool persistent() const;
  void login(LoginCallback);
  void token(TokenCallback);
  void logout();
  void cancel();
  static QString redirectUri();
  static bool hasLegacyCredentials();
  static void clearLegacyCredentials();
  void changed() W_SIGNAL(changed);

private:
  void acceptBrowserConnection();
  void closeListener();
  void requestToken(const QByteArray&, bool refreshing);
  void finish(const QString& error);
  void stopNetwork();
  void forgetSession();
  void restoreSession();
  void saveSession();
  void notify();

  QNetworkAccessManager* const m_network;
  const bool m_isolated;
  QString m_id;
  OAuth::Tokens m_tokens;
  OAuth::Attempt m_attempt;
  LoginCallback m_login;
  std::vector<TokenCallback> m_waiting;
  QTcpServer* m_listener{};
  int m_browserSockets{};
  QNetworkReply* m_reply{};
  quint64 m_accountGeneration{};
  bool m_persistent{};
};
}
