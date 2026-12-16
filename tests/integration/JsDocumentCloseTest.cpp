// A script driven by a QML Timer keeps calling into the Score object while its
// document is closed: the close destroys the model and then runs the event
// loop, with the document still the current one.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <score/document/DocumentInterface.hpp>

#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <JS/Qml/EditContext.hpp>

#include <QObject>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>

#include <functional>

TEST_CASE(
    "The Score object has no root interval while its document closes",
    "[integration][js][document]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);

    JS::EditJsContext score;
    REQUIRE(score.rootInterval() != nullptr);

    auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);

    bool checked = false;
    QObject* root = reinterpret_cast<QObject*>(1);
    int tries = 0;
    QObject pending;
    std::function<void()> check = [&] {
      if(!model.closing() && ++tries < 1000)
      {
        QTimer::singleShot(0, &pending, check);
        return;
      }
      checked = model.closing();
      root = score.rootInterval();
    };
    QTimer::singleShot(0, &pending, check);

    ctx.docManager.forceCloseDocument(ctx, *doc);

    REQUIRE(checked);
    CHECK(root == nullptr);
  });
}
