// Closing a document while one of its processes is selected: the inspector
// shows the controls of that process, each drawn from its inlet. The close
// destroys the model and then runs the event loop, which repaints whatever is
// still on screen: by then the inspector must not show the process any more.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <Process/Dataflow/PortListWidget.hpp>
#include <Process/Process.hpp>

#include <score/graphics/widgets/QGraphicsTimeChooser.hpp>
#include <score/plugins/panel/PanelDelegate.hpp>
#include <score/selection/SelectionStack.hpp>

#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <QApplication>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QPointer>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>

#include <functional>

namespace
{
// Nodes::LFO v3: its period is a time chooser
const QString lfoUuid = QStringLiteral("0b1b1816-c33e-4796-a16d-5aab27fe600f");

QWidget* inspectorPanel(const score::GUIApplicationContext& ctx)
{
  for(auto& panel : ctx.panels())
    if(panel.defaultPanelStatus().prettyName == QStringLiteral("Inspector"))
      return panel.widget();
  return nullptr;
}

std::vector<QGraphicsView*> shownViews(QWidget& root)
{
  std::vector<QGraphicsView*> res;
  for(auto* w : root.findChildren<QWidget*>())
    if(dynamic_cast<Process::PortListWidget*>(w) && w->isVisibleTo(&root))
      for(auto* view : w->findChildren<QGraphicsView*>())
        res.push_back(view);
  return res;
}

bool showsTimeChooser(const std::vector<QGraphicsView*>& views)
{
  for(auto* view : views)
    if(view->scene())
      for(auto* item : view->scene()->items())
        if(dynamic_cast<score::QGraphicsTimeChooser*>(item))
          return true;
  return false;
}
}

TEST_CASE(
    "The inspector lets go of a selected process before its document is destroyed",
    "[integration][inspector][document]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QPointer<Process::ProcessModel> lfo = score::test::add_process(*doc, lfoUuid, {});
    if(!lfo)
      SKIP("the fx plug-in is not built");
    auto* inspector = inspectorPanel(ctx);
    if(!inspector)
      SKIP("no inspector panel in this application");

    doc->context().selectionStack.pushNewSelection({lfo.data()});
    for(int i = 0; i < 3; i++)
      QApplication::processEvents();
    REQUIRE(showsTimeChooser(shownViews(*inspector)));

    // What the event loop run by the close finds once the model is gone
    bool checked = false;
    std::size_t shown = 0;
    int tries = 0;
    QObject pending;
    std::function<void()> check = [&] {
      if(lfo && ++tries < 1000)
      {
        QTimer::singleShot(0, &pending, check);
        return;
      }
      checked = !lfo;
      shown = shownViews(*inspector).size();
      // Paints the panel as a repaint of the window would
      inspector->grab();
    };
    QTimer::singleShot(0, &pending, check);

    ctx.docManager.forceCloseDocument(ctx, *doc);

    REQUIRE(checked);
    CHECK(shown == 0);
  });
}
