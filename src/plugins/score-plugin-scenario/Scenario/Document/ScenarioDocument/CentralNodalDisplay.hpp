#pragma once
#include <QPointer>

#include <Scenario/Document/DisplayedElements/DisplayedElementsPresenter.hpp>

#include <QPointF>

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

  ScenarioDocumentPresenter& parent;
  NodalIntervalView* presenter{};
  //! In a corner of the view, over the canvas
  QPointer<NodalOverview> overview;
};
}
