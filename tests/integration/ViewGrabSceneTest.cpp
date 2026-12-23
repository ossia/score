// View.grabScene() captures what the scenario view shows, not a fixed scene
// region, into an SVG that carries its size.
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>

#include <JS/Qml/ViewContext.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentPresenter.hpp>
#include <core/document/DocumentView.hpp>

#include <QApplication>
#include <QFile>
#include <QImage>
#include <QTemporaryDir>
#include <QWidget>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>

#include <catch2/catch_all.hpp>

TEST_CASE("View.grabScene captures the visible part of the scenario", "[integration][js]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    if(auto w = app.mainWindow)
    {
      w->resize(1280, 800);
      w->show();
    }
    for(int i = 0; i < 10; i++)
      QApplication::processEvents();

    auto view = qobject_cast<Scenario::ScenarioDocumentView*>(
        &doc->view()->viewDelegate());
    REQUIRE(view);
    score::test::wait_until(
        [&] { return view->visibleSceneRect().width() > 10; }, 5000);
    const auto visible = view->visibleSceneRect();
    REQUIRE(visible.width() > 10);
    REQUIRE(visible.height() > 10);

    QTemporaryDir dir;
    JS::JsViewContext js;

    const auto png = dir.filePath("scene.png");
    REQUIRE(js.grabScene(png));
    QImage img{png};
    REQUIRE(!img.isNull());
    CHECK(img.size() == visible.size().toSize());

    const auto svg = dir.filePath("scene.svg");
    REQUIRE(js.grabScene(svg));
    QFile f{svg};
    REQUIRE(f.open(QIODevice::ReadOnly));
    const auto text = f.readAll();
    CHECK(text.contains(
        QStringLiteral("viewBox=\"0 0 %1 %2\"")
            .arg(visible.size().toSize().width())
            .arg(visible.size().toSize().height())
            .toUtf8()));
  });
}

TEST_CASE("The timeline is as wide as its view", "[integration][scenario]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    REQUIRE(app.mainWindow);
    auto view = qobject_cast<Scenario::ScenarioDocumentView*>(
        &doc->view()->viewDelegate());
    auto pres = score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
        *doc);
    REQUIRE(view);
    REQUIRE(pres);

    app.mainWindow->show();
    for(const int width : {1280, 1500, 1501, 1700})
    {
      CAPTURE(width);
      app.mainWindow->resize(width, 800);
      score::test::run_events_for(200);

      const QSizeF viewport = view->viewportRect().size();
      REQUIRE(viewport.width() > 10);
      CHECK(view->visibleSceneRect().size() == viewport);

      // Zoomed out as far as it goes, the interval reaches the view's edge
      pres->setZoomRatio(
          pres->displayedInterval().duration.guiDuration().impl / 100.);
      app.mainWindow->resize(width + 40, 800);
      score::test::run_events_for(200);
      const double timeline
          = pres->displayedInterval().duration.guiDuration().toPixels(pres->zoomRatio());
      CHECK(timeline >= view->viewportRect().width() - 1e-3);
    }
  });
}
