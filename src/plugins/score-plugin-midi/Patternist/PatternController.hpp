#pragma once
#include <Scenario/Document/Interval/PatternRow.hpp>

#include <QObject>

#include <Patternist/PatternEdit.hpp>

#include <QKeySequence>

#include <functional>
#include <optional>
#include <random>
#include <span>

class QMenu;
class QMimeData;
namespace score
{
struct DocumentContext;
}
namespace Patternist
{
class View;
struct MidiClip;

//! Turns edits of the current pattern into commands. Shared by the layer, the
//! node and the editor window.
class SCORE_PLUGIN_MIDI_TEST_EXPORT Controller final : public QObject
{
public:
  Controller(
      const ProcessModel& model, const score::DocumentContext& ctx, QObject* parent);

  //! Edits made in the view become commands.
  void attach(View& view);
  //! For a view with a selected lane: actions leave the user on their lane,
  //! and the menu shows the keys that move it.
  void selectLanesIn(View& view);

  //! Pattern actions, and those of `lane` when it is valid. A lane added from
  //! the menu goes under `addAfter`, or under `lane` when it is left out.
  void fillMenu(QMenu& menu, int lane, int addAfter = -1);

  //! What the last action did, for the editor to show.
  std::function<void(const QString&)> status;
  //! The lane an action leaves the user on: the one added, the one moved.
  std::function<void(int)> selectLane;
  //! Where the name of a tab is typed
  std::function<void(int)> typeName;
  //! Shown beside the menu's entries that move a lane, where the keys do it.
  QKeySequence moveUpShortcut, moveDownShortcut, duplicateShortcut;

  //! Pattern text files and MIDI files dropped on the pattern: the first
  //! pattern of the first, or the notes of the second on the pattern's grid.
  //! False when the drop holds neither.
  bool drop(const QMimeData& mime);
  void importMidi(const MidiClip& clip);

  void copy() const;
  //! Over the pattern shown
  void paste();
  void copyPattern(int index) const;
  //! As a new one
  void pastePattern(int after);
  //! The pattern shown is what was clicked last, on its tab: the edit actions are
  //! for it.
  void pickPattern(bool picked) noexcept { m_patternPicked = picked; }
  //! Copies the pattern picked, or what is selected in `view`: steps, else lanes.
  //! False when nothing is.
  bool copySelection(const View& view) const;
  //! Pastes copied steps on the step under the mouse in `view`, copied lanes
  //! over the lanes picked or from the lane under the mouse, a copied pattern
  //! after the one picked, or over this one. False when the clipboard holds none of
  //! them.
  bool pasteInto(const View& view);
  //! Clears what is selected in `view`. False when nothing is.
  bool clearSelection(const View& view);
  //! The same, but the lanes go with what they play.
  bool removeSelection(const View& view);
  //! What was just copied: cleared, or removed when it is a pattern and no scene
  //! needs it.
  bool cutSelection(const View& view);
  //! Copies steps, to paste at another place.
  void copySteps(const StepSelection& s) const;
  //! Pastes copied steps from `lane` on, each lane from its step in `starts`.
  //! False when the clipboard holds no steps.
  bool pasteSteps(int lane, const std::vector<int>& starts);
  void clearSteps(const StepSelection& s);
  void clear();
  void rotate(int steps);
  //! Every lane's note, by `semitones`.
  void transpose(int semitones);
  //! One lane, or every lane when `lane` is -1.
  void randomize(int lane = -1);

  void toggleMute(int lane);
  void toggleSolo(int lane);
  void copyLanes(const std::vector<int>& lanes) const;
  bool pasteLanes(const std::vector<int>& targets);
  void clearLanes(const std::vector<int>& lanes);
  //! An empty lane under `after`, or under the last note lane.
  void addLane(int after = -1);
  void addControlLane(uint8_t note);
  //! The new lanes
  std::vector<int> duplicateLanes(const std::vector<int>& lanes);
  void removeLane(int lane);
  //! One lane up (-1) or down (1).
  void moveLane(int lane, int delta);
  void setLength(int length);
  void setDivision(int division);

  //! One-shot edits of a lane, as one undo step.
  template <typename F>
  void editLane(int lane, F&& f)
  {
    if(!hasPattern())
      return;
    auto p = current();
    if(lane < 0 || lane >= int(p.lanes.size()))
      return;
    f(p.lanes[lane]);
    submit(p);
  }
  //! Writes a Euclidean rhythm into the lane.
  void euclidean(int lane, int hits, int rotation, Combine c);
  //! One parameter of the steps of `lane`, or of every lane when it is -1.
  //! With @p steps, only those.
  void randomizeField(StepField f, int lane, std::span<const int> steps = {});
  void resetField(StepField f, int lane, std::span<const int> steps = {});
  void setCondition(int lane, int step, Condition c, int a, int b);

  void selectPattern(int index);
  //! What is shown for the patterns: see Scenario::patternTabs
  std::vector<Scenario::PatternTab> tabs() const;
  int shownTab() const;
  //! The pattern of a tab, by hand: the edit actions are for it
  void selectTab(int tab);
  //! Its scene, or its pattern if it has none
  void launchTab(int tab);
  void renameTab(int tab, const QString& name);
  //! A scene after the one shown, or another pattern
  void addTab();
  void removeTab();
  //! The current one; an empty name takes it away.
  void renamePattern(const QString& name);
  void renamePattern(int index, const QString& name);
  void duplicatePattern();
  void removePattern();
  //! What the tab of a pattern offers for it
  void fillPatternMenu(QMenu& menu, int tab);

private:
  bool hasPattern() const noexcept;
  Pattern current() const;
  void submit(const Pattern& p);
  void duplicatePattern(int index);
  void addEmptyPattern(int after);
  void insertPattern(int index, Pattern p);
  void removePattern(int index);

  const ProcessModel& m_model;
  const score::DocumentContext& m_ctx;
  bool m_patternPicked{};
  //! Of the tab chosen last
  std::optional<Id<Process::Scene>> m_scene;
  std::mt19937 m_rng{std::random_device{}()};
};
}
