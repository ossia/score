#include "SceneView.hpp"

#include <Gfx/Graph/BackgroundNode.hpp>
#include <Gfx/Graph/Graph.hpp>

#include <Threedim/GeometryViewer/Node.hpp>
#include <Threedim/GeometryViewer/Process.hpp>
#include <Threedim/SceneEditor/Node.hpp>

#include <cmath>

namespace Gfx::SceneEditor
{
struct SceneView::Impl
{
  score::gfx::GraphicsApi api{};
  score::gfx::Graph graph;
  std::shared_ptr<SceneMailbox> mailbox{std::make_shared<SceneMailbox>()};
  // The graph refers to its nodes: they go after it is emptied, in ~Impl.
  std::unique_ptr<Node> source;
  std::unique_ptr<GeometryViewer::GeometryViewerNode> viewer;
  score::gfx::BackgroundNode* output{};
  std::shared_ptr<QRhiReadbackResult> readback{std::make_shared<QRhiReadbackResult>()};
  QSize size;
  int mode{-1};
  int grid{-1};
  bool attached{false};

  void attach(QSize px)
  {
    source = std::make_unique<Node>(mailbox);
    viewer = std::make_unique<GeometryViewer::GeometryViewerNode>();
    // The lights and cameras are drawn by the view, as icons one can click.
    viewer->processControl(13, false);
    auto out = std::make_unique<score::gfx::BackgroundNode>(
        score::gfx::SharedDeviceMode::Cached);
    out->shared_readback = readback;
    out->setSize(px);
    size = px;
    output = out.get();
    graph.addNode(source.get());
    graph.addNode(viewer.get());
    graph.addNode(out.release());
    // Model Display's inlets: texture, geometry, camera.
    graph.addEdge(source->output[0], viewer->input[1], Process::CableType::ImmediateGlutton);
    graph.addEdge(viewer->output[0], output->input[0], Process::CableType::ImmediateGlutton);
    graph.createAllRenderLists(api);
    attached = true;
  }

  ~Impl()
  {
    if(!attached)
      return;
    graph.removeEdge(viewer->output[0], output->input[0]);
    graph.removeEdge(source->output[0], viewer->input[1]);
    graph.destroyOutputRenderList(*output);
    graph.removeNode(output);
    delete output;
    graph.removeNode(viewer.get());
    graph.removeNode(source.get());
  }
};

SceneView::SceneView(score::gfx::GraphicsApi api)
    : m{std::make_unique<Impl>()}
{
  m->api = api;
}

SceneView::~SceneView() = default;

void SceneView::setScene(std::shared_ptr<const ossia::scene_state> scene)
{
  m->mailbox->set(std::move(scene));
}

QImage SceneView::render(const ViewRequest& r)
{
  if(m->api == score::gfx::GraphicsApi::Null || r.pixels.width() < 2 || r.pixels.height() < 2)
    return {};
  if(!m->attached)
    m->attach(r.pixels);
  else if(r.pixels != m->size)
  {
    m->size = r.pixels;
    m->output->setSize(r.pixels);
  }
  if(!m->output->canRender())
    return {};

  using GeometryViewer::Mode;
  const int mode = r.mode == ShadingMode::Wireframe ? int(Mode::Wireframe)
                   : r.mode == ShadingMode::Solid   ? int(Mode::Solid)
                                                    : int(Mode::Shaded);
  if(mode != m->mode)
  {
    m->mode = mode;
    m->viewer->processControl(2, mode);
  }
  if(int(r.grid) != m->grid)
  {
    m->grid = int(r.grid);
    m->viewer->processControl(11, r.grid);
    m->viewer->processControl(12, r.grid);
  }

  const ViewCamera& cam = r.camera;
  const QVector3D eye = cam.eye(), up = cam.up();
  GeometryViewer::GeometryViewerNode::HostView v;
  v.eye = {eye.x(), eye.y(), eye.z()};
  v.target = {cam.target.x(), cam.target.y(), cam.target.z()};
  v.up = {up.x(), up.y(), up.z()};
  v.fov = cam.fov;
  v.near_plane = cam.nearPlane();
  v.far_plane = cam.farPlane();
  v.ortho_height = cam.orthographic ? cam.heightAtTarget() : 0.f;
  v.cell = r.cell;
  v.plane_origin = {cam.target.x(), 0.f, cam.target.z()};
  v.point_size = r.pointSize;
  m->viewer->setHostView(v);

  m->output->render();
  if(m->output->deviceLost())
  {
    // What was read back is of an earlier view. The next picture is asked of
    // another graph, for the same scene.
    auto fresh = std::make_unique<Impl>();
    fresh->api = m->api;
    fresh->mailbox = m->mailbox;
    m = std::move(fresh);
    return {};
  }

  const auto& rb = *m->readback;
  const int w = rb.pixelSize.width(), h = rb.pixelSize.height();
  if(w <= 0 || h <= 0 || rb.data.size() < qsizetype(w) * h * 4)
    return {};
  return QImage{
      reinterpret_cast<const uchar*>(rb.data.constData()), w, h, w * 4,
      QImage::Format_RGBX8888}
      .copy();
}
}
