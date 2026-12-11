// Standalone operation/round-trip probe. Pins and origin are compiled into Release.cpp just as in score.
#include <Library/Catalog/Release.hpp>
#include <QCoreApplication>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <cstdio>

int main(int argc, char** argv)
{
  QCoreApplication app(argc, argv);
  const auto args = app.arguments();
  using namespace Library::CatalogRelease;
  Result r;
  if(args.size() == 4 && args[1] == "import")
    r = refreshDirectory(args[2], args[3]);
  else if(args.size() == 3 && args[1] == "check")
    r = checkedIndex(args[2]);
  else if(args.size() == 3 && args[1] == "refresh")
    r = refresh(args[2]);
#ifdef CATALOG_LOOPBACK_TLS_TEST
  // Only the temporary test process trusts the ephemeral loopback certificate.
  else if(args.size() == 4 && args[1] == "test-https")
  {
    auto config = QSslConfiguration::defaultConfiguration();
    const auto certs = QSslCertificate::fromPath(args[3]);
    if(certs.size() != 1) return 2;
    config.setCaCertificates(certs);
    QSslConfiguration::setDefaultConfiguration(config);
    r = refresh(args[2]);
  }
#endif
  else
  {
    std::fputs("usage: release_client {import ROOT SITE | check ROOT | refresh ROOT}\n", stderr);
    return 2;
  }
  if(!r.error.isEmpty())
  {
    std::fprintf(stderr, "%s\n", qPrintable(r.error));
    return 1;
  }
  std::puts(qPrintable(r.path));
  return 0;
}
