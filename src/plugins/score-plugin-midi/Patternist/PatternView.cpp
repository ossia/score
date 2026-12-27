#include "PatternView.hpp"

#include <Process/StepGrid/StepLayout.hpp>
#include <Process/Style/GridStyle.hpp>

#include <Scenario/Document/Interval/PatternRow.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>

#include <score/document/DocumentInterface.hpp>
#include <score/graphics/widgets/PixmapIconItem.hpp>
#include <score/graphics/widgets/QGraphicsNoteChooser.hpp>
#include <score/graphics/TextInBox.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>

#include <ossia/detail/flicks.hpp>
#include <ossia/detail/math.hpp>

#include <QApplication>
#include <QFontMetricsF>
#include <QGraphicsScene>
#include <QGraphicsSceneContextMenuEvent>
#include <QGraphicsSceneMouseEvent>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>

#include <Patternist/Commands/PatternProperties.hpp>
#include <Patternist/PatternModel.hpp>
#include <Patternist/PatternParsing.hpp>

#include <cmath>
#include <random>
#include <wobjectimpl.h>

#include <algorithm>
#include <numeric>
W_OBJECT_IMPL(Patternist::View)

namespace Patternist
{
namespace
{
constexpr double margin = 2;
constexpr double button_side = 14;
//! The editor's buttons, and the room above its name for the step numbers.
constexpr double button_w = 24;
constexpr double button_h = 18;
constexpr double min_button_h = 12;
//! The editor scrolls rather than make the lanes lower than this.
constexpr double min_lane_height = 20;
//! With rings: the lane cards at their tallest, and the room for step numbers.
constexpr double ring_row_height = 76;
constexpr double ring_numbers = 16;
//! What is in the middle of the rings leaves them this much each.
constexpr double min_ring = 4;
constexpr double name_h = 20;
constexpr double numbers_height = 18;
//! Over the parameter bars, for their values.
constexpr double bar_value_height = 18;
//! Over the buttons that are beside them
constexpr double field_margin = 2;
//! Room between the header's edge and what it holds.
constexpr double pad = 6;
//! Below this a step is too thin to aim at.
constexpr double min_editable_step = 3;
//! Below this the lane names are hidden.
constexpr double min_label_height = 10;
//! Without names, for the marks of the mute and the solo
constexpr double marks_header = 16;
constexpr double lit_button_w = 17;

using Process::mix;

//! Shades of the step cells. Beats alternate between two close tones and bars
//! are told apart by a wider gap, so that the grid reads without lines drawn
//! over it. Repeats keep the cells' tones and dim their notes; what plays is
//! tinted towards the notes' hue.
//!
//! Derived from the skin once, and again only when another skin loads.
struct Palette
{
  static const Palette& instance()
  {
    static Palette p;
    auto& skin = score::Skin::instance();
    if(p.m_loadIndex != skin.LoadIndex)
      p.reload(skin);
    return p;
  }

  void reload(const score::Skin& skin)
  {
    m_loadIndex = skin.LoadIndex;
    const auto& grid = Process::GridStyle::instance();
    const QColor& bg = grid.background;
    const QColor& base = grid.cell[0];
    const QColor& accent = grid.accent;
    const QColor& light = grid.light;
    cell[0] = base;
    cell[1] = grid.cell[1];
    playingCell = mix(base, accent, 0.22);
    note = accent;
    repeatNote = mix(bg, accent, 0.45);
    playingNote = mix(accent, light, 0.35);
    selectedLane = mix(base, light, 0.06);
    hover = grid.hover;
    selection = grid.selection;
    header = grid.header;
    selectedHeader = grid.selectedHeader;
    gap = bg;
    fieldBackground = grid.fieldBackground;
    restBar = grid.offBar;
    fieldOrigin = grid.fieldOrigin;

    small = skin.MonoFontSmall;
    editorSmall = skin.Medium8Pt;
    editorSmall.setPixelSize(11);
  }
  QColor cell[2];
  QColor playingCell;
  QColor note;
  QColor repeatNote;
  QColor playingNote;
  QColor selectedLane;
  QColor hover;
  QColor selection;
  QColor header;
  QColor selectedHeader;
  QColor gap;
  QColor fieldBackground;
  QColor restBar;
  QColor fieldOrigin;
  QFont small;
  QFont editorSmall;

private:
  int m_loadIndex{-1};
};
}

//! Under each lane
static double laneGap(double lane) noexcept
{
  const double gap = std::clamp(lane * 0.12, lane > 4. ? 1. : 0., 4.);
  return lane >= min_label_height ? std::round(gap) : gap;
}

static QString help()
{
  return View::tr("Pattern sequencer\n"
             "Click: add or remove a note\n"
             "Shift-click or drag: tie to the previous step\n"
             "Right-click on a note: remove it\n"
             "Drag sideways: paint over several steps\n"
             "Drag a note up or down: set its velocity, with Alt for the whole lane\n"
             "Ctrl-drag: select steps\n"
             "Click a lane name: select the lane, Delete removes it\n"
             "Drag a lane name up or down: change its note\n"
             "Right-click a lane name: move the lane up or down, add one under it\n"
             "Drop a MIDI file: its notes replace the pattern's, on its grid\n"
             "In the parameter bars: Shift-drag moves them all, Alt-drag blends them "
             "towards a random state");
}

View::View(const Patternist::ProcessModel& model, QGraphicsItem* parent)
    : LayerView{parent}
    , m_model{model}
{
  setFlag(QGraphicsItem::ItemClipsToShape);
  setFlag(QGraphicsItem::ItemClipsChildrenToShape);
  setToolTip(help());

  con(model, &Patternist::ProcessModel::patternsChanged, this, [this] {
    invalidateSlots();
    updateLanes();
  });
  con(model, &Patternist::ProcessModel::shownPatternChanged, this, [this] {
    invalidateSlots();
    updateLanes();
  });
  con(model, &Patternist::ProcessModel::laneLabelsChanged, this,
      [this] { updateLanes(); });
  con(model, &Patternist::ProcessModel::execStepsChanged, this, [this] { update(); });
  // Colours and fonts come from the skin: another one remeasures and repaints.
  connect(&score::Skin::instance(), &score::Skin::changed, this, [this] { updateLanes(); });
  const auto waiting = [this] {
    const int now = Scenario::waitingPattern(*m_model.patternSelect);
    if(std::exchange(m_waitingPattern, now) != now)
      update();
  };
  waiting();
  Scenario::onSceneStatusChanged(model, *this, waiting);
  con(model, &Patternist::ProcessModel::execPattern, this, [this](int cur, int next) {
    if(cur != m_execPattern || next != m_pendingPattern)
    {
      m_execPattern = cur;
      m_pendingPattern = next;
      m_patterns->setPlaying(cur, next);
      update();
    }
  });

  m_patterns = new Scenario::PatternRow{*model.patternSelect, this};
  m_patterns->setShown(model.shownPattern());
  connect(m_patterns, &Scenario::PatternRow::changed, this, [this] { update(); });
  const auto show = [this] { m_patterns->setShown(m_model.shownPattern()); };
  con(model, &Patternist::ProcessModel::patternsChanged, m_patterns, show);
  con(model, &Patternist::ProcessModel::shownPatternChanged, m_patterns, show);

  updateLanes();
}

View::~View() { }

void View::setMode(Mode m)
{
  if(m != m_mode)
  {
    m_mode = m;
    invalidateSlots();
    layoutLanes();
    update();
  }
}

void View::setAdvanced(bool b)
{
  if(b != m_advanced)
  {
    m_advanced = b;
    invalidateSlots();
    layoutLanes();
    update();
  }
}

void View::setTimeGrid(const TimeGrid& g)
{
  if(!(g == m_grid))
  {
    m_grid = g;
    invalidateSlots();
    update();
  }
}

void View::setZoom(ZoomRatio z)
{
  if(z != m_zoom)
  {
    m_zoom = z;
    invalidateSlots();
    update();
  }
}

void View::setField(StepField f)
{
  m_field = f;
  update();
}

bool View::fieldUsed(StepField f) const noexcept
{
  auto p = pattern();
  if(!p || !ossia::valid_index(m_selectedLane, p->lanes))
    return true;
  switch(p->lanes[m_selectedLane].note)
  {
    case accentLane:
      return f == StepField::Velocity || f == StepField::VelocityRandom
             || f == StepField::Chance || f == StepField::Gate;
    case slideLane:
      return f == StepField::Chance || f == StepField::Gate;
    default:
      return true;
  }
}

StepField View::field() const noexcept
{
  if(fieldUsed(m_field))
    return m_field;
  for(auto f : allFields)
    if(fieldUsed(f))
      return f;
  return m_field;
}

//! What a parameter is to the selected lane: an accent's velocity is how much
//! it accents, a slide's gate how long it glides.
QString View::fieldLabel(StepField f) const
{
  auto p = pattern();
  const int note = p && ossia::valid_index(m_selectedLane, p->lanes)
                       ? p->lanes[m_selectedLane].note
                       : 0;
  if(note == accentLane && f == StepField::Velocity)
    return tr("Amount");
  if(note == slideLane && f == StepField::Gate)
    return tr("Glide");
  for(const auto& row : fieldRows)
    if(row.random == f)
      return tr("Random");
  return fieldName(f);
}

double View::randomButtonWidth() const noexcept
{
  return QFontMetricsF{smallFont()}.horizontalAdvance(tr("Random")) + 12.;
}

void View::setSelectedLane(int lane)
{
  if(lane != m_selectedLane)
  {
    m_selectedLane = lane;
    update();
  }
}

const Pattern* View::pattern() const noexcept
{
  if(!ossia::valid_index(m_model.shownPattern(), m_model.patterns()))
    return nullptr;
  return &m_model.patterns()[m_model.shownPattern()];
}

void View::invalidateSlots()
{
  m_slotsValid = false;
  m_selectionValid = false;
  m_headerWidth.reset();
}

//! Not on a whole pixel: the edges of steps that fall between two would be rounded
//! to one or to the other, and some of the gaps would close.
static constexpr double off_pixel = 1. / 1024.;

const std::vector<StepSlot>& View::slots(int lane) const
{
  if(!m_slotsValid)
  {
    m_slots.clear();
    m_span = 0.;
    if(auto p = pattern())
    {
      if(m_mode == Mode::Timeline)
      {
        for(const Lane& l : p->lanes)
          m_slots.push_back(timelineSlots(
              laneLength(*p, l), laneDivision(*p, l), m_grid, m_zoom, width()));
      }
      else if(ringsMode())
      {
        // Each ring is its own loop; the parameter bars spread its steps.
        const auto sig = signatureAt(m_grid, m_grid.playStart);
        for(const Lane& l : p->lanes)
        {
          const int len = laneLength(*p, l), div = laneDivision(*p, l);
          m_slots.push_back(fitLaneSlots(
              len, div, sig, 4. * len / std::max(1, div), headerWidth() + off_pixel,
              width() - margin + off_pixel));
        }
      }
      else
      {
        auto layout = fitLayout(
            *p, signatureAt(m_grid, m_grid.playStart), headerWidth() + off_pixel,
            width() - margin + off_pixel, Process::min_aligned_step);
        m_slots = std::move(layout.lanes);
        m_span = layout.span;
      }
    }
    m_slotsValid = true;
  }
  static const std::vector<StepSlot> none;
  return ossia::valid_index(lane, m_slots) ? m_slots[lane] : none;
}

int View::playingSlot(int lane) const noexcept
{
  auto p = pattern();
  if(!p || m_execPattern != m_model.shownPattern() || m_execPattern < 0
     || !ossia::valid_index(lane, p->lanes))
    return -1;
  const auto& steps = m_model.execSteps();
  if(!ossia::valid_index(lane, steps))
    return -1;
  const auto& s = slots(lane);
  if(m_mode == Mode::Timeline)
    return slotWithIndex(s, steps[lane]);
  const Lane& l = p->lanes[lane];
  return Patternist::playingSlot(
      s, steps[lane], laneLength(*p, l), laneDivision(*p, l), m_span);
}

void View::updateLanes()
{
  auto p = pattern();
  if(!p)
    return;

  if(p->lanes.size() != m_lanes.size())
  {
    // The lanes picked are counted from the top: they no longer hold.
    m_selectedLanes.clear();
    for(auto l : m_lanes)
      delete l;
    m_lanes.clear();

    for(std::size_t lane = 0; lane < p->lanes.size(); lane++)
    {
      auto sl = new score::QGraphicsNoteChooser{this};
      if(scene())
        sl->installSceneEventFilter(this);
      connect(sl, &score::QGraphicsNoteChooser::sliderMoved, this, [this, sl, lane] {
        noteChanged(lane, sl->value());
      });
      connect(sl, &score::QGraphicsNoteChooser::sliderReleased, this, [this] {
        noteChangeFinished();
      });
      m_lanes.push_back(sl);
    }
  }
  if(m_selectedLane >= int(p->lanes.size()))
    m_selectedLane = int(p->lanes.size()) - 1;

  const auto labels = m_model.laneLabels();
  const bool solo = anySolo(*p);
  for(std::size_t lane = 0; lane < p->lanes.size(); lane++)
  {
    const Lane& l = p->lanes[lane];
    m_lanes[lane]->setFormatter([labels](int n) { return laneLabel(n, labels); });
    m_lanes[lane]->setValue(l.note);
    m_lanes[lane]->setOpacity(l.mute || (solo && !l.solo) ? 0.5 : 1.);
  }

  invalidateSlots();
  layoutLanes();
  update();
}

QFont View::nameFont() const
{
  // The editor's names read like its toolbar.
  return m_advanced ? QApplication::font() : Palette::instance().small;
}

const QFont& View::smallFont() const
{
  const auto& p = Palette::instance();
  return m_advanced ? p.editorSmall : p.small;
}

//! Measures every lane's name: worked out once, then kept until the lanes,
//! their names or the size change.
double View::headerWidth() const noexcept
{
  if(!m_headerWidth)
    m_headerWidth = std::ceil(measureHeader());
  return *m_headerWidth;
}

double View::measureHeader() const noexcept
{
  auto p = pattern();
  if(!p)
    return 0.;
  if(!m_advanced && laneHeight() < min_label_height)
    return ossia::any_of(p->lanes, [](const Lane& l) { return l.mute || l.solo; })
               ? marks_header
               : margin;

  const QFontMetricsF metrics{nameFont()};
  double text = 0., lit = 0.;
  for(const Lane& l : p->lanes)
  {
    const double name
        = metrics.horizontalAdvance(laneLabel(l.note, m_model.laneLabels()));
    text = std::max(text, name);
    lit = std::max(lit, name + lit_button_w * (int(l.mute) + int(l.solo)));
  }
  if(!m_advanced)
  {
    // Room for the buttons that are on beside the names, where there is some to give
    const double names = std::clamp(text + 8., 28., 96.);
    return std::max(names, std::min({lit + 10., 96., width() / 3.}));
  }

  // The name above its buttons, or beside them when the lanes are low; and
  // the parameter buttons under the lanes.
  const QFontMetricsF small{smallFont()};
  double fields = 0.;
  for(const auto& row : fieldRows)
    fields = std::max(
        fields, small.horizontalAdvance(fieldName(row.value)) + 12.
                    + (row.random ? randomButtonWidth() + 2. : 0.));
  fields = std::max(
      fields, small.horizontalAdvance(tr("Randomize")) + small.horizontalAdvance(tr("Reset"))
                  + 26.);
  // The lane's steps and rate side by side, at their widest.
  fields = std::max(
      fields, small.horizontalAdvance(tr("%1 steps").arg(128))
                  + small.horizontalAdvance(QStringLiteral("1/64")) + 2. * 8. + 4.);
  const double buttons = 2. * button_w + 2.;
  const double header
      = stackedHeader() ? std::max(text, buttons) : text + buttons + pad;
  return std::clamp(std::max(header, fields) + 2. * pad, 110., 200.);
}

bool View::stackedHeader() const noexcept
{
  return laneHeight() >= name_h + button_h + 10.;
}

//! Room for a third row in the header: the lane's own steps and rate.
bool View::laneValues() const noexcept
{
  return m_advanced && laneHeight() >= name_h + 2. * button_h + 16.;
}

double View::cellHeight() const noexcept
{
  const double h = laneHeight();
  return h - laneGap(h);
}

bool View::hasPatternRow() const noexcept
{
  // Not in place of the lanes
  return !m_advanced && height() >= 3. * Scenario::PatternRow::Height;
}

int View::patternAt(QPointF pos) const noexcept
{
  return hasPatternRow() ? m_patterns->hit(pos).index : -1;
}

void View::typePatternName(int index, std::function<void(QString)> done)
{
  if(hasPatternRow())
    m_patterns->typeName(*this, index, std::move(done));
}

QRectF View::patternRect(int index) const noexcept
{
  return hasPatternRow() ? m_patterns->rect({Scenario::PatternRow::Part::Tab, index})
                         : QRectF{};
}

double View::gridTop() const noexcept
{
  return m_advanced ? numbers_height
                    : margin + (hasPatternRow() ? Scenario::PatternRow::Height : 0.);
}

double View::fieldHeight() const noexcept
{
  if(!m_advanced)
    return 0.;
  // Room for a row of buttons per parameter, and a row for Random and Reset,
  // the buttons getting smaller before the bars do.
  const double rows = std::size(fieldRows) + 1;
  const double minimum = rows * min_button_h + 8.;
  return std::floor(std::clamp(height() * 0.3, minimum, std::max(minimum, 200.)));
}

double View::fieldButtonHeight() const noexcept
{
  const double rows = std::size(fieldRows) + 1;
  return std::floor(std::clamp((fieldHeight() - 8.) / rows, min_button_h, button_h));
}

double View::minimumHeight() const noexcept
{
  auto p = pattern();
  const int lanes = p ? int(p->lanes.size()) : 0;
  return gridTop() + lanes * min_lane_height + 8. + fieldHeight() + margin;
}

bool View::laneButtons() const noexcept
{
  return laneHeight() >= min_button_h + 2.;
}

QRectF View::fieldRect() const noexcept
{
  if(!m_advanced)
    return {};
  const double h = fieldHeight();
  const double x = headerWidth();
  return {x, height() - margin - h, width() - margin - x, h};
}

//! Without the room for the values, over them.
QRectF View::barsRect() const noexcept
{
  return fieldRect().adjusted(0., bar_value_height, 0., 0.);
}

double View::gridBottom() const noexcept
{
  return m_advanced ? height() - margin - fieldHeight() - 8. : height() - margin;
}

double View::laneHeight() const noexcept
{
  auto p = pattern();
  if(!p || p->lanes.empty())
    return 0.;
  const double h = std::max(0., gridBottom() - gridTop()) / p->lanes.size();
  // With rings, the headers are the same cards as on the grid, stacked from
  // the top: as tall as a name, its buttons, its steps and rate, no taller.
  const double row = ringsMode() ? std::min(h, ring_row_height) : h;
  // The lanes are all alike, on whole pixels, but for the thinnest ones
  return row >= min_label_height ? std::floor(row) : row;
}

bool View::ringsMode() const noexcept
{
  return m_rings && m_advanced && m_mode == Mode::Fit;
}

void View::setRings(bool b)
{
  if(b != m_rings)
  {
    m_rings = b;
    m_selectionArea = {};
    invalidateSlots();
    layoutLanes();
    update();
  }
}

QRectF View::ringArea() const noexcept
{
  const double x = headerWidth() + pad;
  return {x, gridTop(), std::max(0., width() - margin - x), std::max(0., gridBottom() - gridTop())};
}

QPointF View::ringCenter() const noexcept
{
  return ringArea().center();
}

//! Lane 0 outermost, each ring as thick as the others but the selected one,
//! twice as thick; the step numbers of the selected lane go around them all.
View::Ring View::ring(int lane) const noexcept
{
  auto p = pattern();
  const int lanes = p ? int(p->lanes.size()) : 0;
  const QRectF area = ringArea();
  const double outer = std::max(0., std::min(area.width(), area.height()) / 2. - ring_numbers);
  const double hole
      = std::max(outer * 0.3, std::min(outer - min_ring * (lanes + 1), 36.));
  const double unit = (outer - hole) / std::max(1, lanes + 1);
  double r = outer;
  for(int i = 0; i < lanes; i++)
  {
    const double t = unit * (i == m_selectedLane ? 2. : 1.);
    if(i == lane)
      return {r - t + (t > 6. ? 1.5 : 0.), r};
    r -= t;
  }
  return {hole, hole};
}

//! Where a slot of a lane falls on its ring, in turns from the top, clockwise.
std::pair<double, double> View::slotTurns(const StepSlot& sl) const noexcept
{
  const double x0 = headerWidth(), w = std::max(1., width() - margin - x0);
  return {(sl.x0 - x0) / w, (sl.x1 - x0) / w};
}

View::Cell View::ringCellAt(QPointF pos) const noexcept
{
  auto p = pattern();
  if(!p)
    return {};
  const QPointF d = pos - ringCenter();
  const double radius = std::hypot(d.x(), d.y());
  double turn = std::atan2(d.x(), -d.y()) / (2. * M_PI);
  if(turn < 0.)
    turn += 1.;
  for(int lane = 0; lane < int(p->lanes.size()); lane++)
  {
    const Ring r = ring(lane);
    if(radius < r.inner || radius >= r.outer)
      continue;
    for(const StepSlot& sl : slots(lane))
    {
      const auto [a, b] = slotTurns(sl);
      if(turn >= a && turn < b)
        return {lane, sl.step};
    }
  }
  return {};
}

QRectF View::laneRect(int lane) const noexcept
{
  const double h = laneHeight();
  return {0., gridTop() + lane * h, width(), h};
}

QRectF View::nameRect(int lane) const noexcept
{
  const QRectF r = headerCard(lane);
  const double hw = headerWidth();
  if(!m_advanced)
  {
    const double ch = std::min(r.height(), 16.);
    double right = hw;
    if(auto p = pattern(); p && ossia::valid_index(lane, p->lanes))
      if(const Lane& l = p->lanes[lane]; l.mute || l.solo)
        right = muteSolo(lane).left(headerCard(lane), l.mute, l.solo);
    return {4., r.center().y() - ch / 2., std::max(0., right - 4.), ch};
  }
  if(stackedHeader())
  {
    // The name and the rows under it, as one block in the lane's card.
    const double block
        = name_h + 4. + button_h + (laneValues() ? 4. + button_h : 0.);
    const double top = r.y() + std::floor((r.height() - block) / 2.);
    return {pad, top, hw - 2. * pad, name_h};
  }
  const double ch = std::min(r.height(), name_h);
  return {
      pad, r.center().y() - ch / 2., std::max(0., hw - 3. * pad - 2. * button_w - 2.),
      ch};
}

QRectF View::muteRect(int lane) const noexcept
{
  const QRectF r = headerCard(lane);
  if(stackedHeader())
  {
    const QRectF name = nameRect(lane);
    return {pad, name.bottom() + 4., button_w, button_h};
  }
  const double side = std::min(button_h, r.height() - 2.);
  const double x = headerWidth() - pad - 2. * button_w - 2.;
  return {x, r.y() + std::floor((r.height() - side) / 2.), button_w, side};
}

QRectF View::soloRect(int lane) const noexcept
{
  return muteRect(lane).translated(button_w + 2., 0.);
}

QRectF View::headerCard(int lane) const noexcept
{
  return {0., laneRect(lane).y(), headerWidth() - (m_advanced ? 2. : 1.), cellHeight()};
}

Process::MuteSolo View::muteSolo(int lane) const noexcept
{
  if(m_advanced && laneButtons())
    return {.mute = muteRect(lane), .solo = soloRect(lane)};
  const auto p = pattern();
  if(!p || !ossia::valid_index(lane, p->lanes))
    return {};
  const Lane& l = p->lanes[lane];
  return Process::MuteSolo::place(headerCard(lane), false, l.mute, l.solo);
}

//! The lane's steps (0) or rate (1), under its mute and solo buttons.
QRectF View::valueRect(int lane, int which) const noexcept
{
  const QRectF m = muteRect(lane);
  const double w = (headerWidth() - 2. * pad - 4.) / 2.;
  return {pad + which * (w + 4.), m.bottom() + 4., w, button_h};
}

QRectF View::fieldButtonRect(int i) const noexcept
{
  const QRectF area = fieldRect();
  const double w = headerWidth() - 2. * pad;
  const double h = fieldButtonHeight();
  const int n = std::size(allFields);
  // The rows the selected lane uses, one after the other.
  int row = 0;
  for(const auto& r : fieldRows)
  {
    if(!fieldUsed(r.value))
      continue;
    const double top = area.top() + field_margin + row * h;
    const bool random = r.random && fieldUsed(*r.random);
    const double rw = random ? randomButtonWidth() : 0.;
    if(i < n && allFields[i] == r.value)
      return {pad, top, random ? w - rw - 2. : w, h - 2.};
    if(i < n && random && allFields[i] == *r.random)
      return {pad + w - rw, top, rw, h - 2.};
    row++;
  }
  if(i < n)
    return {};
  // Random, then Reset, side by side under the parameters.
  const double half = (w - 2.) / 2.;
  return {pad + (i - n) * (half + 2.), area.top() + field_margin + row * h + 4., half, h - 2.};
}

int View::buttonAt(QPointF pos) const noexcept
{
  auto p = pattern();
  if(!p || pos.x() >= headerWidth())
    return -1;
  if(m_advanced && allButtonRect().contains(pos))
    return all_button;
  if(pos.y() < gridBottom())
  {
    const int lane = headerLaneAt(pos);
    if(lane < 0)
      return -1;
    const auto [mute, solo] = muteSolo(lane);
    if(mute.contains(pos))
      return mute_button + lane;
    if(solo.contains(pos))
      return solo_button + lane;
    if(laneValues())
      for(int which : {0, 1})
        if(valueRect(lane, which).contains(pos))
          return (which == 0 ? steps_button : rate_button) + lane;
    return -1;
  }
  if(!m_advanced)
    return -1;
  for(int i = 0; i < int(std::size(allFields)) + 2; i++)
    if(fieldButtonRect(i).contains(pos))
      return field_button + i;
  return -1;
}

void View::layoutLanes()
{
  m_patterns->setGeometry(margin, width());
  const double h = laneHeight();
  const QFont font = nameFont();
  for(std::size_t lane = 0; lane < m_lanes.size(); lane++)
  {
    const QRectF r = nameRect(lane);
    m_lanes[lane]->setFont(font);
    m_lanes[lane]->setSize(r.size());
    m_lanes[lane]->setPos(r.topLeft());
    // Names that would run into each other are left out.
    m_lanes[lane]->setVisible(h >= min_label_height);
  }
}

void View::heightChanged(qreal)
{
  // The header narrows when the lanes get too thin for their names.
  invalidateSlots();
  layoutLanes();
  update();
}

void View::widthChanged(qreal)
{
  invalidateSlots();
  layoutLanes();
  update();
}

bool View::canEdit() const noexcept
{
  auto p = pattern();
  if(!p)
    return false;
  if(m_mode == Mode::Timeline)
  {
    if(m_zoom <= 0.)
      return false;
    int fastest = p->division;
    for(const Lane& l : p->lanes)
      fastest = std::max(fastest, laneDivision(*p, l));
    const double unit = 4. / std::max(1, fastest) * ossia::quarter_duration<double>;
    return unit / m_zoom >= min_editable_step;
  }
  return true;
}

static std::vector<StepSlot>::const_iterator
slotAt(const std::vector<StepSlot>& s, double x) noexcept
{
  auto it = std::upper_bound(
      s.begin(), s.end(), x, [](double x, const StepSlot& sl) { return x < sl.x0; });
  if(it == s.begin())
    return s.end();
  --it;
  return x < it->x1 ? it : s.end();
}

View::Cell View::cellAt(QPointF pos) const noexcept
{
  auto p = pattern();
  if(!p || !canEdit())
    return {};
  if(ringsMode())
    return pos.x() >= headerWidth() && pos.y() < gridBottom() ? ringCellAt(pos) : Cell{};
  const double h = laneHeight();
  if(h <= 0. || pos.y() >= gridBottom())
    return {};
  const int lane = std::floor((pos.y() - gridTop()) / h);
  if(lane < 0 || lane >= int(p->lanes.size()))
    return {};

  // The header sits over the start of the timeline: it wins there.
  if(pos.x() < headerWidth())
    return {};

  const auto& s = slots(lane);
  auto it = slotAt(s, pos.x());
  if(it == s.end())
    return {};
  return {lane, it->step};
}

int View::fieldStepAt(QPointF pos) const noexcept
{
  const auto& s = slots(m_selectedLane);
  auto it = slotAt(s, pos.x());
  return it == s.end() ? -1 : it->step;
}

int View::headerLaneAt(QPointF pos) const noexcept
{
  auto p = pattern();
  const double h = laneHeight();
  if(!p || h <= 0. || pos.x() < 0. || pos.x() >= headerWidth()
     || pos.y() >= gridBottom())
    return -1;
  const int lane = std::floor((pos.y() - gridTop()) / h);
  return ossia::valid_index(lane, p->lanes) ? lane : -1;
}

void View::paint_impl(QPainter* painter) const
{
  auto p = pattern();
  if(!p)
    return;

  if(ringsMode())
    paintRings(painter, *p);
  else
    paintCells(painter, *p);
  if(exposedRect().left() < headerWidth())
    paintHeader(painter, *p);
  if(hasPatternRow())
    m_patterns->paint(*painter, m_hoverTab, score::buttonTile(*this, true));
  if(m_advanced)
    paintField(painter, *p);
  paintStatus(painter);
}

void View::paintCells(QPainter* painter, const Pattern& p) const
{
  auto& skin = score::Skin::instance();
  const double h = laneHeight();
  if(h <= 0.)
    return;

  const auto& colors = Palette::instance();
  const bool solo = anySolo(p);
  const double gapY = laneGap(h);
  const double cellH = h - gapY;
  const double hw = headerWidth();
  const QRectF seen = exposedRect();
  const double scale = painter->deviceTransform().m11();

  for(int lane = 0; lane < int(p.lanes.size()); lane++)
  {
    const Lane& l = p.lanes[lane];
    const auto& s = slots(lane);
    const QRectF lr = laneRect(lane);
    if(lr.bottom() < seen.top() || lr.top() - gapY > seen.bottom())
      continue;
    const bool audible = !(l.mute || (solo && !l.solo));
    const int playing = playingSlot(lane);

    if(m_advanced && lane == m_selectedLane)
      painter->fillRect(
          QRectF{hw, lr.y() - gapY / 2., width() - hw, h}, colors.selectedLane);

    painter->setOpacity(audible ? 1. : 0.35);
    for(int i = 0; i < int(s.size()); i++)
    {
      const StepSlot& sl = s[i];
      if(sl.x1 < seen.left() || sl.x0 > seen.right())
        continue;
      const double w = sl.x1 - sl.x0;
      // A bar opens with a wider gap than a step.
      const double gapX = Process::stepGap(w, scale);
      const double barGap = sl.barStart && sl.x0 > hw + 0.5 && w >= 3. * gapX
                                ? std::max(gapX, std::clamp(w * 0.2, 1., 3.))
                                : 0.;
      const QRectF cell{sl.x0 + barGap, lr.y(), w - gapX - barGap, cellH};
      const bool isPlaying = i == playing;
      const int shade = sl.shade;

      // Selected steps are tinted wherever they repeat.
      const QColor& cellColor = isPlaying ? colors.playingCell : colors.cell[shade];
      const bool selected = selection().contains(lane, sl.step);
      const auto& grid = Process::GridStyle::instance();
      painter->fillRect(cell, selected ? grid.selectedCell(cellColor) : cellColor);
      // Too thin for a gap: the bar line is the background showing through.
      if(barGap > 0. && w <= 4.)
        painter->fillRect(QRectF{sl.x0, lr.y(), 1., cellH}, colors.gap);

      const Note n = writtenNote(p, l, sl.step);
      if(n == Note::Rest)
        continue;

      const StepParams& sp = stepParams(l, sl.step);
      QColor noteColor = isPlaying   ? colors.playingNote
                         : sl.repeat ? colors.repeatNote
                                     : colors.note;
      if(selected)
        noteColor = grid.selectedStep(noteColor);
      // A note that may not play is faint.
      const double opacity = painter->opacity();
      painter->setOpacity(opacity * (0.3 + 0.7 * sp.chance));

      if(n == Note::Legato)
      {
        // Tied to the step before, as loud as the note it holds.
        const float vel = stepParams(l, struckStep(p, l, sl.step)).velocity;
        const double vh = cellH * (0.3 + 0.7 * vel);
        // Joined to the step before, it ends at its gate.
        const double gw = cell.width() * std::clamp(sp.gate, 0.05f, 1.f);
        const double joined = gapX + barGap;
        if(!Process::eachHit(sp, cell.x(), cell.right(), 1., [&](double x0, double x1) {
             if(x0 == cell.x())
               x0 -= joined;
             painter->fillRect(QRectF{x0, cell.bottom() - vh, x1 - x0, vh}, noteColor);
           }))
          painter->fillRect(
              QRectF{cell.x() - joined, cell.bottom() - vh, gw + joined, vh}, noteColor);
      }
      else
      {
        // Height is velocity, width is gate, position is timing, within the
        // cell: an early note is cut at the cell's start.
        const double vh = cellH * (0.3 + 0.7 * sp.velocity);
        const double gw = cell.width() * std::max(0.25f, sp.gate);
        const auto [left, right]
            = Process::noteSpan(cell.x(), cell.right(), sp.offset * w, gw, scale);
        const QRectF note{left, cell.bottom() - vh, right - left, vh};
        // All the hits are drawn: those past the cell squeeze the others.
        const double from = std::max(cell.x(), cell.x() + sp.offset * w);
        const double to = std::min(cell.right(), cell.right() + sp.offset * w);
        if(!Process::eachHit(sp, from, to, 1., [&](double x0, double x1) {
             painter->fillRect(QRectF{x0, note.y(), x1 - x0, vh}, noteColor);
           }))
          painter->fillRect(note, noteColor);
      }

      if(sp.condition != Condition::Always && w >= 6. && cellH >= 6.)
      {
        const double c = std::min({6., w * 0.4, cellH * 0.4});
        QPainterPath tri;
        tri.moveTo(cell.right() - c, cell.top());
        tri.lineTo(cell.right(), cell.top());
        tri.lineTo(cell.right(), cell.top() + c);
        tri.closeSubpath();
        painter->fillPath(tri, colors.hover);
      }
      painter->setOpacity(opacity);
    }
    painter->setOpacity(1.);

    for(const StepSlot& sl : s)
      if(sl.x1 >= seen.left() && sl.x0 <= seen.right()
         && selection().contains(lane, sl.step))
      {
        const double w = sl.x1 - sl.x0;
        Process::GridStyle::selected(
            *painter, {sl.x0, lr.y(), w - Process::stepGap(w, scale), cellH});
      }
  }

  if(m_draggingHeights)
    paintHeights(painter, p);

  // The step under the mouse, wherever it repeats.
  if(m_hover.lane >= 0)
  {
    painter->setPen(QPen{colors.hover, 1.});
    painter->setBrush(Qt::NoBrush);
    const QRectF lr = laneRect(m_hover.lane);
    for(const StepSlot& sl : slots(m_hover.lane))
      if(sl.step == m_hover.step)
        painter->drawRect(QRectF{sl.x0 + 0.5, lr.y() + 0.5, sl.x1 - sl.x0 - 2., cellH - 1.});
  }

  if(m_advanced)
  {
    painter->setFont(smallFont());
    const QFontMetricsF fm{smallFont()};
    double free = 0.;
    for(const StepSlot& sl : slots(m_selectedLane))
    {
      if(!(sl.beatStart || sl.x1 - sl.x0 >= 20.) || sl.x0 < free)
        continue;
      free = sl.x0 + fm.horizontalAdvance(QString::number(sl.step + 1)) + 5.;
      painter->setPen(sl.repeat ? skin.Gray.darker.pen1 : QPen{Process::GridStyle::instance().label});
      score::drawTextIn(
          *painter,
          QRectF{sl.x0 + 2., 1., std::max(20., sl.x1 - sl.x0), numbers_height - 3.},
          Qt::AlignLeft, QString::number(sl.step + 1));
    }
  }
}

void View::paintHeights(QPainter* painter, const Pattern& p) const
{
  const int lane = m_lastPainted.lane;
  if(!ossia::valid_index(lane, p.lanes))
    return;
  const Lane& l = p.lanes[lane];
  const QRectF lr = laneRect(lane);
  painter->setFont(smallFont());
  const auto draw = [&](const StepSlot& sl, bool pressed) {
    Process::GridStyle::instance().heightValue(
        *painter, QRectF{sl.x0, lr.y(), sl.x1 - sl.x0 - 1., lr.height()},
        fieldText(StepField::Velocity, stepParams(l, sl.step).velocity), pressed);
  };
  const auto& all = slots(lane);
  const int pressed = struckStep(p, l, m_lastPainted.step);
  for(const StepSlot& sl : all)
    if(!sl.repeat && sl.step != pressed && m_heights.contains(sl.step))
      draw(sl, false);
  // Over the others
  auto under = slotAt(all, m_pressedAt.x());
  if(under == all.end() || under->step != pressed)
    under = std::ranges::find(all, pressed, &StepSlot::step);
  if(under != all.end())
    draw(*under, true);
}

void View::paintButton(
    QPainter* painter, QRectF r, const QString& text, bool on, const QColor& onColor,
    int id) const
{
  Process::GridStyle::instance().button(
      *painter, r, text, on, onColor, id == m_hoverButton);
}

//! An annular sector from turn a to turn b (clockwise from the top), between
//! two radii.
static QPainterPath sector(QPointF c, double inner, double outer, double a, double b)
{
  const QRectF ro{c.x() - outer, c.y() - outer, 2. * outer, 2. * outer};
  const QRectF ri{c.x() - inner, c.y() - inner, 2. * inner, 2. * inner};
  const double start = 90. - 360. * a, span = -360. * (b - a);
  QPainterPath path;
  path.arcMoveTo(ro, start);
  path.arcTo(ro, start, span);
  path.arcTo(ri, start + span, -span);
  path.closeSubpath();
  return path;
}

void View::paintRings(QPainter* painter, const Pattern& p) const
{
  auto& skin = score::Skin::instance();
  const auto& colors = Palette::instance();
  const QPointF c = ringCenter();
  const bool solo = anySolo(p);
  painter->setRenderHint(QPainter::Antialiasing, true);
  painter->setPen(Qt::NoPen);

  for(int lane = 0; lane < int(p.lanes.size()); lane++)
  {
    const Lane& l = p.lanes[lane];
    const Ring r = ring(lane);
    const double thick = r.outer - r.inner;
    if(thick <= 0.5)
      continue;
    const bool selected = lane == m_selectedLane;
    const bool audible = !(l.mute || (solo && !l.solo));
    // The selected ring stands out: the others step back.
    const double laneOpacity = (audible ? 1. : 0.35) * (selected ? 1. : 0.7);
    const auto& s = slots(lane);
    const int playing = playingSlot(lane);
    const double mid = (r.inner + r.outer) / 2.;
    // A pixel of gap between cells, wider where a bar starts.
    const double gap = 1. / (2. * M_PI * mid);

    for(int i = 0; i < int(s.size()); i++)
    {
      const StepSlot& sl = s[i];
      auto [a, b] = slotTurns(sl);
      a += (sl.barStart && i > 0 ? 2.5 : 0.5) * gap;
      b -= 0.5 * gap;
      if(b <= a)
        continue;
      const bool isPlaying = i == playing;
      painter->setOpacity(laneOpacity);
      painter->fillPath(
          sector(c, r.inner, r.outer, a, b),
          isPlaying ? colors.playingCell : colors.cell[sl.shade]);

      const Note n = writtenNote(p, l, sl.step);
      if(n == Note::Rest)
        continue;
      const StepParams& sp = stepParams(l, sl.step);
      const QColor& noteColor = isPlaying ? colors.playingNote : colors.note;
      painter->setOpacity(laneOpacity * (0.3 + 0.7 * sp.chance));
      // Outward is velocity, along the ring the gate, shifted by the timing.
      const double outer = r.inner + thick * (0.3 + 0.7 * sp.velocity);
      if(n == Note::Legato)
      {
        const float vel = stepParams(l, struckStep(p, l, sl.step)).velocity;
        const double top = r.inner + thick * (0.3 + 0.7 * vel);
        if(!Process::eachHit(sp, a, b, gap, [&](double from, double to) {
             painter->fillPath(
                 sector(c, r.inner, top, from == a ? a - 1.5 * gap : from, to), noteColor);
           }))
          painter->fillPath(
              sector(
                  c, r.inner, top, a - 1.5 * gap,
                  a + (b - a) * std::clamp(sp.gate, 0.05f, 1.f)),
              noteColor);
        continue;
      }
      const double w = b - a;
      const double na = std::clamp(a + sp.offset * w, a, b);
      const double nb = std::clamp(na + w * std::max(0.25f, sp.gate), a, b);
      if(!Process::eachHit(
             sp, na, std::min(b, b + sp.offset * w), gap, [&](double from, double to) {
        painter->fillPath(sector(c, r.inner, outer, from, to), noteColor);
      }))
        painter->fillPath(sector(c, r.inner, outer, na, nb), noteColor);
      if(sp.condition != Condition::Always && thick >= 6.)
      {
        const double t = (na + nb) / 2. * 2. * M_PI;
        const QPointF dot{
            c.x() + std::sin(t) * (r.outer - 2.5), c.y() - std::cos(t) * (r.outer - 2.5)};
        painter->setOpacity(laneOpacity);
        painter->setBrush(colors.hover);
        painter->drawEllipse(dot, 1.8, 1.8);
        painter->setBrush(Qt::NoBrush);
      }
    }
  }
  painter->setOpacity(1.);

  // The selected lane: an outline around its ring, its step numbers around
  // all of them, its name in the middle.
  if(ossia::valid_index(m_selectedLane, p.lanes))
  {
    const Lane& l = p.lanes[m_selectedLane];
    const Ring r = ring(m_selectedLane);
    painter->setPen(QPen{colors.hover, 1.5});
    painter->setBrush(Qt::NoBrush);
    painter->drawEllipse(c, r.outer + 1., r.outer + 1.);
    painter->drawEllipse(c, r.inner - 1., r.inner - 1.);

    const double outermost = ring(0).outer;
    painter->setFont(smallFont());
    const QFontMetricsF fm{smallFont()};
    const auto& s = slots(m_selectedLane);
    const double perStep = 2. * M_PI * outermost / std::max<std::size_t>(1, s.size());
    for(const StepSlot& sl : s)
    {
      // Every step when there is room, the beats otherwise.
      if(!(perStep >= 18. || sl.beatStart))
        continue;
      const auto [a, b] = slotTurns(sl);
      const double t = (a + b) / 2. * 2. * M_PI;
      const double rr = outermost + ring_numbers / 2. + 1.;
      const QPointF at{c.x() + std::sin(t) * rr, c.y() - std::cos(t) * rr};
      painter->setPen(Process::GridStyle::instance().label);
      score::drawTextIn(
          *painter, QRectF{at.x() - 14., at.y() - fm.height() / 2., 28., fm.height()},
          Qt::AlignHCenter, QString::number(sl.step + 1));
    }

    const double hole = std::max(0., ring(int(p.lanes.size())).inner - 4.);
    if(hole > 20.)
      paintRingCenter(painter, p, QRectF{c.x() - hole, c.y() - hole, 2. * hole, 2. * hole});
  }

  if(m_hover.lane >= 0)
  {
    const Ring r = ring(m_hover.lane);
    painter->setPen(QPen{colors.hover, 1.});
    painter->setBrush(Qt::NoBrush);
    for(const StepSlot& sl : slots(m_hover.lane))
      if(sl.step == m_hover.step)
      {
        const auto [a, b] = slotTurns(sl);
        painter->drawPath(sector(c, r.inner + 0.5, r.outer - 0.5, a, b));
      }
  }
  painter->setRenderHint(QPainter::Antialiasing, false);
}

//! While playing, the notes struck on the step each lane is on; stopped, the
//! selected lane's name and length.
void View::paintRingCenter(QPainter* painter, const Pattern& p, QRectF box) const
{
  auto& skin = score::Skin::instance();
  const bool playing = m_execPattern == m_model.shownPattern() && m_execPattern >= 0
                       && !m_model.execSteps().empty();
  if(playing)
  {
    QStringList struck;
    const bool solo = anySolo(p);
    for(int lane = 0; lane < int(p.lanes.size()); lane++)
    {
      const int slot = playingSlot(lane);
      const auto& s = slots(lane);
      if(slot < 0 || slot >= int(s.size()))
        continue;
      const Lane& l = p.lanes[lane];
      if(audibleNote(p, l, s[slot].step, solo) == Note::Note)
        struck.push_back(laneLabel(l.note, m_model.laneLabels()));
    }
    const QFontMetricsF fm{nameFont()};
    const int fit = std::max(1, int(box.height() * 0.8 / fm.height()));
    if(struck.size() > fit)
    {
      const int more = int(struck.size()) - (fit - 1);
      struck = struck.mid(0, fit - 1);
      struck.push_back(tr("%1 more").arg(more));
    }
    painter->setFont(nameFont());
    painter->setPen(skin.Light.main.pen1);
    painter->drawText(box, Qt::AlignCenter, struck.join(QLatin1Char('\n')));
    return;
  }

  if(!ossia::valid_index(m_selectedLane, p.lanes))
    return;
  const Lane& l = p.lanes[m_selectedLane];
  const double hole = box.height() / 2.;
  int hits = 0;
  const int len = laneLength(p, l);
  for(int i = 0; i < len; i++)
    hits += writtenNote(p, l, i) != Note::Rest;
  painter->setPen(skin.Light.main.pen1);
  painter->setFont(nameFont());
  score::drawTextIn(
      *painter, box.adjusted(0., 0., 0., -hole * 0.35), Qt::AlignHCenter,
      QFontMetricsF{nameFont()}.elidedText(
          laneLabel(l.note, m_model.laneLabels()), Qt::ElideRight, box.width() - 8.));
  // Within the circle, on two lines if one is too long
  const auto text
      = tr("%1 hits, %2 steps, 1/%3").arg(hits).arg(len).arg(laneDivision(p, l));
  const QFontMetricsF fm{smallFont()};
  const double middle = hole * 0.175, h = fm.height();
  const auto fits = [&](const QStringList& lines) {
    for(int i = 0; i < lines.size(); i++)
    {
      const double low = middle + (i + 0.5) * h;
      if(low >= hole
         || fm.horizontalAdvance(lines[i]) > 2. * std::sqrt(hole * hole - low * low))
        return false;
    }
    return true;
  };
  const QString comma = QStringLiteral(", ");
  QStringList lines{text};
  if(!fits(lines))
    lines = {text.section(comma, 0, 0), text.section(comma, 1)};
  if(!fits(lines))
    return;
  painter->setFont(smallFont());
  painter->setPen(Process::GridStyle::instance().label);
  for(int i = 0; i < lines.size(); i++)
    score::drawTextIn(
        *painter,
        QRectF{box.x(), box.center().y() + middle + (i - 0.5) * h, box.width(), h},
        Qt::AlignHCenter, lines[i]);
}

void View::paintValue(
    QPainter* painter, QRectF r, const QString& text, bool inherited, int id) const
{
  auto& skin = score::Skin::instance();
  const auto& colors = Palette::instance();
  const bool active = id == m_hoverButton || (m_valueDrag && m_valueDrag->id == id);
  painter->setPen(Qt::NoPen);
  painter->setBrush(active ? mix(colors.cell[0], colors.hover, 0.4) : colors.cell[0]);
  painter->drawRoundedRect(r, 2., 2.);
  painter->setPen(inherited ? skin.Gray.main.pen1 : skin.Light.main.pen1);
  score::drawTextIn(
      *painter, r.adjusted(3., 0., -3., 0.), Qt::AlignHCenter,
      QFontMetricsF{painter->font()}.elidedText(text, Qt::ElideRight, r.width() - 6.));
}

void View::paintMuteSolo(QPainter& p, int lane) const
{
  const Lane& l = pattern()->lanes[lane];
  const auto buttons = muteSolo(lane);
  const auto& style = Process::GridStyle::instance();
  p.setRenderHint(QPainter::Antialiasing, true);
  if(!buttons.mute.isEmpty())
    style.toggle(p, buttons.mute, tr("M"), l.mute, m_hoverButton == mute_button + lane);
  if(!buttons.solo.isEmpty())
    style.toggle(p, buttons.solo, tr("S"), l.solo, m_hoverButton == solo_button + lane);
  p.setRenderHint(QPainter::Antialiasing, false);
  buttons.paintMarks(p, headerCard(lane), l.mute, l.solo);
}

void View::paintHeader(QPainter* painter, const Pattern& p) const
{
  auto& skin = score::Skin::instance();
  const double hw = headerWidth();

  // Over the timeline the header covers the first steps: let them show through.
  QColor bg = skin.Background1.main.brush.color();
  if(m_mode == Mode::Timeline)
    bg.setAlpha(200);
  painter->fillRect(QRectF{0., 0., hw, gridBottom()}, bg);

  if(!m_advanced)
  {
    const auto& style = Process::GridStyle::instance();
    for(int lane : m_selectedLanes)
    {
      const QRectF r = headerCard(lane);
      painter->fillRect(r, mix(style.selectedHeader, style.selection, 0.3));
      Process::GridStyle::selected(*painter, r);
    }
    painter->setFont(smallFont());
    for(int lane = 0; lane < int(p.lanes.size()); lane++)
      paintMuteSolo(*painter, lane);
    return;
  }

  if(const QRectF all = allButtonRect(); !all.isEmpty())
  {
    painter->setFont(smallFont());
    painter->setRenderHint(QPainter::Antialiasing, true);
    paintButton(
        painter, all, tr("All lanes"),
        !p.lanes.empty() && m_selectedLanes.size() == p.lanes.size(),
        Palette::instance().selection, all_button);
    painter->setRenderHint(QPainter::Antialiasing, false);
  }

  // Each lane's header is a card on its row, the start of the lane: same
  // height, same gaps, lit with it when selected.
  const auto& colors = Palette::instance();
  const double ch = cellHeight();
  painter->setFont(smallFont());
  for(int lane = 0; lane < int(p.lanes.size()); lane++)
  {
    const Lane& l = p.lanes[lane];
    const QRectF lr = laneRect(lane);
    const bool selected = lane == m_selectedLane;
    const bool picked
        = std::binary_search(m_selectedLanes.begin(), m_selectedLanes.end(), lane);
    QColor card = selected ? colors.selectedHeader : colors.header;
    if(picked)
      card = mix(card, colors.selection, 0.3);
    painter->fillRect(headerCard(lane), card);
    if(selected)
      painter->fillRect(
          QRectF{0., lr.y(), 3., ch},
          picked ? colors.selection : Process::GridStyle::instance().label);
    if(picked)
      Process::GridStyle::selected(*painter, headerCard(lane));

    // Too low to aim at: those that are off stay in the lane's menu.
    paintMuteSolo(*painter, lane);
    if(laneValues())
    {
      painter->setRenderHint(QPainter::Antialiasing, true);
      // Dimmed while the lane follows the pattern.
      const int len = laneLength(p, l), div = laneDivision(p, l);
      paintValue(
          painter, valueRect(lane, 0), tr("%1 steps").arg(len), l.length == 0,
          steps_button + lane);
      paintValue(
          painter, valueRect(lane, 1), QStringLiteral("1/%1").arg(div), l.division == 0,
          rate_button + lane);
    }
    painter->setRenderHint(QPainter::Antialiasing, false);
  }
}

void View::paintField(QPainter* painter, const Pattern& p) const
{
  if(!ossia::valid_index(m_selectedLane, p.lanes))
    return;
  auto& skin = score::Skin::instance();
  const Lane& l = p.lanes[m_selectedLane];
  const QRectF area = fieldRect();
  if(area.height() <= 4.)
    return;

  const auto& colors = Palette::instance();
  painter->fillRect(area, colors.fieldBackground);

  // The parameters to choose from, beside their bars, on a card like the
  // lanes' headers.
  painter->fillRect(
      QRectF{0., area.top(), area.left() - 2., area.height()}, colors.header);
  painter->setFont(smallFont());
  painter->setRenderHint(QPainter::Antialiasing, true);
  const StepField shown = field();
  for(int i = 0; i < int(std::size(allFields)); i++)
    if(const QRectF r = fieldButtonRect(i); !r.isEmpty())
      paintButton(
          painter, r, fieldLabel(allFields[i]), allFields[i] == shown,
          Process::GridStyle::instance().on, field_button + i);
  const int n = std::size(allFields);
  paintButton(painter, fieldButtonRect(n), tr("Randomize"), false, {}, field_button + n);
  paintButton(
      painter, fieldButtonRect(n + 1), tr("Reset"), false, {}, field_button + n + 1);
  painter->setRenderHint(QPainter::Antialiasing, false);

  const auto range = fieldRange(shown);
  const QRectF bars = barsRect();
  const auto toY = [&](float v) {
    const double t = (v - range.min) / (range.max - range.min);
    return bars.bottom() - 1. - t * (bars.height() - 1.);
  };
  const double originY = toY(range.origin);
  if(range.origin > range.min)
  {
    painter->setPen(QPen{colors.fieldOrigin, 1.});
    painter->drawLine(QPointF{area.left(), originY}, QPointF{area.right(), originY});
  }

  for(const StepSlot& sl : slots(m_selectedLane))
  {
    const double w = sl.x1 - sl.x0;
    const double inset = w > 4. ? 1. : 0.;
    const float v = stepField(stepParams(l, sl.step), shown);
    const double y = toY(v);
    // A tie that only holds the note before plays no velocity of its own.
    const Note note = writtenNote(p, l, sl.step);
    const bool rest
        = note == Note::Rest
          || (note == Note::Legato
              && (shown == StepField::Velocity || shown == StepField::VelocityRandom)
              && !tieStrikes(p, l, sl.step));
    const QRectF bar{
        QPointF{sl.x0 + inset, std::min(y, originY)},
        QPointF{sl.x1 - inset, std::max(y, originY) + 1.}};
    painter->fillRect(
        bar, rest ? colors.restBar : sl.repeat ? colors.repeatNote : colors.note);
    if(!sl.repeat)
      Process::GridStyle::instance().stepValue(
          *painter, {sl.x0, area.y() + field_margin, w, fieldButtonHeight() - 2.},
          fieldText(shown, v));
  }
}

void View::paintStatus(QPainter* painter) const
{
  QString text;
  if(m_mode == Mode::Timeline && !canEdit() && pattern())
    text = tr("Zoom in to edit steps");
  else if(m_execPattern >= 0 && m_execPattern != m_model.shownPattern() && !hasPatternRow())
    text = tr("Playing pattern %1").arg(m_execPattern);
  const int next = hasPatternRow()      ? -1
                   : m_execPattern >= 0 ? m_pendingPattern
                                        : m_waitingPattern;
  if(next >= 0)
    text += (text.isEmpty() ? QString{} : QStringLiteral(", "))
            + tr("next: pattern %1").arg(next);
  if(text.isEmpty())
    return;

  auto& skin = score::Skin::instance();
  painter->setFont(skin.SansFontSmall);
  const QFontMetricsF metrics{skin.SansFontSmall};
  const QRectF r{
      headerWidth() + 4., gridTop(), metrics.horizontalAdvance(text) + 8.,
      metrics.height() + 2.};
  QColor bg = skin.Background1.main.brush.color();
  bg.setAlpha(220);
  painter->fillRect(r, bg);
  painter->setPen(skin.Light.main.pen1);
  score::drawTextIn(*painter, r, Qt::AlignHCenter, text);
}

void View::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  pressed(event->pos());
  m_swallowContextMenu = false;
  m_held = m_model.shown().hold();

  auto p = pattern();
  if(!p)
    return;

  if(m_advanced && event->button() == Qt::LeftButton)
  {
    if(const int b = buttonAt(event->pos()); b >= steps_button)
    {
      // Dragged up or down; it starts from what the lane plays now.
      const int lane = b % 1000;
      const Lane& l = p->lanes[lane];
      const bool steps = b < rate_button;
      m_valueDrag = ValueDrag{
          b, lane, steps ? 0 : 1, event->pos().y(),
          steps ? laneLength(*p, l) : laneDivision(*p, l)};
      setSelectedLane(lane);
      laneSelected(lane);
      update();
      return;
    }
    if(const int b = buttonAt(event->pos()); b >= 0)
      return pressButton(b, event->modifiers());
    if(int lane = headerLaneAt(event->pos()); lane >= 0)
      return pickLane(lane, event->modifiers());
    if(fieldRect().contains(event->pos()))
    {
      if(event->modifiers() & (Qt::ShiftModifier | Qt::AltModifier))
        return startFieldDrag(event->pos(), event->modifiers());
      m_editingField = true;
      m_paintedTo = event->pos();
      editFieldAt(event->pos());
      return;
    }
  }

  if(hasPatternRow() && m_patterns->boundingRect().contains(event->pos()))
  {
    const auto h = m_patterns->hit(event->pos());
    if(event->button() != Qt::LeftButton)
      return;
    if(h.part == Scenario::PatternRow::Part::Tab)
      patternSelected(h.index);
    else if(h.part == Scenario::PatternRow::Part::Launch)
    {
      update(m_patterns->boundingRect());
      patternLaunched(h.index);
    }
    else if(h.part == Scenario::PatternRow::Part::Add)
      patternDuplicated();
    else if(h.part == Scenario::PatternRow::Part::Power)
      m_patterns->toggleFollow();
    return;
  }

  if(!m_advanced && event->button() == Qt::LeftButton)
  {
    if(const int b = buttonAt(event->pos()); b >= 0)
      return pressButton(b, event->modifiers());
    if(const int lane = headerLaneAt(event->pos()); lane >= 0)
      return pickLane(lane, event->modifiers());
  }

  const Cell c = cellAt(event->pos());
  if(c.lane < 0)
  {
    clearSelection();
    return;
  }

  if(c.lane != m_selectedLane)
  {
    setSelectedLane(c.lane);
    if(m_advanced)
      laneSelected(c.lane);
  }

  if(m_advanced && event->button() == Qt::RightButton)
  {
    m_swallowContextMenu = true;
    stepMenuRequested(c.lane, c.step, event->screenPos());
    return;
  }

  // Selecting: in the select mode, or with Ctrl.
  if(!ringsMode() && event->button() == Qt::LeftButton
     && (m_selectMode || (event->modifiers() & Qt::ControlModifier)))
  {
    m_selectAnchor = event->pos();
    m_selecting = true;
    selectOver(event->pos());
    return;
  }

  const Lane& l = p->lanes[c.lane];
  const Note current = writtenNote(*p, l, c.step);
  m_heights.stop();
  if(event->button() == Qt::LeftButton && !(event->modifiers() & Qt::ShiftModifier))
    startHeights(c, event->modifiers());
  if(!m_heights)
    clearSelection();
  if(event->button() == Qt::LeftButton)
  {
    if(event->modifiers() & Qt::ShiftModifier)
      m_painting = l.note < 128 ? Note::Legato : Note::Note;
    else
      m_painting = toggledNote(current);
  }
  else if(event->button() == Qt::RightButton && current != Note::Rest)
  {
    m_painting = Note::Rest;
    m_swallowContextMenu = true;
  }
  else
  {
    return;
  }

  m_lastPainted = c;
  m_paintedTo = event->pos();
  m_pressedAt = event->pos();
  m_blockEnd = {};
  if(event->button() == Qt::LeftButton && !(event->modifiers() & Qt::ShiftModifier))
    m_blockEnd = blockEndAt(event->pos());
  if(m_blockEnd)
    return;
  m_onNote = bool(m_heights);
  if(!m_onNote)
    paintStep(c.lane, c.step, *m_painting);
}

void View::startHeights(Cell c, Qt::KeyboardModifiers mods)
{
  const auto p = pattern();
  // The slides have no velocity
  if(!p || ringsMode() || p->lanes[c.lane].note == slideLane)
    return;
  const Lane& l = p->lanes[c.lane];
  const auto& sel = selection();
  const int row = c.lane - sel.lane0;
  const bool some = sel.valid() && ossia::valid_index(row, sel.steps);
  m_heights.start(
      c.step, std::min(laneLength(*p, l), int(l.params.size())), mods & Qt::AltModifier,
      [&](int i) { return some && ossia::contains(sel.steps[row], i); },
      // A tie which only holds the note before has no velocity of its own
      [&](int i) {
    return writtenNote(*p, l, i) != Note::Rest && struckStep(*p, l, i) == i ? i : -1;
  }, [&](int i) { return stepParams(l, i).velocity; });
}

void View::dragHeights(QPointF pos)
{
  const auto p = pattern();
  const int lane = m_lastPainted.lane;
  if(!p || !ossia::valid_index(lane, p->lanes))
    return;
  if(!std::exchange(m_draggingHeights, true))
  {
    m_painting.reset();
    m_blockEnd = {};
    m_onNote = false;
    m_dragValues.clear();
    for(const auto& sp : p->lanes[lane].params)
      m_dragValues.push_back(sp.velocity);
    m_valuesBefore = m_dragValues;
  }
  auto values = m_valuesBefore;
  m_heights.move(
      m_pressedAt.y() - pos.y(), laneRect(lane).height(), [&](int i, float height) {
    if(ossia::valid_index(i, values))
      values[i] = height;
  });
  if(values == m_dragValues)
    return;
  m_dragValues = std::move(values);
  fieldValuesEdited(lane, int(StepField::Velocity));
  update();
}

std::vector<Note> View::writtenNotes(int lane) const
{
  std::vector<Note> res;
  const auto p = pattern();
  if(!p || !ossia::valid_index(lane, p->lanes))
    return res;
  const Lane& l = p->lanes[lane];
  const int length = laneLength(*p, l);
  res.reserve(length);
  for(int i = 0; i < length; i++)
    res.push_back(writtenNote(*p, l, i));
  return res;
}

Process::BlockEndDrag<Note> View::blockEndAt(QPointF pos) const
{
  using drag = Process::BlockEndDrag<Note>;
  const auto p = pattern();
  const Cell c = cellAt(pos);
  // The accents and the slides have no length.
  if(!p || ringsMode() || c.lane < 0 || isControlLane(p->lanes[c.lane]))
    return {};
  const auto& s = slots(c.lane);
  const auto slot = slotAt(s, pos.x());
  if(slot == s.end() || pos.x() < slot->x1 - drag::grip(slot->x1 - slot->x0))
    return {};
  const drag res{
      .before = writtenNotes(c.lane),
      .lane = c.lane,
      .step = c.step,
      .cell = int(slot - s.begin())};
  return drag::isEnd(res.before, c.step) ? res : drag{};
}

void View::dragBlockEnd(QPointF pos)
{
  const auto p = pattern();
  const auto& s = slots(m_blockEnd.lane);
  if(!p || s.empty() || !ossia::valid_index(m_blockEnd.cell, s))
    return;
  // The edge is between the two steps that are the closest
  const auto& taken = s[m_blockEnd.cell];
  const double x = pos.x() - (taken.x1 - taken.x0) / 2.;
  const auto after = std::ranges::upper_bound(s, x, {}, &StepSlot::x0);
  const auto steps = m_blockEnd.to(int(after - s.begin()) - 1);
  if(!steps)
    return;
  const Lane l = p->lanes[m_blockEnd.lane];
  for(int i = 0; i < int(steps->size()); i++)
    if(ossia::valid_index(i, l.pattern) && l.pattern[i] != (*steps)[i])
      paintStep(m_blockEnd.lane, i, (*steps)[i]);
}

void View::pressButton(int id, Qt::KeyboardModifiers mods)
{
  const int n = std::size(allFields);
  if(id == all_button)
  {
    auto p = pattern();
    std::vector<int> lanes;
    if(p && m_selectedLanes.size() != p->lanes.size())
      for(int i = 0; i < int(p->lanes.size()); i++)
        lanes.push_back(i);
    setSelectedLanes(std::move(lanes));
  }
  else if(id >= field_button)
  {
    const int i = id - field_button;
    if(i < n)
    {
      setField(allFields[i]);
      fieldSelected(int(field()));
    }
    else
    {
      // Shift applies to every lane.
      const int lane = (mods & Qt::ShiftModifier) ? -1 : m_selectedLane;
      if(i == n)
        fieldRandomized(lane, int(field()));
      else
        fieldReset(lane, int(field()));
    }
  }
  else if(id >= solo_button)
    soloToggled(id - solo_button);
  else if(id >= mute_button)
    muteToggled(id - mute_button);
}

const StepSelection& View::selection() const
{
  if(!m_selectionValid)
  {
    m_selection = {};
    auto p = pattern();
    if(p && m_selectionArea.lane0 >= 0)
    {
      m_selection.lane0 = m_selectionArea.lane0;
      for(int lane = m_selectionArea.lane0;
          lane <= m_selectionArea.lane1 && lane < int(p->lanes.size()); lane++)
      {
        // The steps whose middle is in the area, once each.
        std::vector<int> steps;
        for(const StepSlot& sl : slots(lane))
        {
          const double mid = (sl.x0 + sl.x1) / 2.;
          if(mid < m_selectionArea.x0 || mid >= m_selectionArea.x1)
            continue;
          if(std::find(steps.begin(), steps.end(), sl.step) != steps.end())
            break;
          steps.push_back(sl.step);
        }
        m_selection.steps.push_back(std::move(steps));
      }
    }
    m_selectionValid = true;
  }
  return m_selection;
}

void View::setSelectionArea(SelectionArea a)
{
  if(!(a == m_selectionArea))
  {
    m_selectionArea = a;
    m_selectionValid = false;
    if(a.lane0 >= 0)
      m_selectedLanes.clear();
    update();
    selectionChanged();
  }
}

void View::setSelectedLanes(std::vector<int> lanes)
{
  std::sort(lanes.begin(), lanes.end());
  lanes.erase(std::unique(lanes.begin(), lanes.end()), lanes.end());
  if(lanes == m_selectedLanes)
    return;
  m_selectedLanes = std::move(lanes);
  if(!m_selectedLanes.empty())
  {
    m_selectionArea = {};
    m_selectionValid = false;
  }
  update();
  selectionChanged();
}

//! Ctrl adds it to the others, or takes it out.
void View::pickLane(int lane, Qt::KeyboardModifiers mods)
{
  if(mods & Qt::ControlModifier)
    toggleLane(lane);
  else
    setSelectedLanes({lane});
  setSelectedLane(lane);
  laneSelected(lane);
}

void View::toggleLane(int lane)
{
  auto lanes = m_selectedLanes;
  if(auto it = std::find(lanes.begin(), lanes.end(), lane); it != lanes.end())
    lanes.erase(it);
  else
    lanes.push_back(lane);
  setSelectedLanes(std::move(lanes));
}

bool View::clearSelection()
{
  const bool selected = selection().valid() || !selectedLanes().empty();
  setSelectionArea({});
  setSelectedLanes({});
  return selected;
}

//! Over the lane headers, on the row of the step numbers.
QRectF View::allButtonRect() const noexcept
{
  if(!m_advanced || ringsMode() || !laneButtons())
    return {};
  return {pad, 1., headerWidth() - 2. * pad, numbers_height - 3.};
}

void View::selectAll()
{
  if(auto p = pattern(); p && !p->lanes.empty())
    setSelectionArea({0, int(p->lanes.size()) - 1, headerWidth(), width()});
}

//! The lanes from the anchor's to the one at `pos`, over the steps between
//! theirs: the same stretch of time in every lane.
void View::selectOver(QPointF pos)
{
  const auto under = [this](QPointF pt) -> std::optional<std::pair<int, StepSlot>> {
    const Cell c = cellAt(pt);
    if(c.lane < 0)
      return std::nullopt;
    const auto& s = slots(c.lane);
    auto it = std::find_if(s.begin(), s.end(), [&](const StepSlot& sl) {
      return pt.x() >= sl.x0 && pt.x() < sl.x1;
    });
    if(it == s.end())
      return std::nullopt;
    return std::make_pair(c.lane, *it);
  };
  const auto a = under(m_selectAnchor);
  const auto b = under(pos);
  if(!a || !b)
    return;
  setSelectionArea(
      {std::min(a->first, b->first), std::max(a->first, b->first),
       std::min(a->second.x0, b->second.x0), std::max(a->second.x1, b->second.x1)});
}

View::PasteTarget View::pasteTarget(int lanes) const
{
  PasteTarget t;
  double x = headerWidth();
  if(m_hover.lane >= 0)
  {
    t.lane = m_hover.lane;
    x = m_hoverX;
  }
  else if(m_selectionArea.lane0 >= 0)
  {
    t.lane = m_selectionArea.lane0;
    x = m_selectionArea.x0;
  }
  else
  {
    t.lane = std::max(0, m_selectedLane);
  }

  // Each lane from its step at the same time as the target's.
  for(int r = 0; r < lanes; r++)
  {
    int step = -1;
    for(const StepSlot& sl : slots(t.lane + r))
    {
      if(sl.x1 > x + 0.5)
      {
        step = sl.step;
        break;
      }
    }
    t.starts.push_back(step);
  }
  return t;
}

void View::setSelectMode(bool b)
{
  m_selectMode = b;
}

void View::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  const auto way = [&] {
    return Process::StepHeightDrag::way(event->pos() - m_pressedAt);
  };
  if(m_valueDrag)
  {
    const auto& d = *m_valueDrag;
    const int v = d.start + int(std::round((d.y - event->pos().y()) / 6.));
    laneValueEdited(
        d.lane, d.which,
        std::clamp(v, 1, d.which == 0 ? Pattern::maxLength : Pattern::maxDivision));
  }
  else if(m_editingField)
    editFieldAt(event->pos());
  else if(m_fieldDrag)
    dragField(event->pos());
  else if(m_draggingHeights)
    dragHeights(event->pos());
  else if((m_onNote || (m_blockEnd && !m_blockEnd.moved && m_heights)) && way() == Process::StepHeightDrag::Way::Vertical)
    dragHeights(event->pos());
  else if(m_blockEnd)
    dragBlockEnd(event->pos());
  else if(m_onNote)
  {
    if(way() == Process::StepHeightDrag::Way::Unknown)
      return;
    m_onNote = false;
    clearSelection();
    paintStep(m_lastPainted.lane, m_lastPainted.step, *m_painting);
    paintAt(event->pos());
  }
  else if(m_painting)
    paintAt(event->pos());
  else if(m_selecting)
    selectOver(event->pos());
}

void View::paintAt(QPointF pos)
{
  const auto paint = [this](QPointF on) {
    const Cell c = cellAt(on);
    if(c.lane < 0 || (c.lane == m_lastPainted.lane && c.step == m_lastPainted.step))
      return;
    m_lastPainted = c;
    paintStep(c.lane, c.step, *m_painting);
  };
  const QPointF from = std::exchange(m_paintedTo, pos);
  if(!ringsMode())
    return Process::alongDrag(from, pos, paint);

  // Around the center, the short way: a straight line would cross the rings
  // which are inside
  const QPointF center = ringCenter();
  const auto polar = [&](QPointF p) {
    const QPointF d = p - center;
    return std::pair{std::hypot(d.x(), d.y()), std::atan2(d.y(), d.x())};
  };
  const auto [r0, a0] = polar(from);
  const auto [r1, a1] = polar(pos);
  const double turn = std::remainder(a1 - a0, 2. * M_PI);
  const double arc = std::max(r0, r1);
  Process::alongDrag({0., r0}, {turn * arc, r1}, [&, a0 = a0](QPointF p) {
    const double a = a0 + (arc > 0. ? p.x() / arc : 0.);
    paint(center + p.y() * QPointF{std::cos(a), std::sin(a)});
  });
}

void View::editFieldAt(QPointF pos)
{
  const QRectF area = barsRect();
  const QPointF from = std::exchange(m_paintedTo, pos);
  if(area.height() <= 0.)
    return;
  const auto range = fieldRange(field());
  Process::alongBars(
      from, pos, [this](QPointF on) { return fieldStepAt(on); },
      [&](int step, QPointF on) {
    const double t = std::clamp((area.bottom() - on.y()) / area.height(), 0., 1.);
    fieldEdited(
        m_selectedLane, step, int(field()),
        float(range.min + t * (range.max - range.min)));
  });
}

//! Shift moves every bar by the same amount; Alt picks a random state and
//! blends towards it the further the mouse goes. Both act on the selected
//! steps of the lane when it has some, on all its steps otherwise.
void View::startFieldDrag(QPointF pos, Qt::KeyboardModifiers mods)
{
  auto p = pattern();
  if(!p || !ossia::valid_index(m_selectedLane, p->lanes))
    return;
  const Lane& l = p->lanes[m_selectedLane];
  std::vector<float> base(l.params.size());
  for(std::size_t i = 0; i < l.params.size(); i++)
    base[i] = stepField(l.params[i], field());

  std::mt19937 rng{std::random_device{}()};
  std::vector<float> target(l.params.size());
  for(auto& v : target)
    v = anyFieldValue(field(), rng);

  m_fieldDrag.start(
      (mods & Qt::ShiftModifier) ? score::BarsDrag::Kind::Offset
                                 : score::BarsDrag::Kind::Random,
      pos, std::move(base), std::move(target), editedSteps());
}

std::vector<int> View::editedSteps() const
{
  const auto p = pattern();
  if(!p || !ossia::valid_index(m_selectedLane, p->lanes))
    return {};
  const auto& sel = selection();
  if(sel.valid() && ossia::valid_index(m_selectedLane - sel.lane0, sel.steps)
     && !sel.steps[m_selectedLane - sel.lane0].empty())
    return sel.steps[m_selectedLane - sel.lane0];
  const Lane& l = p->lanes[m_selectedLane];
  std::vector<int> steps(std::min<int>(laneLength(*p, l), l.params.size()));
  std::iota(steps.begin(), steps.end(), 0);
  return steps;
}

void View::dragField(QPointF pos)
{
  const QRectF area = barsRect();
  if(area.height() <= 0.)
    return;
  const auto range = fieldRange(field());
  m_dragValues = m_fieldDrag.values(pos, area.height(), range.min, range.max);
  fieldValuesEdited(m_selectedLane, int(field()));
}

//! On a lane's steps or rate: back to following the pattern.
void View::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event)
{
  if(hasPatternRow() && m_patterns->boundingRect().contains(event->pos()))
    return mousePressEvent(event);
  const int b = buttonAt(event->pos());
  if(b >= steps_button && event->button() == Qt::LeftButton)
  {
    event->accept();
    laneValueEdited(b % 1000, b < rate_button ? 0 : 1, 0);
    laneValueEditFinished();
    return;
  }
  LayerView::mouseDoubleClickEvent(event);
}

void View::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  released(event->pos());
  endPainting();
}

void View::finishEdit()
{
  if(!m_valueDrag && !m_editingField && !m_fieldDrag && !m_draggingHeights
     && !m_painting)
    return;
  if(std::exchange(m_onNote, false) || (m_blockEnd && !m_blockEnd.moved))
  {
    m_blockEnd = {};
    m_painting.reset();
  }
  endPainting();
}

void View::endPainting()
{
  m_selecting = false;
  if(m_valueDrag)
  {
    m_valueDrag.reset();
    laneValueEditFinished();
    update();
  }
  if(m_editingField || m_fieldDrag)
  {
    m_editingField = false;
    m_fieldDrag.stop();
    fieldEditFinished();
  }
  if(std::exchange(m_draggingHeights, false))
  {
    if(m_dragValues == m_valuesBefore)
      paintCancelled();
    else
      fieldEditFinished();
    m_lastPainted = {};
    update();
  }
  if(m_painting)
  {
    const auto end = std::exchange(m_blockEnd, {});
    if(std::exchange(m_onNote, false) || (end && !end.moved))
    {
      clearSelection();
      paintStep(m_lastPainted.lane, m_lastPainted.step, *m_painting);
    }
    m_painting.reset();
    m_lastPainted = {};
    if(end && end.moved && writtenNotes(end.lane) == end.before)
      paintCancelled();
    else
      paintFinished();
  }
  m_held.reset();
}

//! A button-less move makes the scene drop the grab without any release: the
//! painting has to end there too, or the next press would extend it.
bool View::isKey(const QKeyEvent& event) const noexcept
{
  const auto mods = event.modifiers() & ~Qt::KeypadModifier;
  return (event.key() == Qt::Key_D && mods == Qt::ControlModifier)
         || (m_advanced && event.key() == Qt::Key_F2 && !mods && rename);
}

void View::keyPressEvent(QKeyEvent* event)
{
  event->setAccepted(isKey(*event));
  if(!event->isAccepted() || m_held)
    return;
  if(event->key() == Qt::Key_F2)
    rename();
  else
    duplicateAsked();
}

bool View::sceneEvent(QEvent* event)
{
  if(event->type() == QEvent::ShortcutOverride
     && isKey(static_cast<const QKeyEvent&>(*event)))
  {
    event->accept();
    return true;
  }
  if(event->type() == QEvent::UngrabMouse)
  {
    // It was no click
    if(std::exchange(m_onNote, false))
      m_painting.reset();
    endPainting();
  }
  return LayerView::sceneEvent(event);
}

//! A scene event filter only takes when both items are in the same scene.
QVariant View::itemChange(GraphicsItemChange change, const QVariant& value)
{
  if(change == ItemSceneHasChanged && scene())
    for(auto l : m_lanes)
      l->installSceneEventFilter(this);
  return LayerView::itemChange(change, value);
}

//! The lane names are note choosers: pressing one also selects its lane.
bool View::sceneEventFilter(QGraphicsItem* watched, QEvent* event)
{
  // An accent or a slide lane has no note to choose.
  switch(event->type())
  {
    case QEvent::GraphicsSceneMouseMove:
    case QEvent::GraphicsSceneMouseDoubleClick:
    case QEvent::GraphicsSceneWheel:
      if(auto p = pattern())
        if(auto it = std::find(m_lanes.begin(), m_lanes.end(), watched);
           it != m_lanes.end())
          if(const int lane = int(it - m_lanes.begin());
             ossia::valid_index(lane, p->lanes) && isControlLane(p->lanes[lane]))
            return true;
      break;
    default:
      break;
  }
  if(event->type() == QEvent::GraphicsSceneMousePress)
  {
    auto it = std::find(m_lanes.begin(), m_lanes.end(), watched);
    if(it != m_lanes.end())
    {
      const int lane = int(it - m_lanes.begin());
      const auto& ev = static_cast<const QGraphicsSceneMouseEvent&>(*event);
      pressed(mapFromScene(ev.scenePos()));
      if(ev.button() != Qt::LeftButton)
        return false;
      pickLane(lane, ev.modifiers());
      // Ctrl picks the lane rather than its note.
      if(ev.modifiers() & Qt::ControlModifier)
        return true;
    }
  }
  return false;
}

void View::hoverMoveEvent(QGraphicsSceneHoverEvent* event)
{
  const auto tab
      = hasPatternRow() ? m_patterns->hit(event->pos()) : Scenario::PatternRow::Hit{};
  if(std::exchange(m_hoverTab, tab) != tab)
  {
    const auto text = m_patterns->toolTip(tab);
    setToolTip(text.isEmpty() ? help() : text);
    update();
  }
  const Cell c = cellAt(event->pos());
  const int b = buttonAt(event->pos());
  const bool resize
      = !m_selectMode
        && !(event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier))
        && blockEndAt(event->pos());
  if(std::exchange(m_resizeCursor, resize) != resize)
  {
    if(resize)
      setCursor(score::Skin::instance().cursor(Qt::SizeHorCursor));
    else
      unsetCursor();
  }
  if(c.lane >= 0)
    for(const StepSlot& sl : slots(c.lane))
      if(event->pos().x() >= sl.x0 && event->pos().x() < sl.x1)
        m_hoverX = sl.x0;
  if(c.lane != m_hover.lane || c.step != m_hover.step || b != m_hoverButton)
  {
    m_hover = c;
    m_hoverButton = b;
    update();
  }
}

void View::hoverLeaveEvent(QGraphicsSceneHoverEvent* event)
{
  LayerView::hoverLeaveEvent(event);
  unsetCursor();
  m_resizeCursor = false;
  const bool tab = std::exchange(m_hoverTab, {}) != Scenario::PatternRow::Hit{};
  if(tab)
    setToolTip(help());
  if(tab || m_hover.lane >= 0 || m_hoverButton >= 0)
  {
    m_hover = {};
    m_hoverButton = -1;
    update();
  }
}

void View::contextMenuEvent(QGraphicsSceneContextMenuEvent* event)
{
  if(m_swallowContextMenu)
  {
    m_swallowContextMenu = false;
    event->accept();
    return;
  }
  // The press asked for focus through a queued connection, and the menu only
  // opens on the focused layer: ask once the focus is through. The press also
  // grabbed the mouse, which the menu needs to highlight what it hovers.
  event->accept();
  endPainting();
  if(scene() && scene()->mouseGrabberItem() == this)
    ungrabMouse();
  QTimer::singleShot(
      0, this, [this, screen = event->screenPos(), scene = event->scenePos()] {
    askContextMenu(screen, scene);
  });
}

void View::dragEnterEvent(QGraphicsSceneDragDropEvent* event)
{
  if(acceptsDrop(*event->mimeData()))
    event->accept();
  else
    Process::LayerView::dragEnterEvent(event);
}

void View::dropEvent(QGraphicsSceneDragDropEvent* event)
{
  dropReceived(event->pos(), *event->mimeData());
  event->accept();
}
}
