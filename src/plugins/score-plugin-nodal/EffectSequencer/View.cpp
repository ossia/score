#include "View.hpp"

#include <Process/Dataflow/PortType.hpp>
#include <Process/NodeStateButton.hpp>
#include <Process/ProcessMimeSerialization.hpp>
#include <Process/Style/GridStyle.hpp>
#include <Process/Style/Signals.hpp>
#include <Process/TextEditor.hpp>


#include <score/document/DocumentInterface.hpp>
#include <score/graphics/TextInBox.hpp>
#include <score/graphics/widgets/PixmapIconItem.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/network/value/value_conversion.hpp>
#include <ossia/detail/math.hpp>

#include <QCursor>
#include <QFontMetricsF>
#include <QGraphicsSceneDragDropEvent>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsSceneWheelEvent>
#include <QKeyEvent>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>

#include <wobjectimpl.h>
W_OBJECT_IMPL(EffectSequencer::View)

namespace EffectSequencer
{
namespace
{
constexpr double settings_height = 21.;
constexpr double min_row = 20.;
//! From this height on, what a lane has of its own goes under its name.
constexpr double two_lines_row = 37.;
constexpr double max_row = 44.;
constexpr double new_lane_height = 20.;
//! Of the lane of what remains of the input, with the line under it
constexpr double dry_height = 24.;
constexpr double dry_margin = 2.;
constexpr double button = 15.;
//! The accent of the selected lane, then some room
constexpr double header_pad = 6.;
constexpr double min_header = 84.;
//! With what the lane hears and gives next to its name
constexpr double signals_header = 116.;
constexpr double max_header = 150.;
//! Where the names of the values of the steps fit
constexpr double values_header = 180.;
//! From this height on, a lane shows what it hears and gives.
constexpr double signals_row = 32.;
//! The steps of the pattern, its rate, the routing.
constexpr double settings_width = 60. + 42. + 54.;
constexpr double toggle_width = 46.;
//! From this height of the lanes on, the mixer has two rows for each.
constexpr double two_rows_mixer = 40.;
//! Of its controls
constexpr double wide_control = 92.;
constexpr double narrow_control = 58.;
constexpr double mixer_pad = 4.;
constexpr double min_steps_width = 80.;
constexpr double level_height = 4.;
//! Under it, the names of the lanes are alone in their headers.
constexpr double narrow = 440.;
constexpr double length_width = 22.;
constexpr double rate_width = 30.;
constexpr double field_height = 17.;
//! Beside the text of a field's button
constexpr double label_pad = 2.;
//! With the same margin all around its buttons, and a gap under it
constexpr double strip_pad = 2.;
constexpr double strip_height = 4. * field_height + 2. * strip_pad + 2.;
//! Over the bars, for their values: on the line of the first buttons
constexpr double bar_value_height = strip_pad + field_height - 2.;
constexpr double min_step = 2.;
constexpr double max_step = 56.;

using Process::mix;

const Process::GridStyle& style()
{
  return Process::GridStyle::instance();
}
const score::Skin& skin() noexcept
{
  return score::Skin::instance();
}
const QColor& color(const score::BrushSet& b)
{
  return b.brush.color();
}

using Process::StepField;
//! Two columns, three rows, with the random spread beside what it spreads.
struct FieldButton
{
  StepField field;
  int8_t column;
  int8_t row;
  //! 0: alone, 1: with a random spread, 2: a random spread
  int8_t kind;
};
constexpr std::array<FieldButton, 9> fields{{
    {StepField::Velocity, 0, 0, 1}, {StepField::VelocityRandom, 0, 0, 2},
    {StepField::Offset, 0, 1, 1},   {StepField::OffsetRandom, 0, 1, 2},
    {StepField::Gate, 0, 2, 1},     {StepField::GateRandom, 0, 2, 2},
    {StepField::Chance, 1, 0, 0},   {StepField::Ratchet, 1, 1, 0},
    {StepField::Pace, 1, 2, 0}}};

//! A tie goes on as loud as its block started, and plays if it does.
int fieldStep(const Pattern& p, const Process::StepLane& l, int step, StepField f)
{
  if(f == StepField::Velocity || f == StepField::VelocityRandom || f == StepField::Chance)
    if(const int s = blockStart(p, l, step); s >= 0)
      return s;
  return step;
}

//! The hits of a step that lasts all of its time would not be told apart.
void setField(Process::StepTrig& t, StepField f, float v)
{
  const bool ratchets = t.ratchet > 1;
  setStepField(t, f, v);
  if(f != StepField::Ratchet || ratchets == (t.ratchet > 1))
    return;
  if(!ratchets && t.gate == 1.f)
    t.gate = 0.5f;
  else if(ratchets && t.gate == 0.5f)
    t.gate = 1.f;
}

std::mt19937& rng()
{
  static std::mt19937 gen{std::random_device{}()};
  return gen;
}
}

View::View(const Model& model, QGraphicsItem* parent)
    : LayerView{parent}
    , m_model{model}
    , m_open{*this, [this] { return title(); }, [this] {
      if(ossia::valid_index(m_hover.index, m_model.lanes()))
        actions.open(m_model.lanes()[m_hover.index].id);
    }}
{
  setAcceptHoverEvents(true);
  if(model.lane(model.shownLane()))
    m_selected = model.shownLane();
  else if(!model.lanes().empty())
    m_selected = model.lanes().front().id;

  m_patterns = new Scenario::PatternRow{*model.patternSelect, this};
  m_patterns->setShown(model.shownPattern());
  m_patterns->setPlaying(model.playing().pattern, model.playing().pending);
  connect(m_patterns, &Scenario::PatternRow::changed, this, [this] {
    update(m_patterns->boundingRect());
  });
  updateLayout();
  const auto redraw = [this] { update(); };
  con(model, &Model::patternsChanged, this, [this] {
    m_patterns->setShown(m_model.shownPattern());
    relayout();
    followHelp();
  });
  con(model, &Model::shownPatternChanged, this, [this] {
    m_patterns->setShown(m_model.shownPattern());
    relayout();
  });
  con(model, &Model::routingChanged, this, [this] {
    findDry();
    update();
    followHelp();
  });
  con(*model.inputLevel, &Process::ControlInlet::valueChanged, this, [this] {
    findDry();
    update();
  });
  con(model, &Model::playingChanged, this, &View::updatePlaying);
  con(model, &Model::lanesChanged, this, [this] {
    updateLayout();
    if(!m_model.lane(m_selected))
      selectLane(m_model.lanes().empty() ? 0 : m_model.lanes().front().id);
    m_selection = {};
    update();
    followHelp();
  });
  model.shownLaneChanged.connect<&View::selectLane>(this);
  con(model, &Model::signalsChanged, this, &View::relayout);
  con(skin(), &score::Skin::changed, this, redraw);
}

View::~View() = default;

double View::dryTop() const noexcept
{
  return Scenario::PatternRow::Height + (isCompact() ? 0. : settings_height);
}

double View::lanesTop() const noexcept
{
  return dryTop() + dry_height;
}

double View::valuesTop() const noexcept
{
  return lanesBottom() + new_lane_height;
}

int View::selectedIndex() const noexcept
{
  const auto it
      = ossia::find_if(m_model.lanes(), [&](auto& l) { return l.id == m_selected; });
  return it != m_model.lanes().end() ? int(it - m_model.lanes().begin()) : -1;
}

StepField View::fieldAt(int index) noexcept
{
  return ossia::valid_index(index, fields) ? fields[index].field : StepField::Velocity;
}

void View::setField(StepField f)
{
  if(std::exchange(m_field, f) != f)
    update();
}

void View::showValues(bool b)
{
  if(std::exchange(m_showsValues, b) != b)
  {
    updateLayout();
    gridHeightChanged();
    update();
  }
}

bool View::mixerHasTwoRows() const noexcept
{
  return rowHeight() >= two_rows_mixer;
}

double View::mixerWidth() const noexcept
{
  return mixer_pad + (mixerHasTwoRows() ? 2. * wide_control : 4. * narrow_control);
}

void View::showMixer(bool b)
{
  if(std::exchange(m_showsMixer, b) != b)
    relayout();
}

std::optional<Process::Level> View::levelOf(Part part) noexcept
{
  switch(part)
  {
    case Part::Mix:
      return Process::Level::Mix;
    case Part::Pan:
      return Process::Level::Pan;
    case Part::Volume:
      return Process::Level::Volume;
    default:
      return std::nullopt;
  }
}

static float& levelOf(Lane& l, Process::Level level) noexcept
{
  return level == Process::Level::Mix   ? l.mix
         : level == Process::Level::Pan ? l.pan
                                        : l.volume;
}

double View::levelIn(int lane, Process::Level level) const noexcept
{
  auto l = m_model.lanes()[lane];
  return EffectSequencer::levelOf(l, level);
}

void View::setLevel(int lane, Process::Level level, double value)
{
  if(!ossia::valid_index(lane, m_model.lanes()) || levelIn(lane, level) == float(value))
    return;
  auto lanes = m_model.lanes();
  EffectSequencer::levelOf(lanes[lane], level) = float(value);
  m_edited = true;
  actions.editLanes(std::move(lanes));
  setToolTip(Process::levelHelp(level, value));
}

void View::enterLevel(int lane, Process::Level level, double value)
{
  setLevel(lane, level, value);
  if(std::exchange(m_edited, false))
    actions.editFinished();
}

void View::clearSelection()
{
  if(std::exchange(m_selection, {}))
    update();
}

const std::vector<Scenario::PatternTab>& View::patternTabs() const noexcept
{
  return m_patterns->tabs();
}

bool View::selectAll()
{
  const int lanes = int(m_model.lanes().size());
  m_selection = lanes > 0 ? Selection{0., m_layout.span, 0, lanes - 1} : Selection{};
  m_patternPicked = false;
  update();
  return lanes > 0;
}

void View::cancelGesture()
{
  if(std::exchange(m_drag, Drag::None) == Drag::Select)
    m_selection = {};
  m_bars.stop();
  m_pressed = {};
  m_dropAt = -1;
  if(std::exchange(m_edited, false))
    actions.editCancelled();
  m_held.reset();
  update();
}

void View::finishGesture()
{
  m_drag = Drag::None;
  m_bars.stop();
  m_pressed = {};
  m_dropAt = -1;
  if(std::exchange(m_edited, false))
    actions.editFinished();
  m_held.reset();
  update();
}

void View::editName(Hit h, const QString& name, std::function<void(QString)> done)
{
  if(h.part == Part::Name)
    showLane(h.index);
  const auto r = rect(h);
  if(h.part != Part::Name)
    return m_patterns->typeName(*this, h.index, std::move(done));
  Process::EditedText look;
  look.drawnByItem = true;
  m_editor = Process::editText(*this, r, name, std::move(done), look);
  m_typedLane = m_model.lanes()[h.index].id;
}

void View::selectLane(int32_t id)
{
  if(std::exchange(m_selected, id) != id)
  {
    showLane(selectedIndex());
    laneSelected(id);
    update();
  }
  m_model.setShownLane(id);
}

void View::setSignature(ossia::time_signature sig)
{
  if(std::exchange(m_signature, sig) != sig)
    update();
}

void View::setBottom(double h)
{
  if(std::exchange(m_bottom, h) != h)
    relayout();
}

double View::minimumGridHeight() const noexcept
{
  return lanesTop() + two_lines_row * std::max<double>(m_model.lanes().size(), 1)
         + new_lane_height + (m_showsValues ? strip_height : 0.);
}

void View::updateLayout()
{
  const int n = int(m_model.lanes().size());
  const double room = height() - m_bottom - lanesTop() - new_lane_height
                      - (m_showsValues ? strip_height : 0.);
  auto& l = m_layout;
  l.row = std::clamp(std::floor(room / std::max(n, 1)), min_row, max_row);
  l.shown = std::clamp(int(room / l.row), std::min(n, 1), n);
  l.twoLines = l.row >= two_lines_row;
  l.nameX = header_pad + button + 6.;
  l.header = std::clamp(
      std::floor(width() / 5.), width() < narrow ? min_header : signals_header, max_header);
  if(m_showsValues)
    l.header = std::max(l.header, values_header);
  l.names = l.header;
  l.nameWidth = l.names - l.nameX - 6.;
  if(has(Part::Mixer) && m_showsMixer)
    l.header += mixerWidth();

  // As in the pattern sequencer
  std::vector<Process::StepLoop> loops;
  loops.reserve(std::max(n, 1));
  for(int i = 0; i < n; i++)
    loops.push_back(loopOf(i));
  const Process::StepLoop pattern{m_model.pattern().length, m_model.pattern().division};
  if(loops.empty())
    loops.push_back(pattern);
  l.span = pattern.duration();
  for(const auto& loop : loops)
    l.span = std::max(l.span, loop.duration());
  const double steps = std::max(width() - l.header, 0.);
  l.aligned = Process::linesUp(loops, l.span, steps, Process::min_aligned_step);
  double shortest = l.span;
  for(const auto& loop : loops)
    shortest = std::min(shortest, l.aligned ? loop.unit() : l.span / loop.length);
  l.quarter = std::clamp(steps / l.span, min_step / shortest, max_step / shortest);
  if(const int selected = selectedIndex(); m_keepsSelected && selected >= 0)
    m_first = std::clamp(m_first, selected - l.shown + 1, selected);
  m_first = std::clamp(m_first, 0, n - l.shown);
  m_patterns->setGeometry(0., width());
  findDry();
}

//! Those of a step, as it is drawn: f(from, to), in quarters.
template <typename F>
static void eachSpan(const Process::StepTrig& trig, double from, double unit, F f)
{
  const double at = from + trig.offset * unit;
  if(!Process::eachHit(trig, at, at + unit, 0.01 * unit, f))
    f(at, at + unit * std::clamp(trig.gate, 0.05f, 1.f));
}

//! Of the sound if there is any in it, else of the images, else of what comes first.
std::optional<std::size_t> View::dryKind() const noexcept
{
  uint8_t hears = 0;
  for(int i = 0; i < std::ssize(m_model.lanes()); i++)
    hears |= m_model.signals(i).hears;
  for(const auto type : {Process::PortType::Audio, Process::PortType::Texture})
    if(const auto kind = Process::signalIndex(type); hears >> kind & 1)
      return kind;
  if(hears == 0)
    return std::nullopt;
  return std::size_t(std::countr_zero(hears));
}

void View::findDry()
{
  // As the engine has it: where a lane that takes the input is on, what its mix
  // lets through; elsewhere, the level of the input.
  struct Edge
  {
    double at{};
    int lane{};
    //! How much of the input it takes, 0 at its end
    float takes{};
  };
  m_dry.clear();
  const auto& p = m_model.pattern();
  const auto& lanes = m_model.lanes();
  const double span = m_layout.span;
  std::vector<Edge> edges;
  if(const auto kind = dryKind())
  {
    const auto type = Process::signalTypes[*kind];
    const bool mixes
        = type == Process::PortType::Audio || type == Process::PortType::Texture;
    for(int i = 0; i < std::ssize(lanes); i++)
    {
      const auto steps = p.find(lanes[i].id);
      const auto s = m_model.signals(i);
      if(!steps || !m_model.graph(lanes[i])
         || !EffectSequencer::isEnabled(lanes, lanes[i])
         // A value cannot be added: it replaces
         || !((type == Process::PortType::Message ? s.gives : s.hears & s.gives) >> *kind & 1))
        continue;
      const auto loop = loopOf(i);
      for(int k = 0; k < loop.stepsIn(span); k++)
      {
        const int n = k % loop.length;
        const int block = stepState(p, *steps, n) != Process::StepState::Off
                              ? blockStart(p, *steps, n)
                              : -1;
        if(block < 0)
          continue;
        const float on = mixes ? steps->trigs[block].velocity : 1.f;
        eachSpan(
            steps->trigs[n], k * loop.unit(), loop.unit(), [&](double from, double to) {
          from = std::clamp(from, 0., span);
          to = std::clamp(to, 0., span);
          if(to - from > 1e-6)
          {
            edges.push_back({from, i, on});
            edges.push_back({to, i, -1.f});
          }
        });
      }
    }
  }
  std::ranges::stable_sort(edges, {}, [](const Edge& e) {
    return std::pair{std::llround(e.at * 1e6), e.takes >= 0.f};
  });

  std::vector<std::pair<int, float>> on(lanes.size());
  const double level = inputLevel();
  const bool series = m_model.routing() == Routing::Series;
  const auto remains = [&] {
    double res = series ? 1. : 0.;
    bool any = false;
    for(std::size_t i = 0; i < on.size(); i++)
    {
      const auto [count, takes] = on[i];
      if(count == 0)
        continue;
      any = true;
      const double mix = lanes[i].mix;
      if(series)
        res *= 1. - takes * mix;
      else
        res += takes * (1. - mix);
    }
    return any ? std::min(res, 1.) : level;
  };
  const auto add = [&](double from, double to) {
    if(to - from < 1e-6)
      return;
    const double height = remains();
    if(!m_dry.empty() && std::abs(m_dry.back().height - height) < 1e-6)
      m_dry.back().to = to;
    else
      m_dry.push_back({from, to, height});
  };
  double at = 0.;
  for(const auto& e : edges)
  {
    add(at, e.at);
    at = std::max(at, e.at);
    auto& [count, takes] = on[e.lane];
    if(e.takes < 0.f)
      count--;
    else
    {
      count++;
      takes = e.takes;
    }
  }
  add(at, span);
}

double View::dryAt(double time) const noexcept
{
  const auto it = std::ranges::upper_bound(m_dry, time, {}, &Dry::to);
  return it != m_dry.end() ? it->height : 0.;
}

void View::relayout()
{
  updateLayout();
  update();
}

void View::heightChanged(qreal)
{
  updateLayout();
}

void View::widthChanged(qreal)
{
  updateLayout();
}

double View::laneTop(int lane) const noexcept
{
  return lanesTop() + rowHeight() * (lane - m_first);
}

double View::lanesBottom() const noexcept
{
  return lanesTop() + rowHeight() * m_layout.shown;
}

void View::scrollTo(int lane)
{
  m_keepsSelected = false;
  lane = std::clamp(lane, 0, int(m_model.lanes().size()) - m_layout.shown);
  if(std::exchange(m_first, lane) != lane)
    update();
}

void View::showLane(int lane)
{
  if(lane < 0)
    return;
  scrollTo(std::clamp(m_first, lane - m_layout.shown + 1, lane));
  m_keepsSelected = m_alone && lane == selectedIndex();
}

void View::setAlone()
{
  m_alone = m_keepsSelected = true;
  showValues(true);
  relayout();
}

void View::scrollUnder(QPointF pos)
{
  if(pos.y() < lanesTop())
    scrollTo(m_first - 1);
  else if(pos.y() > lanesBottom())
    scrollTo(m_first + 1);
}

double View::rowGap() const noexcept
{
  return std::clamp(std::round(rowHeight() * 0.12), 1., 4.);
}

double View::gridBottom() const noexcept
{
  return valuesTop() + (m_showsValues ? strip_height : 0.);
}

bool View::has(Part part, int lane) const noexcept
{
  switch(part)
  {
    case Part::Length:
    case Part::Rate:
    case Part::Routing:
    case Part::Values:
      return !isCompact();
    case Part::Mixer:
      return !isCompact()
             && width() - m_layout.names - mixerWidth() >= min_steps_width;
    case Part::Mix:
    case Part::Pan:
    case Part::Volume:
      return m_showsMixer && has(Part::Mixer)
             && hasLevel(m_model.signals(lane), *levelOf(part));
    case Part::Cut:
      return m_showsMixer && has(Part::Mixer) && hasCut(m_model.signals(lane))
             && (!ossia::valid_index(lane, m_model.lanes())
                 || m_model.lanes()[lane].plays == Plays::WithScore);
    case Part::Solo:
      return ossia::valid_index(lane, m_model.lanes()) && m_model.lanes()[lane].solo;
    case Part::LaneLength:
    case Part::LaneRate: {
      if(!twoLines() || !ossia::valid_index(lane, m_model.lanes()))
        return false;
      const auto l = m_model.pattern().find(m_model.lanes()[lane].id);
      return l && (l->length > 0 || l->division > 0);
    }
    default:
      return true;
  }
}

int View::laneAt(double y) const noexcept
{
  return m_first + int(std::floor((y - lanesTop()) / rowHeight()));
}

Process::StepLoop View::loopOf(int lane) const noexcept
{
  const auto& p = m_model.pattern();
  const auto l = ossia::valid_index(lane, m_model.lanes())
                     ? p.find(m_model.lanes()[lane].id)
                     : nullptr;
  return l ? Process::StepLoop{laneLength(p, *l), laneDivision(p, *l)}
           : Process::StepLoop{p.length, p.division};
}

View::Cells View::cellsOf(int lane) const noexcept
{
  const auto loop = loopOf(lane);
  const double unit = m_layout.aligned ? loop.unit() : m_layout.span / loop.length;
  return {
      .unit = unit,
      .width = unit * m_layout.quarter,
      .length = loop.length,
      .shown = m_layout.aligned ? loop.stepsIn(m_layout.span) : loop.length,
      .beats = Process::StepBeats::of(
          loop.division, m_signature.upper, m_signature.lower)};
}

int View::cellAt(double x, const Cells& c) const noexcept
{
  return int(std::floor((x - headerWidth()) / c.width));
}

QRectF
View::cellRect(int cell, const Cells& c, double top, double height) const noexcept
{
  const double x = headerWidth() + cell * c.width;
  // The last repeat can be cut by the end of the longest loop
  const double end = headerWidth() + m_layout.span * m_layout.quarter;
  return {x, top, cell + 1 == c.shown ? end - x : c.width, height};
}

View::StepRange View::selectedSteps(int lane) const noexcept
{
  if(!m_selection || lane < m_selection.lane0 || lane > m_selection.lane1)
    return {};
  const auto c = cellsOf(lane);
  const auto cell = [&](double time) {
    return std::clamp(int(std::ceil(time / c.unit - 0.5 - 1e-6)), 0, c.shown);
  };
  const int from = cell(m_selection.from);
  const int count = std::min(cell(m_selection.to) - from, c.length);
  return count > 0 ? StepRange{from % c.length, count} : StepRange{};
}

double View::timeOf(int lane, int step) const noexcept
{
  return step * cellsOf(lane).unit;
}

int View::stepAt(int lane, double time) const noexcept
{
  const auto c = cellsOf(lane);
  return std::clamp(int(std::floor(time / c.unit + 1e-6)), 0, c.shown - 1) % c.length;
}

int View::playedCell(int lane) const noexcept
{
  const auto& playing = m_model.playing();
  if(!ossia::valid_index(lane, playing.lanes) || playing.pattern != m_model.shownPattern()
     || playing.lanes[lane].step < 0)
    return -1;
  return Process::playedCell(
      playing.lanes[lane].step, loopOf(lane), m_layout.aligned ? m_layout.span : 0.);
}

void View::updatePlaying()
{
  const auto& playing = m_model.playing();
  m_patterns->setPlaying(playing.pattern, playing.pending);

  const auto& p = m_model.pattern();
  m_lit.resize(m_model.lanes().size());
  for(int i = 0; i < std::ssize(m_lit); i++)
  {
    const int step = playedCell(i);
    const Lit now{step, step >= 0 && playing.lanes[i].on};
    const auto before = std::exchange(m_lit[i], now);
    if(now == before || i < m_first || i >= m_first + m_layout.shown)
      continue;
    // The step, and the whole block when it is lit
    const auto l = p.find(m_model.lanes()[i].id);
    const auto c = cellsOf(i);
    for(const auto& lit : {before, now})
    {
      if(lit.step < 0)
        continue;
      const int step = lit.step % c.length;
      const int block = l && lit.on ? blockStart(p, *l, step) : -1;
      auto r = rect({Part::Step, i, block >= 0 ? lit.step - step + block : lit.step});
      if(block >= 0)
        r.setWidth(blockLength(p, *l, block) * c.width);
      update(r.adjusted(-1., -1., 1., 1.));
    }
  }
}

//! The buttons of the values are in two columns, 2 pixels apart
double View::fieldColumn() const noexcept
{
  return std::floor((namesWidth() - 2. - 2. * header_pad - 2.) / 2.);
}

QRectF View::rect(Hit h) const noexcept
{
  const double top = laneTop(h.index);
  const double cell = rowHeight() - rowGap();
  // With a second line under the name when the lane has something for it
  const bool two = has(Part::LaneLength, h.index);
  const double space = two ? std::max(1., std::floor((cell - 2. * button) / 3.)) : 0.;
  const double line = two ? top + space : top + std::floor((cell - button) / 2.);
  const double line2 = top + cell - space - button;
  const auto setting = [](double x, double w) -> QRectF {
    return {x, Scenario::PatternRow::Height + 1., w, settings_height - 5.};
  };
  switch(h.part)
  {
    case Part::PatternTab:
      return m_patterns->rect({Scenario::PatternRow::Part::Tab, h.index});
    case Part::PatternLaunch:
      return m_patterns->rect({Scenario::PatternRow::Part::Launch, h.index});
    case Part::NewPattern:
      return m_patterns->rect({Scenario::PatternRow::Part::Add});
    case Part::FollowScenes:
      return m_patterns->rect({Scenario::PatternRow::Part::Power});
    case Part::Length:
      return setting(0., 56.);
    case Part::Rate:
      return setting(60., 38.);
    case Part::Routing:
      return setting(102., 50.);
    case Part::Input:
      return {
          0., dryTop() + dry_margin, namesWidth() - 2.,
          dry_height - 2. * dry_margin};
    case Part::Values:
      return setting(settings_width, toggle_width - 4.);
    case Part::Mixer:
      return setting(settings_width + toggle_width, toggle_width - 4.);
    case Part::Mix:
    case Part::Pan:
    case Part::Volume:
    case Part::Cut: {
      const int at = int(h.part) - int(Part::Mix);
      if(!mixerHasTwoRows())
        return {
            namesWidth() + mixer_pad + at * narrow_control, top + 1.,
            narrow_control - 6., cell - 2.};
      // The mix over the pan, the volume over what is cut
      const double height = std::floor(cell / 2.);
      return {
          namesWidth() + mixer_pad + at / 2 * wide_control, top + at % 2 * height + 1.,
          wide_control - 6., height - 2.};
    }
    case Part::Field: {
      if(!ossia::valid_index(h.index, fields))
        return {};
      const auto& f = fields[h.index];
      const double w = fieldColumn();
      const double random = std::min(
          std::ceil(QFontMetricsF{skin().Medium7Pt}.horizontalAdvance(tr("Random")))
              + 2. * label_pad,
          std::floor(w * 0.5));
      const double x = header_pad + f.column * (w + 2.);
      const double y = valuesTop() + strip_pad + f.row * field_height;
      switch(f.kind)
      {
        case 1:
          return {x, y, w - random - 2., field_height - 2.};
        case 2:
          return {x + w - random, y, random, field_height - 2.};
        default:
          return {x, y, w, field_height - 2.};
      }
    }
    case Part::RandomField:
    case Part::ResetField: {
      const double w = fieldColumn();
      return {
          header_pad + (h.part == Part::ResetField ? w + 2. : 0.),
          valuesTop() + strip_pad + 2. + 3. * field_height, w, field_height - 2.};
    }
    case Part::Bar:
      return cellRect(
          h.step, cellsOf(selectedIndex()), valuesTop() + bar_value_height,
          strip_height - 2. - bar_value_height);
    case Part::Bypass:
      return {header_pad, line, button, button};
    case Part::Solo:
      return {nameX(), line, button, button};
    case Part::Port:
    case Part::Name: {
      const double x = nameX() + (has(Part::Solo, h.index) ? button + 4. : 0.);
      const double w = nameX() + nameWidth() - x;
      return two ? QRectF{x, line, w, button} : QRectF{x, top, w, cell};
    }
    case Part::LaneLength:
      return {nameX(), line2, length_width, button};
    case Part::LaneRate:
      return {nameX() + length_width + 2., line2, rate_width, button};
    case Part::Step:
      return cellRect(h.step, cellsOf(h.index), top, cell);
    case Part::NewLane: {
      // All that is left, when nothing is under it
      const double y = lanesBottom();
      const double least = new_lane_height - 2.;
      const bool last = !m_showsValues && m_bottom <= 0.;
      return {0., y, width(), last ? std::max(least, height() - y) : least};
    }
    case Part::Nothing:
      break;
  }
  return {};
}

View::Hit View::hit(QPointF pos) const noexcept
{
  if(pos.x() < 0. || pos.y() < 0.)
    return {};
  if(pos.y() < Scenario::PatternRow::Height)
  {
    const auto h = m_patterns->hit(pos);
    return h.part == Scenario::PatternRow::Part::Tab ? Hit{Part::PatternTab, h.index}
           : h.part == Scenario::PatternRow::Part::Launch
               ? Hit{Part::PatternLaunch, h.index}
           : h.part == Scenario::PatternRow::Part::Add   ? Hit{Part::NewPattern}
           : h.part == Scenario::PatternRow::Part::Power ? Hit{Part::FollowScenes}
                                                         : Hit{};
  }
  if(pos.y() < lanesTop())
  {
    for(auto part :
        {Part::Input, Part::Length, Part::Rate, Part::Routing, Part::Values, Part::Mixer})
      if(has(part) && rect({part}).contains(pos))
        return {part};
    return {};
  }
  const int lane = laneAt(pos.y());
  if(pos.y() >= lanesBottom() || !ossia::valid_index(lane, m_model.lanes()))
  {
    if(rect({Part::NewLane}).contains(pos))
      return {Part::NewLane};
    if(!m_showsValues || pos.y() < valuesTop() || pos.y() >= gridBottom())
      return {};
    if(pos.x() < headerWidth())
    {
      for(int i = 0; i < std::ssize(fields); i++)
        if(rect({Part::Field, i}).contains(pos))
          return {Part::Field, i};
      for(auto part : {Part::RandomField, Part::ResetField})
        if(rect({part}).contains(pos))
          return {part};
      return {};
    }
    const int selected = selectedIndex();
    if(selected < 0)
      return {};
    const auto c = cellsOf(selected);
    const int step = cellAt(pos.x(), c);
    return step < c.shown ? Hit{Part::Bar, -1, step} : Hit{};
  }

  if(pos.x() >= headerWidth())
  {
    const auto c = cellsOf(lane);
    const int step = cellAt(pos.x(), c);
    return step < c.shown ? Hit{Part::Step, lane, step} : Hit{Part::Nothing, lane};
  }
  for(auto part :
      {Part::Bypass, Part::Solo, Part::LaneLength, Part::LaneRate, Part::Mix, Part::Pan,
       Part::Volume, Part::Cut})
    if(has(part, lane) && rect({part, lane}).contains(pos))
      return {part, lane};
  if(pos.x() >= namesWidth())
    return {Part::Nothing, lane};
  if(hasSignals())
    if(const auto sign = Process::signalAt(
           pos, rect({Part::Name, lane}), nameTextWidth(lane), m_model.signals(lane)))
    {
      const Hit port{
          Part::Port, lane, int(Process::signalIndex(sign->type) * 2 + sign->input)};
      if(portOf(port))
        return port;
    }
  return {Part::Name, lane};
}

void View::paint_impl(QPainter* painter) const
{
  auto& p = *painter;
  const auto& sk = skin();
  const QRectF seen = exposedRect();
  const double bottom = std::max(gridBottom(), rect({Part::NewLane}).bottom());
  p.fillRect(QRectF{0., 0., width(), bottom} & seen, sk.Background1.main.brush);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setFont(sk.Medium8Pt);
  if(seen.top() < lanesTop())
    paintSettings(p);
  if(seen.intersects(m_patterns->boundingRect()))
    m_patterns->paint(
        p, m_hover.part == Part::PatternTab
               ? Scenario::PatternRow::Hit{Scenario::PatternRow::Part::Tab, m_hover.index}
           : m_hover.part == Part::PatternLaunch
               ? Scenario::PatternRow::
                     Hit{Scenario::PatternRow::Part::Launch, m_hover.index}
           : m_hover.part == Part::NewPattern
               ? Scenario::PatternRow::Hit{Scenario::PatternRow::Part::Add}
           : m_hover.part == Part::FollowScenes
               ? Scenario::PatternRow::Hit{Scenario::PatternRow::Part::Power}
               : Scenario::PatternRow::Hit{},
        score::buttonTile(*this, true));
  if(seen.bottom() > dryTop() && seen.top() < lanesTop())
    paintDry(p);
  for(int i = m_first; i < m_first + m_layout.shown; i++)
  {
    const double y = laneTop(i);
    if(seen.bottom() < y || seen.top() > y + rowHeight())
      continue;
    if(seen.left() < headerWidth())
    {
      paintHeader(p, i);
      paintMixer(p, i);
    }
    if(seen.right() > headerWidth())
    {
      paintSteps(p, i);
      paintSelectedSteps(p, i);
    }
  }
  {
    const bool lands = m_dropPlace == LanePlace{};
    style().emptyPlace(
        p, rect({Part::NewLane}),
        lands                            ? Process::Place::Lands
        : m_dropPlace                    ? Process::Place::Fits
        : m_hover.part == Part::NewLane ? Process::Place::Hovered
        : m_model.lanes().empty()        ? Process::Place::Rest
                                         : Process::Place::RestLater,
        score::buttonTile(*this, m_onAdd));
  }
  if(m_showsValues && seen.bottom() > valuesTop() && seen.top() < gridBottom())
    paintValues(p);
  if(m_dropAt >= 0)
  {
    const double y = laneTop(m_dropAt);
    p.fillRect(QRectF{0., y - 1., width(), 2.}, sk.Base4.main.brush);
  }
  p.setRenderHint(QPainter::Antialiasing, false);
  if(const double n = m_model.lanes().size(); m_layout.shown < n)
  {
    const double h = lanesBottom() - lanesTop();
    p.fillRect(
        QRectF{headerWidth() - 2., lanesTop() + h * m_first / n, 2., h * m_layout.shown / n},
        sk.Gray.main.brush);
  }
  if(m_dropPlace && *m_dropPlace != LanePlace{})
    paintDrop(p, *m_dropPlace);
  m_open.painted();
}

void View::paintDrop(QPainter& p, LanePlace at) const
{
  const auto& brush = skin().Base4.main.brush;
  if(at.replace)
  {
    const QRectF r{0., laneTop(at.index), width(), rowHeight() - 1.};
    p.setPen(QPen{brush, 2.});
    p.setBrush(Qt::NoBrush);
    p.drawRect(r.adjusted(1., 1., -1., -1.));
    return;
  }
  const double y = laneTop(at.index);
  p.fillRect(QRectF{0., y - 1., width(), 2.}, brush);
}

static QString signalsToolTip(LaneSignals s)
{
  return s != LaneSignals{}
             ? Process::signalsText(s)
             : View::tr("Nothing is cabled to its inputs nor to its outputs");
}

QString View::toolTipOf(Hit h) const
{
  switch(h.part)
  {
    case Part::PatternTab:
      return m_patterns->toolTip({Scenario::PatternRow::Part::Tab, h.index});
    case Part::PatternLaunch:
      return m_patterns->toolTip({Scenario::PatternRow::Part::Launch, h.index});
    case Part::NewPattern:
      return m_patterns->toolTip({Scenario::PatternRow::Part::Add});
    case Part::FollowScenes:
      return m_patterns->toolTip({Scenario::PatternRow::Part::Power});
    case Part::Length:
      return tr("Steps of the pattern: drag up or down to change");
    case Part::Rate:
      return tr("Steps per whole note in the pattern: drag up or down to change");
    case Part::Values:
      return tr(
          "Values of the steps of the selected lane: intensity, timing, gate, "
          "ratchet...");
    case Part::Field:
      return fieldName(fieldAt(h.index), Process::StepsOf::Effects);
    case Part::RandomField:
      return tr("%1 at random, for the selected steps or the whole lane")
          .arg(fieldName(m_field, Process::StepsOf::Effects));
    case Part::ResetField:
      return tr("%1 as it was, for the selected steps or the whole lane")
          .arg(fieldName(m_field, Process::StepsOf::Effects));
    case Part::LaneLength:
      return tr("Steps of this lane before it loops: drag up or down to change, "
                "double-click to follow the pattern");
    case Part::LaneRate:
      return tr("Steps per whole note in this lane: drag up or down to change, "
                "double-click to follow the pattern");
    case Part::Routing:
      return m_model.routing() == Routing::Series
                 ? tr("Series: each effect takes what the one above made")
                 : tr("Parallel: each effect takes the input, and the results are "
                      "combined");
    case Part::Input:
      return tr("Dry: %1 of the input while no effect is on. Drag to change, "
                "click to switch it off or on, right-click to type a value.")
          .arg(Process::levelToText(Process::Level::Mix, inputLevel()));
    case Part::Bypass: {
      const auto through = m_model.routing() == Routing::Series
                               ? tr("what it takes goes out unchanged.")
                               : tr("it adds nothing to the others.");
      const auto alone = tr("Alt+click for solo: only the effects in solo are used.");
      return (m_model.lanes()[h.index].bypassed
                  ? tr("Bypassed: %1 Click to turn on.").arg(through)
                  : tr("On.\nClick to bypass: %1").arg(through))
             + u'\n' + alone;
    }
    case Part::Solo:
      return tr("Solo: only the effects in solo are used. Click to end it.");
    case Part::Mixer:
      return tr("Mix, pan and volume of the lanes, and what they do while their steps "
                "are off");
    case Part::Mix:
    case Part::Pan:
    case Part::Volume: {
      const auto level = *levelOf(h.part);
      return Process::levelHelp(level, levelIn(h.index, level));
    }
    case Part::Cut:
      return tr("While its steps are off");
    case Part::Name:
      return m_model.laneName(m_model.lanes()[h.index]) + '\n'
             + signalsToolTip(m_model.signals(h.index));
    case Part::Port:
      return portOf(h)->name();
    case Part::NewLane:
      return tr("Choose an effect to add");
    case Part::Step: {
      const auto& p = m_model.pattern();
      const auto l = p.find(m_model.lanes()[h.index].id);
      const int block = l ? blockStart(p, *l, h.step % cellsOf(h.index).length) : -1;
      if(block < 0)
        return {};
      return tr("Intensity: %1. Drag up or down to change it, with Alt for the whole "
                "lane; drag sideways to erase steps.")
          .arg(fieldText(StepField::Velocity, l->trigs[block].velocity));
    }
    case Part::Bar:
    case Part::Nothing:
      break;
  }
  return {};
}

void View::paintInputLevel(QPainter& p) const
{
  const auto r = rect({Part::Input});
  const double level = inputLevel();
  p.setRenderHint(QPainter::Antialiasing, false);
  p.fillRect(r, style().quiet[0]);
  p.fillRect(
      QRectF{r.x(), r.y(), std::round(r.width() * level), r.height()},
      m_hover.part == Part::Input ? mix(style().input[0], style().light, 0.1)
                                  : style().input[0]);
  p.setRenderHint(QPainter::Antialiasing, true);
  const auto text = r.adjusted(header_pad, 0., -header_pad, 0.);
  p.setPen(skin().Light.main.pen1);
  score::drawTextIn(p, text, Qt::AlignLeft, tr("Dry"));
  score::drawTextIn(
      p, text, Qt::AlignRight, Process::levelToText(Process::Level::Mix, level));
}

void View::paintSettings(QPainter& p) const
{
  const auto hovered = [&](Part part) { return m_hover.part == part; };
  if(isCompact())
    return;
  const int length = m_model.pattern().length;
  style().value(
      p, rect({Part::Length}), length == 1 ? tr("1 step") : tr("%1 steps").arg(length),
      hovered(Part::Length));
  style().value(
      p, rect({Part::Rate}), QStringLiteral("1/%1").arg(m_model.pattern().division),
      hovered(Part::Rate));
  const bool parallel = m_model.routing() == Routing::Parallel;
  style().value(
      p, rect({Part::Routing}), parallel ? tr("Parallel") : tr("Series"),
      hovered(Part::Routing));
  style().toggle(
      p, rect({Part::Values}), tr("Values"), m_showsValues, hovered(Part::Values));
  if(has(Part::Mixer))
    style().toggle(
        p, rect({Part::Mixer}), tr("Mixer"), m_showsMixer, hovered(Part::Mixer));
}

static QString cutText(CutMode cut)
{
  switch(cut)
  {
    case CutMode::Input:
      return View::tr("Rings");
    case CutMode::Output:
      return View::tr("Hears");
    case CutMode::Both:
      break;
  }
  return View::tr("Silent");
}

void View::paintMixer(QPainter& p, int i) const
{
  p.setFont(skin().Medium7Pt);
  const QFontMetricsF font{p.font()};
  for(const auto& [part, name] :
      {std::pair{Part::Mix, tr("Mix")}, std::pair{Part::Pan, tr("Pan")},
       std::pair{Part::Volume, tr("Vol")}})
  {
    if(!has(part, i))
      continue;
    const auto level = *levelOf(part);
    const double value = levelIn(i, level);
    const auto r = rect({part, i});
    const auto text = Process::levelToText(level, value);
    // Clear of the text
    const double bar = r.height() < 17. ? level_height - 1. : level_height;
    p.setPen(m_hover == Hit{part, i} ? style().light : style().label);
    const double width = font.horizontalAdvance(text);
    const bool named = width + font.horizontalAdvance(name) + 4. <= r.width();
    if(named)
      score::drawTextIn(p, r, Qt::AlignLeft, name);
    p.setPen(style().light);
    score::drawTextIn(p, r, Qt::AlignRight, text);
    p.setRenderHint(QPainter::Antialiasing, false);
    Process::paintLevel(p, {r.x(), r.bottom() - bar, r.width(), bar}, level, value);
    p.setRenderHint(QPainter::Antialiasing, true);
  }
  if(has(Part::Cut, i))
  {
    auto r = rect({Part::Cut, i});
    const double height = std::min(r.height(), 16.);
    r = {r.x(), r.y() + std::floor((r.height() - height) / 2.), r.width(), height};
    const auto text = cutText(m_model.lanes()[i].cut);
    const auto off = tr("Off: %1").arg(text);
    style().value(
        p, r, font.horizontalAdvance(off) + 6. <= r.width() ? off : text,
        m_hover == Hit{Part::Cut, i});
  }
  p.setFont(skin().Medium8Pt);
}

bool View::hasSignals() const noexcept
{
  return rowHeight() >= signals_row;
}

double View::nameTextWidth(int lane) const
{
  return QFontMetricsF{skin().Medium8Pt}.horizontalAdvance(
             m_model.laneName(m_model.lanes()[lane]))
         + 2.;
}

QRectF View::nameLine(int lane) const
{
  auto r = rect({Part::Name, lane});
  const auto signs = m_model.signals(lane);
  if(hasSignals() && Process::hasRoomForSignals(r, nameTextWidth(lane), signs))
    r.setRight(r.right() - Process::signalsWidth(signs) - 4.);
  return r;
}

std::optional<Process::TitleLine> View::title() const
{
  if(!m_mouse || m_alone || m_dropAt >= 0 || m_hover.part != Part::Name
     || !ossia::valid_index(m_hover.index, m_model.lanes()))
    return std::nullopt;
  const auto& lane = m_model.lanes()[m_hover.index];
  if(!m_model.graph(lane))
    return std::nullopt;
  return Process::titleLine(
      skin().Medium8Pt, nameLine(m_hover.index), m_model.laneName(lane));
}

const Process::Port* View::portOf(Hit h) const noexcept
{
  if(h.part != Part::Port || h.step < 0)
    return nullptr;
  const bool input = h.step & 1;
  const auto type = Process::signalTypes[h.step / 2];
  const auto id = Model::signalId(type);
  const auto find = [&](const auto& ports) -> const Process::Port* {
    const auto it = ossia::find_if(
        ports, [&](const auto* p) { return p->id() == id && p->type() == type; });
    return it != ports.end() ? *it : nullptr;
  };
  return input ? find(m_model.inlets()) : find(m_model.outlets());
}

void View::paintHeader(QPainter& p, int i) const
{
  const auto& sk = skin();
  const auto& l = m_model.lanes()[i];
  const bool selected = l.id == m_selected;
  const QRectF card{
      0., laneTop(i), headerWidth() - 2., rowHeight() - rowGap()};
  p.setRenderHint(QPainter::Antialiasing, false);
  p.fillRect(card, selected ? style().selectedHeader : style().header);
  const auto graph = m_model.graph(l);
  if(graph && graph->selection.get())
  {
    p.fillRect(QRectF{0., card.y(), 3., card.height()}, style().selection);
    Process::GridStyle::selected(p, card);
  }
  else if(selected)
  {
    p.fillRect(QRectF{0., card.y(), 3., card.height()}, style().label);
  }
  p.setRenderHint(QPainter::Antialiasing, true);

  const auto toggle = [&](Part part, const QString& text, bool on) {
    style().toggle(p, rect({part, i}), text, on, m_hover == Hit{part, i});
  };
  toggle(Part::Bypass, {}, false);
  Process::paintNodeState(
      p, rect({Part::Bypass, i}),
      l.bypassed ? Process::NodeState::Bypassed : Process::NodeState::On);
  if(has(Part::Solo, i))
    toggle(Part::Solo, tr("S"), true);

  const bool enabled
      = m_model.graph(l) && EffectSequencer::isEnabled(m_model.lanes(), l);
  const bool typed = m_editor && m_editor->isVisible() && m_typedLane == l.id;
  if(!typed && hasSignals())
    Process::paintSignals(
        p, rect({Part::Name, i}), nameTextWidth(i), m_model.signals(i));
  auto r = nameLine(i);
  const auto name = m_model.laneName(l);
  if(const auto open = m_hover == Hit{Part::Name, i} ? m_open.textWidth() : std::nullopt)
    r.setWidth(*open + 2.);
  p.setPen(enabled ? sk.Light.main.pen1 : sk.Gray.main.pen1);
  if(typed)
    m_editor->draw(p, rect({Part::Name, i}), p.pen().color());
  else
    score::drawTextIn(
        p, r, Qt::AlignLeft,
        QFontMetricsF{p.font()}.elidedText(
            name, Qt::ElideRight, r.width() - 2.));

  p.setFont(sk.Medium7Pt);
  if(has(Part::LaneLength, i))
  {
    // Dimmed: that of the pattern
    const auto steps = m_model.pattern().find(l.id);
    const auto value = [&](Part part, const QString& text, bool own) {
      const auto r = rect({part, i});
      p.setPen(Qt::NoPen);
      p.setBrush(m_hover == Hit{part, i} ? style().hoveredButton : style().cell[0]);
      p.drawRoundedRect(r, 2., 2.);
      p.setPen(own ? sk.Light.main.pen1 : sk.Gray.main.pen1);
      score::drawTextIn(p, r, Qt::AlignHCenter, text);
    };
    const auto& pattern = m_model.pattern();
    value(
        Part::LaneLength,
        QString::number(steps ? laneLength(pattern, *steps) : pattern.length),
        steps && steps->length > 0);
    value(
        Part::LaneRate,
        QStringLiteral("1/%1").arg(
            steps ? laneDivision(pattern, *steps) : pattern.division),
        steps && steps->division > 0);
  }
  p.setFont(sk.Medium8Pt);
}

double View::heightOf(int lane, const Process::StepTrig& block) const noexcept
{
  const auto s = m_model.signals(lane);
  const bool mixes = s.hasOut(Process::PortType::Audio) || s.hasOut(Process::PortType::Texture);
  return block.velocity * (mixes ? m_model.lanes()[lane].mix : 1.f);
}

void View::paintDry(QPainter& p) const
{
  const double top = dryTop() + dry_margin, bottom = lanesTop() - dry_margin;
  p.setRenderHint(QPainter::Antialiasing, false);
  p.fillRect(QRectF{0., lanesTop() - 1., width(), 1.}, style().cell[1]);
  p.fillRect(QRectF{0., top, headerWidth() - 2., bottom - top}, style().header);

  const auto x = [&](double time) {
    return std::round(headerWidth() + time * m_layout.quarter);
  };
  const auto& pattern = m_model.pattern();
  const Process::StepLoop loop{pattern.length, pattern.division};
  const auto beats = Process::StepBeats::of(
      loop.division, m_signature.upper, m_signature.lower);
  const double gap
      = Process::stepGap(loop.unit() * m_layout.quarter, p.deviceTransform().m11());
  for(int k = 0; k < loop.stepsIn(m_layout.span); k++)
  {
    const double from = x(k * loop.unit());
    const double to = x(std::min((k + 1) * loop.unit(), m_layout.span));
    p.fillRect(
        QRectF{from, top, std::max(to - from - gap, 0.), bottom - top},
        style().quiet[beats.shade(k)]);
  }
  for(const auto& dry : m_dry)
  {
    const double h = std::round((bottom - top) * dry.height);
    if(h > 0.)
      p.fillRect(
          QRectF{x(dry.from), bottom - h, x(dry.to) - x(dry.from), h}, style().input[0]);
  }
  p.setRenderHint(QPainter::Antialiasing, true);
  paintInputLevel(p);
}

void View::paintSelectedSteps(QPainter& p, int i) const
{
  const auto cells = cellsOf(i);
  const auto selected = selectedSteps(i);
  const auto seen = exposedRect();
  const double gap = Process::stepGap(cells.width, p.deviceTransform().m11());
  for(int k = 0; k < cells.shown; k++)
    if(selected.contains(k % cells.length, cells.length))
      if(const auto r = rect({Part::Step, i, k}).adjusted(0., 0., -gap, 0.);
         r.intersects(seen))
        Process::GridStyle::selected(p, r);
}

void View::paintSteps(QPainter& p, int i) const
{
  const auto& sk = skin();
  const auto& l = m_model.lanes()[i];
  const auto& pattern = m_model.pattern();
  const auto steps = pattern.find(l.id);
  const auto cells = cellsOf(i);
  const int length = cells.length, shown = cells.shown;
  const auto selected = selectedSteps(i);

  const int at = playedCell(i);
  const QColor& bg = style().background;
  const QColor on = EffectSequencer::isEnabled(m_model.lanes(), l)
                        ? style().accent
                        : mix(bg, style().accent, 0.4);
  const double w = cells.width;
  const double gap = Process::stepGap(w, p.deviceTransform().m11());
  // As in the pattern sequencer, a bar opens with a wider gap.
  const auto start = [&](int k) {
    return w > 4. * gap && k > 0 && cells.beats.startsBar(k) ? 2. * gap : 0.;
  };

  const QRectF seen = exposedRect();
  p.setRenderHint(QPainter::Antialiasing, false);
  for(int k = 0; k < shown; k++)
  {
    const auto r = rect({Part::Step, i, k}).adjusted(start(k), 0., -gap, 0.);
    if(r.right() < seen.left() || r.left() > seen.right())
      continue;
    QColor c = style().quiet[cells.beats.shade(k)];
    if(k == at)
    {
      c = mix(c, style().accent, 0.22);
    }
    else
    {
      if(k >= length)
      {
        c = mix(bg, c, 0.35);
      }
      if(m_hover.part == Part::Step && m_hover.index == i && m_hover.step % length == k % length)
      {
        c = mix(c, color(sk.Light.main), 0.15);
      }
    }
    if(selected.contains(k % length, length))
    {
      c = style().selectedCell(c);
    }
    p.fillRect(r, c);
  }
  if(!steps)
    return;

  std::vector<std::pair<QRectF, QString>> labels;
  std::optional<std::pair<QRectF, QString>> pressed;

  // As in the pattern sequencer: height is velocity, width is gate, position is
  // timing, gaps are the hits of a ratchet, and what may not play is faint. A
  // lane with a shorter loop shows its repeats, dimmed.
  for(int k = 0; k < shown; k++)
  {
    const int n = k % length;
    const auto state = stepState(pattern, *steps, n);
    if(state == Process::StepState::Off)
      continue;
    const auto full = rect({Part::Step, i, k});
    if(full.right() < seen.left() || full.left() > seen.right())
      continue;
    const int head = blockStart(pattern, *steps, n);
    if(head < 0)
      continue;
    const auto& block = steps->trigs[head];
    const auto& trig = steps->trigs[n];
    const bool tie = state == Process::StepState::Tie;
    const bool last
        = k + 1 >= shown || n + 1 >= length
          || stepState(pattern, *steps, n + 1) != Process::StepState::Tie;

    const bool plays = at >= 0 && at / length == k / length && at % length >= head
                       && at % length < head + blockLength(pattern, *steps, head)
                       && m_model.playing().lanes[i].on;
    QColor c = k < length ? on : mix(bg, on, 0.45);
    if(plays)
      c = mix(c, color(sk.Light.main), 0.4);
    c = mix(bg, c, 0.3 + 0.7 * block.chance);
    if(selected.contains(n, length))
      c = style().selectedStep(c);

    const QRectF cell = full.adjusted(tie ? 0. : start(k), 0., last ? -gap : 0., 0.);
    const double h
        = std::max(2., std::round(cell.height() * heightOf(i, block)));
    const double width = cell.width() * std::clamp(trig.gate, 0.05f, 1.f);
    const auto [left, right] = Process::noteSpan(
        cell.x(), cell.right(), trig.offset * w, width, p.deviceTransform().m11());
    const QRectF note{left, cell.bottom() - h, right - left, h};
    // All the hits are drawn: those that play past the cell squeeze the others.
    const double from = std::max(cell.x(), cell.x() + trig.offset * w);
    const double span
        = std::min(cell.right(), cell.right() + trig.offset * w) - from;
    const auto fill = [&](double x0, double x1) {
      p.fillRect(QRectF{x0, note.y(), x1 - x0, h}, c);
    };
    if(!Process::eachHit(trig, from, from + span, 1., fill))
      fill(note.left(), note.right());
    if(m_drag == Drag::Height && m_pressed.index == i && !tie && k < length
       && m_heights.contains(head))
    {
      const auto text = fieldText(StepField::Velocity, block.velocity);
      const QRectF whole{
          cell.x(), cell.y(), blockLength(pattern, *steps, head) * w - gap, cell.height()};
      if(head == blockStart(pattern, *steps, m_pressed.step % length))
        pressed.emplace(whole, text);
      else
        labels.emplace_back(whole, text);
    }
    if(!tie && block.condition != Process::StepCondition::Always && w >= 6.)
    {
      const double size = std::min({6., w * 0.4, cell.height() * 0.4});
      QPainterPath corner;
      corner.moveTo(cell.right() - size, cell.top());
      corner.lineTo(cell.right(), cell.top());
      corner.lineTo(cell.right(), cell.top() + size);
      corner.closeSubpath();
      p.fillPath(corner, sk.Light.main.brush);
    }
  }
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setFont(sk.Medium7Pt);
  for(const auto& [r, text] : labels)
    style().heightValue(p, r, text, false);
  if(pressed)
    style().heightValue(p, pressed->first, pressed->second, true);
  p.setFont(sk.Medium8Pt);
}

void View::paintValues(QPainter& p) const
{
  const auto& sk = skin();
  const double top = valuesTop();
  p.setRenderHint(QPainter::Antialiasing, false);
  p.fillRect(QRectF{0., top, headerWidth() - 2., strip_height - 2.}, style().header);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setFont(sk.Medium7Pt);
  for(int i = 0; i < std::ssize(fields); i++)
  {
    const Hit h{Part::Field, i};
    const auto r = rect(h);
    const auto name = fields[i].kind == 2
                          ? tr("Random")
                          : fieldName(fields[i].field, Process::StepsOf::Effects);
    style().toggle(
        p, r, QFontMetricsF{p.font()}.elidedText(
               name, Qt::ElideRight, r.width() - 2. * label_pad),
        fields[i].field == m_field, m_hover == h);
  }
  style().button(
      p, rect({Part::RandomField}), tr("Randomize"), false, {},
      m_hover.part == Part::RandomField);
  style().button(
      p, rect({Part::ResetField}), tr("Reset"), false, {},
      m_hover.part == Part::ResetField);
  p.setRenderHint(QPainter::Antialiasing, false);

  const int lane = selectedIndex();
  if(lane < 0)
    return;
  const auto cells = cellsOf(lane);
  const int length = cells.length, shown = cells.shown;
  const auto selected = selectedSteps(lane);
  const auto& pattern = m_model.pattern();
  const auto steps = pattern.find(m_selected);
  const auto range = fieldRange(m_field);
  const auto area = rect({Part::Bar, -1, 0});
  const auto y = [&](float v) {
    return area.bottom() - 1.
           - (v - range.min) / (range.max - range.min) * (area.height() - 1.);
  };
  const double values = area.y() - bar_value_height;
  const double all = m_layout.span * m_layout.quarter;
  p.fillRect(
      QRectF{area.x(), values, all, area.bottom() - values},
      style().fieldBackground);
  const double origin = y(range.origin);
  if(range.origin > range.min)
    p.fillRect(QRectF{area.x(), origin, all, 1.}, style().fieldOrigin);

  const QRectF seen = exposedRect();
  static const Process::StepTrig none;
  for(int k = 0; k < shown; k++)
  {
    const auto r = rect({Part::Bar, -1, k});
    if(r.right() < seen.left() || r.left() > seen.right())
      continue;
    const int n = k % length;
    const bool on
        = steps && stepState(pattern, *steps, n) != Process::StepState::Off;
    const float v = stepField(
        steps ? steps->trigs[fieldStep(pattern, *steps, n, m_field)] : none, m_field);
    QColor c = on ? style().accent : style().offBar;
    if(k >= length)
      c = mix(style().background, c, 0.45);
    if(m_hover.part == Part::Bar && m_hover.step % length == k % length)
      c = mix(c, style().light, 0.2);
    if(k < length && selected.contains(k, length))
      p.fillRect(
          r.adjusted(0., -bar_value_height, 0., 0.),
          style().selectedCell(style().fieldBackground));
    const double gap = r.width() > 4. ? 1. : 0.;
    p.fillRect(
        QRectF{
            QPointF{r.x(), std::min(y(v), origin)},
            QPointF{r.right() - gap, std::max(y(v), origin) + 1.}},
        c);
    if(k < length)
      style().stepValue(
          p,
          {r.x(), values + strip_pad, r.width(), bar_value_height - strip_pad},
          fieldText(m_field, v));
  }
  p.setFont(sk.Medium8Pt);
}

void View::followHelp()
{
  if(m_mouse)
    changeHelp(toolTipOf(hit(*m_mouse)));
}

//! Given again at each move, it would be that of the desktop for a moment
void View::showCursor(Qt::CursorShape shape)
{
  if(std::exchange(m_cursorShape, shape) != shape)
    setCursor(score::Skin::instance().cursor(shape));
}

void View::hoverMoveEvent(QGraphicsSceneHoverEvent* event)
{
  m_mouse = event->pos();
  const auto h = hit(event->pos());
  auto cursor = Qt::ArrowCursor;
  if(h.part == Part::Input || levelOf(h.part))
    cursor = Qt::SizeHorCursor;
  else if(
      h.part == Part::Length || h.part == Part::Rate || h.part == Part::LaneLength
      || h.part == Part::LaneRate)
    cursor = Qt::SizeVerCursor;
  else if(
      !(event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier))
      && blockEndAt(h, event->pos()))
    cursor = Qt::SizeHorCursor;
  showCursor(cursor);
  setToolTip(toolTipOf(h));
  const bool onAdd = h.part == Part::NewLane && isOnAdd(event->pos());
  if((std::exchange(m_hover, h) != h) | (std::exchange(m_onAdd, onAdd) != onAdd))
    update();
  m_open.refresh();
}

bool View::isOnAdd(QPointF pos) const noexcept
{
  return Process::GridStyle::emptyPlaceSign(rect({Part::NewLane})).contains(pos);
}

void View::hoverLeaveEvent(QGraphicsSceneHoverEvent*)
{
  m_hover = {};
  m_onAdd = false;
  m_mouse.reset();
  m_open.refresh();
  m_cursorShape.reset();
  unsetCursor();
  update();
}

void View::wheelEvent(QGraphicsSceneWheelEvent* event)
{
  const auto n = int(m_model.lanes().size());
  // Where there is nothing to scroll, the view behind does
  if(m_layout.shown >= n || event->orientation() != Qt::Vertical
     || (event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier))
     || event->pos().y() > gridBottom())
  {
    event->ignore();
    return;
  }
  event->accept();
  m_wheel -= event->delta();
  const int lanes = m_wheel / 120;
  m_wheel -= lanes * 120;
  scrollTo(m_first + lanes);
  m_hover = {};
  m_open.refresh();
}

void View::keyPressEvent(QKeyEvent* event)
{
  event->setAccepted(isKey(*event));
  if(!event->isAccepted() || inGesture())
    return;
  switch(event->key())
  {
    case Qt::Key_Left:
      moveCursor(-1, 0);
      break;
    case Qt::Key_Right:
      moveCursor(1, 0);
      break;
    case Qt::Key_Up:
      moveCursor(0, -1);
      break;
    case Qt::Key_Down:
      moveCursor(0, 1);
      break;
    case Qt::Key_F2:
      actions.renameSelected();
      break;
    case Qt::Key_M:
      actions.bypassSelected();
      break;
    case Qt::Key_D:
      actions.duplicateSelected();
      break;
    default:
      break;
  }
}

bool View::isKey(const QKeyEvent& event) noexcept
{
  const auto mods = event.modifiers() & ~Qt::KeypadModifier;
  switch(event.key())
  {
    case Qt::Key_F2:
      return true;
    case Qt::Key_Left:
    case Qt::Key_Right:
    case Qt::Key_Up:
    case Qt::Key_Down:
    case Qt::Key_M:
      return !mods;
    case Qt::Key_D:
      return mods == Qt::ControlModifier;
    default:
      return false;
  }
}

void View::moveCursor(int steps, int lanes)
{
  const int last = int(m_model.lanes().size()) - 1;
  if(last < 0)
    return;
  m_patternPicked = false;
  const int before = selectedIndex();
  const int lane = std::clamp(before + lanes, 0, last);
  selectLane(m_model.lanes()[lane].id);
  if(steps == 0 && !m_selection)
    return;

  const auto c = cellsOf(lane);
  int cell = steps < 0 ? c.shown : -1;
  if(m_selection)
    cell = int(std::floor(m_selection.from / c.unit + 1e-6));
  cell = std::clamp(cell + steps, 0, c.shown - 1);
  m_selection = {cell * c.unit, (cell + 1) * c.unit, lane, lane};
  update();
}

void View::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  pressed(event->pos());
  if(event->button() != Qt::LeftButton)
    return;

  m_held = m_model.shown().hold();
  m_drag = Drag::None;
  m_edited = false;
  m_origin = event->pos();
  m_pressed = hit(event->pos());
  if(m_pressed.part == Part::NewPattern || m_pressed.part == Part::PatternLaunch)
    update(m_patterns->boundingRect());
  m_before = m_model.pattern();
  const auto h = m_pressed;
  m_patternPicked = h.part == Part::PatternTab;
  if(h.index >= 0 && h.part >= Part::Bypass)
    selectLane(m_model.lanes()[h.index].id);

  const auto toggle = [&](auto f) {
    auto lanes = m_model.lanes();
    f(lanes[h.index]);
    actions.editLanes(std::move(lanes));
    actions.editFinished();
  };
  switch(h.part)
  {
    case Part::PatternTab:
      actions.selectPattern(h.index);
      break;
    case Part::PatternLaunch:
      actions.launchPattern(h.index);
      break;
    case Part::NewPattern:
      actions.duplicatePattern();
      break;
    case Part::FollowScenes:
      m_patterns->toggleFollow();
      break;
    case Part::Length:
    case Part::Rate:
    case Part::LaneLength:
    case Part::LaneRate: {
      m_drag = Drag::Value;
      const auto lane
          = h.index >= 0 ? m_before.find(m_model.lanes()[h.index].id) : nullptr;
      m_value = h.part == Part::Length || h.part == Part::LaneLength
                    ? (lane ? laneLength(m_before, *lane) : m_before.length)
                    : (lane ? laneDivision(m_before, *lane) : m_before.division);
      break;
    }
    case Part::Values:
      showValues(!m_showsValues);
      break;
    case Part::Mixer:
      showMixer(!m_showsMixer);
      break;
    case Part::Mix:
    case Part::Pan:
    case Part::Volume: {
      const auto level = *levelOf(h.part);
      m_drag = Drag::Level;
      m_level.start(
          level, event->pos().x(), rect(h).width(), levelIn(h.index, level));
      break;
    }
    case Part::Cut:
      // On release: it opens a popup.
      break;
    case Part::Field:
      setField(fieldAt(h.index));
      break;
    case Part::RandomField:
      editField([this] { return randomFieldValue(m_field, rng()); });
      break;
    case Part::ResetField:
      editField([this] { return stepField(Process::StepTrig{}, m_field); });
      break;
    case Part::Bar:
      startBars(event->pos(), event->modifiers());
      break;
    case Part::Routing:
      actions.setRouting(
          m_model.routing() == Routing::Series ? Routing::Parallel : Routing::Series);
      break;
    case Part::Input:
      m_drag = Drag::Input;
      if(const auto v = inputLevel(); v > 0.)
        m_model.setLastInputLevel(v);
      m_level.start(
          Process::Level::Mix, event->pos().x(), rect(h).width(), inputLevel());
      break;
    case Part::Bypass:
      if(event->modifiers() & Qt::AltModifier)
        toggle([](Lane& l) { l.solo = !l.solo; });
      else
        toggle([](Lane& l) { l.bypassed = !l.bypassed; });
      break;
    case Part::Solo:
      toggle([](Lane& l) { l.solo = !l.solo; });
      break;
    case Part::Port:
      actions.selectPort(*portOf(h));
      break;
    case Part::Name:
      m_drag = Drag::Reorder;
      break;
    case Part::NewLane:
      // On release: it opens a popup.
      break;
    case Part::Step: {
      if(event->modifiers() & Qt::ControlModifier)
      {
        m_drag = Drag::Select;
        m_selection = {};
        selectTo(event->pos());
        break;
      }
      normalize(m_before);
      startHeights(h, event->modifiers());
      if(!(event->modifiers() & Qt::ShiftModifier))
        if((m_blockEnd = blockEndAt(h, event->pos())))
        {
          m_drag = Drag::BlockEnd;
          break;
        }
      const auto l = m_before.find(m_model.lanes()[h.index].id);
      const bool lit = l
                       && stepState(m_before, *l, h.step % cellsOf(h.index).length)
                              != Process::StepState::Off;
      m_drawing = (event->modifiers() & Qt::ShiftModifier) ? Process::StepState::Tie
                  : lit                                    ? Process::StepState::Off
                                                           : Process::StepState::On;
      m_drag = Drag::Draw;
      m_drawn.clear();
      m_drawnTo = event->pos();
      // Until it is known where the mouse goes
      if(m_drawing == Process::StepState::Off)
      {
        m_drag = Drag::Step;
        break;
      }
      clearSelection();
      drawSteps(event->pos());
      break;
    }
    case Part::Nothing:
      break;
  }
}

std::vector<int> View::editedSteps(const Pattern& p, const Process::StepLane& l) const
{
  std::vector<int> res;
  const int lane = selectedIndex();
  const int length = cellsOf(lane).length;
  const auto selected = selectedSteps(lane);
  res.reserve(length);
  for(int i = 0; i < length; i++)
    if(selected.count == 0 || selected.contains(i, length))
      if(const int step = fieldStep(p, l, i, m_field); res.empty() || res.back() != step)
        res.push_back(step);
  return res;
}

template <typename F>
void View::editField(F value)
{
  if(selectedIndex() < 0)
    return;
  auto p = m_model.pattern();
  auto& l = p.lane(m_selected);
  normalize(p);
  for(const int i : editedSteps(p, l))
    EffectSequencer::setField(l.trigs[i], m_field, value());
  if(p == m_model.pattern())
    return;
  actions.editPattern(std::move(p));
  actions.editFinished();
}

void View::startBars(QPointF pos, Qt::KeyboardModifiers mods)
{
  if(selectedIndex() < 0)
    return;
  m_before.lane(m_selected);
  normalize(m_before);
  if(!(mods & (Qt::ShiftModifier | Qt::AltModifier)))
  {
    m_drag = Drag::Bar;
    m_drawnTo = pos;
    dragBars(pos);
    return;
  }
  const auto& l = *m_before.find(m_selected);
  std::vector<float> values, targets;
  values.reserve(l.trigs.size());
  targets.reserve(l.trigs.size());
  for(auto& t : l.trigs)
  {
    values.push_back(stepField(t, m_field));
    targets.push_back(anyFieldValue(m_field, rng()));
  }
  m_drag = Drag::Bars;
  m_bars.start(
      (mods & Qt::ShiftModifier) ? score::BarsDrag::Kind::Offset
                                 : score::BarsDrag::Kind::Random,
      pos, std::move(values), std::move(targets), editedSteps(m_before, l));
}

void View::dragBars(QPointF pos)
{
  if(selectedIndex() < 0)
    return;
  const auto range = fieldRange(m_field);
  const auto area = rect({Part::Bar, -1, 0});
  if(m_drag == Drag::Bars)
  {
    auto p = m_before;
    auto& l = p.lane(m_selected);
    const auto values = m_bars.values(pos, area.height(), range.min, range.max);
    for(const int i : m_bars.steps)
      if(ossia::valid_index(i, l.trigs))
        EffectSequencer::setField(l.trigs[i], m_field, values[i]);
    m_edited = true;
    actions.editPattern(std::move(p));
    return;
  }

  const auto cells = cellsOf(selectedIndex());
  // m_before gathers the bars drawn: each move adds to those before.
  auto& l = m_before.lane(m_selected);
  Process::alongBars(
      std::exchange(m_drawnTo, pos), pos,
      [&](QPointF on) { return std::clamp(cellAt(on.x(), cells), 0, cells.shown - 1); },
      [&](int cell, QPointF on) {
    const float t = std::clamp((area.bottom() - on.y()) / area.height(), 0., 1.);
    EffectSequencer::setField(
        l.trigs[fieldStep(m_before, l, cell % cells.length, m_field)], m_field,
        range.min + t * (range.max - range.min));
  });
  m_edited = true;
  actions.editPattern(m_before);
}

void View::dragValue(QPointF pos)
{
  auto p = m_before;
  const int v = m_value + int(std::lround((m_origin.y() - pos.y()) / 6.));
  if(v == m_value && !m_edited)
    return;
  const int length = std::clamp(v, 1, Pattern::maxLength);
  const int division = std::clamp(v, 1, Pattern::maxDivision);
  switch(m_pressed.part)
  {
    case Part::Length:
      p.length = length;
      break;
    case Part::Rate:
      p.division = division;
      break;
    default: {
      if(!ossia::valid_index(m_pressed.index, m_model.lanes()))
        return;
      auto& l = p.lane(m_model.lanes()[m_pressed.index].id);
      if(m_pressed.part == Part::LaneLength)
        l.length = length;
      else
        l.division = division;
      break;
    }
  }
  m_edited = true;
  actions.editPattern(std::move(p));
}

double View::inputLevel() const noexcept
{
  return std::clamp(ossia::convert<float>(m_model.inputLevel->value()), 0.f, 1.f);
}

void View::setInputLevel(double value)
{
  if(inputLevel() == float(value))
    return;
  m_edited = true;
  actions.setInputLevel(float(value));
  setToolTip(toolTipOf({Part::Input}));
}

void View::switchInput()
{
  setInputLevel(inputLevel() > 0. ? 0. : m_model.lastInputLevel());
}

void View::startHeights(Hit h, Qt::KeyboardModifiers mods)
{
  m_heights.stop();
  const auto l = m_before.find(m_model.lanes()[h.index].id);
  if(!l)
    return;
  const int length = cellsOf(h.index).length;
  const auto selected = selectedSteps(h.index);
  m_heights.start(
      h.step % length, length, mods & Qt::AltModifier,
      [&](int i) { return selected.contains(i, length); },
      [&](int i) { return blockStart(m_before, *l, i); },
      [&](int i) { return l->trigs[i].velocity; });
}

void View::dragHeights(QPointF pos)
{
  if(!ossia::valid_index(m_pressed.index, m_model.lanes()))
    return;
  auto p = m_before;
  auto& l = p.lane(m_model.lanes()[m_pressed.index].id);
  m_heights.move(
      m_origin.y() - pos.y(), rect(m_pressed).height(), [&](int i, float height) {
    if(ossia::valid_index(i, l.trigs))
      l.trigs[i].velocity = height;
  });
  if(p == m_model.pattern())
    return;
  m_edited = true;
  actions.editPattern(std::move(p));
  setToolTip(toolTipOf(m_pressed));
}

//! From the step pressed to the one there: the same time in all the lanes
//! between them.
void View::selectTo(QPointF pos)
{
  const int lane = std::clamp(laneAt(pos.y()), 0, int(m_model.lanes().size()) - 1);
  const auto from = cellsOf(m_pressed.index), to = cellsOf(lane);
  const int cell = std::clamp(cellAt(pos.x(), to), 0, to.shown - 1);
  const Selection area{
      std::min(m_pressed.step * from.unit, cell * to.unit),
      std::max((m_pressed.step + 1) * from.unit, (cell + 1) * to.unit),
      std::min(lane, m_pressed.index), std::max(lane, m_pressed.index)};
  if(std::exchange(m_selection, area) != area)
    update();
}

Process::BlockEndDrag<Process::StepState> View::blockEndAt(Hit h, QPointF pos) const
{
  using drag = Process::BlockEndDrag<Process::StepState>;
  if(h.part != Part::Step || !ossia::valid_index(h.index, m_model.lanes()))
    return {};
  const auto r = rect(h);
  const auto& p = m_model.pattern();
  const auto l = p.find(m_model.lanes()[h.index].id);
  if(!l || pos.x() < r.right() - drag::grip(r.width()))
    return {};
  const int length = cellsOf(h.index).length;
  drag res{.lane = h.index, .step = h.step % length, .cell = h.step};
  res.before.reserve(length);
  for(int i = 0; i < length; i++)
    res.before.push_back(stepState(p, *l, i));
  return drag::isEnd(res.before, res.step) ? res : drag{};
}

void View::dragBlockEnd(QPointF pos)
{
  const int lane = m_blockEnd.lane;
  if(!ossia::valid_index(lane, m_model.lanes()))
    return;
  const auto c = cellsOf(lane);
  // The edge is between the two steps that are the closest
  const auto steps = m_blockEnd.to(cellAt(pos.x() - c.width / 2., c));
  if(!steps)
    return;
  auto p = m_before;
  auto& l = p.lane(m_model.lanes()[lane].id);
  std::copy_n(steps->begin(), std::min(steps->size(), l.steps.size()), l.steps.begin());
  if(p == m_model.pattern())
    return;
  m_edited = true;
  actions.editPattern(std::move(p));
}

void View::drawSteps(QPointF pos)
{
  const auto count = m_drawn.size();
  Process::alongDrag(std::exchange(m_drawnTo, pos), pos, [&](QPointF on) {
    const auto h = hit(on);
    if(h.part != Part::Step)
      return;
    const std::pair at{h.index, h.step % cellsOf(h.index).length};
    const auto it = std::ranges::lower_bound(m_drawn, at);
    if(it == m_drawn.end() || *it != at)
      m_drawn.insert(it, at);
  });
  if(m_drawn.size() == count)
    return;

  // Ties go from one step to the next whichever way the mouse goes
  auto p = m_before;
  bool changed = false;
  for(const auto& [lane, step] : m_drawn)
    if(ossia::valid_index(lane, m_model.lanes()))
      changed |= setStep(p, p.lane(m_model.lanes()[lane].id), step, m_drawing);
  if(!changed)
    return;
  m_edited = true;
  actions.editPattern(std::move(p));
}

void View::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  const auto pos = event->pos();
  switch(m_drag)
  {
    case Drag::Input:
      setInputLevel(m_level.move(pos.x()));
      break;
    case Drag::Level:
      setLevel(m_pressed.index, *levelOf(m_pressed.part), m_level.move(pos.x()));
      break;
    case Drag::Step: {
      using enum Process::StepHeightDrag::Way;
      const auto way = Process::StepHeightDrag::way(pos - m_origin);
      if(way == Unknown)
        break;
      if(way == Vertical)
      {
        m_drag = Drag::Height;
        dragHeights(pos);
        break;
      }
      m_drag = Drag::Draw;
      clearSelection();
      drawSteps(pos);
      break;
    }
    case Drag::Height:
      dragHeights(pos);
      break;
    case Drag::Draw:
      drawSteps(pos);
      break;
    case Drag::BlockEnd:
      if(!m_blockEnd.moved
         && Process::StepHeightDrag::way(pos - m_origin)
                == Process::StepHeightDrag::Way::Vertical)
      {
        m_drag = Drag::Height;
        dragHeights(pos);
        break;
      }
      dragBlockEnd(pos);
      break;
    case Drag::Value:
      dragValue(pos);
      break;
    case Drag::Bar:
    case Drag::Bars:
      dragBars(pos);
      break;
    case Drag::Select:
      scrollUnder(pos);
      selectTo(pos);
      break;
    case Drag::Reorder:
      if(m_dropAt >= 0 || std::abs(pos.y() - m_origin.y()) > 6.)
      {
        scrollUnder(pos);
        m_dropAt = std::clamp(
            m_first + int(std::lround((pos.y() - lanesTop()) / rowHeight())), m_first,
            m_first + m_layout.shown);
        update();
      }
      break;
    case Drag::None:
      break;
  }
}

void View::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  released(event->pos());
  if(event->button() != Qt::LeftButton)
    return;
  const auto held = std::move(m_held);
  if(m_pressed.part == Part::NewPattern || m_pressed.part == Part::PatternLaunch)
    update(m_patterns->boundingRect());
  if(m_pressed.part == Part::NewLane)
  {
    if(isOnAdd(m_origin) && isOnAdd(event->pos()))
      actions.newLane();
    return;
  }
  if(m_pressed.part == Part::Cut && hit(event->pos()) == m_pressed)
    return actions.chooseCut(m_model.lanes()[m_pressed.index].id);
  const auto drag = std::exchange(m_drag, Drag::None);
  if(drag == Drag::Level && m_edited
     && ossia::valid_index(m_pressed.index, m_model.lanes())
     && m_level.isBack(levelIn(m_pressed.index, *levelOf(m_pressed.part))))
  {
    m_edited = false;
    actions.editCancelled();
  }
  m_bars.stop();
  if(drag == Drag::Step || (drag == Drag::BlockEnd && !m_blockEnd.moved))
  {
    clearSelection();
    m_drawing = Process::StepState::Off;
    m_drawn.clear();
    m_drawnTo = m_origin;
    drawSteps(m_origin);
  }
  if((drag == Drag::BlockEnd || drag == Drag::Height) && m_edited
     && m_model.pattern() == m_before)
  {
    m_edited = false;
    actions.editCancelled();
  }
  if(drag == Drag::Height)
    update();
  if(drag == Drag::Input)
  {
    if(!m_edited)
      switchInput();
    else if(m_level.isBack(inputLevel()) && std::exchange(m_edited, false))
      actions.editCancelled();
  }
  if(std::exchange(m_edited, false))
    actions.editFinished();
  if(const int to = std::exchange(m_dropAt, -1); drag == Drag::Reorder && to >= 0)
  {
    update();
    if(ossia::valid_index(m_pressed.index, m_model.lanes()))
      actions.moveLane(
          m_model.lanes()[m_pressed.index].id, to > m_pressed.index ? to - 1 : to);
  }
}

//! The mouse can be taken away without any release
bool View::sceneEvent(QEvent* event)
{
  if(event->type() == QEvent::ShortcutOverride
     && isKey(static_cast<const QKeyEvent&>(*event)))
  {
    event->accept();
    return true;
  }
  if(event->type() == QEvent::UngrabMouse && inGesture())
    cancelGesture();
  return LayerView::sceneEvent(event);
}

LanePlace View::placeAt(QPointF pos) const noexcept
{
  const double row = m_first + (pos.y() - lanesTop()) / rowHeight();
  const int n = int(m_model.lanes().size());
  if(pos.y() < lanesTop() || pos.y() >= lanesBottom())
    return {};
  const int lane = int(row);
  // The edge between two lanes
  constexpr double edge = 0.2;
  if(row - lane < edge)
    return {lane};
  if(row - lane > 1. - edge)
    return {lane + 1 < n ? lane + 1 : -1};
  return {lane, true};
}

void View::dragEnterEvent(QGraphicsSceneDragDropEvent* event)
{
  const bool ok = actions.canDrop && actions.canDrop(*event->mimeData());
  event->setAccepted(ok);
  if(ok)
    m_dropPlace = placeAt(event->pos());
  update();
}

void View::dragMoveEvent(QGraphicsSceneDragDropEvent* event)
{
  if(!m_dropPlace)
    return;
  event->accept();
  if(const auto place = placeAt(event->pos()); place != *m_dropPlace)
  {
    m_dropPlace = place;
    update();
  }
}

void View::dragLeaveEvent(QGraphicsSceneDragDropEvent* event)
{
  m_dropPlace.reset();
  update();
  event->accept();
}

void View::dropEvent(QGraphicsSceneDragDropEvent* event)
{
  m_dropPlace.reset();
  update();
  event->accept();
  dropReceived(event->pos(), *event->mimeData());
}

void View::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event)
{
  if(const auto h = hit(event->pos()); h.part == Part::Name)
  {
    event->accept();
    if(m_alone)
      actions.renameSelected();
    else
      actions.open(m_model.lanes()[h.index].id);
    return;
  }
  else if(const auto level = levelOf(h.part))
  {
    event->accept();
    enterLevel(h.index, *level, Process::defaultLevel(*level));
    return;
  }
  else if(h.part == Part::LaneLength || h.part == Part::LaneRate)
  {
    event->accept();
    auto p = m_model.pattern();
    auto& l = p.lane(m_model.lanes()[h.index].id);
    if(std::exchange(h.part == Part::LaneLength ? l.length : l.division, 0) != 0)
    {
      actions.editPattern(std::move(p));
      actions.editFinished();
    }
    return;
  }
  mousePressEvent(event);
}
}
