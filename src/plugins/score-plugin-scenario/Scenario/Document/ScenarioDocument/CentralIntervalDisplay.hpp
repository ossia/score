#pragma once

#include <Scenario/Document/DisplayedElements/DisplayedElementsPresenter.hpp>

#include <score/statemachine/GraphicsSceneToolPalette.hpp>

#include <QPointer>

namespace Library
{
struct ProcessData;
}
namespace Scenario
{
class ScenarioDocumentPresenter;
class CentralIntervalDisplay
{
public:
  explicit CentralIntervalDisplay(ScenarioDocumentPresenter& p);
  CentralIntervalDisplay(const CentralIntervalDisplay&) = delete;
  CentralIntervalDisplay(CentralIntervalDisplay&&) noexcept = delete;
  CentralIntervalDisplay& operator=(const CentralIntervalDisplay&) = delete;
  CentralIntervalDisplay& operator=(CentralIntervalDisplay&&) noexcept = delete;

  ~CentralIntervalDisplay();

  // Init method necessary because of
  // https://stackoverflow.com/questions/69050714/observing-the-state-of-a-variant-during-construction
  void init();

  //! A snippet of the library pasted in the timeline shown.
  void insertSnippet(const QString& path);
  void on_addProcessFromLibrary(const Library::ProcessData& dat);
  void on_addPresetFromLibrary(const Process::Preset& dat);

  //! Adds a process of the library to what is selected: in the selected
  //! interval, in the selected cable, after the selected process, next to
  //! the selected port. False when the selection takes none.
  static bool addProcessToSelection(
      ScenarioDocumentPresenter& parent, const Library::ProcessData& dat);
  static bool
  addPresetToSelection(ScenarioDocumentPresenter& parent, const Process::Preset& dat);
  void on_visibleRectChanged(const QRectF&);
  void on_executionTimer();

  //! Scrolls down to where the interval was left.
  void restoreScroll();

  ScenarioDocumentPresenter& parent;
  DisplayedElementsPresenter presenter;

private:
  //! Null for a process shown alone, which has nothing to scroll.
  QPointer<IntervalModel> m_scrolled;
  std::unique_ptr<GraphicsSceneToolPalette> m_stateMachine;
};
}
