#include "LibrarySettingsDialog.hpp"

#include <score_test/App.hpp>

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QLineEdit>
#include <QValidator>
#include <QPushButton>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

namespace
{
using Library::External::Model;
using Library::External::Service;

struct Environment
{
  const char* name;
  QByteArray old;
  Environment(const char* name, const QByteArray& value)
      : name{name}, old{qgetenv(name)}
  {
    if(value.isNull()) qunsetenv(name);
    else qputenv(name, value);
  }
  ~Environment()
  {
    if(old.isNull()) qunsetenv(name);
    else qputenv(name, old);
  }
};

}

TEST_CASE("External library session keys commit on OK and never enter persistent settings", "[discover][settings]")
{
  Environment session{"SCORE_UNSPLASH_ACCESS_KEY", {}};
  Environment offline{"SCORE_UNSPLASH_OFFLINE_IMPORT", {}};
  Environment managed{"SCORE_PEXELS_API_KEY", "operator-pexels-example"};
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto& model = ctx.settings<Model>();
    score::test::LibrarySettingsDialog dialog{ctx};
    auto* root = dialog.tabs->currentWidget()->findChild<QLineEdit*>();
    REQUIRE(root);
    CHECK(root->text() == ctx.settings<Library::Settings::Model>().getRootPath());
    auto* operatorKey = dialog.select("Pexels")->findChild<QLineEdit*>("pexelsSettingsKey");
    auto* unsplash = dialog.select("Unsplash");
    auto* key = unsplash->findChild<QLineEdit*>("unsplashSettingsKey");
    auto* permission = unsplash->findChild<QCheckBox*>("unsplashSettingsOfflineCopies");
    REQUIRE(key);
    REQUIRE(permission);
    REQUIRE(operatorKey);
    CHECK(key->echoMode() == QLineEdit::Password);
    CHECK_FALSE(operatorKey->isEnabled());
    CHECK(operatorKey->text().isEmpty());
    REQUIRE(key->validator());
    QString accented = QStringLiteral("cl\u00e9");
    int cursor = 0;
    CHECK(key->validator()->validate(accented, cursor) == QValidator::Invalid);
    model.setSessionKey(Service::Pexels, "not-an-override");
    CHECK(model.key(Service::Pexels) == "operator-pexels-example");
    int changes = 0;
    QObject::connect(&model, &Model::changed, &dialog.window, [&] { ++changes; });
    key->setText("discard-me");
    permission->setChecked(true);
    CHECK(changes == 0);
    CHECK(model.key(Service::Unsplash).isEmpty());
    dialog.select("General");
    dialog.select("Unsplash");
    CHECK(key->text() == "discard-me");
    CHECK(permission->isChecked());
    CHECK_FALSE(model.offlineCopiesAllowed());
    dialog.buttons->button(QDialogButtonBox::Cancel)->click();
    dialog.window.show();
    CHECK(key->text().isEmpty());
    CHECK_FALSE(permission->isChecked());
    CHECK(changes == 0);

    key->setText("unsplash-example-only");
    permission->setChecked(true);
    dialog.buttons->button(QDialogButtonBox::Ok)->click();
    CHECK(changes > 0);
    CHECK(model.key(Service::Unsplash) == "unsplash-example-only");
    CHECK(model.offlineCopiesAllowed());
    CHECK(model.sessionOfflineCopiesAuthorized());
    QSettings saved;
    for(const auto& name : saved.allKeys())
      CHECK_FALSE(saved.value(name).toByteArray().contains("unsplash-example-only"));

    dialog.window.show();
    key->setText("replacement");
    CHECK_FALSE(permission->isChecked());
    dialog.buttons->button(QDialogButtonBox::Cancel)->click();
    CHECK(model.key(Service::Unsplash) == "unsplash-example-only");
    CHECK(model.sessionOfflineCopiesAuthorized());
    dialog.window.show();
    key->clear();
    dialog.buttons->button(QDialogButtonBox::Ok)->click();
    CHECK(model.key(Service::Unsplash).isEmpty());
    CHECK_FALSE(model.offlineCopiesAllowed());
    CHECK_FALSE(model.sessionOfflineCopiesAuthorized());
  });
}

TEST_CASE("An Unsplash deployment controls both its key and its offline authorization", "[discover][settings][policy]")
{
  Environment managed{"SCORE_UNSPLASH_ACCESS_KEY", "operator-unsplash-example"};
  Environment blocked{"SCORE_UNSPLASH_OFFLINE_IMPORT", "0"};
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto& model = ctx.settings<Model>();
    model.setSessionKey(Service::Unsplash, "not-an-override");
    model.setSessionOfflineCopiesAuthorized(true);
    CHECK(model.key(Service::Unsplash) == "operator-unsplash-example");
    CHECK_FALSE(model.offlineCopiesAllowed());
    CHECK_FALSE(model.sessionOfflineCopiesAuthorized());
    score::test::LibrarySettingsDialog dialog{ctx};
    auto* unsplash = dialog.select("Unsplash");
    auto* key = unsplash->findChild<QLineEdit*>("unsplashSettingsKey");
    auto* permission = unsplash->findChild<QCheckBox*>("unsplashSettingsOfflineCopies");
    REQUIRE(key);
    REQUIRE(permission);
    CHECK_FALSE(key->isEnabled());
    CHECK(key->text().isEmpty());
    CHECK_FALSE(permission->isEnabled());
    CHECK_FALSE(permission->isChecked());

    Environment allowed{"SCORE_UNSPLASH_OFFLINE_IMPORT", "1"};
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    QSettings store{dir.filePath("settings.ini"), QSettings::IniFormat};
    Model deployment{model.concreteKey(), store, ctx};
    CHECK(deployment.offlineCopiesAllowed());
    deployment.setSessionOfflineCopiesAuthorized(false);
    CHECK(deployment.offlineCopiesAllowed());
    CHECK_FALSE(deployment.sessionOfflineCopiesAuthorized());
    CHECK(store.allKeys().isEmpty());
  });
}
