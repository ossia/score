#include "Layer.hpp"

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
  m_painter.frame(m_model.scene());
}

View::~View() = default;

void View::sceneChanged()
{
  m_painter.frame(m_model.scene());
  update();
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
