#pragma once
#include <Process/ZoomHelper.hpp>

#include <QPointer>

#include <Scenario/Document/DisplayedElements/DisplayedElementsPresenter.hpp>

#include <QPointF>

#include <score_plugin_scenario_export.h>

#include <memory>
#include <optional>

namespace Library
{
struct ProcessData;
}
namespace Scenario
{
class ScenarioDocumentPresenter;
class NodalIntervalView;
class NodalOverview;
class IntervalRow;
class TimeRulerBase;
class CentralNodalDisplay
{
public:
  explicit CentralNodalDisplay(ScenarioDocumentPresenter& p);
  ~CentralNodalDisplay();

  void init();
  void recenter();
  //! Where a process added without a place goes: the middle of the view,
  //! when there is one
  std::optional<QPointF> newNodePosition() const;

  void on_addProcessFromLibrary(const Library::ProcessData& dat);
  void on_addPresetFromLibrary(const Process::Preset& dat);
  void on_visibleRectChanged(const QRectF&);
  void on_executionTimer();

  //! The nodes have no time, but what holds the interval plays it in one: its
  //! row is over them with the ruler, both fitted to the whole of it.
  void fitRow();
  void useRuler(TimeRulerBase& ruler);
  [[nodiscard]] SCORE_PLUGIN_SCENARIO_TEST_EXPORT IntervalRow*
  playedRow() const noexcept;
  //! Of the ruler
  [[nodiscard]] ZoomRatio zoomRatio() const noexcept;

  ScenarioDocumentPresenter& parent;
  NodalIntervalView* presenter{};
  //! In a corner of the view, over the canvas
  QPointer<NodalOverview> overview;

private:
  struct Row;
  std::unique_ptr<Row> m_row;
};
}
