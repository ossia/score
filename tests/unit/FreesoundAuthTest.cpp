#include <Freesound/Auth.hpp>

#include <QCoreApplication>
#include <QNetworkAccessManager>
#include <QSettings>
#include <QTemporaryDir>
#include <QUrlQuery>

#include <catch2/catch_test_macros.hpp>

using Freesound::Auth;
namespace OAuth = Freesound::OAuth;

namespace
{
QByteArray callback(
    const QByteArray& query, const QByteArray& host = "127.0.0.1:17843",
    const QByteArray& path = "/freesound/callback")
{
  return "GET " + path + '?' + query + " HTTP/1.1\r\nHost: " + host + "\r\n\r\n";
}
}

TEST_CASE(
    "Freesound uses a fresh S256 verifier and state for each authorization",
    "[freesound][auth]")
{
  const auto a = OAuth::Attempt::create();
  const auto b = OAuth::Attempt::create();
  CHECK(a.state != a.verifier);
  CHECK(a.state != b.state);
  CHECK(a.verifier != b.verifier);
  CHECK(a.state.size() == 43);
  CHECK(a.verifier.size() == 43);
  CHECK_FALSE(a.verifier.contains('='));

  // RFC 7636 Appendix B: hash the ASCII verifier, not its decoded random bytes.
  const OAuth::Attempt example{"csrf", "dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk"};
  const auto url = example.authorizeUrl("public+id");
  CHECK(url.scheme() == "https");
  CHECK(url.host() == "freesound.org");
  CHECK(url.path() == "/apiv2/oauth2/authorize/");
  const QUrlQuery q{url};
  CHECK(
      q.queryItemValue("code_challenge")
      == "E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM");
  CHECK(q.queryItemValue("code_challenge_method") == "S256");
  CHECK(q.queryItemValue("response_type") == "code");
  CHECK(q.queryItemValue("state") == "csrf");
  CHECK(q.queryItemValue("redirect_uri", QUrl::FullyDecoded) == Auth::redirectUri());
  CHECK_FALSE(q.hasQueryItem("code_verifier"));
  CHECK_FALSE(q.hasQueryItem("client_secret"));
  CHECK(url.toEncoded().contains("client_id=public%2Bid"));
  const auto exchange = example.exchangeForm("public+id", "one+%&two");
  CHECK(exchange.contains("code=one%2B%25%26two"));
  CHECK(exchange.contains("code_verifier=dBjftJeZ4CVP"));
  CHECK(exchange.contains(
      "redirect_uri=http%3A%2F%2F127.0.0.1%3A17843%2Ffreesound%2Fcallback"));
  CHECK_FALSE(exchange.contains("secret"));
  CHECK_FALSE(exchange.contains("csrf"));
}

TEST_CASE(
    "Only one matching state and code at the exact loopback callback are accepted",
    "[freesound][auth]")
{
  const auto result = OAuth::parseCallback(
      callback("state=match&code=one%2Btwo&original_path=unused"), "match");
  REQUIRE(result.atRedirect);
  CHECK(result.stateMatches);
  CHECK(result.code == "one+two");
  CHECK(result.error.isEmpty());
  for(const QByteArray query :
      {"code=c", "state=other&code=c", "state=match&state=match&code=c",
       "state=match&code=c&code=d", "state=match&code=", "state=match&code=%0d%0a",
       "state=match&error=access_denied&code=c"})
  {
    const auto invalid = OAuth::parseCallback(callback(query), "match");
    CHECK(invalid.atRedirect);
    CHECK(invalid.stateMatches == (query.startsWith("state=match&") && !query.contains("state=match&state")));
    CHECK(invalid.code.isEmpty());
    CHECK_FALSE(invalid.error.isEmpty());
  }
  for(const auto& request :
      {callback("state=match&code=c", "127.0.0.1:1"),
       callback("state=match&code=c", "untrusted.example"),
       callback("state=match&code=c", "localhost:17843"),
       callback("state=match&code=c", "127.0.0.1:17843\r\nHost: localhost"),
       callback("state=match&code=c", "127.0.0.1:17843", "/freesound/callback/"),
       callback("state=match&code=c", "127.0.0.1:17843", "/freesound/%63allback"),
       callback("state=match&code=c#fragment"), callback(QByteArray(8192, 'x'))})
    CHECK_FALSE(OAuth::parseCallback(request, "match").atRedirect);
}

TEST_CASE(
    "Rotated Freesound tokens must form a complete usable pair", "[freesound][auth]")
{
  auto tokens = OAuth::parseTokens(
      R"({"access_token":"first","refresh_token":"previous","expires_in":86400})");
  REQUIRE(tokens.access == "first");
  tokens = OAuth::parseTokens(
      R"({"access_token":"second","refresh_token":"new+/=","expires_in":3600,"token_type":"bearer"})");
  REQUIRE(tokens.access == "second");
  CHECK(tokens.expiry.remainingTime() > 0);
  CHECK(tokens.expiry.remainingTime() <= 3540000);
  CHECK(
      OAuth::refreshForm("app", tokens.refresh)
      == "grant_type=refresh_token&client_id=app&refresh_token=new%2B%2F%3D");
  for(const QByteArray body :
      {R"({"access_token":"a","expires_in":1})",
       R"({"access_token":"a\r\nx","refresh_token":"r","expires_in":10})",
       R"({"access_token":"a","refresh_token":"r","expires_in":0})",
       R"({"access_token":"a","refresh_token":"r","expires_in":1,"token_type":"Basic"})"})
    CHECK(OAuth::parseTokens(body).access.isEmpty());
}

TEST_CASE(
    "Freesound does not resume or silently remove plaintext pilot credentials",
    "[freesound][auth]")
{
  static int argc = 1;
  static char name[] = "score-freesound-auth-test";
  static char* argv[] = {name, nullptr};
  static QCoreApplication app{argc, argv};
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  QCoreApplication::setOrganizationName("ossia-unit-test");
  QSettings::setDefaultFormat(QSettings::IniFormat);
  QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
  QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, dir.path());
  QSettings settings;
  settings.setValue("Freesound/ClientId", "public");
  settings.setValue("Freesound/ClientSecret", "obsolete");
  settings.setValue("Freesound/AccessToken", "obsolete");
  settings.setValue("Freesound/RefreshToken", "obsolete");
  settings.setValue("Freesound/RememberedClient", "public");

  QNetworkAccessManager isolated;
  Auth auth{nullptr, &isolated};
  CHECK(auth.clientId() == "public");
  CHECK_FALSE(auth.connected());
  CHECK_FALSE(auth.persistent());
  CHECK(auth.hasLegacyCredentials());
  bool called = false;
  auth.token([&](const QByteArray& access, const QString& error) {
    CHECK(access.isEmpty());
    CHECK_FALSE(error.isEmpty());
    called = true;
  });
  CHECK(called);
  auth.setClientId("  public-override  ");
  CHECK(auth.clientId() == "public-override");
  auth.logout();
  CHECK(settings.contains("Freesound/ClientSecret"));
  CHECK(settings.contains("Freesound/RememberedClient"));
  Auth::clearLegacyCredentials();
  settings.sync();
  CHECK_FALSE(Auth::hasLegacyCredentials());
  CHECK_FALSE(settings.contains("Freesound/ClientSecret"));
  CHECK_FALSE(settings.contains("Freesound/AccessToken"));
  CHECK_FALSE(settings.contains("Freesound/RefreshToken"));
  CHECK(settings.value("Freesound/ClientId").toString() == "public-override");
}
