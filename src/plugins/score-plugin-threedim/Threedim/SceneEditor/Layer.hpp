#pragma once
#include <Process/GenericProcessFactory.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>

#include <Threedim/SceneEditor/Process.hpp>
#include <Threedim/SceneEditor/Viewport.hpp>

namespace Gfx::GeometryViewer
{
class OrbitHandle;
}
namespace Gfx::SceneEditor
{
//! What the process shows in the score: the scene as a wireframe, with the
//! handle the Geometry viewer has in its corner: drag it to orbit, wheel to
//! zoom, double click for the default view. Editing happens in the window
//! (Editor.hpp).
class View final : public Process::LayerView
{
public:
  View(const Model& model, QGraphicsItem* parent);
  ~View() override;

  void sceneChanged();

private:
  void paint_impl(QPainter*) const override;
  void heightChanged(qreal) override;
  void placeOrbit();

  const Model& m_model;
  mutable ViewportPainter m_painter;
  GeometryViewer::OrbitHandle* m_orbit{};
  //! Over the distance that frames the scene.
  float m_zoom{1.f};
};

class Presenter final : public Process::LayerPresenter
{
public:
  Presenter(
      const Model& model, View* view, const Process::Context& ctx, QObject* parent);
  ~Presenter() override;

  void setWidth(qreal width, qreal defaultWidth) override;
  void setHeight(qreal height) override;
  void putToFront() override;
  void putBehind() override;
  void on_zoomRatioChanged(ZoomRatio) override;
  void parentGeometryChanged() override;

private:
  View* m_view{};
};

struct LayerFactory final : Process::LayerFactory_T<Model, Presenter, View>
{
  bool hasExternalUI(
      const Process::ProcessModel&, const score::DocumentContext&) const noexcept override;
  QWidget* makeExternalUI(
      Process::ProcessModel&, const score::DocumentContext&, QWidget* parent) const override;
};
}
