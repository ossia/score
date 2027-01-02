#include "View.hpp"

#include <Process/Dataflow/PortType.hpp>
#include <Process/Style/GridStyle.hpp>
#include <Process/Style/MuteSolo.hpp>
#include <Process/Style/Pixmaps.hpp>
#include <Process/Style/Signals.hpp>
#include <Process/TextEditor.hpp>
#include <Process/Thumbnail.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/graphics/TextInBox.hpp>
#include <score/graphics/widgets/PixmapIconItem.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/FilePath.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>

#include <QCursor>
#include <QFontMetricsF>
#include <QGraphicsScene>
#include <QGraphicsSceneDragDropEvent>
#include <QGraphicsSceneMouseEvent>
#include <QKeyEvent>
#include <QMimeData>
#include <QPainter>
#include <QTimer>

#include <EffectSequencer/LaneSeam.hpp>
#include <NoteRack/Sampler.hpp>

#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>

#include <wobjectimpl.h>
W_OBJECT_IMPL(NoteRack::View)

namespace NoteRack
{
namespace
{
constexpr double margin = 2.;
constexpr double bank_width = 26.;
constexpr double bank_left = 2.;
constexpr double gap = 3.;
constexpr double min_cell = 38.;
constexpr int bank_delay = 400;
constexpr double max_cell = 110.;
constexpr double level_hit = 13.;
constexpr double level_height = 5.;
constexpr double pan_width = 28.;

// Shown alone, from top to bottom
constexpr double pads_part = 0.45;
constexpr double min_pads = 4. * min_cell + margin;
constexpr double split_height = 5.;
constexpr double bar_height = 24.;
constexpr double under_pads = split_height + bar_height;
constexpr double min_nodes = 96.;

constexpr double field_height = 16.;
constexpr double field_gap = 10.;
constexpr double ports_margin = 5.;
constexpr double threshold = 8.;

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

//! The height from which the name and the note of a pad are one above the other
constexpr double tall_pad = 32.;
//! Where its name starts
constexpr double name_left = 7.;
//! Of the line of its name, that moves the pad
constexpr double handle_height = 19.;
//! From there, what it plays is drawn between them
constexpr double picture_from = 52.;
//! From there, the name of the note is under the plus
constexpr double name_and_add = 40.;

int placeOf(int note) noexcept
{
  return ((note + 124) & 0x7F) % 16;
}

//! Without its buttons
View::Hit wholePad(View::Hit h) noexcept
{
  if(h.part > View::Part::Pad && h.part <= View::Part::PadPan)
    h.part = View::Part::Pad;
  return h;
}

bool isOfSelected(View::Part p) noexcept
{
  return p >= View::Part::Color;
}

QString nameOf(const Model& model, const Pad& pad)
{
  return model.isEmpty(pad) ? pad.name : model.padName(pad);
}

double widthOf(const QFont& font, const QString& text)
{
  return std::ceil(QFontMetricsF{font}.horizontalAdvance(text));
}

//! All of its notes where there is room for them
QString notesText(const Pad& pad, double width)
{
  constexpr double wide = 110.;
  return width >= wide ? notesName(pad) : noteName(pad.note);
}

Process::Signals signalsOf(const Model& model, const Pad& pad)
{
  const auto graph = model.graph(pad);
  return graph ? EffectSequencer::laneSignals(*graph) : Process::Signals{};
}

//! There is always something to click: at least the notes of the pad.
Process::Signals barSignals(const Model& model, const Pad& pad)
{
  auto res = signalsOf(model, pad);
  if(res == Process::Signals{})
    res.addIn(Process::PortType::Midi);
  return res;
}

struct Field
{
  View::Part part{};
  double width{};
  QString label;
};
//! Of the bar, in the order in which they are kept when it gets narrow
std::array<Field, 5> fields()
{
  return {
      {{View::Part::Note, 38., View::tr("Note")},
       {View::Part::UpTo, 38., View::tr("Up to")},
       {View::Part::Cuts, 96., View::tr("Cuts")},
       {View::Part::Sends, 38., View::tr("Sends")},
       {View::Part::Gate, 52., {}}}};
}

//! Under all that a tall pad shows: the levels and the name of the note
QRectF lastLine(const QRectF& pad, double left, double right) noexcept
{
  return {left, pad.bottom() - level_hit - 1., right - left, level_hit};
}

//! With dots only where enough is left to read.
void drawName(QPainter& p, const QRectF& r, const QString& name, bool elided)
{
  constexpr double min_elided = 40.;
  score::drawTextIn(
      p, r, Qt::AlignLeft,
      r.width() < min_elided && !elided
          ? name
          : QFontMetricsF{p.font()}.elidedText(name, Qt::ElideRight, r.width()));
}
}

View::View(const Model& model, QGraphicsItem* parent)
    : LayerView{parent}
    , m_model{model}
    , m_open{*this, [this] { return title(); }, [this] {
      actions.open(m_hover.part == Part::Name ? m_selected : m_hover.pad);
    }}
{
  setAcceptHoverEvents(true);
  const auto& pads = model.pads();
  if(const auto bank = model.shownBank())
    m_bank = *bank;
  else if(!pads.empty())
    m_bank = bankOf(pads.front().note);
  const auto front
      = ossia::find_if(pads, [this](auto& p) { return bankOf(p.note) == m_bank; });
  if(model.pad(model.shownPad()))
    selectPad(model.shownPad());
  else if(front != pads.end())
    selectPad(front->id);
  m_known.reserve(pads.size());
  for(const auto& p : pads)
    m_known.push_back(p.id);

  const auto redraw = [this] { update(); };
  con(model, &Model::padsChanged, this, &View::padsChanged);
  model.shownPadChanged.connect<&View::selectPad>(this);
  con(model, &Model::outletsChanged, this, redraw);
  con(model, &Model::propagationChanged, this, redraw);
  con(model, &Model::gateChanged, this, [this] {
    update();
    followHelp();
  });
  con(model, &Model::lightsChanged, this, &View::updateLights);
  con(skin(), &score::Skin::changed, this, redraw);
}

View::~View() = default;

void View::updateLights()
{
  if(std::exchange(m_isPlaying, m_model.isPlaying()) != m_model.isPlaying())
    followHelp();
  const auto& now = m_model.lights();
  const auto before = std::exchange(m_lights, now);
  const auto to = scene();
  if(!to)
    return;
  std::bitset<128> notes;
  const auto light = [](const Model::Lights& l, std::size_t i) {
    return i < l.pads.size() ? l.pads[i] : Model::Lights::PadLight{};
  };
  const auto& pads = m_model.pads();
  for(std::size_t i = 0; i < pads.size(); i++)
    if(light(now, i) != light(before, i))
      notes.set(pads[i].note);
  for(std::size_t n = 0; n < notes.size(); n++)
    if(now.unanswered[n] != before.unanswered[n])
      notes.set(n);

  // Those of an item would be drawn as a single one with all that is between
  std::bitset<banks> lit;
  for(int n = 0; n < std::ssize(now.unanswered); n++)
    if(notes[n])
    {
      lit.set(bankOf(n));
      if(const auto r = cell(n); !r.isEmpty())
        to->update(mapRectToScene(r.adjusted(-1., -1., 1., 1.)));
    }
  for(int b = 0; b < banks; b++)
    if(lit[b])
      to->update(mapRectToScene(rect({Part::Bank, b}).adjusted(-1., -1., 1., 1.)));
}

void View::showBank(int bank)
{
  bank = std::clamp(bank, 0, banks - 1);
  m_model.setShownBank(bank);
  if(std::exchange(m_bank, bank) != bank)
    update();
}

void View::chooseBank(int bank)
{
  showBank(bank);
  if(m_cursor >= 0 && bankOf(m_cursor) != m_bank)
    m_cursor = -1;
  if(const auto pad = m_model.pad(m_selected); pad && bankOf(pad->note) != m_bank)
    selectPad(0);
}

//! What an undo changed or brought back is shown if it is in this bank.
void View::padsChanged()
{
  m_message.clear();
  const auto& pads = m_model.pads();
  const auto added = ossia::find_if(pads, [this](const Pad& p) {
    return !ossia::contains(m_known, p.id) && bankOf(p.note) == m_bank;
  });
  const auto selected = m_model.pad(m_selected);
  if(m_drag == Drag::None)
  {
    if(added != pads.end())
      selectPad(added->id);
    else if(selected && selected->note != m_selectedNote)
      selectPad(m_selected);
  }
  if(m_selected != 0 && !m_model.pad(m_selected))
    selectPad(0);

  for(auto it = m_files.begin(); it != m_files.end();)
    it = m_model.pad(it->first) ? std::next(it) : m_files.erase(it);
  m_known.clear();
  m_known.reserve(pads.size());
  for(const auto& p : pads)
    m_known.push_back(p.id);
  const auto now = m_model.pad(m_selected);
  m_selectedNote = now ? now->note : -1;
  update();
  followHelp();
}

void View::selectPad(int32_t id)
{
  const auto p = m_model.pad(id);
  if(p)
    showBank(bankOf(p->note));
  m_selectedNote = p ? p->note : -1;
  m_model.setShownPad(id);
  if(std::exchange(m_selected, id) != id)
  {
    padSelected(id);
    update();
  }
}

void View::cancelGesture()
{
  release();
  const auto drag = std::exchange(m_drag, Drag::None);
  if(std::exchange(m_edited, false))
    actions.editCancelled();
  if(drag == Drag::Split)
  {
    m_model.setPadsPart(m_splitFrom);
    actions.split();
  }
  if(drag == Drag::Value || drag == Drag::Moving)
    if(const auto pad = m_model.pad(m_selected))
      showBank(bankOf(pad->note));
  m_pressed = {};
  setMessage({});
  update();
}

void View::finishGesture()
{
  release();
  m_drag = Drag::None;
  m_pressed = {};
  if(std::exchange(m_edited, false))
    actions.editFinished();
  update();
}

QColor View::padBody(const Pad& pad, bool enabled) const
{
  QColor body = pad.color != score::ColorRef{}
                    ? style().tint(color(pad.color.getBrush().main)).body
                    : style().header;
  if(!enabled)
    body = mix(style().background, body, 0.5);
  return m_hover == Hit{Part::Pad, pad.note, pad.id} ? mix(body, style().light, 0.08) : body;
}

void View::editName(int32_t id, std::function<void(QString)> done)
{
  const auto pad = m_model.pad(id);
  if(!pad)
    return;
  selectPad(id);
  Process::EditedText look;
  look.drawnByItem = true;
  auto r = rect({Part::Name});
  m_typedPad = id;
  m_typedInBar = !r.isEmpty();
  if(m_typedInBar)
    look.font = skin().Bold10Pt;
  else
  {
    r = typedPlace(*pad);
    if(rect({Part::Pad, pad->note, id}).height() < tall_pad)
      look.font = skin().Medium7Pt;
  }
  m_editor = Process::editText(*this, r, m_model.padName(*pad), std::move(done), look);
}

bool View::isTyped(int32_t pad, bool inBar) const noexcept
{
  return m_editor && m_editor->isVisible() && m_typedPad == pad && m_typedInBar == inBar;
}

QRectF View::typedPlace(const NoteRack::Pad& pad) const noexcept
{
  const auto on = rect({Part::Pad, pad.note, pad.id});
  const auto line = titleRect(pad);
  return on.height() >= tall_pad ? line
                                 : QRectF{line.x(), on.y(), line.width(), on.height()};
}

void View::setAlone(bool b)
{
  if(std::exchange(m_alone, b) != b)
    update();
}

void View::setMessage(QString text)
{
  if(text == m_message)
    return;
  m_message = std::move(text);
  update();
}

double View::minimumAloneHeight() noexcept
{
  return min_pads;
}

bool View::canSplit() const noexcept
{
  return m_alone && height() >= min_pads + under_pads + min_nodes;
}

double View::padsHeight() const noexcept
{
  const double h = height();
  if(!m_alone || h < min_pads + under_pads)
    return h;
  const double part = m_model.padsPart();
  if(!canSplit() || part >= 1.)
    return h - under_pads;
  const double wanted
      = part > 0. ? part * h : std::min(pads_part * h, 4. * max_cell + margin);
  return std::clamp(std::round(wanted), min_pads, h - under_pads - min_nodes);
}

QRectF View::barRect() const noexcept
{
  const double top = padsHeight() + split_height;
  return top < height() ? QRectF{0., top, width(), bar_height} : QRectF{};
}

QRectF View::nodesRect() const noexcept
{
  const auto bar = barRect();
  if(bar.isEmpty() || bar.bottom() >= height())
    return {};
  return {0., bar.bottom(), width(), height() - bar.bottom()};
}

void View::dragSplit(double y)
{
  const double most = height() - under_pads;
  const double part = most - y < min_nodes / 2.
                          ? 1.
                          : std::clamp(y, min_pads, most - min_nodes) / height();
  if(part == m_model.padsPart())
    return;
  m_model.setPadsPart(part);
  update();
  actions.split();
}

std::optional<uint8_t> View::selectedPlace() const noexcept
{
  if(m_model.pad(m_selected) || m_cursor < 0)
    return std::nullopt;
  return uint8_t(m_cursor);
}

void View::selectPlace(int note)
{
  selectPad(0);
  if(std::exchange(m_cursor, note) != note)
    update();
}

double View::cellHeight() const noexcept
{
  return std::max(std::floor((padsHeight() - margin) / 4.), m_alone ? min_cell : 6.);
}

double View::cellWidth() const noexcept
{
  return std::max(std::floor((width() - banksWidth() - margin) / 4.), 8.);
}

double View::padsBottom() const noexcept
{
  return 4. * cellHeight() + margin;
}

double View::banksWidth() const noexcept
{
  return bank_width;
}

double View::padsRight() const noexcept
{
  return banksWidth() + 4. * cellWidth();
}

QRectF View::cell(int note) const noexcept
{
  if(bankOf(note) != m_bank)
    return {};
  const int place = placeOf(note);
  return {
      banksWidth() + (place % 4) * cellWidth(), (3 - place / 4) * cellHeight() + margin,
      cellWidth() - gap, cellHeight() - gap};
}

bool View::has(Part part) const noexcept
{
  return !isOfSelected(part) || (m_alone && m_model.pad(m_selected));
}

QRectF View::fieldRect(Part part) const noexcept
{
  const auto bar = barRect();
  const auto selected = m_model.pad(m_selected);
  const auto place = selectedPlace();
  if(bar.isEmpty() || !(selected || place))
    return {};
  const auto field = [&](double x, double w) -> QRectF {
    return {x, bar.y() + (bar.height() - field_height) / 2., w, field_height};
  };
  const auto& font = skin().Medium8Pt;

  double x = 10.;
  double limit = bar.right() - 4.;
  if(selected)
  {
    const auto menu = field(limit - 18., 18.);
    if(part == Part::Menu)
      return menu;
    const double w = Process::signalsWidth(barSignals(m_model, *selected)) + 2. * ports_margin;
    const auto outlets = field(menu.x() - 6. - w, w);
    if(part == Part::Outlets)
      return outlets;
    limit = outlets.x() - field_gap;

    if(part == Part::Color)
      return field(x, field_height).adjusted(2., 2., -2., -2.);
    x += field_height + 4.;
    const double name
        = std::clamp(
            widthOf(skin().Bold10Pt, m_model.padName(*selected)) + 4.
                + (m_model.graph(*selected) ? Process::titleIconWidth : 0.),
            40., 200.);
    const auto r = field(x, std::max(std::min(name, limit - x), 0.));
    if(part == Part::Name)
      return r;
    x = r.right() + field_gap;
  }
  for(const auto& f : fields())
  {
    if(f.part == Part::Gate && !selected)
      break;
    if(!f.label.isEmpty())
      x += widthOf(font, f.label) + 6.;
    if(x + f.width > limit)
      break;
    if(part == f.part)
      return field(x, f.width);
    if(place)
      break;
    x += f.width + field_gap;
  }
  return {};
}

QRectF View::rect(Hit h) const noexcept
{
  if(!has(h.part))
    return {};
  switch(h.part)
  {
    case Part::Bank: {
      // Two for each row of pads, as high as it
      const int row = (banks - 1 - h.index) / 2;
      const bool second = (banks - 1 - h.index) % 2;
      const double height = cellHeight() - gap;
      const double half = std::floor((height - 1.) / 2.);
      return {
          bank_left, margin + row * cellHeight() + (second ? half + 1. : 0.),
          bank_width - bank_left - gap, second ? height - half - 1. : half};
    }
    case Part::Pad: {
      auto r = cell(h.index);
      if(r.isEmpty())
        return {};
      int count = 0, at = 0;
      for(auto& p : m_model.pads())
        if(p.note == h.index)
        {
          if(p.id == h.pad)
            at = count;
          count++;
        }
      if(count > 1)
        r = {r.x() + at * r.width() / count, r.y(), r.width() / count - 1., r.height()};
      return r;
    }
    case Part::PadPort: {
      const auto pad = m_model.pad(h.pad);
      return pad ? titleRect(*pad) : QRectF{};
    }
    case Part::PadMute:
    case Part::PadSolo:
    case Part::PadVolume:
    case Part::PadPan: {
      const auto pad = m_model.pad(h.pad);
      const auto r = rect({Part::Pad, h.index, h.pad});
      if(!pad)
        return {};
      const bool tall = r.height() >= tall_pad;
      if(h.part == Part::PadVolume || h.part == Part::PadPan)
      {
        if(!tall)
          return {};
        const bool pan = r.width() >= 110.;
        if(!m_alone || r.width() < 76. || (h.part == Part::PadPan && !pan))
          return {};
        const double right = r.right() - 8.;
        if(h.part == Part::PadPan)
          return lastLine(r, right - pan_width, right);
        const double notes
            = name_left + widthOf(skin().Medium7Pt, notesText(*pad, r.width())) + 8.;
        return lastLine(
            r, r.x() + std::max(34., notes), right - (pan ? pan_width + 8. : 0.));
      }
      // Those that are on go before the name, the others after it
      const auto all = Process::MuteSolo::place(r, tall, true, true);
      const double name = r.x() + name_left + widthOf(skin().Medium8Pt, nameOf(m_model, *pad));
      const bool both = m_alone && tall && r.width() >= 96. && all.mute.x() >= name + 2.;
      const auto shown
          = both ? all : Process::MuteSolo::place(r, tall, pad->mute, pad->solo);
      return h.part == Part::PadMute ? shown.mute : shown.solo;
    }
    case Part::Split:
      return m_alone && !barRect().isEmpty()
                 ? QRectF{0., padsHeight(), width(), split_height}
                 : QRectF{};
    case Part::Nodes: {
      const auto pad = m_model.pad(m_selected);
      return m_alone && !(pad && m_model.graph(*pad)) ? nodesRect() : QRectF{};
    }
    case Part::Nothing:
      return {};
    default:
      return fieldRect(h.part);
  }
}

View::Hit View::hit(QPointF pos) const noexcept
{
  if(pos.x() < 0. || pos.y() < 0.)
    return {};
  if(pos.y() >= padsHeight())
  {
    for(auto part :
        {Part::Split, Part::Color, Part::Name, Part::Note, Part::UpTo, Part::Cuts, Part::Sends,
         Part::Gate, Part::Outlets, Part::Menu, Part::Nodes})
      if(rect({part}).contains(pos))
        return {part};
    return {};
  }
  if(pos.x() < banksWidth())
  {
    for(int i = 0; i < banks; i++)
      if(rect({Part::Bank, i}).contains(pos))
        return {Part::Bank, i};
    return {};
  }
  for(int place = 0; place < 16; place++)
  {
    const int note = noteOf(m_bank, place);
    if(!cell(note).contains(pos))
      continue;
    for(auto& p : m_model.pads())
    {
      if(p.note != note)
        continue;
      for(const auto part :
          {Part::PadMute, Part::PadSolo, Part::PadVolume, Part::PadPan, Part::Pad})
        if(rect({part, note, p.id}).contains(pos))
          return {part == Part::Pad && portAt(pos) ? Part::PadPort : part, note, p.id};
    }
    return {Part::Pad, note};
  }
  return {};
}

void View::paint_impl(QPainter* painter) const
{
  auto& p = *painter;
  const auto& sk = skin();
  const QRectF seen = exposedRect();
  p.fillRect(QRectF{0., 0., width(), height()} & seen, sk.Background1.main.brush);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setFont(sk.Medium8Pt);
  paintBanks(p);
  int next = -1;
  for(const auto& pad : m_model.pads())
    next = std::max(next, pad.note + 1);
  for(int place = 0; place < 16; place++)
  {
    const int note = noteOf(m_bank, place);
    paintPad(p, note, next < 0 ? place == 0 : note <= next);
  }
  if(m_alone && seen.bottom() > padsHeight())
    paintBar(p);
  if(!m_message.isEmpty())
    paintMessage(p);
  m_open.painted();
  p.setRenderHint(QPainter::Antialiasing, false);
}

void View::paintMessage(QPainter& p) const
{
  constexpr double pad = 4.;
  constexpr int flags = Qt::AlignCenter | Qt::TextWordWrap;
  const QRectF pads{banksWidth(), margin, 4. * cellWidth() - gap, padsBottom() - margin};
  const QRectF room = pads.adjusted(2. * pad, 2. * pad, -2. * pad, -2. * pad);
  p.setFont(skin().Medium8Pt);
  const QRectF text = p.boundingRect(room, flags, m_message) & room;
  p.setPen(QPen{style().accent, 1.});
  p.setBrush(style().background);
  p.drawRoundedRect(text.adjusted(-pad, -pad, pad, pad), 3., 3.);
  p.setPen(style().light);
  p.drawText(text, flags, m_message);
}

void View::paintBanks(QPainter& p) const
{
  std::array<bool, banks> used{};
  std::array<bool, banks> solo{};
  std::array<uint8_t, banks> lit{};
  const auto& pads = m_model.pads();
  const auto& lights = m_model.lights();
  for(int i = 0; i < std::ssize(pads); i++)
  {
    const int b = bankOf(pads[i].note);
    used[b] = true;
    solo[b] |= pads[i].solo;
    if(ossia::valid_index(i, lights.pads))
      lit[b] = std::max(lit[b], lights.pads[i].hit);
  }
  for(int note = 0; note < std::ssize(lights.unanswered); note++)
    lit[bankOf(note)] = std::max(lit[bankOf(note)], lights.unanswered[note]);
  p.setFont(skin().Medium7Pt);
  for(int i = 0; i < banks; i++)
  {
    const auto r = rect({Part::Bank, i});
    const bool hovered = m_hover == Hit{Part::Bank, i};
    const auto off = used[i] ? mix(style().cell[0], style().on, 0.3) : style().cell[0];
    p.setPen(Qt::NoPen);
    p.setBrush(
        i == m_bank ? style().on
        : hovered   ? mix(off, style().hover, 0.4)
                    : mix(off, style().on, lit[i] / 255.));
    p.drawRoundedRect(r, 2., 2.);
    if(solo[i])
      Process::MuteSolo::paintSoloMark(
          p, r, i == m_bank ? style().buttonText(true) : style().on);
    p.setPen(style().buttonText(i == m_bank));
    if(r.height() >= 9.)
      score::drawTextIn(p, r, Qt::AlignHCenter, noteName(noteOf(i, 0)));
  }
  p.setFont(skin().Medium8Pt);
}

static double levelIn(const Pad& pad, Process::Level level) noexcept
{
  return level == Process::Level::Pan ? pad.pan : pad.volume;
}

static QString levelText(const Pad& pad, Process::Level level)
{
  return Process::levelToText(level, levelIn(pad, level));
}

void View::paintPicture(
    QPainter& p, const NoteRack::Pad& pad, const QRectF& r, const QBrush& brush) const
{
  const auto graph = m_model.graph(pad);
  const auto host = graph ? graph->asHost() : nullptr;
  if(!host || r.width() < 16.)
    return;
  const auto draw = [&](auto paint) {
    p.save();
    p.setClipRect(r, Qt::IntersectClip);
    p.setRenderHint(QPainter::Antialiasing, false);
    const bool complete = paint();
    p.restore();
    if(!complete && !std::exchange(m_refreshing, true))
      QTimer::singleShot(200, this, [this] {
        m_refreshing = false;
        const_cast<View*>(this)->update();
      });
  };
  const auto& app = score::GUIAppContext();
  const auto& painters = app.interfaces<Process::ThumbnailPainterList>();
  const auto& samplers = app.interfaces<PadSamplerList>();
  for(const auto& child : host->childProcesses())
  {
    if(const auto painter = painters.find(child))
    {
      const auto content = child.contentDuration();
      return draw([&] {
        return painter->paint(
            p, child, r, TimeVal::zero(),
            content > TimeVal::zero() ? content : child.duration(), brush);
      });
    }
    for(const auto& sampler : samplers)
      if(sampler.made(child))
        if(const auto file = sampler.file(child); !file.isEmpty())
          return draw([&] {
            return m_files[pad.id].paint(
                p,
                score::locateFilePath(file, score::IDocument::documentContext(m_model)),
                r, brush);
          });
  }
}

QRectF View::titleRect(const NoteRack::Pad& pad) const noexcept
{
  const auto r = rect({Part::Pad, pad.note, pad.id});
  const Process::MuteSolo buttons{
      .mute = rect({Part::PadMute, pad.note, pad.id}),
      .solo = rect({Part::PadSolo, pad.note, pad.id})};
  const double x = r.x() + name_left;
  return {
      x, r.y() + 3., std::max(buttons.left(r, pad.mute, pad.solo) - x, 0.), 15.};
}

QRectF View::nameRect(const NoteRack::Pad& pad) const noexcept
{
  const auto r = rect({Part::Pad, pad.note, pad.id});
  auto line = titleRect(pad);
  if(r.height() >= tall_pad)
  {
    const auto signs = signalsOf(m_model, pad);
    const double name = widthOf(skin().Medium8Pt, nameOf(m_model, pad));
    if(Process::hasRoomForSignals(line, name, signs))
      line.setRight(line.right() - Process::signalsWidth(signs) - 4.);
    return line;
  }
  if(!nameOf(m_model, pad).isEmpty() && line.width() >= 60.)
    line.setRight(
        line.right() - widthOf(skin().Medium7Pt, notesText(pad, r.width())) - 4.);
  return {line.x(), r.y(), line.width(), r.height()};
}

bool View::isOnTitle(const NoteRack::Pad& pad, QPointF pos) const noexcept
{
  const auto r = rect({Part::Pad, pad.note, pad.id});
  const auto line = titleRect(pad);
  return r.height() < tall_pad || (pos.y() >= line.top() && pos.y() < line.bottom());
}

QRectF View::handleRect(const NoteRack::Pad& pad) const noexcept
{
  const auto r = rect({Part::Pad, pad.note, pad.id});
  return r.height() >= tall_pad ? QRectF{r.x(), r.y(), r.width(), handle_height}
                                : QRectF{r.x(), r.y(), name_left, r.height()};
}

std::optional<Process::TitleLine> View::title() const
{
  if(!m_mouse || m_alone || m_drag == Drag::Moving)
    return std::nullopt;
  const bool inBar = m_hover.part == Part::Name;
  const auto pad = m_model.pad(inBar ? m_selected : m_hover.pad);
  if(!pad || !m_model.graph(*pad))
    return std::nullopt;
  if(inBar)
    return Process::titleLine(
        skin().Bold10Pt, rect({Part::Name}), m_model.padName(*pad));
  const auto r = rect({Part::Pad, pad->note, pad->id});
  if(m_hover.part != Part::Pad || r.height() < 9. || !isOnTitle(*pad, *m_mouse))
    return std::nullopt;
  return Process::titleLine(
      r.height() >= tall_pad ? skin().Medium8Pt : skin().Medium7Pt, nameRect(*pad),
      nameOf(m_model, *pad));
}

const Process::Port* View::portAt(QPointF pos) const noexcept
{
  for(const auto& pad : m_model.pads())
  {
    const auto r = rect({Part::Pad, pad.note, pad.id});
    if(!r.contains(pos))
      continue;
    if(r.height() < tall_pad)
      return nullptr;
    const auto sign = Process::signalAt(
        pos, titleRect(pad), widthOf(skin().Medium8Pt, nameOf(m_model, pad)),
        signalsOf(m_model, pad));
    if(!sign)
      return nullptr;
    if(!sign->input)
      return m_model.outletList().of(pad.id, sign->type);
    return sign->type == Process::PortType::Midi ? m_model.inlet.get() : nullptr;
  }
  return nullptr;
}

void View::paintBorder(QPainter& p, const QRectF& r) const
{
  const auto pad = m_model.pad(m_selected);
  const auto graph = pad ? m_model.graph(*pad) : nullptr;
  const bool selected = graph ? graph->selection.get() : m_model.selection.get();
  (selected ? Process::GridStyle::selected : Process::GridStyle::current)(p, r, 3.);
}

void View::paintPad(QPainter& p, int note, bool markAtRest) const
{
  const auto& sk = skin();
  const auto whole = cell(note);
  if(!whole.intersects(exposedRect()))
    return;
  const auto& pads = m_model.pads();
  const auto& lights = m_model.lights().pads;
  const uint8_t unanswered = m_model.lights().unanswered[note];
  const auto selected = m_model.pad(m_selected);
  const bool tall = whole.height() >= tall_pad;
  const auto outline = [&](const QRectF& r, const QColor& c, double w) {
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen{c, w});
    p.drawRoundedRect(r.adjusted(w / 2., w / 2., -w / 2., -w / 2.), 3., 3.);
  };

  const bool target = m_drop ? m_filled[note]
                             : m_drag == Drag::Moving && m_hover.part == Part::Pad
                                   && m_hover.index == note
                                   && m_hover.pad != m_pressed.pad;
  bool any = false;
  for(int i = 0; i < std::ssize(pads); i++)
  {
    const auto& pad = pads[i];
    if(pad.note != note)
      continue;
    any = true;
    const Hit h{Part::Pad, note, pad.id};
    const auto r = rect(h);
    const bool empty = m_model.isEmpty(pad);
    const bool enabled = !empty && NoteRack::isEnabled(pads, pad);
    const bool colored = pad.color != score::ColorRef{};
    const QColor own = colored ? color(pad.color.getBrush().main) : style().accent;
    const uint8_t hit = ossia::valid_index(i, lights) ? lights[i].hit : 0;
    const double light = (empty ? std::max(hit, unanswered) : hit) / 255.;
    const bool open = m_model.gateOf(pad) == Gate::Toggle && ossia::valid_index(i, lights)
                      && lights[i].open;

    const auto tint = style().tint(own);
    const QColor body = padBody(pad, enabled);
    p.setPen(Qt::NoPen);
    p.setBrush(mix(body, own, 0.75 * light));
    p.drawRoundedRect(r, 3., 3.);
    {
      auto lighter = style().light;
      lighter.setAlphaF(0.1);
      p.save();
      p.setClipRect(handleRect(pad), Qt::IntersectClip);
      p.setBrush(lighter);
      p.drawRoundedRect(r, 3., 3.);
      p.restore();
    }
    p.setBrush(mix(enabled ? tint.border : style().cell[0], style().light, light));
    p.drawRoundedRect(QRectF{r.x(), r.y(), 3., r.height()}, 1.5, 1.5);

    if(open)
    {
      p.setBrush(style().light);
      p.drawRect(QRectF{r.x() + 3., r.bottom() - 2., r.width() - 6., 2.});
    }

    const Process::MuteSolo buttons{
        .mute = rect({Part::PadMute, note, pad.id}),
        .solo = rect({Part::PadSolo, note, pad.id})};
    const auto& [mute, solo] = buttons;
    const auto volume = rect({Part::PadVolume, note, pad.id});
    const auto pan = rect({Part::PadPan, note, pad.id});
    const auto text = r.adjusted(name_left, 2., -3., -2.);
    const auto pen = enabled || light > 0.5 ? sk.Light.main.pen1 : sk.Gray.main.pen1;
    const bool dragged = m_drag == Drag::Level && m_pressed.pad == pad.id;
    const auto name = dragged ? levelText(pad, *levelOf(m_pressed.part))
                              : nameOf(m_model, pad);
    const double right = buttons.left(r, pad.mute, pad.solo);
    auto named = nameRect(pad);
    const bool typed = isTyped(pad.id, false);
    const auto shortened = m_hover == h ? m_open.textWidth() : std::nullopt;
    if(shortened)
      named.setWidth(*shortened);
    if(tall)
    {
      if(r.height() >= picture_from)
        paintPicture(
            p, pad, r.adjusted(8., 19., -8., -17.),
            QBrush{enabled ? tint.content : mix(body, tint.content, 0.4)});
      p.setFont(sk.Medium8Pt);
      p.setPen(pen);
      if(typed)
      {
        m_editor->draw(p, typedPlace(pad), pen.color());
      }
      else
      {
        Process::paintSignals(
            p, titleRect(pad), widthOf(p.font(), nameOf(m_model, pad)),
            signalsOf(m_model, pad));
        drawName(p, named, name, shortened.has_value());
      }
      p.setFont(sk.Medium7Pt);
      p.setPen(empty ? pen : QPen{mix(style().label, style().light, light)});
      score::drawTextIn(
          p, lastLine(r, text.left(), text.right()), Qt::AlignLeft, notesText(pad, r.width()));
    }
    else if(r.height() >= 9.)
    {
      p.setFont(sk.Medium7Pt);
      const double line = std::max(right - text.x(), 0.);
      const bool room = name.isEmpty() || line >= 60.;
      if(room && !typed)
      {
        p.setPen(empty ? pen : QPen{mix(style().label, style().light, light)});
        score::drawTextIn(
            p, QRectF{text.x(), r.y(), line, r.height()},
            name.isEmpty() ? Qt::AlignLeft : Qt::AlignRight, notesText(pad, r.width()));
      }
      p.setPen(pen);
      if(typed)
        m_editor->draw(p, typedPlace(pad), pen.color());
      else
        drawName(p, named, name, shortened.has_value());
    }
    p.setFont(sk.Medium8Pt);
    if(!mute.isEmpty())
      style().toggle(
          p, mute, tr("M"), pad.mute, m_hover == Hit{Part::PadMute, note, pad.id});
    if(!solo.isEmpty())
      style().toggle(
          p, solo, tr("S"), pad.solo, m_hover == Hit{Part::PadSolo, note, pad.id});
    p.setRenderHint(QPainter::Antialiasing, false);
    for(const auto& [at, level] :
        {std::pair{volume, Process::Level::Volume}, std::pair{pan, Process::Level::Pan}})
      if(!at.isEmpty())
        Process::paintLevel(
            p,
            QRectF{
                at.x(), at.center().y() - level_height / 2., at.width(),
                level_height},
            level, levelIn(pad, level));
    p.setRenderHint(QPainter::Antialiasing, true);

    if(selected && pad.id == m_selected)
      paintBorder(p, r);
    else if(selected && m_alone && ossia::contains(selected->cuts, pad.id))
      outline(r, color(sk.Warn3.main), 1.);
    buttons.paintMarks(p, r, pad.mute, pad.solo);
  }

  if(!any)
  {
    const bool hovered = m_hover.part == Part::Pad && m_hover.index == note;
    p.setPen(Qt::NoPen);
    p.setBrush(
        mix(mix(style().background, style().cell[0], hovered ? 0.6 : 0.25),
            style().accent, 0.75 * unanswered / 255.));
    p.drawRoundedRect(whole, 3., 3.);
    if(target || hovered || markAtRest)
      style().emptyPlace(
          p, whole,
          target    ? Process::Place::Lands
          : hovered ? Process::Place::Hovered
                    : Process::Place::RestLater,
          score::buttonTile(*this, m_onAdd));
    if(m_alone && selectedPlace() == note)
      paintBorder(p, whole);
    if(whole.height() >= (hovered ? name_and_add : 9.))
    {
      p.setFont(sk.Medium7Pt);
      p.setPen(
          mix(mix(style().background, style().label, 0.6), style().light,
              unanswered / 255.));
      const auto text = whole.adjusted(13., 0., -3., 0.);
      score::drawTextIn(
          p, tall ? lastLine(whole, text.left(), text.right()) : text, Qt::AlignLeft,
          noteName(note));
      p.setFont(sk.Medium8Pt);
    }
  }
  if(m_showCursor && hasFocus()
     && (selected ? selected->note == note : m_cursor == note))
  {
    paintBorder(p, selected ? rect({Part::Pad, note, m_selected}) : whole);
  }
  if(target && any)
    outline(whole, color(sk.Base4.main), 2.);
}

std::optional<Process::Level> View::levelOf(Part part) noexcept
{
  switch(part)
  {
    case Part::PadVolume:
      return Process::Level::Volume;
    case Part::PadPan:
      return Process::Level::Pan;
    default:
      return std::nullopt;
  }
}

void View::paintBar(QPainter& p) const
{
  const auto& sk = skin();
  const auto bar = barRect();
  if(bar.isEmpty())
    return;
  const auto split = rect({Part::Split});
  const bool held = m_drag == Drag::Split || (canSplit() && m_hover.part == Part::Split);
  p.setRenderHint(QPainter::Antialiasing, false);
  p.fillRect(split, held ? style().hover : style().background);
  p.fillRect(
      QRectF{std::round(split.center().x()) - 12., split.y() + 2., 24., 1.},
      held ? style().light : style().label);
  p.fillRect(bar, style().header);
  p.setRenderHint(QPainter::Antialiasing, true);

  if(const auto nodes = rect({Part::Nodes}); !nodes.isEmpty())
    style().emptyPlace(
        p, nodes.adjusted(4., 4., -4., -4.),
        m_drop                         ? m_drop->part == Part::Nodes ? Process::Place::Lands
                                                                     : Process::Place::Fits
        : m_hover.part == Part::Nodes ? Process::Place::Hovered
                                      : Process::Place::Rest,
        score::buttonTile(*this, m_onAdd));

  const auto selected = m_model.pad(m_selected);
  const auto place = selectedPlace();
  const auto value = [&](Part part, const QString& text, bool own = true) {
    const auto r = rect({part});
    if(!r.isEmpty())
      style().value(p, r, text, m_hover.part == part, own);
  };
  p.setFont(sk.Medium8Pt);
  for(const auto& f : fields())
    if(const auto r = fieldRect(f.part); !r.isEmpty() && !f.label.isEmpty())
    {
      p.setPen(style().label);
      score::drawTextIn(
          p, QRectF{r.x() - 100., r.y(), 94., r.height()}, Qt::AlignRight, f.label);
    }
  if(place)
    if(const auto r = fieldRect(Part::Note); !r.isEmpty())
      style().value(p, r, noteName(*place), false);
  if(!selected)
    return;

  const auto& pad = *selected;
  const bool colored = pad.color != score::ColorRef{};
  const QColor own = colored ? color(pad.color.getBrush().main) : style().accent;
  p.setPen(Qt::NoPen);
  p.setBrush(own);
  p.drawRect(QRectF{bar.x(), bar.y(), 3., bar.height()});
  p.drawRoundedRect(rect({Part::Color}), 2., 2.);
  if(m_hover.part == Part::Color)
  {
    p.setBrush(Qt::NoBrush);
    p.setPen(sk.Light.main.pen1);
    p.drawRoundedRect(rect({Part::Color}), 2., 2.);
  }
  p.setFont(sk.Bold10Pt);
  p.setPen(sk.Light.main.pen1);
  auto named = rect({Part::Name});
  const auto shortened
      = m_hover.part == Part::Name ? m_open.textWidth() : std::nullopt;
  if(shortened)
    named.setWidth(*shortened);
  if(isTyped(pad.id, true))
    m_editor->draw(p, rect({Part::Name}), p.pen().color());
  else
    drawName(p, named, m_model.padName(pad), shortened.has_value());
  p.setFont(sk.Medium8Pt);

  value(Part::Note, noteName(pad.note));
  value(Part::UpTo, noteName(pad.lastNote()), pad.notesAbove > 0);
  value(Part::Sends, noteName(pad.sentNote()), pad.sends.has_value());
  value(Part::Gate, gateName(m_model.gateOf(pad)), pad.gate.has_value());
  QStringList cuts;
  cuts.reserve(pad.cuts.size() + 1);
  if(pad.cutsItself)
    cuts.push_back(tr("Itself"));
  for(const auto id : pad.cuts)
    if(const auto other = m_model.pad(id))
      cuts.push_back(m_model.padName(*other));
  value(Part::Cuts, cuts.isEmpty() ? tr("None") : cuts.join(", "));

  // A ring for an outlet of its own
  const auto ports = rect({Part::Outlets});
  if(m_hover.part == Part::Outlets)
  {
    p.setPen(Qt::NoPen);
    p.setBrush(style().hoveredButton);
    p.drawRoundedRect(ports, 2., 2.);
  }
  Process::Signals own_outlets;
  for(const auto type : outputTypes)
    if(m_model.outletList().own(pad.id, type))
      own_outlets.addOut(type);
  Process::drawSignals(
      p, {ports.x() + ports_margin, ports.center().y()}, barSignals(m_model, pad),
      own_outlets.gives);

  const auto menu = rect({Part::Menu});
  const double x = std::round(menu.center().x()), y = std::round(menu.center().y());
  score::paintButtonTile(
      p, QRectF{x - 8., y - 8., 16., 16.} & menu, skin().WidgetPalette,
      score::buttonTile(*this, m_hover.part == Part::Menu));
  const auto ink = Process::iconColor(Process::IconState::On, style().header);
  for(const double dy : {-5., -1., 3.})
    p.fillRect(QRectF{x - 5., y + dy, 10., 2.}, ink);
}

QString View::toolTipOf(Hit h) const
{
  const auto pad = isOfSelected(h.part) ? m_model.pad(m_selected) : m_model.pad(h.pad);
  switch(h.part)
  {
    case Part::Bank:
      return tr("Pads from %1 to %2")
          .arg(noteName(noteOf(h.index, 0)), noteName(noteOf(h.index, 15)));
    case Part::Pad:
      if(!pad)
        return tr("%1 (%2)").arg(noteName(h.index)).arg(h.index);
      {
        auto res = tr("%1, played by %2 (%3)")
                       .arg(m_model.padName(*pad), noteName(h.index))
                       .arg(h.index);
        if(const auto s = Process::signalsText(signalsOf(m_model, *pad)); !s.isEmpty())
          res += '\n' + s;
        if(m_model.isEmpty(*pad))
          res += '\n' + tr("Silent: there is nothing in it");
        else if(pad->mute)
          res += '\n' + tr("Silent: it is muted");
        else if(!NoteRack::isEnabled(m_model.pads(), *pad))
          res += '\n' + tr("Silent: another pad is in solo");
        else if(!m_model.isPlaying())
          res += '\n' + tr("Silent: score does not play the rack");
        return res;
      }
    case Part::PadPort: {
      const auto port = m_mouse ? portAt(*m_mouse) : nullptr;
      return port ? port->name() : QString{};
    }
    case Part::PadMute:
      return tr("Mute");
    case Part::PadSolo:
      return tr("Solo");
    case Part::PadVolume:
    case Part::PadPan: {
      const auto which = *levelOf(h.part);
      return pad ? Process::levelHelp(which, levelIn(*pad, which)) : QString{};
    }
    case Part::Color:
      return tr("Color");
    case Part::Name:
      return pad ? m_model.padName(*pad) : QString{};
    case Part::Note:
      return tr("Note that plays the pad");
    case Part::UpTo:
      return tr("Highest note that plays the pad");
    case Part::Sends:
      return pad && pad->sends ? tr("Note that its processes receive")
                               : tr("Note that its processes receive: that of the pad");
    case Part::Cuts:
      return tr("Pads that a hit silences");
    case Part::Gate:
      return pad && m_model.gateOf(*pad) == Gate::Toggle
                 ? tr("Toggle: it plays from a hit to the next one")
                 : tr("Hold: it plays while a note is held");
    case Part::Outlets:
      return pad ? tr("Outlets") + '\n' + Process::signalsText(barSignals(m_model, *pad))
                 : QString{};
    case Part::Menu:
      return tr("Menu of the pad");
    case Part::Nodes:
      return tr("Add a process");
    case Part::Split:
    case Part::Nothing:
      break;
  }
  return {};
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
  const bool onAdd = isOnAdd(h, event->pos());
  const bool moved
      = (std::exchange(m_hover, h) != h) | (std::exchange(m_onAdd, onAdd) != onAdd);
  if(h.part == Part::Note || h.part == Part::UpTo || h.part == Part::Sends)
    showCursor(Qt::SizeVerCursor);
  else if(h.part == Part::Split && canSplit())
    showCursor(Qt::SplitVCursor);
  else
    showCursor(Qt::ArrowCursor);
  if(moved)
    update();
  m_open.refresh();
  setToolTip(toolTipOf(h));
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

bool View::isOnAdd(Hit h, QPointF pos) const noexcept
{
  if(h.pad != 0 || (h.part != Part::Pad && h.part != Part::Nodes))
    return false;
  auto r = rect(h);
  if(h.part == Part::Nodes)
    r.adjust(4., 4., -4., -4.);
  return Process::GridStyle::emptyPlaceSign(r).contains(pos);
}

uint8_t View::velocityAt(const QRectF& pad, double y) noexcept
{
  static constexpr double least = 20., most = 127.;
  const double down = std::clamp((y - pad.top()) / pad.height(), 0., 1.);
  return uint8_t(std::lround(least + down * (most - least)));
}

void View::release()
{
  if(const auto id = std::exchange(m_played, 0); id != 0)
    actions.play(id, 0);
}

void View::play(Hit h, double y)
{
  if(h.pad == m_played)
    return;
  release();
  if(h.pad == 0)
    return;
  m_played = h.pad;
  actions.play(h.pad, velocityAt(rect(h), y));
}

void View::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  pressed(event->pos());
  if(event->button() != Qt::LeftButton)
    return;

  release();
  setMessage({});
  m_drag = Drag::None;
  m_edited = false;
  m_origin = event->pos();
  const auto h = m_pressed = hit(event->pos());
  if(h.part == Part::Menu)
    update();
  m_showCursor = false;
  if(h.part == Part::Pad)
    m_cursor = h.index;
  if(h.part == Part::Pad && h.pad != 0)
  {
    play(h, event->pos().y());
    selectPad(h.pad);
    const auto pad = m_model.pad(h.pad);
    m_drag = pad && handleRect(*pad).contains(event->pos()) ? Drag::Pad : Drag::Playing;
    return;
  }

  if(h.part == Part::Pad)
    selectPad(0);
  else if(h.pad != 0)
    selectPad(h.pad);
  const auto pad = m_model.pad(m_selected);
  const auto edit = [&](auto f) {
    if(!pad)
      return;
    auto p = *pad;
    f(p);
    actions.edit(std::move(p));
    actions.editFinished();
  };
  switch(h.part)
  {
    case Part::Bank:
      chooseBank(h.index);
      break;
    case Part::PadPort:
      if(const auto port = portAt(event->pos()))
        actions.selectPort(*port);
      break;
    case Part::PadMute:
      edit([](auto& p) { p.mute = !p.mute; });
      break;
    case Part::PadSolo:
      edit([](auto& p) { p.solo = !p.solo; });
      break;
    case Part::Split:
      if(!canSplit())
        break;
      m_drag = Drag::Split;
      m_splitFrom = m_model.padsPart();
      m_origin.ry() -= padsHeight();
      break;
    case Part::Note:
    case Part::UpTo:
    case Part::Sends:
      m_drag = Drag::Value;
      m_value = h.part == Part::Note   ? pad->note
                : h.part == Part::UpTo ? pad->lastNote()
                                       : pad->sentNote();
      break;
    case Part::PadVolume:
    case Part::PadPan: {
      const auto which = *levelOf(h.part);
      m_drag = Drag::Level;
      m_level.start(which, event->pos().x(), rect(h).width(), levelIn(*pad, which));
      update();
      break;
    }
    default:
      // On release: they open a popup.
      break;
  }
}

void View::dragValue(QPointF pos)
{
  const auto pad = m_model.pad(m_selected);
  const int v = std::clamp(
      m_value + int(std::lround((m_origin.y() - pos.y()) / 6.)),
      pad && m_pressed.part == Part::UpTo ? pad->note : 0, 127);
  if(!pad || (v == m_value && !m_edited))
    return;
  auto p = *pad;
  if(m_pressed.part == Part::Note)
    p.note = uint8_t(v);
  else if(m_pressed.part == Part::UpTo)
    p.notesAbove = uint8_t(v - p.note);
  else
    p.sends = uint8_t(v);
  m_edited = true;
  actions.edit(std::move(p));
  if(m_pressed.part == Part::Note)
    showBank(bankOf(v));
}

void View::setLevel(Process::Level level, double value)
{
  const auto pad = m_model.pad(m_selected);
  if(!pad || levelIn(*pad, level) == float(value))
    return;
  auto p = *pad;
  (level == Process::Level::Pan ? p.pan : p.volume) = value;
  m_edited = true;
  actions.edit(std::move(p));
  setToolTip(Process::levelHelp(level, value));
}

void View::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  const auto pos = event->pos();
  switch(m_drag)
  {
    case Drag::Level:
      setLevel(*levelOf(m_pressed.part), m_level.move(pos.x()));
      break;
    case Drag::Value:
      dragValue(pos);
      break;
    case Drag::Split:
      dragSplit(pos.y() - m_origin.y());
      break;
    case Drag::Pad:
      if((pos - m_origin).manhattanLength() < threshold)
        break;
      release();
      m_drag = Drag::Moving;
      [[fallthrough]];
    case Drag::Moving: {
      if(const auto w = event->widget();
         w && !w->rect().contains(w->mapFromGlobal(event->screenPos())))
      {
        const auto id = m_pressed.pad;
        cancelGesture();
        ungrabMouse();
        actions.dragOut(id);
        break;
      }
      const auto h = wholePad(hit(pos));
      if(std::exchange(m_hover, h) != h)
        update();
      if(h.part == Part::Bank)
        showBank(h.index);
      break;
    }
    case Drag::Playing: {
      const auto h = wholePad(hit(pos));
      if(std::exchange(m_hover, h) != h)
        update();
      play(h, pos.y());
      break;
    }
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
  release();
  if(m_pressed.part == Part::Menu)
    update();
  const auto drag = std::exchange(m_drag, Drag::None);
  if(drag == Drag::Level)
  {
    update();
    if(const auto pad = m_model.pad(m_selected);
       m_edited && pad && m_level.isBack(levelIn(*pad, *levelOf(m_pressed.part)))
       && std::exchange(m_edited, false))
      actions.editCancelled();
  }
  if(std::exchange(m_edited, false))
    actions.editFinished();
  if(drag == Drag::Split)
    return update();

  auto h = hit(event->pos());
  if(drag == Drag::Moving)
  {
    h = wholePad(h);
    update();
    if(h.part == Part::Pad && h.index != m_pressed.index)
      return actions.move(m_pressed.pad, h.pad, uint8_t(h.index));
    setMessage({});
    selectPad(m_selected);
    return;
  }
  if(h != m_pressed)
    return;
  const bool adds = isOnAdd(h, m_origin) && isOnAdd(h, event->pos());
  switch(h.part)
  {
    case Part::Pad:
      if(adds)
        actions.newPad(uint8_t(h.index));
      break;
    case Part::Color:
      actions.chooseColor(m_selected);
      break;
    case Part::Nodes:
      if(!adds)
        break;
      if(m_model.pad(m_selected))
        actions.addTo(m_selected);
      else
        actions.newPad(selectedPlace());
      break;
    case Part::Cuts:
      actions.chooseCuts(m_selected);
      break;
    case Part::Gate:
      actions.chooseGate(m_selected);
      break;
    case Part::Outlets:
      actions.chooseOutlets(m_selected);
      break;
    case Part::Menu:
      actions.menu(m_selected);
      break;
    default:
      break;
  }
}

void View::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event)
{
  const auto h = hit(event->pos());
  if(event->button() == Qt::LeftButton)
  {
    if(const auto level = levelOf(h.part))
    {
      event->accept();
      selectPad(h.pad);
      enterLevel(*level, Process::defaultLevel(*level));
      return;
    }
    if(h.part == Part::Name)
    {
      event->accept();
      if(const auto pad = m_model.pad(m_selected);
         !m_alone && pad && m_model.graph(*pad))
        actions.open(m_selected);
      else
        actions.rename(m_selected);
      return;
    }
    if(const auto pad = m_model.pad(m_selected);
       pad && (h.part == Part::Sends || h.part == Part::UpTo))
    {
      event->accept();
      auto p = *pad;
      if(h.part == Part::Sends)
        p.sends.reset();
      else
        p.notesAbove = 0;
      if(p != *pad)
      {
        actions.edit(std::move(p));
        actions.editFinished();
      }
      return;
    }
    if(h.part == Part::Split)
    {
      event->accept();
      m_model.setPadsPart(0.);
      update();
      actions.split();
      return;
    }
    if(const auto pad = m_model.pad(h.pad);
       !m_alone && h.part == Part::Pad && pad && m_model.graph(*pad)
       && isOnTitle(*pad, event->pos()))
    {
      event->accept();
      actions.open(h.pad);
      return;
    }
  }
  mousePressEvent(event);
}

void View::enterLevel(Process::Level level, double value)
{
  setLevel(level, value);
  if(std::exchange(m_edited, false))
    actions.editFinished();
}

//! The mouse can be taken away without any release
bool View::sceneEvent(QEvent* event)
{
  if(event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut)
    update();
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

void View::keyPressEvent(QKeyEvent* event)
{
  event->setAccepted(isKey(*event));
  if(!event->isAccepted() || inGesture())
    return;
  m_showCursor = true;
  setMessage({});
  switch(event->key())
  {
    case Qt::Key_Left:
      moveCursor(-1, 0);
      break;
    case Qt::Key_Right:
      moveCursor(1, 0);
      break;
    case Qt::Key_Up:
      moveCursor(0, 1);
      break;
    case Qt::Key_Down:
      moveCursor(0, -1);
      break;
    case Qt::Key_F2:
      actions.renameSelected();
      break;
    case Qt::Key_M:
      actions.muteSelected();
      break;
    case Qt::Key_D:
      actions.duplicateSelected();
      break;
    default:
      break;
  }
  update();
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

//! To the first pad of a note, or to its place when none has it.
void View::setCursorNote(int note, bool last)
{
  const auto& pads = m_model.pads();
  const auto on = [note](const Pad& p) { return p.note == note; };
  int32_t id = 0;
  for(const auto& p : pads)
    if(on(p) && (id == 0 || last))
      id = p.id;
  showBank(bankOf(note));
  selectPad(id);
  m_cursor = note;
}

void View::moveCursor(int dx, int dy)
{
  const auto selected = m_model.pad(m_selected);
  const int note = selected ? selected->note : m_cursor;
  if(note < 0 || bankOf(note) != m_bank)
    return setCursorNote(noteOf(m_bank, 0), false);

  // Several pads can have the note
  if(selected && dx != 0)
  {
    int32_t before = 0;
    bool past = false;
    for(const auto& p : m_model.pads())
    {
      if(p.note != note)
        continue;
      if(p.id == m_selected)
      {
        if(dx < 0)
          break;
        past = true;
      }
      else if(past)
      {
        return selectPad(p.id);
      }
      else
      {
        before = p.id;
      }
    }
    if(dx < 0 && before != 0)
      return selectPad(before);
  }

  const int place = placeOf(note);
  const int column = place % 4 + dx;
  const int row = m_bank * 4 + place / 4 + dy;
  if(column >= 0 && column < 4 && row >= 0 && row < banks * 4)
    setCursorNote(noteOf(row / 4, row % 4 * 4 + column), dx < 0);
}

bool View::addProcessAt(QPointF scenePos)
{
  const auto pos = mapFromScene(scenePos);
  const auto h = hit(pos);
  if(pos.y() >= padsHeight() && h.part != Part::Nodes)
    return false;
  if(h.part == Part::Nodes && m_selected != 0)
    actions.addTo(m_selected);
  else if(h.part == Part::Nodes)
    actions.newPad(selectedPlace());
  else if(h.pad != 0)
    actions.addTo(h.pad);
  else
    actions.newPad(h.part == Part::Pad ? std::optional{uint8_t(h.index)} : std::nullopt);
  return true;
}

void View::dragEnterEvent(QGraphicsSceneDragDropEvent* event)
{
  const bool ok = actions.canDrop && actions.canDrop(*event->mimeData());
  event->setAccepted(ok);
  if(ok)
  {
    m_dropped = actions.droppedPads ? actions.droppedPads(*event->mimeData())
                                    : decltype(m_dropped){std::nullopt};
    readDropKeys(*event);
    dragOver(event->pos());
  }
  update();
}

PadPlace View::placeAt(QPointF pos) const noexcept
{
  const auto h = hit(pos);
  if(h.pad != 0)
    return {.pad = h.pad};
  if(h.part == Part::Pad)
    return {.note = uint8_t(h.index)};
  if(const auto place = selectedPlace(); place && h.part >= Part::Nodes)
    return {.note = *place};
  if(pos.y() > padsHeight())
    return {.pad = m_selected};
  return {};
}

bool View::readDropKeys(QGraphicsSceneDragDropEvent& event)
{
  const bool named = event.modifiers() & Qt::ShiftModifier;
  // Elsewhere this key moves the files
  if(event.mimeData()->hasUrls() && event.possibleActions().testFlag(Qt::CopyAction))
    event.setDropAction(Qt::CopyAction);
  return std::exchange(m_dropByName, named) != named;
}

void View::dragOver(QPointF pos)
{
  m_drop = hit(pos);
  m_filled.reset();
  const auto asked
      = m_dropByName ? m_dropped : decltype(m_dropped)(m_dropped.size(), std::nullopt);
  for(const auto& place : filledPads(m_model, placeAt(pos), asked))
    if(place)
      m_filled.set(*place->note & 0x7F);
}

void View::dragMoveEvent(QGraphicsSceneDragDropEvent* event)
{
  if(!m_drop)
    return;
  event->accept();
  const auto h = hit(event->pos());
  if(const bool same = h == *m_drop; !readDropKeys(*event) && same)
    return;
  dragOver(event->pos());
  // Not when they are only on the way to the pads
  if(h.part == Part::Bank)
    m_bankTimer.start(bank_delay, this);
  else
    m_bankTimer.stop();
  update();
}

void View::timerEvent(QTimerEvent* event)
{
  if(event->timerId() != m_bankTimer.timerId())
    return LayerView::timerEvent(event);
  m_bankTimer.stop();
  if(m_drop && m_drop->part == Part::Bank)
    chooseBank(m_drop->index);
}

void View::dragLeaveEvent(QGraphicsSceneDragDropEvent* event)
{
  m_drop.reset();
  m_bankTimer.stop();
  update();
  event->accept();
}

void View::dropEvent(QGraphicsSceneDragDropEvent* event)
{
  m_drop.reset();
  m_bankTimer.stop();
  update();
  event->accept();
  readDropKeys(*event);
  dropReceived(event->pos(), *event->mimeData());
}
}
