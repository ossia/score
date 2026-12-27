// The magnetism is turned off and on from the tools at the top right, for all that
// attracts, and it is remembered.

#include <Magnetism/MagnetismAdjuster.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Settings/ScenarioSettingsModel.hpp>

#include <score/application/GUIApplicationContext.hpp>

#include <QAction>
#include <QMainWindow>
#include <QToolButton>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

TEST_CASE("The magnetism has a button beside the musical mode", "[integration][gui][magnetism]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    score::test::run_events_for(100);
    QList<QToolButton*> tools;
    for(auto* w : ctx.mainWindow->findChildren<QWidget*>("DocumentTools"))
      tools = w->findChildren<QToolButton*>();
    int at = -1;
    for(int i = 0; i < tools.size(); i++)
      if(tools[i]->defaultAction()
         && tools[i]->defaultAction()->objectName() == "Magnetism")
        at = i;
    REQUIRE(at > 0);
    CHECK(tools[at - 1]->defaultAction()->text().contains("musical"));

    auto& magnetism = const_cast<Process::MagnetismAdjuster&>(
        ctx.interfaces<Process::MagnetismAdjuster>());
    auto& settings = ctx.settings<Scenario::Settings::Model>();
    const auto ms = [](double t) { return TimeVal::fromMsecs(t); };
    // Beside the second bar
    settings.setMeasureBars(true);
    settings.setMagneticMeasures(true);
    const auto& interval = score::test::base_interval(*doc);
    const auto moved = [&] { return magnetism.closestPosition(&interval, ms(2005.)); };

    auto& button = *tools[at];
    REQUIRE(button.isChecked());
    CHECK(moved().time == ms(2000.));
    button.click();
    CHECK(!settings.getMagnetism());
    CHECK(moved().time == ms(2005.));
    CHECK(!moved().snapLine);
    CHECK(magnetism.getPosition(&interval, ms(2005.)).time == ms(2005.));
    // From the settings too
    settings.setMagnetism(true);
    CHECK(button.isChecked());
    CHECK(moved().time == ms(2000.));
  });
}
