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
  void updateMessage();
  //! The x of the timeline's grid between left and right: its bars and
  //! beats in musical mode, else the time ruler's graduations.
  void grid(double left, double right, std::vector<double>& out);

  const ProcessModel& m_model;
  LayerView* m_view{};
  ZoomRatio m_zoom{1.};
  Scenario::BarGrid* m_bars{};
};
}
