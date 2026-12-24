// A script driven by a QML Timer keeps calling into the Score object while its
// document is closed: the close runs the event loop with the document still the
// current one, once its plug-ins are closed.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Explorer/Settings/ExplorerModel.hpp>
#include <Transport/TransportInterface.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>

#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <Engine/ApplicationPlugin.hpp>
#include <JS/Qml/EditContext.hpp>

#include <QApplication>
#include <QObject>
#include <QSignalBlocker>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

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

namespace
{
void settle()
{
  for(int i = 0; i < 16; i++)
    QApplication::processEvents();
}

//! A document that the next one does not replace
score::Document* editedDocument(const score::GUIApplicationContext& ctx)
{
  auto* doc = score::test::new_document(ctx);
  if(doc)
  {
    auto& base
        = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc).baseInterval();
    CommandDispatcher<>{doc->context().commandStack}
        .submit<Scenario::Command::AddOnlyProcessToInterval>(
            base, Metadata<ConcreteKey_k, Scenario::ProcessModel>::get(), QString{},
            QPointF{});
  }
  return doc;
}

void requestPlayWhileClosing(const score::GUIApplicationContext& ctx, int way, bool other)
{
  if(other)
    REQUIRE(editedDocument(ctx));
  auto* doc = score::test::new_document(ctx);
  REQUIRE(doc);
  auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
  auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();

  // As a request that comes from the network just before the close
  bool requested = false;
  QObject pending;
  QTimer::singleShot(0, &pending, [&] {
    requested = model.closing();
    if(way == 0)
      exec.request_play_global_from_localtree(true);
    else if(way == 1)
      exec.request_play_from_localtree(true);
    else if(way == 2)
      exec.request_play_interval(model.baseInterval(), {}, TimeVal::zero());
    else if(way == 3)
      exec.request_play_from_here(TimeVal::zero());
    else
      exec.request_begin_scrub(TimeVal::zero());
  });
  bool started = false;
  const auto listening = QObject::connect(
      &exec, &Execution::ExecutionController::playStarted, &pending,
      [&] { started = true; });
  ctx.docManager.forceCloseDocument(ctx, *doc);
  CHECK(ctx.docManager.documents().size() == (other ? 1 : 0));
  // Neither does the one that is current now, from an action still queued
  settle();
  QObject::disconnect(listening);

  REQUIRE(requested);
  CHECK(!started);
  exec.request_stop();

  // The next document plays
  REQUIRE(score::test::new_document(ctx));
  exec.request_play_global(true);
  CHECK(exec.has_execution());
  exec.request_stop();
}
}

TEST_CASE(
    "Nothing starts to play in a document that closes", "[integration][js][document]")
{
  const bool gui = GENERATE(true, false);
  const bool other = GENERATE(false, true);
  const int way = GENERATE(0, 1, 2, 3, 4);
  INFO("window " << gui << ", other document " << other << ", way " << way);
  const auto run = [=](const score::GUIApplicationContext& ctx) {
    requestPlayWhileClosing(ctx, way, other);
  };
  if(gui)
    score::test::run_in_gui_app(run);
  else
    score::test::run_in_app(run);
}

TEST_CASE(
    "Closing a document that played before does not stop the other one",
    "[integration][document][execution]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    auto* played = editedDocument(ctx);
    REQUIRE(played);
    exec.request_play_global(true);
    REQUIRE(exec.has_execution());
    exec.request_stop();

    auto* other = score::test::new_document(ctx);
    REQUIRE(other);
    REQUIRE(ctx.docManager.documents().size() == 2);
    // A new document stops the others with a queued action
    settle();
    exec.request_play_global(true);
    REQUIRE(exec.has_execution());

    int stops = 0;
    QObject receiver;
    QObject::connect(
        &exec, &Execution::ExecutionController::playStopped, &receiver,
        [&] { stops++; });
    ctx.docManager.forceCloseDocument(ctx, *played);
    settle();
    CHECK(stops == 0);
    CHECK(exec.has_execution());
    exec.request_stop();
    CHECK(stops == 1);
  });
}

TEST_CASE(
    "An interval whose document closes before the transport answers is not played",
    "[integration][document][execution]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    auto* other = editedDocument(ctx);
    REQUIRE(other);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);

    // As the JACK transport, which answers later
    {
      const QSignalBlocker late{exec.transport()};
      exec.request_play_interval(model.baseInterval(), {}, TimeVal::zero());
    }
    ctx.docManager.forceCloseDocument(ctx, *doc);
    REQUIRE(ctx.docManager.documents().size() == 1);

    exec.transport().play();
    settle();
    CHECK(!exec.has_execution());
  });
}

TEST_CASE(
    "The local tree is not built for a document that closes",
    "[integration][document][localtree]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& settings = ctx.settings<Explorer::Settings::Model>();

    // The components of the root interval in the last events of its document
    auto componentsAtClose = [&](bool enable) {
      settings.setLocalTree(false);
      auto* doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);

      settings.setLocalTree(enable);
      int count = -1;
      QObject pending;
      QMetaObject::invokeMethod(&pending, [&] {
        REQUIRE(doc->closing());
        count = int(model.baseInterval().components().size());
      }, Qt::QueuedConnection);
      ctx.docManager.forceCloseDocument(ctx, *doc);
      return count;
    };
    const int without = componentsAtClose(false);
    REQUIRE(without >= 0);
    CHECK(componentsAtClose(true) == without);
    settings.setLocalTree(false);
  });
}
