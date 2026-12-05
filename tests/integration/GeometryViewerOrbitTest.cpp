// The orbit handle of the Geometry viewer: while it is dragged, the yaw and
// pitch controls only ever take the values the drag is at. The values from
// before the drag are not sent again in between, which the renderer would
// show for a frame. A drag is one undo step, and so is the double click that
// resets the view.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <Process/Dataflow/Port.hpp>
#include <Process/DocumentPlugin.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/ProcessList.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/network/value/value_conversion.hpp>

#include <QApplication>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <vector>

namespace
{
const QString viewerUuid = QStringLiteral("e8e99740-31b8-4392-8098-4255759d38a6");

QGraphicsItem* orbitHandle(QGraphicsItem& layer)
{
  for(auto* item : layer.childItems())
    if(item->toolTip().contains(QStringLiteral("orbit")))
      return item;
  return nullptr;
}

void mouse(
    QGraphicsScene& scene, QGraphicsItem& item, QEvent::Type type, QPointF pos,
    QPointF pressed)
{
  QGraphicsSceneMouseEvent ev{type};
  ev.setButton(Qt::LeftButton);
  ev.setButtons(type == QEvent::GraphicsSceneMouseRelease ? Qt::NoButton : Qt::LeftButton);
  ev.setScenePos(pos);
  ev.setPos(item.mapFromScene(pos));
  ev.setButtonDownScenePos(Qt::LeftButton, pressed);
  ev.setButtonDownPos(Qt::LeftButton, item.mapFromScene(pressed));
  scene.sendEvent(&item, &ev);
}

float value(const Process::ControlInlet& c)
{
  return ossia::convert<float>(c.value());
}
}

TEST_CASE(
    "Dragging the orbit handle of the Geometry viewer sends only where the drag is",
    "[integration][threedim][geometry_viewer]")
{
  using Catch::Approx;
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = score::test::add_process(*doc, viewerUuid, {});
    if(!proc)
      SKIP("the threedim plug-in is not built");
    auto& dc = doc->context();

    Process::DataflowManager dfm;
    FocusDispatcher fd;
    Process::Context pctx{dc, dfm, fd};
    QGraphicsScene scene;
    auto* root = new QGraphicsRectItem{QRectF{0., 0., 2000., 1000.}};
    scene.addItem(root);
    QGraphicsView gview{&scene};

    auto* lf = dc.app.interfaces<Process::LayerFactoryList>().findDefaultFactory(*proc);
    REQUIRE(lf);
    auto* view = lf->makeLayerView(*proc, pctx, root);
    REQUIRE(view);
    auto* presenter = lf->makeLayerPresenter(*proc, view, pctx, nullptr);
    REQUIRE(presenter);
    presenter->on_zoomRatioChanged(1.);
    presenter->parentGeometryChanged();
    presenter->setWidth(400., 400.);
    presenter->setHeight(300.);

    auto* handle = orbitHandle(*view);
    REQUIRE(handle);
    auto* yaw = qobject_cast<Process::ControlInlet*>(proc->inlets()[3]);
    auto* pitch = qobject_cast<Process::ControlInlet*>(proc->inlets()[4]);
    auto* zoom = qobject_cast<Process::ControlInlet*>(proc->inlets()[5]);
    REQUIRE(yaw);
    REQUIRE(pitch);
    REQUIRE(zoom);
    REQUIRE(value(*yaw) == Approx(35.f));
    REQUIRE(value(*pitch) == Approx(25.f));

    // Everything the controls are set to, which is what the renderer gets
    std::vector<float> yaws, pitches;
    QObject::connect(yaw, &Process::ControlInlet::valueChanged, view, [&] {
      yaws.push_back(value(*yaw));
    });
    QObject::connect(pitch, &Process::ControlInlet::valueChanged, view, [&] {
      pitches.push_back(value(*pitch));
    });

    auto& stack = doc->commandStack();
    const auto before = stack.size();

    // Half a degree per pixel: right turns the yaw down, down the pitch up
    const QPointF p0 = handle->sceneBoundingRect().center();
    mouse(scene, *handle, QEvent::GraphicsSceneMousePress, p0, p0);
    mouse(scene, *handle, QEvent::GraphicsSceneMouseMove, p0 + QPointF{10, 0}, p0);
    mouse(scene, *handle, QEvent::GraphicsSceneMouseMove, p0 + QPointF{40, 10}, p0);
    mouse(scene, *handle, QEvent::GraphicsSceneMouseMove, p0 + QPointF{80, 30}, p0);
    mouse(scene, *handle, QEvent::GraphicsSceneMouseRelease, p0 + QPointF{80, 30}, p0);

    CHECK(yaws == std::vector<float>{30.f, 15.f, -5.f});
    CHECK(pitches == std::vector<float>{30.f, 40.f});
    CHECK(value(*yaw) == Approx(-5.f));
    CHECK(value(*pitch) == Approx(40.f));

    // The drag is one step
    CHECK(stack.size() == before + 1);
    stack.undo();
    CHECK(value(*yaw) == Approx(35.f));
    CHECK(value(*pitch) == Approx(25.f));
    stack.redo();
    CHECK(value(*yaw) == Approx(-5.f));
    CHECK(value(*pitch) == Approx(40.f));

    // A double click goes back to the default view, zoom included, in one step
    zoom->setValue(2.f);
    mouse(scene, *handle, QEvent::GraphicsSceneMouseDoubleClick, p0, p0);
    CHECK(value(*yaw) == Approx(35.f));
    CHECK(value(*pitch) == Approx(25.f));
    CHECK(value(*zoom) == Approx(1.f));
    CHECK(stack.size() == before + 2);
    stack.undo();
    CHECK(value(*yaw) == Approx(-5.f));
    CHECK(value(*pitch) == Approx(40.f));
    CHECK(value(*zoom) == Approx(2.f));

    delete presenter;
  });
}
