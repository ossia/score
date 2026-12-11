#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <Process/Dataflow/Port.hpp>
#include <Process/Drop/DeferredFileDrop.hpp>

#include <Gfx/Images/Metadata.hpp>
#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Process/ScenarioPresenter.hpp>
#include <Scenario/Process/ScenarioView.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentPresenter.hpp>

#include <QGraphicsScene>
#include <QGraphicsSceneDragDropEvent>
#include <QImage>
#include <QTemporaryDir>
#include <QUrl>

#include <catch2/catch_test_macros.hpp>

namespace
{
struct Offer
{
  QObject owner;
  int starts{};
  Process::FileDropReady finish;
  std::unique_ptr<QMimeData> mime;

  explicit Offer(QString suffix = QStringLiteral("jpg"))
      : mime{Process::makeDeferredFileDrop(owner, suffix, [this](Process::FileDropReady ready) {
          ++starts;
          finish = std::move(ready);
        })}
  {
  }
};

void send(Scenario::ScenarioView& view, QEvent::Type type, const QMimeData& mime, QPointF pos)
{
  QGraphicsSceneDragDropEvent e{type};
  e.setPos(pos);
  e.setMimeData(&mime);
  view.scene()->sendEvent(&view, &e);
}

QString jpeg(const QTemporaryDir& dir)
{
  QImage image{8, 6, QImage::Format_RGB32};
  image.fill(Qt::red);
  auto path = dir.filePath("test.jpg");
  REQUIRE(image.save(path, "JPEG"));
  return path;
}

const Scenario::IntervalModel* imageInterval(const Scenario::ProcessModel& scenario, const QString& path)
{
  for(const auto& interval : scenario.intervals)
    for(const auto& p : interval.processes)
      if(p.concreteKey() == Metadata<ConcreteKey_k, Gfx::Images::Model>::get())
      {
        REQUIRE(p.inlets().size() > 5);
        auto* images = qobject_cast<const Process::ControlInlet*>(p.inlets()[5]);
        REQUIRE(images);
        const auto* paths = images->value().target<std::vector<ossia::value>>();
        REQUIRE(paths);
        REQUIRE(paths->size() == 1);
        CHECK(paths->front() == ossia::value{path.toStdString()});
        return &interval;
      }
  return nullptr;
}
}

TEST_CASE("Deferred JPEG follows the normal canvas drop and undo", "[integration][discover][drop][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = score::test::base_interval(*doc);
    auto& scenario = static_cast<Scenario::ProcessModel&>(*root.processes.begin());
    auto& stack = doc->commandStack();
    QApplication::processEvents();
    static_cast<Scenario::ScenarioDocumentPresenter&>(*doc->presenter()->presenterDelegate())
        .focusFrontProcess();
    auto* pres = ctx.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>().focusedPresenter();
    REQUIRE(pres);
    REQUIRE(&pres->model() == &scenario);
    auto& view = pres->view();
    const QPointF pos{300., 60.};
    QTemporaryDir dir;
    const auto path = jpeg(dir);
    const auto before = stack.size();

    QMimeData local;
    local.setUrls({QUrl::fromLocalFile(path)});
    send(view, QEvent::GraphicsSceneDragEnter, local, pos);
    send(view, QEvent::GraphicsSceneDrop, local, pos);
    const auto* native = imageInterval(scenario, path);
    REQUIRE(native);
    const auto y = native->heightPercentage();
    const auto end = scenario.event(scenario.state(native->endState()).eventId()).date();
    stack.undo();
    REQUIRE_FALSE(imageInterval(scenario, path));

    Offer offer;
    CHECK_FALSE(offer.mime->hasUrls());
    send(view, QEvent::GraphicsSceneDragEnter, *offer.mime, pos);
    send(view, QEvent::GraphicsSceneDragMove, *offer.mime, pos);
    send(view, QEvent::GraphicsSceneDragLeave, *offer.mime, pos);
    CHECK(offer.starts == 0);
    send(view, QEvent::GraphicsSceneDragEnter, *offer.mime, pos);
    send(view, QEvent::GraphicsSceneDrop, *offer.mime, pos);
    REQUIRE(offer.starts == 1);
    REQUIRE(offer.finish);
    CHECK_FALSE(imageInterval(scenario, path));
    offer.mime.reset(); // Qt releases the drag before the download completes.
    // Another hover cannot change the original attachment or position.
    send(view, QEvent::GraphicsSceneDragEnter, local, {150., 10.});
    send(view, QEvent::GraphicsSceneDragLeave, local, {150., 10.});
    offer.finish(path);
    offer.finish(path); // A repeated callback cannot duplicate a command.
    REQUIRE(stack.size() == before + 1);
    const auto* dropped = imageInterval(scenario, path);
    REQUIRE(dropped);
    CHECK(dropped->heightPercentage() == y);
    CHECK(scenario.event(scenario.state(dropped->endState()).eventId()).date() == end);
    stack.undo();
    CHECK_FALSE(imageInterval(scenario, path));
    stack.redo();
    REQUIRE(imageInterval(scenario, path));

    // Undo the box while a second import is still targeting that exact box.
    auto* box = imageInterval(scenario, path);
    Offer pending;
    REQUIRE(ctx.interfaces<Scenario::IntervalDropHandlerList>().drop(doc->context(), *box, {}, *pending.mime));
    stack.undo();
    stack.redo(); // Recreates a box with the same ID, not the original target.
    const auto count = imageInterval(scenario, path)->processes.size();
    pending.finish(path);
    CHECK(imageInterval(scenario, path)->processes.size() == count);
  });
}

TEST_CASE("Rejected or failed deferred drops never change a box", "[integration][discover][drop][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = score::test::base_interval(*doc);
    const auto commands = doc->commandStack().size();
    const auto processes = root.processes.size();
    auto drop = [&](const QMimeData& mime) {
      return ctx.interfaces<Scenario::IntervalDropHandlerList>().drop(doc->context(), root, {}, mime);
    };
    Offer unknown{"unsupported-score-test-extension"};
    CHECK_FALSE(drop(*unknown.mime));
    CHECK(unknown.starts == 0);
    Offer offer;
    QMimeData external;
    for(const auto& format : offer.mime->formats())
      external.setData(format, offer.mime->data(format));
    CHECK(Process::deferredFileDropSuffix(external).isEmpty());
    CHECK_FALSE(drop(external));
    CHECK(offer.starts == 0);
    REQUIRE(drop(*offer.mime));
    CHECK_FALSE(drop(*offer.mime));
    offer.finish({});

    QTemporaryDir dir;
    const auto path = jpeg(dir);
    Offer switchedType{"fs"};
    REQUIRE(drop(*switchedType.mime));
    switchedType.finish(path); // A shader offer cannot create an Images process.
    Offer missing;
    REQUIRE(drop(*missing.mime));
    missing.finish(dir.filePath("absent.jpg"));
    auto owner = std::make_unique<QObject>();
    Process::FileDropReady ready;
    auto mime = std::unique_ptr<QMimeData>{Process::makeDeferredFileDrop(*owner, "jpg", [&](auto cb) { ready = std::move(cb); })};
    REQUIRE(drop(*mime));
    owner.reset();
    ready(path);
    CHECK(doc->commandStack().size() == commands);
    CHECK(root.processes.size() == processes);
  });
}
