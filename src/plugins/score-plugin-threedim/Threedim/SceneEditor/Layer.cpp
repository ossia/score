#include "Layer.hpp"

#include <score/document/DocumentInterface.hpp>
#include <score/tools/FilePath.hpp>

#include <Threedim/GeometryViewer/OrbitHandle.hpp>
#include <Threedim/SceneEditor/AssetCache.hpp>
#include <Threedim/SceneEditor/Editor.hpp>

#include <QPainter>

namespace Gfx::SceneEditor
{
View::View(const Model& model, QGraphicsItem* parent)
    : Process::LayerView{parent}
    , m_model{model}
{
  m_painter.showGizmo = false;
  m_painter.showNames = false;
  m_painter.locate = [this](const QString& stored) {
    return score::locateFilePath(stored, score::IDocument::documentContext(m_model));
  };
  m_painter.frame(m_model.scene());

  // The camera of this preview is its own: turning it edits nothing.
  GeometryViewer::OrbitHandle::Hooks hooks;
  hooks.yaw = [this] { return double(m_painter.camera.yaw); };
  hooks.pitch = [this] { return double(m_painter.camera.pitch); };
  hooks.orbit = [this](double yaw, double pitch) {
    m_painter.camera.yaw = float(yaw - 360. * std::floor((yaw + 180.) / 360.));
    m_painter.camera.pitch = float(std::clamp(pitch, -89., 89.));
    m_orbit->update();
    update();
  };
  hooks.reset = [this] {
    m_painter.camera.yaw = 35.f;
    m_painter.camera.pitch = 25.f;
    m_zoom = 1.f;
    sceneChanged();
    m_orbit->update();
  };
  hooks.zoom = [this](double factor) {
    m_zoom = float(std::clamp(double(m_zoom) * factor, 0.01, 100.));
    sceneChanged();
  };
  m_orbit = new GeometryViewer::OrbitHandle{std::move(hooks), this};
  placeOrbit();
}

View::~View() = default;

void View::sceneChanged()
{
  // frame() leaves the camera where it is when the scene has nothing to
  // frame: the zoom is then over the distance of a new view, not over the
  // one it left the last time.
  m_painter.camera.distance = ViewCamera{}.distance;
  m_painter.frame(m_model.scene());
  m_painter.camera.distance /= m_zoom;
  update();
}

void View::heightChanged(qreal)
{
  placeOrbit();
}

void View::placeOrbit()
{
  // Bottom left, as in the Geometry viewer.
  m_orbit->setPos(4., std::max(4., height() - GeometryViewer::OrbitHandle::size - 4.));
}

void View::paint_impl(QPainter* p) const
{
  m_painter.paint(*p, boundingRect(), m_model.scene());
}

Presenter::Presenter(
    const Model& model, View* view, const Process::Context& ctx, QObject* parent)
    : Process::LayerPresenter{model, view, ctx, parent}
    , m_view{view}
{
  connect(&model, &Model::sceneChanged, this, [this] { m_view->sceneChanged(); });
  connect(&AssetCache::instance(), &AssetCache::changed, this, [this] {
    m_view->sceneChanged();
  });
}

Presenter::~Presenter() = default;

void Presenter::setWidth(qreal width, qreal)
{
  m_view->setWidth(width);
}

void Presenter::setHeight(qreal height)
{
  m_view->setHeight(height);
}

void Presenter::putToFront()
{
  m_view->setEnabled(true);
}

void Presenter::putBehind()
{
  m_view->setEnabled(false);
}

void Presenter::on_zoomRatioChanged(ZoomRatio) { }

void Presenter::parentGeometryChanged() { }

bool LayerFactory::hasExternalUI(
    const Process::ProcessModel&, const score::DocumentContext&) const noexcept
{
  return true;
}

QWidget* LayerFactory::makeExternalUI(
    Process::ProcessModel& proc, const score::DocumentContext& ctx, QWidget* parent) const
{
  return new Editor{static_cast<Model&>(proc), ctx, parent};
}
}
