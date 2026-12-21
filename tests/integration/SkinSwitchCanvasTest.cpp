// The canvas' items are laid out again for the fonts of a skin chosen while
// score runs
#include <score/graphics/widgets/QGraphicsEnum.hpp>
#include <score/model/Skin.hpp>

#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>

#include <score/document/DocumentInterface.hpp>

#include <core/document/Document.hpp>

#include <QFile>
#include <QFontMetricsF>
#include <QGraphicsScene>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Project.hpp>

#include <algorithm>

TEST_CASE(
    "A node's choices fit their names in the skin chosen while score runs",
    "[integration][gui][skin]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    score::registerApplicationFonts();
    auto& skin = score::Skin::instance();
    // Made in the 11 px skin
    {
      QFile f{QStringLiteral(":/skin/Default11pxSkin.json")};
      REQUIRE(f.open(QIODevice::ReadOnly));
      skin.load(QJsonDocument::fromJson(f.readAll()).object(), score::Skin::Fonts);
    }
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    score::test::run_events_for(200);
    // MIDI Sync Out: rows of choices
    if(!score::test::add_process(
           *doc, QStringLiteral("aa7c1ae5-495e-436e-a079-e3f1a19861bb"), {}))
      SKIP("MIDI Sync Out not built");
    auto pr = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(pr);
    pr->setNodalMode(true);
    score::test::run_events_for(300);

    // Not compared by address: a new item can get that of a deleted one
    const auto enums = [&] {
      std::vector<QPointer<score::QGraphicsEnum>> res;
      for(auto* item : pr->view().scene().items())
        if(auto e = dynamic_cast<score::QGraphicsEnum*>(item))
          res.push_back(e);
      return res;
    };
    const auto kept = [](const auto& items) {
      return std::all_of(items.begin(), items.end(), [](auto& e) { return bool(e); });
    };
    const auto remade = [&](const auto& items) {
      return std::none_of(items.begin(), items.end(), [](auto& e) { return bool(e); })
             && !enums().empty();
    };
    const auto before = enums();
    REQUIRE(!before.empty());

    // Then the default skin, with larger fonts: the canvas is made again
    skin.load(QJsonObject{}, score::Skin::Fonts);
    REQUIRE(score::test::wait_until([&] { return remade(before); }, 5000));

    const QFontMetricsF metrics{skin.MonoFontSmall};
    int checked = 0;
    for(const auto& e : enums())
    {
      const int cols = std::min<int>(e->array.size(), e->columns);
      REQUIRE(cols > 0);
      const double cell = e->boundingRect().width() / cols;
      for(const auto& name : e->array)
      {
        INFO(name.toStdString());
        CHECK(metrics.boundingRect(name).width() <= cell);
      }
      checked++;
    }
    CHECK(checked > 0);

    // A colour dragged in the skin editor changes the skin at every step: the
    // canvas is made again once the changes stop, not at each
    const auto shown = enums();
    for(int i = 0; i < 6; i++)
    {
      skin.changed();
      score::test::run_events_for(40);
      CHECK(kept(shown));
    }
    CHECK(score::test::wait_until([&] { return remade(shown); }, 5000));
  });
}
