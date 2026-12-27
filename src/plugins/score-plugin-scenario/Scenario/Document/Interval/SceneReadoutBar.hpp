#pragma once
#include <Scenario/Document/Interval/SceneReadout.hpp>

#include <QPointer>
#include <QTimer>
#include <QWidget>

#include <score_plugin_scenario_export.h>

#include <optional>

namespace Scenario
{
//! What the scenes of the interval shown do, in the header of the document: over its
//! timeline as over its nodes
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT SceneReadoutBar final : public QWidget
{
public:
  explicit SceneReadoutBar(QWidget* parent = nullptr);

  void setInterval(const IntervalModel* interval);
  //! Null without an interval
  const SceneReadout* readout() const noexcept { return m_readout ? &*m_readout : nullptr; }

  QSize sizeHint() const override;

private:
  void refresh();
  //! Between the views, in the middle of the row, and the tools at its end
  double room();
  bool eventFilter(QObject* watched, QEvent* event) override;
  void hover(SceneReadout::Part part);
  bool event(QEvent* event) override;
  void paintEvent(QPaintEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void leaveEvent(QEvent* event) override;

  QPointer<const IntervalModel> m_interval;
  std::optional<SceneReadout> m_readout;
  QTimer m_blinking;
  QPointer<QWidget> m_row;
  SceneReadout::Part m_hovered{};
};
}
