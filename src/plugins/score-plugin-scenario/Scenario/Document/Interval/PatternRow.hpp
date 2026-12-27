#pragma once
#include <Process/Scene/Scene.hpp>
#include <Process/TextEditor.hpp>

#include <Scenario/Document/Interval/SceneFlag.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>

#include <score/widgets/ApplicationStyle.hpp>

#include <QColor>
#include <QObject>
#include <QPointer>
#include <QRectF>
#include <QString>
#include <QTimer>

#include <verdigris>

#include <score_plugin_scenario_export.h>

#include <functional>
#include <optional>
#include <vector>

class QGraphicsItem;
class QMenu;
class QPainter;
namespace Process
{
class ControlInlet;
class Inlet;
}
namespace score
{
struct DocumentContext;
}
namespace Scenario
{
//! What a sequencer shows for one of its patterns, or, when it follows the scenes of
//! its interval, for each of these: they have a pattern each.
struct PatternTab
{
  //! -1: the scene has none
  int pattern{-1};
  //! Before its name: of the scene or of the pattern
  int number{};
  std::optional<Id<Process::Scene>> scene;
  //! That can be typed: of the scene or of the pattern
  QString name;
  QString text;
  QString toolTip;
  //! Another scene before this one has the same pattern
  bool same{};
  //! Nothing in it, or no scene for it
  bool dim{};
  //! No scene plays it
  bool spare{};
  //! Of the scene; without one, that of what is on
  std::optional<QColor> color;
  //! Whether its scene plays; without one, its pattern
  SceneLook look{};
  static constexpr double DimOpacity = 0.7;

  //! For all of it, at most `most`
  [[nodiscard]] SCORE_PLUGIN_SCENARIO_EXPORT double width(double most) const;
  //! `launch`: of what launches it. `typed`: without its name, which is being typed
  SCORE_PLUGIN_SCENARIO_EXPORT void paint(
      QPainter& p, const QRectF& r, bool shown, bool hovered, score::ButtonTile launch,
      bool typed = false) const;
  //! It looks as its scene in the row of its interval
  [[nodiscard]] SCORE_PLUGIN_SCENARIO_EXPORT bool ofScene() const noexcept;
  [[nodiscard]] SCORE_PLUGIN_SCENARIO_EXPORT QColor
  ground(bool shown, bool hovered) const;
  [[nodiscard]] SCORE_PLUGIN_SCENARIO_EXPORT QColor ink(bool shown) const;
  //! In its rectangle, of the name that is typed
  [[nodiscard]] QRectF nameRect(const QRectF& r) const;
  //! In its rectangle, of what launches it
  [[nodiscard]] SCORE_PLUGIN_SCENARIO_EXPORT static QRectF
  launchRect(const QRectF& r) noexcept;
};
//! Selects its scene, which shows its inspector. Nothing if it has none.
SCORE_PLUGIN_SCENARIO_EXPORT
void selectScene(const Process::Inlet& patternSelect, const PatternTab& tab);
//! In the order in which they are shown
[[nodiscard]] SCORE_PLUGIN_SCENARIO_EXPORT std::vector<PatternTab>
patternTabs(const Process::ControlInlet& inlet);
//! Sets the look of each: `playing` and `next` are the patterns that play now and next,
//! -1 for none. Whether one changed.
SCORE_PLUGIN_SCENARIO_EXPORT bool updateLooks(
    std::vector<PatternTab>& tabs, const Process::ControlInlet& inlet, int playing,
    int next);
//! Whether one waits: it blinks
[[nodiscard]] SCORE_PLUGIN_SCENARIO_EXPORT bool
waits(const std::vector<PatternTab>& tabs) noexcept;
//! As in the header of a launcher. False if it has no scene.
SCORE_PLUGIN_SCENARIO_EXPORT bool
launchTab(const Process::ControlInlet& inlet, const PatternTab& tab);
//! The tab of a pattern: that of the scene if there is one with it. -1: none
[[nodiscard]] SCORE_PLUGIN_SCENARIO_EXPORT int tabOf(
    const std::vector<PatternTab>& tabs, int pattern,
    const std::optional<Id<Process::Scene>>& scene = {}) noexcept;

//! The patterns of a sequencer, above its lanes: a tab for each, then what adds
//! one, and whether the scenes choose, if there are some. The view that has it paints it and gives it the mouse.
class SCORE_PLUGIN_SCENARIO_EXPORT PatternRow final : public QObject
{
  W_OBJECT(PatternRow)
public:
  static constexpr double Height = 22.;

  enum class Part : uint8_t
  {
    None,
    //! index: among the tabs
    Tab,
    //! What launches it, in the tab
    Launch,
    Add,
    //! Whether the scenes choose
    Power
  };
  struct Hit
  {
    Part part{};
    int index{-1};
    bool operator==(const Hit&) const noexcept = default;
  };

  //! `inlet` chooses the pattern that plays.
  PatternRow(const Process::ControlInlet& inlet, QObject* parent);
  ~PatternRow() override;

  [[nodiscard]] const std::vector<PatternTab>& tabs() const noexcept { return m_tabs; }

  void setGeometry(double y, double width);
  //! The tabs that do not fit scroll to show this one.
  void setShown(int pattern);
  //! What plays, and what plays next: -1 for none
  void setPlaying(int pattern, int next);

  [[nodiscard]] QRectF boundingRect() const noexcept;
  [[nodiscard]] Hit hit(QPointF pos) const noexcept;
  [[nodiscard]] QRectF rect(Hit h) const noexcept;
  [[nodiscard]] QString toolTip(Hit h) const;
  //! Of a press on Part::Power: an undo step, or nothing if something else chooses
  void toggleFollow();
  //! `tile`: of what adds a pattern or launches one, if it is hovered
  void paint(QPainter& p, Hit hovered, score::ButtonTile tile) const;

  //! Types a name in its tab, which gets the room for it. `over`: the view
  void typeName(QGraphicsItem& over, int index, std::function<void(QString)> done);

  //! What it shows is another
  void changed() E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, changed)

private:
  void layout();
  void updateWaiting();
  bool updateLooks();
  //! -1: none
  [[nodiscard]] int typedTab() const noexcept;
  [[nodiscard]] double end() const noexcept;
  [[nodiscard]] double offset() const noexcept;

  const Process::ControlInlet& m_inlet;
  QPointer<Process::TextEditor> m_editor;
  //! What is typed is the name of this one
  std::optional<Id<Process::Scene>> m_typedScene;
  int m_typedPattern{-1};
  //! Where each tab starts, and where the last one ends
  std::vector<double> m_edges;
  std::vector<PatternTab> m_tabs;
  QTimer m_blinking;
  FollowSign m_follow{};
  double m_y{};
  double m_width{};
  int m_shown{};
  int m_playing{-1};
  int m_next{-1};
  //! The one of the scene that waits for Play
  int m_waiting{-1};
};

//! As it would be if the scenes were followed, -1: none
[[nodiscard]] SCORE_PLUGIN_SCENARIO_EXPORT std::vector<int>
scenePatterns(const Process::ControlInlet& inlet);

//! The pattern that a scene has, also while a cable or an address chooses it. -1:
//! none, or the sequencer has a list of its own. `alone`: and no other scene has it.
[[nodiscard]] SCORE_PLUGIN_SCENARIO_EXPORT int patternOfScene(
    const Process::ControlInlet& inlet, const Id<Process::Scene>& scene, bool alone);

//! Adds a scene to the interval of a sequencer, after this one and as a copy of it,
//! and shows its pattern.
SCORE_PLUGIN_SCENARIO_EXPORT
void addSceneAfter(
    const Process::ControlInlet& inlet, const Id<Process::Scene>& scene,
    const score::DocumentContext& ctx);
SCORE_PLUGIN_SCENARIO_EXPORT
void renameScene(
    const Process::ControlInlet& inlet, const Id<Process::Scene>& scene,
    const QString& name, const score::DocumentContext& ctx);

SCORE_PLUGIN_SCENARIO_EXPORT
void removeScene(
    const Process::ControlInlet& inlet, const Id<Process::Scene>& scene,
    const score::DocumentContext& ctx);

//! For the menu of a tab, what is about its scene. `rename`: types its name.
SCORE_PLUGIN_SCENARIO_EXPORT
void addSceneActions(
    QMenu& menu, const Process::ControlInlet& inlet, const PatternTab& tab,
    std::function<void()> rename, const score::DocumentContext& ctx);
//! Whether the scenes choose the pattern. Nothing without scenes.
SCORE_PLUGIN_SCENARIO_EXPORT
void addFollowAction(
    QMenu& menu, const Process::ControlInlet& inlet, const score::DocumentContext& ctx);
}
