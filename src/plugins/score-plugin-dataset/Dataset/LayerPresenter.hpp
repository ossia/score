#pragma once
#include <Process/LayerPresenter.hpp>

#include <score_plugin_dataset_export.h>

#include <vector>

namespace Scenario
{
class BarGrid;
}
namespace Dataset
{
class ProcessModel;
class LayerView;

//! Keeps the view's scale and message in step with the process.
class SCORE_PLUGIN_DATASET_EXPORT LayerPresenter final : public Process::LayerPresenter
{
public:
  LayerPresenter(
      const ProcessModel& model, LayerView* view, const Process::Context& ctx,
      QObject* parent);
  ~LayerPresenter() override;

  void setWidth(qreal width, qreal defaultWidth) override;
  void setHeight(qreal height) override;

  void putToFront() override;
  void putBehind() override;

  void on_zoomRatioChanged(ZoomRatio) override;
  void parentGeometryChanged() override;

private:
  void updateScale();
  //! The width given, and that of the start offset the layer is moved by in
  //! its slot: the data reaches the end of the slot
  void updateWidth();
  void updateMessage();
  //! The x of the timeline's grid between left and right: its bars and
  //! beats in musical mode, else the time ruler's graduations.
  void grid(double left, double right, std::vector<double>& out);

  const ProcessModel& m_model;
  LayerView* m_view{};
  ZoomRatio m_zoom{1.};
  //! That of the slot: of the parent's duration
  qreal m_width{};
  Scenario::BarGrid* m_bars{};
};
}
