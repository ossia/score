// The GPU buffer of a Dataset shown by a Buffer view while the document
// plays: the cable from the Buffer outlet reaches the view through the
// execution and render graphs, and the view reads back the rows of the table,
// each the floats of its numeric columns.
//
// With DATASET_SCREEN_DIR set to a folder: pictures of the view there.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/DocumentPlugin.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <core/document/Document.hpp>

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QImage>
#include <QPainter>
#include <QThread>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/Model.hpp>
#include <Ui/BufferView.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <numbers>

namespace
{
const QString datasetUuid = QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a");
const QString bufferViewUuid = QStringLiteral("4c1f7a2e-93b8-4d56-a0e1-6b2d8f3c9e14");
constexpr int rows = 400;

void settle(int ms)
{
  QElapsedTimer t;
  t.start();
  do
  {
    QApplication::processEvents();
    QThread::msleep(2);
  } while(t.elapsed() < ms);
}

//! Stands for the node around a view: views tell it from a slot by its type
struct NodeStandIn final : QGraphicsRectItem
{
  using QGraphicsRectItem::QGraphicsRectItem;
  int type() const override { return Process::NodeItem::Type; }
};

//! x y z r g b of a helix
Dataset::TablePtr helix()
{
  Dataset::TableBuilder b{6};
  const char* names[]{"x", "y", "z", "r", "g", "b"};
  for(int c = 0; c < 6; c++)
    b.setName(c, names[c]);
  for(int i = 0; i < rows; i++)
  {
    const double u = double(i) / rows;
    const double a = u * 6. * std::numbers::pi;
    b.time(int64_t(i) * 10'000'000);
    b.number(0, std::cos(a), false);
    b.number(1, std::sin(a), false);
    b.number(2, 2. * u - 1., false);
    b.number(3, u, false);
    b.number(4, 1. - u, false);
    b.number(5, 0.5 + 0.5 * std::sin(a), false);
    b.endRow();
  }
  return b.finalize();
}

Process::ControlInlet* control(Process::ProcessModel& p, const QString& name)
{
  for(auto* inlet : p.inlets())
    if(auto* c = qobject_cast<Process::ControlInlet*>(inlet); c && c->name() == name)
      return c;
  return nullptr;
}
}

TEST_CASE("Dataset GPU buffer in a Buffer view while playing", "[dataset][gpu][integration]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    CommandDispatcher<> disp{dc.commandStack};

    auto* data = dynamic_cast<Dataset::ProcessModel*>(
        score::test::add_process(*doc, datasetUuid, {}));
    REQUIRE(data);
    disp.submit(new Dataset::SetStorage{*data, Dataset::StorageMode::Embedded});
    const auto table = helix();
    data->setTable(table);
    // One field of the six columns: a float[6] in std430, 24 bytes a row
    auto b = Dataset::newGpuOutput(Dataset::GpuOutputKind::Buffer, {});
    b.fields[0].name = "xyzrgb";
    for(const char* c : {"x", "y", "z", "r", "g", "b"})
      b.fields[0].sources.push_back({Dataset::GpuSource::Column, c, -1, 0, 0.f});
    disp.submit(new Dataset::SetGpuOutputs{*data, {b}, dc});
    auto* bufferOut = data->outlets().back();
    REQUIRE(bufferOut->id().val() == Dataset::ProcessModel::gpuOutletId(b.key));

    // The view, shown as a node shows it: it is watched. The context first:
    // the items of the scene read it until they are destroyed with it.
    Process::DataflowManager dfm;
    FocusDispatcher fd;
    Process::Context pctx{dc, dfm, fd};
    QGraphicsScene scene;
    QGraphicsView gview{&scene};
    auto* root = new NodeStandIn{QRectF{0., 0., 2000., 1000.}};
    scene.addItem(root);
    auto* view = score::test::add_process(*doc, bufferViewUuid, {});
    REQUIRE(view);
    auto* lf = dc.app.interfaces<Process::LayerFactoryList>().findDefaultFactory(*view);
    REQUIRE(lf);
    auto* lv = lf->makeLayerView(*view, pctx, root);
    auto* presenter = lf->makeLayerPresenter(*view, lv, pctx, nullptr);
    presenter->on_zoomRatioChanged(1.);
    presenter->parentGeometryChanged();
    presenter->setWidth(320., 320.);
    presenter->setHeight(240.);

    // Six floats per element: a position and its colour
    auto* components = control(*view, QStringLiteral("Components"));
    auto* mode = qobject_cast<Process::ComboBox*>(control(*view, QStringLiteral("Mode")));
    REQUIRE(components);
    REQUIRE(mode);
    components->setValue(6);
    mode->setValue(mode->alternatives[int(Ui::BufferView::Mode::XYZRGB)].second);

    const auto cable = getStrongId(sm.cables);
    disp.submit(new Dataflow::CreateCable{
        sm, cable, Process::CableType::ImmediateGlutton, *bufferOut,
        *view->inlets().front()});

    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    exec.request_play_local(true);

    // The view reads the buffer back
    Ui::BufferView::Frame frame;
    bool got = false;
    QElapsedTimer t;
    t.start();
    while(t.elapsed() < 20000)
    {
      settle(20);
      auto* mon = static_cast<Ui::BufferView::BufferMonitor*>(view->monitor().get());
      if(!mon)
        continue;
      Ui::BufferView::Frame f;
      // Once the view reads elements of six floats
      if(mon->frames.consume(f) && f.available == rows && f.count == rows)
      {
        frame = std::move(f);
        got = true;
        break;
      }
    }
    auto* plug = dc.findPlugin<Execution::DocumentPlugin>();
    const bool playing = plug && plug->isPlaying();

    // What the view reads once an edit made while playing has reached the
    // render graph: the last frame of 1.5 s
    const auto lastFrame = [&] {
      Ui::BufferView::Frame last;
      QElapsedTimer w;
      w.start();
      while(w.elapsed() < 1500)
      {
        settle(20);
        auto* mon = static_cast<Ui::BufferView::BufferMonitor*>(view->monitor().get());
        Ui::BufferView::Frame f;
        if(mon && mon->frames.consume(f))
          last = std::move(f);
      }
      return last;
    };
    const auto sameAsTable = [&](const Ui::BufferView::Frame& f) {
      if(f.available != rows || f.first != 0 || f.values.size() < std::size_t(rows) * 6)
        return false;
      for(int i = 0; i < rows; i++)
        for(int c = 0; c < 6; c++)
          if(f.values[i * 6 + c] != table->numeric(c, i)[0])
            return false;
      return true;
    };
    // Another outlet, not a GPU one: the view still reads the rows
    disp.submit(new Dataset::SetRowIndexOutput{*data, true, dc});
    const auto afterIndex = lastFrame();
    // A geometry added: a new GPU node, whose buffer the view reads
    {
      auto outs = data->gpuOutputs();
      auto g = Dataset::newGpuOutput(Dataset::GpuOutputKind::Geometry, outs);
      for(const char* c : {"x", "y", "z"})
        g.fields[0].sources.push_back({Dataset::GpuSource::Column, c, -1, 0, 0.f});
      outs.push_back(std::move(g));
      disp.submit(new Dataset::SetGpuOutputs{*data, std::move(outs), dc});
    }
    const auto afterGeometry = lastFrame();

    // The picture, in XYZRGB and as a table
    const auto picture = [&](const QString& name) {
      const QByteArray dir = qgetenv("DATASET_SCREEN_DIR");
      if(dir.isEmpty())
        return;
      settle(300);
      const QRectF r = lv->sceneBoundingRect();
      QImage img{r.size().toSize(), QImage::Format_ARGB32_Premultiplied};
      img.fill(QColor(0x1c, 0x1c, 0x1c));
      QPainter p{&img};
      scene.render(&p, QRectF{QPointF{}, r.size()}, r);
      p.end();
      QDir{}.mkpath(QString::fromUtf8(dir));
      img.save(QString::fromUtf8(dir) + "/" + name + ".png");
    };
    picture(QStringLiteral("bufferview-xyzrgb"));
    mode->setValue(mode->alternatives[int(Ui::BufferView::Mode::Table)].second);
    picture(QStringLiteral("bufferview-table"));
    mode->setValue(mode->alternatives[int(Ui::BufferView::Mode::Curves)].second);
    picture(QStringLiteral("bufferview-curves"));

    exec.request_stop();
    settle(200);
    delete presenter;

    CHECK(playing);
    REQUIRE(got);
    // Element i is row i: x y z r g b, as the table holds them
    CHECK(frame.available == rows);
    CHECK(frame.buffer_bytes == rows * 6 * 4);
    REQUIRE(frame.first == 0);
    REQUIRE(frame.values.size() >= std::size_t(rows) * 6);
    bool same = true;
    for(int i = 0; i < rows && same; i++)
      for(int c = 0; c < 6 && same; c++)
        same = frame.values[i * 6 + c] == table->numeric(c, i)[0];
    CHECK(same);

    INFO("after the Index outlet: " << afterIndex.available << " elements");
    CHECK(sameAsTable(afterIndex));
    INFO("after the geometry: " << afterGeometry.available << " elements");
    CHECK(sameAsTable(afterGeometry));
  });
}
