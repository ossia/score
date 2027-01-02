#include "PatternRow.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Scene/SceneHolder.hpp>
#include <Process/Scene/ScenePatterns.hpp>
#include <Process/Style/GridStyle.hpp>
#include <Process/Style/NumberedLabel.hpp>
#include <Process/Style/ScenarioStyle.hpp>
#include <Process/TextEditor.hpp>

#include <Scenario/Inspector/Scene/SceneInspector.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/SceneTag.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/graphics/TextInBox.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QApplication>
#include <QFontMetricsF>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPointer>

#include <algorithm>
#include <cmath>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Scenario::PatternRow)

namespace Scenario
{
namespace
{
constexpr double tab_height = 16.;
constexpr double tab_width = 22.;
constexpr double tab_margin = 5.;
constexpr double max_tab_width = 102.;
//! Its name can be aimed at, besides what launches it
constexpr double least_tab = 36.;
//! Of a name while it is typed
constexpr double least_typed = 40.;
constexpr double max_typed = 180.;
}

//! Around the number and the name: the same as that of another, or left out
static QString signOf(const PatternTab& tab)
{
  return tab.same ? QStringLiteral("=") : tab.spare ? QStringLiteral("(") : QString{};
}

static double signWidth(const PatternTab& tab)
{
  const auto sign = signOf(tab);
  return sign.isEmpty() ? 0.
                        : std::ceil(QFontMetricsF{score::Skin::instance().Medium8Pt}
                                        .horizontalAdvance(sign))
                              + 2.;
}

double PatternTab::width(double most) const
{
  const double around
      = scene_launch_width + tab_margin + signWidth(*this) * (spare ? 2. : 1.);
  return std::max(
      around + Process::NumberedLabel{number, name, most - around}.width, least_tab);
}

QRectF PatternTab::launchRect(const QRectF& r) noexcept
{
  return {r.x(), r.y(), scene_launch_width, r.height()};
}

bool PatternTab::ofScene() const noexcept
{
  return scene && color;
}

QColor PatternTab::ground(bool shown, bool hovered) const
{
  const auto& style = Process::GridStyle::instance();
  if(shown)
    return ofScene() ? score::mix(style.cell[0], *color, 0.4) : style.on;
  return hovered ? style.hoveredButton : style.cell[0];
}

QColor PatternTab::ink(bool shown) const
{
  return ofScene() ? score::inkOn(QApplication::palette(), ground(shown, false))
                   : Process::GridStyle::instance().buttonText(shown);
}

QRectF PatternTab::nameRect(const QRectF& r) const
{
  const double sign = signWidth(*this);
  return r.adjusted(
      scene_launch_width + sign + Process::NumberedLabel::nameLeft(number), 0.,
      -tab_margin - (spare ? sign : 0.), 0.);
}

void PatternTab::paint(
    QPainter& p, const QRectF& r, bool shown, bool hovered, score::ButtonTile launch,
    bool typed) const
{
  const auto& style = Process::GridStyle::instance();
  const double opacity = p.opacity();
  if(dim && !shown && !typed)
    p.setOpacity(DimOpacity * opacity);
  // Of a scene: as in the row of its interval
  const auto ground = this->ground(shown, hovered);
  if(ofScene())
  {
    p.setRenderHint(QPainter::Antialiasing, false);
    p.fillRect(r, ground);
    p.fillRect(
        QRectF{r.x(), r.bottom() - scene_line, r.width(), scene_line}, *color);
  }
  else
  {
    style.toggle(p, r, {}, shown, hovered);
  }
  const QPointF triangle = launchRect(r).center();
  const auto sign_color
      = shown ? score::Skin::instance().Light.color()
        : look == SceneLook::Waiting
            ? score::readable(
                  Process::Style::instance().EventPending().main.brush.color(), ground, 2.)
            : style.playing(ground);
  paintLaunchSign(p, triangle, sign_color, look, launch);
  if(look == SceneLook::Playing)
    Process::GridStyle::played(p, r, 2.);
  p.setRenderHint(QPainter::Antialiasing, true);
  const double sign = signWidth(*this);
  const Process::NumberedLabel label{
      number, name,
      r.width() - scene_launch_width - tab_margin - sign * (spare ? 2. : 1.)};
  const double room = r.width() - scene_launch_width - tab_margin;
  const double all = typed ? room
                           : label.width + sign * (spare ? 2. : 1.);
  const double x = r.x() + scene_launch_width + std::round((room - all) / 2.);
  const auto ink = this->ink(shown);
  if(sign > 0.)
  {
    p.setFont(score::Skin::instance().Medium8Pt);
    p.setPen(ink);
    score::drawTextIn(p, {x, r.y(), sign, r.height()}, Qt::AlignLeft, signOf(*this));
    if(spare)
      score::drawTextIn(
          p, {x + all - sign, r.y(), sign, r.height()}, Qt::AlignRight,
          QStringLiteral(")"));
  }
  const QRectF text{x + sign, r.y(), label.width, r.height()};
  if(typed)
    label.paintNumber(p, text, ground, color.value_or(style.on));
  else
    label.paint(p, text, ground, color.value_or(style.on), ink);
  p.setOpacity(opacity);
}

void selectScene(const Process::Inlet& patternSelect, const PatternTab& tab)
{
  if(const auto src = closestParentWithScenes(patternSelect); src && tab.scene)
    selectScene(*src.interval, Id<Process::Scene>{*tab.scene});
}

PatternRow::PatternRow(const Process::ControlInlet& inlet, QObject* parent)
    : QObject{parent}
    , m_inlet{inlet}
{
  const auto relayout = [this] {
    m_waiting = waitingPattern(m_inlet);
    layout();
    changed();
  };
  m_blinking.setInterval(scene_blink_period);
  connect(&m_blinking, &QTimer::timeout, this, &PatternRow::changed);
  onSceneStatusChanged(inlet, *this, [this] { updateWaiting(); });
  onScenesChanged(inlet, *this, relayout);
  con(inlet, &Process::Inlet::sceneFollowChanged, this, relayout);
  con(inlet, &Process::Port::cablesChanged, this, relayout);
  con(inlet, &Process::Port::addressChanged, this, relayout);
  con(score::Skin::instance(), &score::Skin::changed, this, [this] {
    layout();
    changed();
  });
  m_waiting = waitingPattern(m_inlet);
  layout();
}

PatternRow::~PatternRow() = default;

void PatternRow::layout()
{
  m_tabs = patternTabs(m_inlet);
  m_follow = followSign(m_inlet);
  updateLooks();
  m_edges.clear();
  m_edges.reserve(m_tabs.size() + 1);
  double x = 0.;
  const int typed = typedTab();
  for(int i = 0; i < std::ssize(m_tabs); i++)
  {
    const auto& tab = m_tabs[i];
    m_edges.push_back(x);
    if(i != typed)
    {
      x += tab.width(max_tab_width - 2.) + 2.;
      continue;
    }
    const double name
        = QFontMetricsF{score::Skin::instance().Medium8Pt}.horizontalAdvance(
            m_editor->line().text());
    const double around = 200. - tab.nameRect({0., 0., 200., tab_height}).width();
    x += around + std::clamp(std::ceil(name) + 4., least_typed, max_typed) + 2.;
  }
  m_edges.push_back(x);
}

int PatternRow::typedTab() const noexcept
{
  if(!m_editor || !m_editor->isVisible())
    return -1;
  const auto it = ossia::find_if(m_tabs, [&](const PatternTab& tab) {
    return tab.scene == m_typedScene && (tab.scene || tab.pattern == m_typedPattern);
  });
  return it != m_tabs.end() ? int(it - m_tabs.begin()) : -1;
}

void PatternRow::typeName(
    QGraphicsItem& over, int index, std::function<void(QString)> done)
{
  if(!ossia::valid_index(index, m_tabs))
    return;
  const auto tab = m_tabs[index];
  m_typedScene = tab.scene;
  m_typedPattern = tab.pattern;
  Process::EditedText look;
  look.drawnByItem = true;
  m_editor = Process::editText(
      over, tab.nameRect(rect({Part::Tab, index})), tab.name, std::move(done), look);
  const auto follow = [this] {
    layout();
    changed();
  };
  connect(&m_editor->line(), &QLineEdit::textChanged, this, follow);
  connect(m_editor, &QObject::destroyed, this, follow);
  follow();
}

void PatternRow::updateWaiting()
{
  const int now = waitingPattern(m_inlet);
  if(updateLooks() | (std::exchange(m_waiting, now) != now))
    changed();
}

bool PatternRow::updateLooks()
{
  const bool res = Scenario::updateLooks(m_tabs, m_inlet, m_playing, m_next);
  if(const bool blinks = waits(m_tabs); blinks != m_blinking.isActive())
    blinks ? m_blinking.start() : m_blinking.stop();
  return res;
}

void PatternRow::setGeometry(double y, double width)
{
  m_y = y;
  m_width = width;
}

void PatternRow::setShown(int pattern)
{
  m_shown = pattern;
  m_waiting = waitingPattern(m_inlet);
  layout();
  changed();
}

void PatternRow::setPlaying(int pattern, int next)
{
  if((std::exchange(m_playing, pattern) != pattern)
     | (std::exchange(m_next, next) != next))
  {
    updateLooks();
    changed();
  }
}

double PatternRow::end() const noexcept
{
  const double signs = m_follow == FollowSign::None ? tab_width : 2. * tab_width;
  return std::max(0., std::min(m_edges.back(), m_width - signs));
}

double PatternRow::offset() const noexcept
{
  const int typed = typedTab();
  const int shown = typed >= 0 ? typed : tabOf(m_tabs, m_shown);
  if(shown < 0 || shown + 1 >= std::ssize(m_edges))
    return 0.;
  const double room = end();
  return std::clamp(
      (m_edges[shown] + m_edges[shown + 1] - room) / 2., 0.,
      std::max(m_edges.back() - room, 0.));
}

QRectF PatternRow::boundingRect() const noexcept
{
  return {0., m_y, m_width, Height};
}

QRectF PatternRow::rect(Hit h) const noexcept
{
  switch(h.part)
  {
    case Part::Tab:
      if(h.index < 0 || h.index + 1 >= std::ssize(m_edges))
        return {};
      return {
          m_edges[h.index] - offset(), m_y + 1., m_edges[h.index + 1] - m_edges[h.index] - 2.,
          tab_height};
    case Part::Launch: {
      const auto tab = rect({Part::Tab, h.index});
      return tab.isEmpty() ? tab : PatternTab::launchRect(tab);
    }
    case Part::Add:
      return {end(), m_y + 1., tab_width - 2., tab_height};
    case Part::Power:
      if(m_follow == FollowSign::None)
        return {};
      return {end() + tab_width, m_y + 1., tab_width - 2., tab_height};
    case Part::None:
      break;
  }
  return {};
}

PatternRow::Hit PatternRow::hit(QPointF pos) const noexcept
{
  if(pos.y() < m_y || pos.y() >= m_y + Height || pos.x() < 0.)
    return {};
  if(rect({Part::Add}).contains(pos))
    return {Part::Add};
  if(rect({Part::Power}).contains(pos))
    return {Part::Power};
  if(pos.x() >= end())
    return {};
  const auto next = std::ranges::upper_bound(m_edges, pos.x() + offset());
  const int tab = int(next - m_edges.begin()) - 1;
  if(tab < 0 || tab + 1 >= std::ssize(m_edges))
    return {};
  const Hit launch{Part::Launch, tab};
  return pos.x() < rect(launch).right() ? launch : Hit{Part::Tab, tab};
}

QString PatternRow::toolTip(Hit h) const
{
  if(h.part == Part::Add)
    return !m_tabs.empty() && m_tabs.front().scene ? tr("Add a scene")
                                                   : tr("Duplicate the pattern");
  if(h.part == Part::Power)
    return followHelp(m_inlet);
  if(!ossia::valid_index(h.index, m_tabs))
    return {};
  const auto& tab = m_tabs[h.index];
  if(h.part == Part::Launch)
    return tab.scene ? tr("Launch the scene") : tr("Launch the pattern");
  return tab.toolTip;
}

void PatternRow::toggleFollow()
{
  if(m_follow == FollowSign::On || m_follow == FollowSign::Off)
    toggleFollowsScenes(m_inlet, score::IDocument::documentContext(m_inlet));
}

void PatternRow::paint(QPainter& p, Hit hovered, score::ButtonTile tile) const
{
  const auto& style = Process::GridStyle::instance();
  const double room = end();
  p.save();
  p.setRenderHint(QPainter::Antialiasing, false);
  // As that of the names of the lanes under it, up to the gap over the steps
  p.fillRect(QRectF{0., 0., m_width, m_y + Height - 3.}, style.background);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setClipRect(QRectF{0., m_y, room, Height}, Qt::IntersectClip);
  for(int i = 0; i < std::ssize(m_tabs); i++)
  {
    const Hit h{Part::Tab, i};
    const auto r = rect(h);
    if(r.right() < 0. || r.x() > room)
      continue;
    const auto& tab = m_tabs[i];
    const bool shown = tab.pattern >= 0 && tab.pattern == m_shown;
    const bool typed = i == typedTab();
    tab.paint(
        p, r, shown, hovered == h,
        hovered == Hit{Part::Launch, i} ? tile : score::ButtonTile::None, typed);
    if(typed)
      m_editor->draw(p, tab.nameRect(r), tab.ink(shown));
    // It plays without its scene
    if(tab.pattern >= 0 && tab.look == SceneLook::None
       && (tab.pattern == m_playing || tab.pattern == m_next || tab.pattern == m_waiting))
      style.playingMark(p, r, shown, tab.pattern != m_playing);
  }
  p.restore();
  style.add(
      p, rect({Part::Add}),
      hovered.part == Part::Add ? tile : score::ButtonTile::None);
  if(const auto power = rect({Part::Power}); !power.isEmpty())
  {
    const bool set = m_follow == FollowSign::Set;
    p.save();
    if(set)
      p.setOpacity(0.5 * p.opacity());
    paintSceneLink(
        p, {std::floor(power.center().x()) + 0.5, std::floor(power.center().y()) + 0.5},
        m_follow == FollowSign::On, style.background,
        hovered.part == Part::Power && !set ? tile : score::ButtonTile::None);
    p.restore();
  }
}

std::vector<int> scenePatterns(const Process::ControlInlet& inlet)
{
  std::vector<int> res;
  const auto src = closestParentWithScenes(inlet);
  if(!src)
    return res;
  const auto saved = inlet.savedSceneFollow();
  const auto table = Process::resolveFollow(
      inlet, saved ? *saved : Process::automaticFollow(),
      score::IDocument::unsafe_path(*src.interval), *src.settings);
  const int count = int(inlet.patterns().size());
  res.reserve(src.settings->scenes.size());
  for(const auto& scene : src.settings->scenes)
  {
    const auto it = table.values.find(scene.id);
    const auto* v = it != table.values.end() ? &it->second
                    : table.otherwise        ? &*table.otherwise
                                             : nullptr;
    const int n = v ? ossia::convert<int>(*v) : -1;
    res.push_back(n >= 0 && n < count ? n : -1);
  }
  return res;
}

int patternOfScene(
    const Process::ControlInlet& inlet, const Id<Process::Scene>& scene, bool alone)
{
  const auto follow = inlet.savedSceneFollow();
  const auto src = closestParentWithScenes(inlet);
  if(!follow || !follow->enabled || !src)
    return -1;
  const auto played = scenePatterns(inlet);
  const int at = src.settings->indexOf(scene);
  if(!ossia::valid_index(at, played))
    return -1;
  const int res = played[at];
  return alone && std::ranges::count(played, res) > 1 ? -1 : res;
}

std::vector<PatternTab> patternTabs(const Process::ControlInlet& inlet)
{
  const auto patterns = inlet.patterns();
  const auto holder = dynamic_cast<const Process::PatternHolder*>(inlet.parent());
  const auto isEmpty = [&](int i) { return holder && holder->isPatternEmpty(i); };
  std::vector<PatternTab> res;
  res.reserve(patterns.size());
  if(!followsScenes(inlet))
  {
    for(int i = 0; const auto& p : patterns)
    {
      res.push_back(
          {.pattern = i,
           .number = i,
           .name = p.name,
           .text = Process::numberedText(i, p.name),
           .toolTip = patternTabToolTip(i, p.name),
           .dim = patterns.size() > 1 && isEmpty(i)});
      i++;
    }
    return res;
  }

  const auto& scenes = closestParentWithScenes(inlet).settings->scenes;
  const auto played = scenePatterns(inlet);
  for(int i = 0; i < std::ssize(scenes); i++)
  {
    PatternTab tab{
        .pattern = played[i],
        .number = i,
        .scene = scenes[i].id,
        .name = scenes[i].name,
        .color = scenes[i].color.getBrush().color()};
    const auto text = Process::sceneText(i, tab.name);
    tab.text = text;
    tab.toolTip = text;
    tab.dim = tab.pattern < 0 || isEmpty(tab.pattern);
    const auto like = tab.pattern >= 0 ? ossia::find(played, tab.pattern) : played.end();
    if(const auto k = like - played.begin(); like != played.end() && k < i)
    {
      tab.same = true;
      tab.text = QStringLiteral("= ") + tab.text;
      tab.toolTip = PatternRow::tr("%1: same pattern as %2")
                        .arg(text, Process::sceneText(int(k), scenes[k].name));
    }
    res.push_back(std::move(tab));
  }
  for(int i = 0; i < std::ssize(patterns); i++)
    if(!ossia::contains(played, i))
      res.push_back(
          {.pattern = i,
           .number = i,
           .name = patterns[i].name,
           .text = QStringLiteral("(%1)").arg(Process::numberedText(i, patterns[i].name)),
           .toolTip = PatternRow::tr("%1: no scene plays it")
                          .arg(patternTabToolTip(i, patterns[i].name)),
           .dim = true,
           .spare = true});
  return res;
}

bool updateLooks(
    std::vector<PatternTab>& tabs, const Process::ControlInlet& inlet, int playing,
    int next)
{
  const auto src = closestParentWithScenes(inlet);
  const auto status = src ? &src.interval->sceneStatus() : nullptr;
  const auto lookOf = [&](const PatternTab& tab) {
    if(tab.scene)
      return !status                         ? SceneLook::None
             : status->pending == *tab.scene ? SceneLook::Waiting
             : status->running && status->current == *tab.scene
                 ? SceneLook::Playing
                 : SceneLook::None;
    return tab.pattern < 0            ? SceneLook::None
           : tab.pattern == next      ? SceneLook::Waiting
           : tab.pattern == playing   ? SceneLook::Playing
                                      : SceneLook::None;
  };
  bool changed = false;
  for(auto& tab : tabs)
  {
    const auto look = lookOf(tab);
    changed |= std::exchange(tab.look, look) != look;
  }
  return changed;
}

bool waits(const std::vector<PatternTab>& tabs) noexcept
{
  return ossia::any_of(
      tabs, [](const PatternTab& tab) { return tab.look == SceneLook::Waiting; });
}

bool launchTab(const Process::ControlInlet& inlet, const PatternTab& tab)
{
  const auto src = closestParentWithScenes(inlet);
  if(!tab.scene || !src)
    return false;
  launchOrStartScene(*src.interval, src.settings->indexOf(*tab.scene));
  return true;
}

int tabOf(
    const std::vector<PatternTab>& tabs, int pattern,
    const std::optional<Id<Process::Scene>>& scene) noexcept
{
  int res = -1;
  for(int i = 0; i < std::ssize(tabs); i++)
    if(tabs[i].pattern == pattern && (res < 0 || (scene && tabs[i].scene == scene)))
      res = i;
  return res;
}

void addSceneAfter(
    const Process::ControlInlet& inlet, const Id<Process::Scene>& scene,
    const score::DocumentContext& ctx)
{
  const auto src = closestParentWithScenes(inlet);
  const int at = src ? src.settings->indexOf(scene) : -1;
  if(at < 0)
    return;
  const QPointer alive{&inlet};
  CommandDispatcher<>{ctx.commandStack}.submit(
      new Command::AddScene{
          *src.interval, {}, at + 1});
  const auto played = alive ? scenePatterns(inlet) : std::vector<int>{};
  if(const auto holder = dynamic_cast<Process::PatternHolder*>(inlet.parent());
     holder && ossia::valid_index(at + 1, played) && played[at + 1] >= 0)
    holder->showAddedPattern(played[at + 1]);
}

void renameScene(
    const Process::ControlInlet& inlet, const Id<Process::Scene>& scene,
    const QString& name, const score::DocumentContext& ctx)
{
  const auto src = closestParentWithScenes(inlet);
  const auto s = src ? src.settings->find(scene) : nullptr;
  if(s && s->name != name && !name.isEmpty())
    CommandDispatcher<>{ctx.commandStack}.submit(
        new Command::RenameScene{*src.interval, scene, name});
}

void removeScene(
    const Process::ControlInlet& inlet, const Id<Process::Scene>& scene,
    const score::DocumentContext& ctx)
{
  if(const auto src = closestParentWithScenes(inlet); src && src.settings->find(scene))
    CommandDispatcher<>{ctx.commandStack}.submit(
        new Command::RemoveScene{*src.interval, scene});
}

void addSceneActions(
    QMenu& menu, const Process::ControlInlet& inlet, const PatternTab& tab,
    std::function<void()> rename, const score::DocumentContext& ctx)
{
  const auto src = closestParentWithScenes(inlet);
  const auto holder = dynamic_cast<const Process::PatternHolder*>(inlet.parent());
  if(!src || !holder)
    return;
  const auto act = [&menu, to = QPointer{&inlet}](const QString& text, auto f) {
    return menu.addAction(text, &menu, [to, f = std::move(f)] {
      if(const auto now = to ? closestParentWithScenes(*to) : SceneSource{})
        f(*to, *dynamic_cast<const Process::PatternHolder*>(to->parent()), now);
    });
  };
  const auto submit = [&ctx](score::Command* cmd) {
    CommandDispatcher<>{ctx.commandStack}.submit(cmd);
  };
  // The tab of the scene stays the one that is shown, with the pattern it has now
  const auto change = [submit](
                          const Process::ControlInlet& in, const Id<Process::Scene>& scene,
                          const Process::PatternsEdit& edit, int shared) {
    const QPointer alive{&in};
    auto& h = *dynamic_cast<Process::PatternHolder*>(in.parent());
    const int before = patternOfScene(in, scene, false);
    const bool shown = before >= 0 && h.shownPattern() == before;
    if(shown && shared >= 0)
      h.showPatternOnceGone(shared);
    submit(h.makeEdit(edit));
    if(!shown || !alive)
      return;
    if(const int now = patternOfScene(in, scene, false);
       now >= 0 && now != h.shownPattern())
      h.showAddedPattern(now);
  };
  const auto share = [&](QMenu& in, const QString& text, Id<Process::Scene> scene,
                         int pattern) {
    return in.addAction(
        text, &menu, [to = QPointer{&inlet}, change, scene, pattern] {
      const auto now = to ? closestParentWithScenes(*to) : SceneSource{};
      if(!now)
        return;
      const auto h = dynamic_cast<const Process::PatternHolder*>(to->parent());
      if(const auto edit = Process::sharePattern(
             *to, h->currentPattern(), score::IDocument::unsafe_path(*now.interval),
             *now.settings, scene, pattern))
        change(*to, scene, *edit, pattern);
    });
  };
  const auto& scenes = src.settings->scenes;
  const auto played = scenePatterns(inlet);
  if(!tab.scene)
  {
    auto to = menu.addMenu(PatternRow::tr("Give to"));
    for(int i = 0; i < std::ssize(scenes); i++)
      share(*to, Process::sceneText(i, scenes[i].name), scenes[i].id, tab.pattern);
    return;
  }

  const auto scene = *tab.scene;
  auto same = menu.addMenu(PatternRow::tr("Same as"));
  for(int i = 0; i < std::ssize(scenes); i++)
    if(scenes[i].id != scene && played[i] >= 0)
    {
      auto a = share(
          *same, Process::sceneText(i, scenes[i].name), scene, played[i]);
      a->setCheckable(true);
      a->setChecked(played[i] == tab.pattern);
    }
  same->setEnabled(!same->isEmpty());
  if(tab.pattern >= 0 && std::ranges::count(played, tab.pattern) > 1)
    act(PatternRow::tr("Make separate"),
        [change, scene](const auto& in, const auto& h, const SceneSource& now) {
      if(const auto edit = Process::separatePattern(
             in, h.currentPattern(), score::IDocument::unsafe_path(*now.interval),
             *now.settings, scene))
        change(in, scene, *edit, -1);
    });
  menu.addSeparator();
  act(PatternRow::tr("Duplicate the scene"),
      [&ctx, scene](const auto&, const auto&, const SceneSource& now) {
    Command::Macro m{new Command::DuplicateSceneMacro, ctx};
    if(Command::duplicateScene(m, *now.interval, scene))
      m.commit();
  });
  menu.addAction(PatternRow::tr("Rename the scene"), &menu, std::move(rename));
  act(PatternRow::tr("Remove the scene"),
      [&ctx, scene](const auto& in, const auto&, const SceneSource&) {
    removeScene(in, scene, ctx);
  });
  menu.addSeparator();
}

void addFollowAction(
    QMenu& menu, const Process::ControlInlet& inlet, const score::DocumentContext& ctx)
{
  if(!closestParentWithScenes(inlet))
    return;
  auto follow = menu.addAction(
      PatternRow::tr("Follow the scenes"), &menu, [to = QPointer{&inlet}, &ctx] {
    if(to)
      toggleFollowsScenes(*to, ctx);
  });
  follow->setCheckable(true);
  follow->setChecked(followsScenes(inlet));
  follow->setEnabled(!Process::isPatternSet(inlet));
}
}
