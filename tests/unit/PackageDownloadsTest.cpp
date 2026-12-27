// The packages downloaded in the user library, and the notification that shows
// them. No network: the archives are on disk, or come from a server of the test.
#include <Library/LibrarySettings.hpp>
#include <PackageManager/Model.hpp>
#include <PackageManager/PluginItemModel.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/plugins/Addon.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegateFactory.hpp>
#include <score/tools/Zip.hpp>
#include <score/widgets/Notifications.hpp>

#include <ossia/detail/algorithms.hpp>

#include <score_test/App.hpp>
#include <score_test/Events.hpp>

#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QTableView>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>

#include <algorithm>
#include <functional>

#include <catch2/catch_test_macros.hpp>

namespace
{
using Kind = score::NotificationKind;
using score::test::wait_until;

struct Setup
{
  Library::Settings::Model& settings;
  PM::PluginSettingsModel& pm;
  score::Notifications& all{score::Notifications::instance()};
  QTemporaryDir dir;
  QString previous{settings.getRootPath()};
  //! What to do once something is being extracted: a short time, which looking
  //! at the notifications now and then could miss
  std::function<void()> whenInstalling;
  bool installing{};
  QObject watcher;

  explicit Setup(const score::GUIApplicationContext& ctx)
      : settings{ctx.settings<Library::Settings::Model>()}
      , pm{ctx.settings<PM::PluginSettingsModel>()}
  {
    REQUIRE(dir.isValid());
    settings.setRootPath(dir.filePath("library"));
    all.clear();
    QObject::connect(&all, &score::Notifications::changed, &watcher, [this] {
      const auto n = shown(Kind::Progress);
      if(installing || !n || !n->text.startsWith("Installing"))
        return;
      installing = true;
      if(whenInstalling)
        QTimer::singleShot(0, &watcher, whenInstalling);
    });
  }
  ~Setup()
  {
    all.clear();
    settings.setRootPath(previous);
  }

  //! With an archive for this platform too, when there is a \p binary
  PM::Package
  package(const QString& name, int id, const QUrl& url, const QUrl& binary = {})
  {
    QJsonObject json{
        {"name", name},
        {"raw_name", name},
        {"kind", "media"},
        {"key", QStringLiteral("1d2ec7b8-5e44-4f0e-8a5b-3a6a52f8f1%1")
                    .arg(id, 2, 10, QLatin1Char('0'))},
        {"file", url.toString()},
        {"version", 1},
        {"size", "1K"}};
    if(!binary.isEmpty())
      json[score::addonArchitecture()] = binary.toString();
    pm.handleAddon(json);
    const auto& listed = pm.remotePlugins.addons();
    const auto it = std::find_if(listed.rbegin(), listed.rend(), [&](const auto& p) {
      return p.name == name;
    });
    REQUIRE(it != listed.rend());
    return *it;
  }

  QString folder(const QString& name) const
  {
    return settings.getPackagesPath() + "/" + name;
  }

  //! An archive of `files` files
  QUrl archive(const QString& name, int files)
  {
    QDir{}.mkpath(dir.filePath("site"));
    const auto source = dir.filePath("site/source");
    {
      QFile f{source};
      REQUIRE(f.open(QIODevice::WriteOnly));
      f.write(QByteArray(20000, 'a'));
    }
    std::vector<score::ZipEntry> entries;
    entries.reserve(files);
    for(int i = 0; i < files; i++)
      entries.push_back({source, QStringLiteral("root/%1.txt").arg(i)});
    const auto path = dir.filePath("site/" + name + ".zip");
    QString error;
    REQUIRE(score::writeZipArchive(path, entries, 0, error));
    return QUrl::fromLocalFile(path);
  }

  const score::Notification* shown(Kind k) const
  {
    for(const auto& i : all.active())
      if(i.content.kind == k)
        return &i.content;
    return nullptr;
  }
};

//! Sends half of what it says it will, then waits
struct StalledServer
{
  QTcpServer server;
  bool asked{};
  StalledServer()
  {
    REQUIRE(server.listen(QHostAddress::LocalHost));
    QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
      auto s = server.nextPendingConnection();
      QObject::connect(s, &QTcpSocket::readyRead, s, [this, s] {
        asked = true;
        s->readAll();
        s->write("HTTP/1.1 200 OK\r\nContent-Length: 200000\r\n\r\n");
        // Not at once: Qt tells the progress every 100 ms at most
        for(int i = 0; i < 4; i++)
          QTimer::singleShot(150 * i, s, [s] { s->write(QByteArray(25000, 'x')); });
      });
    });
  }
  QUrl url() const
  {
    return QUrl{QStringLiteral("http://127.0.0.1:%1/a.zip").arg(server.serverPort())};
  }
};
}

TEST_CASE("The archive of the platform is the last one", "[packagemanager]")
{
  // Whatever its name: before and after the others in alphabetical order
  for(const char* platform : {"darwin-aarch64", "windows-x86_64"})
  {
    const QJsonObject json{
        {"name", "A"},
        {"raw_name", "A"},
        {"key", "1d2ec7b8-5e44-4f0e-8a5b-3a6a52f8f101"},
        {"file", "file.zip"},
        {"src", "src.zip"},
        {"darwin-aarch64", "darwin-aarch64.zip"},
        {"windows-x86_64", "windows-x86_64.zip"}};
    const auto package = PM::Package::fromJson(json, platform);
    REQUIRE(package);
    REQUIRE(package->files.size() == 3);
    CHECK(package->files.back().toString() == QString{platform} + ".zip");
  }
}

TEST_CASE("An error stays while another package downloads", "[packagemanager]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Setup s{ctx};
    s.package("A", 1, QUrl{"http://127.0.0.1:1/a.zip"});
    s.package("B", 2, QUrl{"http://127.0.0.1:1/b.zip"});

    score::SettingsDelegateFactory* factory{};
    const auto key = UuidKey<score::SettingsDelegateFactory>::fromString(
        std::string{"96d1d318-76d3-4313-87d8-0e80ba18ac28"});
    for(auto& f : ctx.interfaces<score::SettingsDelegateFactoryList>())
      if(f.concreteKey() == key)
        factory = &f;
    REQUIRE(factory);
    auto* view = factory->makeView();
    REQUIRE(view);
    QWidget page;
    view->setParent(&page);
    auto* presenter = factory->makePresenter(s.pm, *view, &page);
    REQUIRE(presenter);
    auto* widget = view->getWidget();
    widget->setParent(&page);
    page.resize(700, 500);
    page.show();
    score::test::settle();

    auto* bar = widget->findChild<QProgressBar*>();
    REQUIRE(bar);
    QTableView* remote{};
    for(auto* table : widget->findChildren<QTableView*>())
      if(table->model() == &s.pm.remotePlugins)
        remote = table;
    REQUIRE(remote);
    const auto error = [&]() -> const QLabel* {
      for(const auto* label : widget->findChildren<QLabel*>())
        if(label->isVisible() && label->text() == "Nothing there")
          return label;
      return nullptr;
    };

    remote->selectRow(0);
    CHECK(!error());
    s.pm.warning("A", "Nothing there");
    REQUIRE(error());
    // The other one goes on
    s.pm.progress_from_bytes(100, 1000);
    score::test::settle();
    REQUIRE(error());
    CHECK(bar->isVisible());
    CHECK(bar->value() == 10);
    CHECK(bar->y() > error()->y());

    remote->selectRow(1);
    CHECK(!error());

    // Another one started
    s.pm.warning("A", "Nothing there");
    REQUIRE(error());
    for(auto* button : widget->findChildren<QPushButton*>())
      if(button->text() == "Install")
      {
        button->setVisible(true);
        button->setEnabled(true);
        Q_EMIT button->pressed();
      }
    CHECK(!error());
  });
}

TEST_CASE("Package downloads", "[packagemanager]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Setup s{ctx};

    SECTION("A download shows its progress, then where it is")
    {
      s.pm.installLibrary(s.package("Sounds", 1, s.archive("sounds", 3000)));
      REQUIRE(s.shown(Kind::Progress));
      CHECK(s.shown(Kind::Progress)->title.contains("Sounds"));

      // Extracted while the application goes on: the notification says so
      REQUIRE(wait_until([&] { return s.shown(Kind::Information) != nullptr; }, 60000));
      CHECK(s.installing);
      CHECK(!s.shown(Kind::Progress));
      CHECK(s.all.active().size() == 1);
      const auto& n = *s.shown(Kind::Information);
      CHECK(n.title.contains("Sounds"));
      REQUIRE(n.actions.size() == 1);
      CHECK(QFile::exists(s.folder("Sounds") + "/2999.txt"));
      CHECK(QFile::exists(s.folder("Sounds") + "/package.json"));
    }

    SECTION("Cancelled, it leaves nothing")
    {
      StalledServer server;
      s.pm.installLibrary(s.package("Sounds", 1, server.url()));
      REQUIRE(wait_until(
          [&] {
        auto n = s.shown(Kind::Progress);
        return n && n->progress > 0.4;
      }, 10000));
      CHECK(s.shown(Kind::Progress)->progress < 0.6);

      const auto cancel = s.shown(Kind::Progress)->actions.at(0).run;
      cancel();
      REQUIRE(wait_until([&] { return s.all.active().empty(); }, 10000));
      CHECK(QDir{s.settings.getPackagesPath()}
                .entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)
                .isEmpty());

      // It can be asked for again
      s.pm.installLibrary(s.package("Sounds", 1, s.archive("sounds", 3)));
      CHECK(wait_until([&] { return s.shown(Kind::Information) != nullptr; }, 10000));
    }

    SECTION("Cancelled while it is extracted")
    {
      s.whenInstalling = [&] {
        if(auto n = s.shown(Kind::Progress))
          std::function{n->actions.at(0).run}();
      };
      s.pm.installLibrary(s.package("Sounds", 1, s.archive("sounds", 6000)));
      REQUIRE(wait_until([&] { return s.installing; }, 30000));
      REQUIRE(wait_until([&] { return s.all.active().empty(); }, 30000));
      CHECK(QDir{s.settings.getPackagesPath()}
                .entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)
                .isEmpty());
    }

    SECTION("A failure says why, and can be tried again")
    {
      const auto url = QUrl::fromLocalFile(s.dir.filePath("site/late.zip"));
      s.pm.installLibrary(s.package("Late", 2, url));
      REQUIRE(wait_until([&] { return s.shown(Kind::Error) != nullptr; }, 10000));
      CHECK(!s.shown(Kind::Progress));
      CHECK(!s.shown(Kind::Error)->text.isEmpty());

      s.archive("late", 3);
      const auto again = s.shown(Kind::Error)->actions.at(0).run;
      again();
      REQUIRE(wait_until([&] { return s.shown(Kind::Information) != nullptr; }, 10000));
      CHECK(QFile::exists(s.folder("Late") + "/2.txt"));
      // It is solved
      CHECK(!s.shown(Kind::Error));
    }

    SECTION("The archives of one package are installed one after the other")
    {
      // The first takes longer to extract: it must not end over the second
      const auto pkg
          = s.package("Two", 4, s.archive("source", 3000), s.archive("binary", 30));
      REQUIRE(pkg.files.size() == 2);
      s.pm.installLibrary(pkg);
      CHECK(s.shown(Kind::Progress)->title.contains("Two"));
      REQUIRE(wait_until([&] { return s.shown(Kind::Progress) == nullptr; }, 60000));
      CHECK(!s.shown(Kind::Error));
      REQUIRE(s.shown(Kind::Information));
      CHECK(s.shown(Kind::Information)->title.contains("Two"));
      // Those of the last one, and package.json
      CHECK(QDir{s.folder("Two")}.entryList(QDir::Files).size() == 31);
      CHECK(QDir{s.settings.getPackagesPath()}
                .entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)
            == QStringList{"Two"});
    }

    SECTION("Cancelled, the second archive of a package is not installed")
    {
      StalledServer server;
      s.pm.installLibrary(s.package("Two", 4, server.url(), s.archive("binary", 3)));
      const auto cancel = s.shown(Kind::Progress)->actions.at(0).run;
      cancel();
      REQUIRE(wait_until([&] { return s.all.active().empty(); }, 10000));
      score::test::settle();
      CHECK(QDir{s.settings.getPackagesPath()}
                .entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)
                .isEmpty());
    }

    SECTION("When the first archive of a package fails, the second is given up")
    {
      const auto missing = QUrl::fromLocalFile(s.dir.filePath("site/missing.zip"));
      s.pm.installLibrary(s.package("Two", 4, missing, s.archive("binary", 3)));
      REQUIRE(wait_until([&] { return s.shown(Kind::Error) != nullptr; }, 10000));
      REQUIRE(wait_until([&] { return s.shown(Kind::Progress) == nullptr; }, 10000));
      score::test::settle();
      CHECK(s.all.active().size() == 1);
      CHECK(!QFile::exists(s.folder("Two")));
    }

    SECTION("Cancelled at its second archive, an update leaves the installed version")
    {
      s.pm.installLibrary(s.package("Two", 4, s.archive("first", 5)));
      REQUIRE(wait_until([&] { return s.shown(Kind::Information) != nullptr; }, 10000));
      const auto files = [&] { return QDir{s.folder("Two")}.entryList(QDir::Files); };
      const auto before = files();
      REQUIRE(before.size() == 6);
      s.all.clear();

      StalledServer server;
      s.pm.installLibrary(s.package("Two", 4, s.archive("source", 3), server.url()));
      // The first archive is extracted by then
      REQUIRE(wait_until([&] { return server.asked; }, 10000));
      REQUIRE(s.shown(Kind::Progress));
      const auto cancel = s.shown(Kind::Progress)->actions.at(0).run;
      cancel();
      REQUIRE(wait_until([&] { return s.shown(Kind::Progress) == nullptr; }, 10000));
      CHECK(s.all.active().empty());
      CHECK(files() == before);
      CHECK(QDir{s.settings.getPackagesPath()}
                .entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)
            == QStringList{"Two"});
    }

    SECTION("An SDK is only there once it is whole")
    {
      const QDir sdk{s.settings.getSDKPath()};
      const auto entries = [&] {
        return sdk.entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
      };
      s.pm.installSDKFrom(s.archive("sdk", 3));
      REQUIRE(wait_until([&] { return s.shown(Kind::Information) != nullptr; }, 10000));
      REQUIRE(entries().size() == 1);
      // With the folder of the archive
      const QString installed = sdk.filePath(entries().front()) + "/root/2.txt";
      REQUIRE(QFile::exists(installed));

      // Another one, cancelled while it is extracted, leaves the first
      s.all.clear();
      s.installing = false;
      s.whenInstalling = [&] {
        if(auto n = s.shown(Kind::Progress))
          std::function{n->actions.at(0).run}();
      };
      s.pm.installSDKFrom(s.archive("other", 6000));
      REQUIRE(wait_until([&] { return s.installing; }, 30000));
      REQUIRE(wait_until([&] { return s.all.active().empty(); }, 30000));
      CHECK(entries().size() == 1);
      CHECK(QFile::exists(installed));
      CHECK(!QFile::exists(sdk.filePath(entries().front()) + "/root/5999.txt"));
    }

    SECTION("Several are one notification")
    {
      StalledServer server;
      s.pm.installLibrary(s.package("Stalled", 1, server.url()));
      s.pm.installLibrary(s.package("A", 2, s.archive("a", 3)));
      s.pm.installLibrary(s.package("B", 3, s.archive("b", 3)));
      CHECK(s.all.active().size() == 1);
      CHECK(s.shown(Kind::Progress)->title.contains("3"));
      REQUIRE(wait_until(
          [&] {
        return QFile::exists(s.folder("A") + "/package.json")
               && QFile::exists(s.folder("B") + "/package.json");
      }, 10000));
      REQUIRE(s.shown(Kind::Progress));
      const auto cancel = s.shown(Kind::Progress)->actions.at(0).run;
      cancel();
      REQUIRE(wait_until([&] { return s.shown(Kind::Information) != nullptr; }, 10000));
      CHECK(s.all.active().size() == 1);
      CHECK(s.shown(Kind::Information)->title.contains("2"));
      // Whichever is extracted first
      const auto& text = s.shown(Kind::Information)->text;
      CHECK((text.contains("A, B") || text.contains("B, A")));
    }
  });
}
