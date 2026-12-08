// Zooming resizes the slot headers and footers of every interval on screen; it
// does not rebuild them. Rebuilding them on each zoom step made a minimap drag
// on a large score cost a relayout of every slot of every nested interval.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>

#include <Process/HeaderDelegate.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Midi/MidiProcess.hpp>

#include <score/document/DocumentInterface.hpp>

#include <core/document/Document.hpp>

#include <QGraphicsScene>
#include <QPointer>

#include <catch2/catch_test_macros.hpp>

#include <vector>

TEST_CASE("Zooming keeps the slot headers of the intervals", "[zoom][slot][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.2);
      auto& box
          = m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(8000), 0.2});
      REQUIRE(m.createProcessInNewSlot(
          box, Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {}));
      m.commit();
    }
    score::test::settle();

    auto* presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter);

    std::vector<QPointer<Process::HeaderDelegate>> headers;
    for(auto* item : presenter->view().scene().items())
      if(auto* h = dynamic_cast<Process::HeaderDelegate*>(item))
        headers.emplace_back(h);
    REQUIRE(!headers.empty());

    const auto zoom = presenter->zoomRatio();
    presenter->setZoomRatio(zoom * 0.5);
    presenter->setZoomRatio(zoom * 2.);
    score::test::settle();

    for(auto& h : headers)
      CHECK(h);
  });
}
