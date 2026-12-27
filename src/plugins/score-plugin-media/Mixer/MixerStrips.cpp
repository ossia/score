#include "MixerStrips.hpp"

#include <State/MessageListSerialization.hpp>

#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortAddressComboBox.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/Dataflow/PortListWidget.hpp>
#include <Process/Process.hpp>

#include <Scenario/Commands/Interval/MakeBus.hpp>
#include <Scenario/Commands/Interval/SetMuteSolo.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Audio/AudioBus.hpp>
#include <Audio/AudioRouting.hpp>
#include <Audio/PortGain.hpp>
#include <Execution/DocumentPlugin.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/Skin.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/GainScale.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/CursorTheme.hpp>
#include <score/widgets/HelpInteraction.hpp>

#include <ossia/audio/audio_parameter.hpp>
#include <ossia/dataflow/telemetry.hpp>
#include <ossia/network/base/node.hpp>
#include <ossia/network/dataspace/gain.hpp>

#include <QLineEdit>
#include <QApplication>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QDoubleSpinBox>
#include <QDrag>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <cmath>

#include <functional>
#include <utility>

namespace Mixer
{
namespace
{
constexpr score::GainScale gain_scale{};
constexpr double floor_db = score::GainScale::silence_db;

// Every row keeps its place when empty, so that strips line up.
void keepPlace(QWidget* w)
{
  auto sp = w->sizePolicy();
  sp.setRetainSizeWhenHidden(true);
  w->setSizePolicy(sp);
}

// Height of the controls under the meters of buses, at the reference font size.
constexpr int toggle_h = 20;
constexpr int pan_h = 14;
constexpr int route_h = 22;
constexpr int row_gap = 3;

void setSkinHeight(QWidget* w, int h)
{
  score::onSkinChange(w, [w, h] { w->setFixedHeight(score::scaledPixels(h)); });
}

void drawFocus(QPainter& p, const QWidget& w)
{
  p.setRenderHint(QPainter::Antialiasing, false);
  p.setPen(score::accent(w.palette()));
  p.setBrush(Qt::NoBrush);
  p.drawRect(w.rect().adjusted(0, 0, -1, -1));
}

class GainReadout final : public QLabel
{
public:
  GainReadout(GainFader& fader, QWidget* parent)
      : QLabel{parent}
      , m_fader{fader}
  {
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::TabFocus);
    setAccessibleName(QObject::tr("Gain"));
  }

protected:
  void keyPressEvent(QKeyEvent* e) override
  {
    if(e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter)
      m_fader.createPopup(mapToGlobal(rect().bottomLeft()));
    else
      QLabel::keyPressEvent(e);
  }

  void paintEvent(QPaintEvent* e) override
  {
    QLabel::paintEvent(e);
    if(hasFocus())
    {
      QPainter p{this};
      drawFocus(p, *this);
    }
  }

  void mousePressEvent(QMouseEvent* e) override
  {
    if(e->button() != Qt::LeftButton)
    {
      QLabel::mousePressEvent(e);
      return;
    }
    m_fader.createPopup(mapToGlobal(rect().bottomLeft()));
    e->accept();
  }

private:
  GainFader& m_fader;
};

QToolButton* makeToggle(
    const QString& text, const QString& help, const QColor& on, QWidget* parent)
{
  auto b = new ColorToggle{on, parent};
  b->setText(text);
  b->setCheckable(true);
  b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  setSkinHeight(b, toggle_h);
  b->setFocusPolicy(Qt::TabFocus);
  b->setAccessibleName(help.section(':', 0, 0));
  score::setHelp(b, help);
  return b;
}
}

DragSlider::DragSlider(Qt::Orientation ort, QWidget* parent)
    : score::DoubleSlider{ort, parent}
{
  setFocusPolicy(Qt::StrongFocus);
}

bool DragSlider::handles(const QKeyEvent& e) const
{
  switch(e.key())
  {
    case Qt::Key_Up:
    case Qt::Key_Down:
    case Qt::Key_Left:
    case Qt::Key_Right:
    case Qt::Key_PageUp:
    case Qt::Key_PageDown:
    case Qt::Key_Home:
    case Qt::Key_End:
    case Qt::Key_Return:
    case Qt::Key_Enter:
      return !(e.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier));
    case Qt::Key_Escape:
      return m_held;
    default:
      return false;
  }
}

bool DragSlider::event(QEvent* e)
{
  // Before the shortcuts of the score: Return stops it.
  if(e->type() == QEvent::ShortcutOverride && handles(*static_cast<QKeyEvent*>(e)))
  {
    e->accept();
    return true;
  }
  return score::DoubleSlider::event(e);
}

void DragSlider::keyPressEvent(QKeyEvent* e)
{
  if(!handles(*e))
  {
    score::DoubleSlider::keyPressEvent(e);
    return;
  }
  const bool fine = e->modifiers() & Qt::ShiftModifier;
  double next = value();
  switch(e->key())
  {
    case Qt::Key_Return:
    case Qt::Key_Enter:
      createPopup(mapToGlobal(rect().bottomLeft()));
      return;
    case Qt::Key_Escape:
      // The drag goes back to where it started.
      m_held = false;
      if(std::exchange(m_moved, false) && cancelled)
        cancelled();
      return;
    case Qt::Key_Up:
    case Qt::Key_Right:
      next = stepped(1, fine);
      break;
    case Qt::Key_Down:
    case Qt::Key_Left:
      next = stepped(-1, fine);
      break;
    case Qt::Key_PageUp:
      next = stepped(6, false);
      break;
    case Qt::Key_PageDown:
      next = stepped(-6, false);
      break;
    case Qt::Key_Home:
      next = 0.;
      break;
    case Qt::Key_End:
      next = 1.;
      break;
  }
  next = std::clamp(next, 0., 1.);
  if(m_held || next == value())
    return;
  m_keys = true;
  setValue(next);
  sliderMoved(value());
}

// A key held down is one change.
void DragSlider::endKeys()
{
  if(std::exchange(m_keys, false))
    sliderReleased();
}

void DragSlider::keyReleaseEvent(QKeyEvent* e)
{
  switch(e->key())
  {
    case Qt::Key_Shift:
    case Qt::Key_Control:
    case Qt::Key_Alt:
    case Qt::Key_Meta:
      score::DoubleSlider::keyReleaseEvent(e);
      return;
    default:
      break;
  }
  if(m_keys && !e->isAutoRepeat())
    endKeys();
  else
    score::DoubleSlider::keyReleaseEvent(e);
}

void DragSlider::focusOutEvent(QFocusEvent* e)
{
  endKeys();
  score::DoubleSlider::focusOutEvent(e);
}

void DragSlider::contextMenuEvent(QContextMenuEvent* e)
{
  e->accept();
}

double DragSlider::along(const QMouseEvent& e) const
{
  return orientation() == Qt::Horizontal ? e.position().x() : -e.position().y();
}

void DragSlider::mousePressEvent(QMouseEvent* e)
{
  if(e->button() != Qt::LeftButton)
  {
    score::DoubleSlider::mousePressEvent(e);
    return;
  }
  m_held = true;
  m_moved = false;
  m_grabbedAt = along(*e);
  m_grabbedValue = value();
  e->accept();
}

void DragSlider::mouseMoveEvent(QMouseEvent* e)
{
  if(!m_held)
    return;
  e->accept();
  const double distance = along(*e) - m_grabbedAt;
  if(distance == 0.)
  {
    // The position alone does not tell the gains under the scale apart.
    if(std::exchange(m_moved, false) && cancelled)
      cancelled();
    return;
  }
  m_moved = true;
  setValue(m_grabbedValue + distance / std::max(1., travel()));
  sliderMoved(value());
}

void DragSlider::mouseReleaseEvent(QMouseEvent* e)
{
  if(e->button() != Qt::LeftButton || !std::exchange(m_held, false))
    return;
  if(std::exchange(m_moved, false))
    sliderReleased();
  e->accept();
}

namespace
{
//! The gain changes once the number is typed: "-6" comes before "-60".
class GainEditor final : public QDoubleSpinBox
{
public:
  explicit GainEditor(QWidget* parent)
      : QDoubleSpinBox{parent}
  {
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint);
    setAttribute(Qt::WA_DeleteOnClose);
  }

  std::function<void(double)> onTyped;

  QValidator::State validate(QString& text, int& pos) const override
  {
    auto number = plain(text);
    if(QStringLiteral("-inf").startsWith(number, Qt::CaseInsensitive))
      return number.size() == 4 ? QValidator::Acceptable : QValidator::Intermediate;
    return QDoubleSpinBox::validate(number, pos);
  }

  double valueFromText(const QString& text) const override
  {
    const auto number = plain(text);
    return score::isSilenceText(number)
               ? minimum()
               : QDoubleSpinBox::valueFromText(number);
  }

protected:
  bool event(QEvent* e) override
  {
    if(e->type() == QEvent::ShortcutOverride && ends(*static_cast<QKeyEvent*>(e)))
    {
      e->accept();
      return true;
    }
    return QDoubleSpinBox::event(e);
  }

  void keyPressEvent(QKeyEvent* e) override
  {
    if(ends(*e))
      finish(e->key() != Qt::Key_Escape);
    else
      QDoubleSpinBox::keyPressEvent(e);
  }

  void focusInEvent(QFocusEvent* e) override
  {
    QDoubleSpinBox::focusInEvent(e);
    selectAll();
  }

  void focusOutEvent(QFocusEvent* e) override
  {
    QDoubleSpinBox::focusOutEvent(e);
    finish(true);
  }

private:
  //! What was typed, as the spin box reads it.
  QString plain(QString text) const
  {
    return score::gainTextNumber(std::move(text)).replace('.', locale().decimalPoint());
  }

  static bool ends(const QKeyEvent& e) noexcept
  {
    return e.key() == Qt::Key_Return || e.key() == Qt::Key_Enter
           || e.key() == Qt::Key_Escape;
  }

  void finish(bool apply)
  {
    if(std::exchange(m_done, true))
      return;
    // Silence shows like the bottom of the scale: typed, it is still a change.
    const double before = m_shown;
    const bool typed = lineEdit()->isModified();
    interpretText();
    if(apply && (value() != before || (typed && value() <= floor_db)))
      onTyped(value());
    close();
  }

  void showEvent(QShowEvent* e) override
  {
    m_shown = value();
    QDoubleSpinBox::showEvent(e);
  }

  double m_shown{};
  bool m_done{};
};
}

GainFader::GainFader(QWidget* parent)
    : DragSlider{Qt::Vertical, parent}
{
  setRange(floor_db, 0., 0.);
  setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
  score::onSkinChange(this, [this] { setMinimumHeight(score::scaledPixels(60)); });
  score::setHelp(
      this, QObject::tr("Gain. Double-click for 0 dB, right-click to type a value."));
}

int GainFader::capHeight() noexcept
{
  return score::scaledPixels(8);
}

double GainFader::travel() const
{
  return height() - capHeight();
}

double GainFader::stepped(int steps, bool fine) const
{
  return unmap(map(value()) + (fine ? 0.1 : 1.) * steps);
}

void GainFader::createPopup(QPoint pos)
{
  auto w = new GainEditor{this};
  // Wider than the fader: a number out of range could not be typed, and "-80"
  // would stop at "-8".
  w->setRange(-1000., 0.);
  w->setDecimals(3);
  w->setValue(map(value()));
  w->selectAll();
  w->onTyped = [this](double db) {
    const double position = unmap(db);
    if(gain && gain() == positionToGain(position))
      return;
    setValue(position);
    sliderMoved(value());
    sliderReleased();
  };
  w->show();
  score::placeEditor(*w, *this, pos, Qt::Vertical);
  QTimer::singleShot(5, w, [w] { w->setFocus(); });
}

double GainFader::positionToGain(double p) noexcept
{
  return gain_scale.positionToGain(p);
}

double GainFader::gainToPosition(double g) noexcept
{
  return gain_scale.gainToPosition(g);
}

double GainFader::map(double position) const
{
  return gain_scale.positionToDb(position);
}

double GainFader::unmap(double db) const
{
  return gain_scale.dbToPosition(db);
}

void GainFader::paintEvent(QPaintEvent*)
{
  auto& skin = score::Skin::instance();
  QPainter p{this};

  // A thin track, lit below a cap that sits at the value.
  const double w = width();
  const double cap_h = capHeight();
  const double usable = std::max(1., travel());
  const double y = (1. - value()) * usable;
  const double cx = w / 2.;

  p.fillRect(
      QRectF{cx - 1.5, cap_h / 2., 3., usable}, skin.Background1.color().darker(260));
  p.fillRect(QRectF{cx - 1.5, y + cap_h / 2., 3., usable - y}, skin.SliderInteriorBrush);

  p.setPen(skin.Dark.color());
  p.setBrush(skin.SliderInteriorBrush);
  p.drawRect(QRectF{0.5, y + 0.5, w - 1., cap_h - 1.});
  p.setPen(skin.Light.color());
  p.drawLine(QPointF{2., y + cap_h / 2.}, QPointF{w - 2., y + cap_h / 2.});
  if(hasFocus())
    drawFocus(p, *this);
}

PanSlider::PanSlider(QWidget* parent)
    : DragSlider{Qt::Horizontal, parent}
{
  setRange(-100., 100., 0.);
  score::setHelp(
      this, QObject::tr("Balance between the first two channels. A mono group is "
                        "panned once upmixed to two channels (right-click the "
                        "strip). Double-click to centre."));
}

double PanSlider::travel() const
{
  return width();
}

double PanSlider::stepped(int steps, bool fine) const
{
  return value() + (fine ? 0.005 : 0.05) * steps;
}

std::pair<double, double> PanSlider::weights(double position) noexcept
{
  position = std::clamp(position, 0., 1.);
  return {std::min(1., 2. * (1. - position)), std::min(1., 2. * position)};
}

double PanSlider::position(double left, double right) noexcept
{
  if(left <= 0. && right <= 0.)
    return 0.5;
  if(left >= right)
    return 0.5 * right / left;
  return 1. - 0.5 * left / right;
}

void PanSlider::paintEvent(QPaintEvent*)
{
  auto& skin = score::Skin::instance();
  QPainter p{this};

  const double ratio = 2. * value() - 1.;
  p.setPen(skin.TransparentPen);
  p.setBrush(skin.SliderBrush);
  p.drawRect(rect());

  const double hw = width() / 2.;
  const double w = hw * std::abs(ratio);
  p.setBrush(skin.SliderInteriorBrush);
  if(ratio < 0)
    p.drawRect(QRectF{hw - w, 0., w, double(height())});
  else if(ratio > 0)
    p.drawRect(QRectF{hw, 0., w, double(height())});

  p.setPen(skin.SliderLine);
  p.drawLine(QPointF{hw, 0.}, QPointF{hw, double(height())});

  p.setFont(skin.SansFontSmall);
  p.setPen(ratio < 0 ? skin.SliderLine : skin.LightGray.main.pen0);
  p.drawText(rect().adjusted(3, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, "L");
  p.setPen(ratio > 0 ? skin.SliderLine : skin.LightGray.main.pen0);
  p.drawText(rect().adjusted(0, 0, -3, 0), Qt::AlignRight | Qt::AlignVCenter, "R");
  if(hasFocus())
    drawFocus(p, *this);
}

Strip::Strip(const score::DocumentContext& ctx, QWidget* parent)
    : QWidget{parent}
    , m_context{ctx}
    , m_telemetry{&ctx.plugin<Execution::DocumentPlugin>().telemetry()}
{
  auto& skin = score::Skin::instance();
  m_layout = new QVBoxLayout{this};
  m_layout->setContentsMargins(3, 3, 3, 3);
  m_layout->setSpacing(row_gap);

  m_title = new StripTitle{this};
  m_title->setAttribute(Qt::WA_Hover);
  m_title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  setTitleColor(Qt::transparent);
  m_layout->addWidget(m_title);

  m_badge = new QLabel{this};
  m_badge->setAlignment(Qt::AlignCenter);
  m_badge->setFont(skin.SansFontSmall);
  keepPlace(m_badge);
  score::setHelp(m_badge, tr("Channels, and the CPU its processes take when the benchmark is on."));
  m_layout->addWidget(m_badge);

  // The meter spans the travel of the fader's cap, so that both have the
  // same top and bottom.
  auto row = new QHBoxLayout;
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(2);
  m_meterColumn = new QVBoxLayout;
  m_meter = new score::LevelMeter{this};
  m_meter->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  keepPlace(m_meter);
  m_meterColumn->addWidget(m_meter);
  m_fader = new GainFader{this};
  row->addLayout(m_meterColumn, 1);
  row->addWidget(m_fader);
  m_layout->addLayout(row, 1);

  m_readout = new GainReadout{*m_fader, this};
  score::setHelp(m_readout, tr("Gain. Click to type a value in dB."));
  m_readout->setAlignment(Qt::AlignCenter);
  m_readout->setFont(skin.SansFontSmall);
  keepPlace(m_readout);
  m_layout->addWidget(m_readout);

  m_controls = new QWidget{this};
  auto controls = new QVBoxLayout{m_controls};
  controls->setContentsMargins(0, 0, 0, 0);
  controls->setSpacing(row_gap);
  m_buttons = new QWidget{m_controls};
  auto buttons = new QHBoxLayout{m_buttons};
  buttons->setContentsMargins(0, 0, 0, 0);
  buttons->setSpacing(1);
  controls->addWidget(m_buttons);
  controls->addStretch(1);
  m_layout->addWidget(m_controls);

  m_meter->hide();
  m_badge->hide();
  setStripWidth(StripWidth::Normal);
  score::onSkinChange(this, [this] { updateMetrics(); });
}

void Strip::updateMetrics()
{
  auto& skin = score::Skin::instance();
  for(auto label : {m_badge, m_readout})
  {
    label->setFont(skin.SansFontSmall);
    label->setFixedHeight(label->fontMetrics().height());
  }
  m_title->setFixedHeight(m_title->fontMetrics().height() + score::scaledPixels(6));
  // The clip marks of the meter are above its scale.
  const int margin = GainFader::capHeight() / 2;
  m_meterColumn->setContentsMargins(
      0, std::max(0, margin - score::scaledPixels(4) - 1), 0, margin);
  m_controls->setFixedHeight(
      score::scaledPixels(toggle_h) + score::scaledPixels(pan_h)
      + score::scaledPixels(route_h) + 2 * row_gap);
  setStripWidth(m_width);
  elideTitle();
}

void Strip::setTitle(const QString& t)
{
  m_titleText = t;
  m_title->setAccessibleName(t);
  elideTitle();
}

void Strip::elideTitle()
{
  // The colour bar and the margins take 8 pixels.
  const auto fm = m_title->fontMetrics();
  const int room = std::max(0, m_title->width() - 8);
  auto text = m_titleText;
  // The number of a channel says more than the start of its address.
  if(fm.horizontalAdvance(text) > room)
    text = text.section('/', -1);
  m_title->setText(fm.elidedText(text, Qt::ElideMiddle, room));
}

void Strip::resizeEvent(QResizeEvent* e)
{
  QWidget::resizeEvent(e);
  elideTitle();
}

void Strip::setTitleColor(const QColor& c)
{
  m_title->setColor(c);
}

void StripTitle::setColor(const QColor& c)
{
  if(c != m_color)
  {
    m_color = c;
    update();
  }
}

void StripTitle::mousePressEvent(QMouseEvent* e)
{
  m_pressed = e->button() == Qt::LeftButton;
  m_pressedAt = e->position().toPoint();
  QAbstractButton::mousePressEvent(e);
}

void StripTitle::mouseReleaseEvent(QMouseEvent* e)
{
  m_pressed = false;
  QAbstractButton::mouseReleaseEvent(e);
}

void StripTitle::mouseMoveEvent(QMouseEvent* e)
{
  // The button is not down any more once the mouse is out of it.
  if(!dragData || !m_pressed
     || (e->position().toPoint() - m_pressedAt).manhattanLength()
            < QApplication::startDragDistance())
  {
    QAbstractButton::mouseMoveEvent(e);
    return;
  }
  m_pressed = false;
  setDown(false);
  auto data = dragData();
  if(!data)
    return;
  // This strip can go away during the drag, e.g. when the device reconnects.
  auto drag = new QDrag{window()};
  drag->setMimeData(data);
  score::CursorTheme::instance().setDragCursors(*drag);
  Dataflow::execPortDrag(drag, Qt::CopyAction);
}

void StripTitle::keyPressEvent(QKeyEvent* e)
{
  if(doubleClicked && (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter))
    doubleClicked();
  else
    QAbstractButton::keyPressEvent(e);
}

void StripTitle::mouseDoubleClickEvent(QMouseEvent* e)
{
  if(doubleClicked && e->button() == Qt::LeftButton)
  {
    doubleClicked();
    e->accept();
    return;
  }
  QAbstractButton::mouseDoubleClickEvent(e);
}

void StripTitle::paintEvent(QPaintEvent*)
{
  QPainter p{this};
  const auto& pal = palette();
  if(underMouse() || isDown())
    p.fillRect(rect(), pal.color(QPalette::Midlight));
  // The same box for every strip; a bus shows its interval's colour on the left.
  if(m_color.alpha() > 0)
    p.fillRect(QRect{0, 0, 4, height()}, m_color);
  p.setPen(pal.color(QPalette::WindowText));
  p.drawText(rect().adjusted(4, 0, -4, 0), Qt::AlignCenter, text());
  if(hasFocus())
    drawFocus(p, *this);
}

ColorToggle::ColorToggle(const QColor& on, QWidget* parent)
    : QToolButton{parent}
    , m_on{on}
{
}

void ColorToggle::paintEvent(QPaintEvent*)
{
  QPainter p{this};
  p.setRenderHint(QPainter::Antialiasing);
  const auto& pal = palette();
  const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
  const bool on = isChecked();
  p.setPen(on ? m_on : score::Skin::instance().Gray.color());
  p.setBrush(on ? QBrush{m_on}
                : (underMouse() ? pal.brush(QPalette::Midlight) : QBrush{Qt::NoBrush}));
  p.drawRoundedRect(r, 2, 2);
  p.setPen(on ? QColor{Qt::black} : pal.color(QPalette::ButtonText));
  p.drawText(rect(), Qt::AlignCenter, text());
  if(hasFocus())
    drawFocus(p, *this);
}

Strip::~Strip()
{
  unsubscribe();
}

void Strip::subscribe()
{
  if(m_telemetry && m_subscribe && !m_meterHandle)
    m_meterHandle = m_subscribe();
}

void Strip::unsubscribe()
{
  if(m_telemetry && m_meterHandle)
    m_telemetry->release(m_meterHandle);
  m_meterHandle = {};
}

void Strip::showEvent(QShowEvent* e)
{
  QWidget::showEvent(e);
  subscribe();
  poll();
}

void Strip::hideEvent(QHideEvent* e)
{
  QWidget::hideEvent(e);
  unsubscribe();
  m_meter->setInactive();
}

void Strip::setStripWidth(StripWidth w)
{
  m_width = w;
  switch(w)
  {
    case StripWidth::Narrow:
      setFixedWidth(score::scaledPixels(52));
      break;
    case StripWidth::Normal:
      setFixedWidth(score::scaledPixels(84));
      break;
    case StripWidth::Wide:
      setFixedWidth(score::scaledPixels(140));
      break;
  }
  m_meter->setScaleVisible(w != StripWidth::Narrow);
  m_readout->setVisible(w != StripWidth::Narrow);
}

void Strip::setMeter(
    std::function<Execution::Telemetry::Meter()> subscribe, std::vector<int> channels)
{
  unsubscribe();
  m_subscribe = std::move(subscribe);
  m_channels = std::move(channels);
  m_meter->setVisible(bool(m_subscribe));
  // A single channel needs no count.
  m_badge->setVisible(m_subscribe && m_channels.size() != 1);
  m_badge->clear();
  if(isVisible())
    this->subscribe();
}

void Strip::updateMeter(const Execution::Telemetry& t)
{
  if(!m_meterHandle)
    return;

  const auto* levels = t.levels(m_meterHandle);
  if(!levels)
  {
    m_meter->setInactive();
    m_badge->clear();
    return;
  }

  const int total = int(levels->channels);
  m_levels.clear();
  auto add = [&](int src) {
    const float scale = float(meterGain(int(m_levels.size())));
    if(src >= 0 && src < total)
      m_levels.push_back(
          {levels->peak[src] * scale, levels->rms(src) * scale,
           levels->is_clipped(src)});
    else
      m_levels.push_back({});
  };
  if(m_channels.empty())
    for(int c = 0; c < total; c++)
      add(c);
  else
    for(int c : m_channels)
      add(c);

  m_meter->setLevels(m_levels);
  const int shown = int(m_levels.size());
  auto text = shown == 0 ? QString{} : tr("%n ch", nullptr, shown);
  if(const auto load = loadText(t); !load.isEmpty())
    text += (text.isEmpty() ? QString{} : QStringLiteral(" · ")) + load;
  m_badge->setText(text);
}

void Strip::setGainReadout(double gain)
{
  m_readout->setText(score::gainToText(gain));
}

void Strip::setHighlighted(bool b)
{
  if(b != m_highlighted)
  {
    m_highlighted = b;
    update();
  }
}

void Strip::paintEvent(QPaintEvent*)
{
  if(!m_highlighted)
    return;
  QPainter p{this};
  p.setPen(QPen{palette().highlight().color(), 2.});
  p.setBrush(Qt::NoBrush);
  p.drawRect(rect().adjusted(1, 1, -1, -1));
}

void Strip::contextMenuEvent(QContextMenuEvent* e)
{
  QMenu menu;
  fillContextMenu(menu);
  if(m_meter->isVisible())
  {
    auto clear = menu.addAction(tr("Reset clipping"));
    connect(clear, &QAction::triggered, m_meter, &score::LevelMeter::resetClips);
  }
  if(fillPanelMenu)
    fillPanelMenu(menu);
  menu.exec(e->globalPos());
}

BusStrip::BusStrip(
    const Scenario::IntervalModel& itv, const score::DocumentContext& ctx,
    QWidget* parent)
    : Strip{ctx, parent}
    , m_model{itv}
{
  auto& outlet = *itv.outlet;

  connect(m_title, &QAbstractButton::clicked, this, [this] {
    score::SelectionDispatcher{m_context.selectionStack}.select(m_model);
  });

  setMeter([this] { return m_telemetry->meterOutlet(*m_model.outlet); });

  auto buttons = static_cast<QHBoxLayout*>(m_buttons->layout());
  m_mute = makeToggle("M", tr("Mute"), QColor{230, 120, 50}, m_buttons);
  m_solo = makeToggle(
      "S", tr("Solo: mute the other groups"),
      QColor{226, 196, 64}, m_buttons);
  m_propagate = makeToggle(
      "P",
      tr("Propagate: send to the parent interval instead of the output address"),
      QColor{90, 160, 220}, m_buttons);
  buttons->addWidget(m_mute);
  buttons->addWidget(m_solo);
  buttons->addWidget(m_propagate);

  auto controls = static_cast<QVBoxLayout*>(m_controls->layout());
  m_pan = new PanSlider{m_controls};
  setSkinHeight(m_pan, pan_h);
  controls->insertWidget(1, m_pan);

  auto combo = Process::makePortAddressCombo(outlet, ctx, m_controls);
  static_cast<Process::PortAddressComboBox*>(combo)->setShort(true);
  combo->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  setSkinHeight(combo, route_h);
  controls->insertWidget(2, combo);
  // Greyed while something else takes the sound, e.g. P.
  const auto sync_output = [this, combo] {
    combo->setEnabled(
        !m_model.outlet->address().isSet()
        || Process::AddressStatus::of(*m_model.outlet, m_context).kind
               != Process::AddressStatus::Unused);
  };
  con(outlet, &Process::AudioOutlet::propagateChanged, this, sync_output);
  con(outlet, &Process::Port::addressChanged, this, sync_output);
  const auto watch_cables = [this, sync_output] {
    delete m_cableWatch;
    m_cableWatch = new QObject{this};
    for(const auto& path : m_model.outlet->cables())
      if(auto cable = path.try_find(m_context))
        connect(cable, &Process::Cable::typeChanged, m_cableWatch, sync_output);
    sync_output();
  };
  con(outlet, &Process::Port::cablesChanged, this, watch_cables);
  watch_cables();

  m_fader->gain = [this] { return m_model.outlet->gain(); };
  connect(m_fader, &GainFader::valueChanged, this, [this](double p) {
    const double g = GainFader::positionToGain(p);
    m_context.dispatcher.submit<Process::SetGain>(*m_model.outlet, g);
    setGainReadout(g);
  });
  connect(m_fader, &GainFader::sliderReleased, this, [this] {
    m_context.dispatcher.commit();
  });
  m_fader->cancelled = m_pan->cancelled = [this] {
    m_context.dispatcher.rollback();
    syncGain();
    syncPan();
  };
  connect(m_pan, &PanSlider::valueChanged, this, [this](double p) {
    // The balance only moves the first two weights, and keeps their level:
    // they are also the channel gains of the bus.
    auto [l, r] = PanSlider::weights(p);
    auto w = m_model.outlet->pan();
    while(w.size() < 2)
      w.push_back(1.);
    const double level = std::max(w[0], w[1]);
    if(level <= 0.)
      return;
    w[0] = l * level;
    w[1] = r * level;
    m_context.dispatcher.submit<Process::SetPan>(*m_model.outlet, w);
  });
  connect(m_pan, &PanSlider::sliderReleased, this, [this] {
    m_context.dispatcher.commit();
    syncPan();
  });
  connect(m_mute, &QToolButton::toggled, this, [this](bool b) {
    Scenario::toggleMute(m_model, b, m_context.commandStack);
  });
  connect(m_solo, &QToolButton::toggled, this, [this](bool b) {
    CommandDispatcher<>{m_context.commandStack}
        .submit<Scenario::Command::SetIntervalSoloed>(m_model, b);
  });
  connect(m_propagate, &QToolButton::toggled, this, [this](bool b) {
    CommandDispatcher<>{m_context.commandStack}.submit<Process::SetPropagate>(
        *m_model.outlet, b);
  });

  // Each change updates only what shows it: a fader drag changes the gain at
  // every move.
  con(outlet, &Process::AudioOutlet::gainChanged, this, [this] { syncGain(); });
  con(outlet, &Process::AudioOutlet::panChanged, this, [this] { syncPan(); });
  auto sync_buttons = [this] { syncButtons(); };
  con(outlet, &Process::AudioOutlet::propagateChanged, this, sync_buttons);
  con(itv, &Scenario::IntervalModel::liveMutedChanged, this, sync_buttons);
  con(itv, &Scenario::IntervalModel::soloedChanged, this, sync_buttons);
  auto title = [this] { syncTitle(); };
  con(itv, &Scenario::IntervalModel::soloMutedChanged, this, title);
  con(itv.metadata(), &score::ModelMetadata::NameChanged, this, title);
  con(itv.metadata(), &score::ModelMetadata::ColorChanged, this, title);

  syncFromModel();
}

BusStrip::~BusStrip()
{
  delete m_channelGains.data();
}

void BusStrip::syncFromModel()
{
  syncGain();
  syncPan();
  syncButtons();
  syncTitle();
}

void BusStrip::syncGain()
{
  const double g = m_model.outlet->gain();
  {
    QSignalBlocker b{m_fader};
    m_fader->setValue(GainFader::gainToPosition(g));
  }
  setGainReadout(g);
}

void BusStrip::syncPan()
{
  QSignalBlocker b{m_pan};
  const auto& pan = m_model.outlet->pan();
  m_pan->setValue(pan.size() >= 2 ? PanSlider::position(pan[0], pan[1]) : 0.5);
}

void BusStrip::syncButtons()
{
  for(auto [button, state] :
      {std::pair{m_mute, m_model.liveMuted()}, std::pair{m_solo, m_model.soloed()},
       std::pair{m_propagate, m_model.outlet->propagate()}})
  {
    QSignalBlocker b{button};
    button->setChecked(state);
  }
}

void BusStrip::syncTitle()
{
  const auto& name = m_model.metadata().getName();
  setTitle(name);
  setTitleColor(m_model.metadata().getColor().getBrush().color());

  QFont f = m_title->font();
  f.setItalic(m_model.soloMuted());
  m_title->setFont(f);
  score::setHelp(
      m_title,
      m_model.soloMuted() ? tr("%1\nMuted: another group is soloed").arg(name) : name,
      tr("%1\nClick to select its interval.").arg(name));
  if(m_channelGains)
    m_channelGains->setWindowTitle(tr("Channel gains: %1").arg(name));
}

QString BusStrip::loadText(const Execution::Telemetry& t)
{
  if(!t.benchEnabled())
    return {};

  // Every process under the bus, looked up again now and then rather than at
  // each update: a whole score may be under it.
  if(!m_processesAge.isValid() || m_processesAge.elapsed() > 1000)
  {
    m_processes.clear();
    for(auto proc : m_model.findChildren<Process::ProcessModel*>())
      m_processes.emplace_back(proc);
    m_processesAge.start();
  }

  double load = -1.;
  for(const auto& proc : m_processes)
    if(proc)
      if(const double l = t.cpuLoad(*proc); l >= 0.)
        load = std::max(load, 0.) + l;

  return load >= 0. ? QString::number(100. * load, 'f', 1) + '%' : QString{};
}

namespace
{
//! One fader per channel of a bus, on its pan weights.
class ChannelGains final : public QWidget
{
public:
  ChannelGains(
      const Process::AudioOutlet& outlet, int channels,
      const score::DocumentContext& ctx, QWidget* parent)
      // Not a popup: it would close as soon as a value is typed.
      : QWidget{parent, Qt::Tool}
      , m_outlet{outlet}
      , m_context{ctx}
  {
    setAttribute(Qt::WA_DeleteOnClose);
    // Its bus may be removed while it is open, e.g. by a remote control.
    connect(&outlet, &QObject::destroyed, this, &QObject::deleteLater);
    auto outer = new QHBoxLayout{this};
    outer->setContentsMargins(0, 0, 0, 0);
    m_scroll = new QScrollArea{this};
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setWidgetResizable(true);
    m_scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    outer->addWidget(m_scroll);
    auto content = new QWidget{m_scroll};
    auto lay = new QHBoxLayout{content};
    lay->setContentsMargins(4, 4, 4, 4);
    lay->setSpacing(2);

    m_faders.reserve(channels);
    m_gains.reserve(channels);
    m_labels.reserve(2 * channels);
    for(int c = 0; c < channels; c++)
    {
      auto col = new QVBoxLayout;
      auto fader = new GainFader{content};
      m_faders.push_back(fader);
      fader->gain = [this, c] {
        const auto& pan = m_outlet.pan();
        return c < int(pan.size()) ? double(pan[c]) : 1.;
      };
      connect(fader, &GainFader::valueChanged, this, [this, c](double p) {
        m_editing = true;
        auto w = m_outlet.pan();
        while(int(w.size()) <= c)
          w.push_back(1.);
        w[c] = GainFader::positionToGain(p);
        m_context.dispatcher.submit<Process::SetPan>(m_outlet, w);
      });
      connect(fader, &GainFader::sliderReleased, this, [this] {
        m_editing = false;
        m_context.dispatcher.commit();
      });
      fader->cancelled = [this] {
        m_editing = false;
        m_context.dispatcher.rollback();
        sync();
      };
      auto gain = new QLabel{content};
      auto label = new QLabel{QString::number(c + 1), content};
      for(auto l : {gain, label})
      {
        l->setAlignment(Qt::AlignCenter);
        m_labels.push_back(l);
      }
      m_gains.push_back(gain);
      col->addWidget(fader, 1, Qt::AlignHCenter);
      col->addWidget(gain);
      col->addWidget(label);
      lay->addLayout(col);
    }
    lay->addStretch(1);
    m_scroll->setWidget(content);
    connect(&outlet, &Process::AudioOutlet::panChanged, this, [this] { sync(); });
    sync();
    score::onSkinChange(this, [this] {
      for(auto fader : m_faders)
        fader->setMinimumHeight(score::scaledPixels(120));
      for(auto label : m_labels)
        label->setFont(score::Skin::instance().SansFontSmall);
      for(auto gain : m_gains)
        gain->setMinimumWidth(gain->fontMetrics().horizontalAdvance("-60.0"));
      resize(sizeHint());
    });
  }

  QSize sizeHint() const override
  {
    auto s = m_scroll->widget()->sizeHint();
    // With room for its title.
    s.setWidth(std::max(s.width(), score::scaledPixels(240)));
    if(const auto scr = screen();
       scr && s.width() > scr->availableSize().width() * 3 / 4)
    {
      s.setWidth(scr->availableSize().width() * 3 / 4);
      s.rheight() += m_scroll->horizontalScrollBar()->sizeHint().height();
    }
    return s;
  }

private:
  void closeEvent(QCloseEvent* e) override
  {
    // A fader that is still held will not say it is released.
    if(std::exchange(m_editing, false))
      m_context.dispatcher.commit();
    QWidget::closeEvent(e);
  }

  void keyPressEvent(QKeyEvent* e) override
  {
    if(e->key() == Qt::Key_Escape)
      close();
    else
      QWidget::keyPressEvent(e);
  }

  void sync()
  {
    // Setting a value repaints at once.
    const auto pan = m_outlet.pan();
    for(std::size_t c = 0; c < m_faders.size(); c++)
    {
      const double gain = c < pan.size() ? pan[c] : 1.;
      auto text = score::gainToText(gain);
      text.chop(3);
      m_gains[c]->setText(text);
      const double p = GainFader::gainToPosition(gain);
      if(p == m_faders[c]->value())
        continue;
      QSignalBlocker b{m_faders[c]};
      m_faders[c]->setValue(p);
    }
  }

  std::vector<GainFader*> m_faders;
  std::vector<QLabel*> m_labels;
  std::vector<QLabel*> m_gains;
  QScrollArea* m_scroll{};
  const Process::AudioOutlet& m_outlet;
  const score::DocumentContext& m_context;
  bool m_editing{};
};
}

void BusStrip::fillContextMenu(QMenu& menu)
{
  auto gains = menu.addAction(tr("Channel gains..."));
  connect(gains, &QAction::triggered, this, [this] {
    // Again, for the channels there are now.
    delete m_channelGains.data();
    const auto& out = *m_model.outlet;
    const int channels = std::max(
        {m_meter->channelCount(), int(out.pan().size()),
         out.upmixMode() != 0 ? int(out.upmixChannels()) : 0, 2});
    m_channelGains = new ChannelGains{out, channels, m_context, window()};
    m_channelGains->setWindowTitle(
        tr("Channel gains: %1").arg(m_model.metadata().getName()));
    auto pos = mapToGlobal(rect().topRight());
    if(const auto scr = screen())
    {
      const auto area = scr->availableGeometry();
      const auto size = m_channelGains->sizeHint();
      pos.setX(std::max(area.left(), std::min(pos.x(), area.right() - size.width())));
      pos.setY(std::max(area.top(), std::min(pos.y(), area.bottom() - size.height())));
    }
    m_channelGains->move(pos);
    m_channelGains->show();
  });

  // How a narrower signal is widened before the gain and pan.
  auto& outlet = *m_model.outlet;
  auto upmix = menu.addMenu(tr("Upmix"));
  auto set_upmix = [this](int mode, int channels) {
    CommandDispatcher<>{m_context.commandStack}.submit<Process::SetUpmix>(
        *m_model.outlet, mode, channels);
  };
  {
    auto off = upmix->addAction(tr("Off"));
    off->setCheckable(true);
    off->setChecked(outlet.upmixMode() == 0);
    connect(off, &QAction::triggered, this, [set_upmix] { set_upmix(0, 0); });
  }
  for(auto [mode, title] :
      {std::pair{1, tr("Repeat channels")},
       std::pair{2, tr("Pad with silence")}})
  {
    auto sub = upmix->addMenu(title);
    for(int n : {2, 4, 6, 8, 16, 32, 64})
    {
      auto act = sub->addAction(tr("%n channels", nullptr, n));
      act->setCheckable(true);
      act->setChecked(outlet.upmixMode() == mode && outlet.upmixChannels() == n);
      connect(act, &QAction::triggered, this, [set_upmix, mode = mode, n] {
        set_upmix(mode, n);
      });
    }
  }

  auto remove = menu.addAction(tr("Remove group"));
  connect(remove, &QAction::triggered, this, [this] {
    auto& doc = m_context.model<Scenario::ScenarioDocumentModel>();
    CommandDispatcher<>{m_context.commandStack}.submit<Scenario::Command::SetBus>(
        doc, m_model, false);
  });
}

PortStrip::PortStrip(
    ossia::audio_parameter& param, Meter meter, std::vector<int> channels,
    const score::DocumentContext& ctx, QWidget* parent)
    : Strip{ctx, parent}
    , m_param{&param}
    , m_address{Audio::portAddress(param)}
    , m_portChannels{channels}
    , m_meterKind{meter}
{
  const auto& address = m_address;
  setTitle(address.path.join('/'));
  const bool cue = Audio::isCue(address);
  score::setHelp(
      m_title, address.toString(),
      (cue ? tr("%1\nThe metronome and the count-in play here. Drag it to an inlet or "
                "an outlet to use it there, double-click to show it in the device "
                "explorer.")
       : meter == Meter::HardwareInputs
           ? tr("%1\nDrag it to an inlet to use it there, double-click to show it in "
                "the device explorer.")
       : meter == Meter::HardwareOutputs
           ? tr("%1\nDrag it to an outlet to use it there, double-click to show it in "
                "the device explorer.")
           : tr("%1\nDrag it to an inlet or an outlet to use it there, double-click to "
                "show it in the device explorer."))
          .arg(address.toString()));
  m_title->doubleClicked = [this] {
    if(m_param)
      Audio::revealPort(m_context, Audio::portAddress(*m_param));
  };
  m_title->dragData = [this]() -> QMimeData* {
    if(!m_param)
      return nullptr;
    State::Message message;
    message.address = State::AddressAccessor{Audio::portAddress(*m_param)};
    message.value = float(m_param->gain());

    auto data = new QMimeData;
    Mime<State::MessageList>::Serializer s{*data};
    s.serialize({message});
    return data;
  };
  // No controls: the meter and the fader take their room.
  m_controls->hide();

  if(m_telemetry)
  {
    switch(meter)
    {
      case Meter::HardwareInputs:
        setMeter(
            [this] { return m_telemetry->meterHardwareInputs(); }, std::move(channels));
        break;
      case Meter::HardwareOutputs:
        setMeter(
            [this] { return m_telemetry->meterHardwareOutputs(); }, std::move(channels));
        break;
      case Meter::Virtual:
        setMeter([this]() -> Execution::Telemetry::Meter {
          if(auto v = dynamic_cast<ossia::virtual_audio_parameter*>(m_param))
            return m_telemetry->meterVirtualPort(*v);
          return {};
        });
        break;
    }
  }

  m_fader->gain = [this] { return m_param ? m_param->gain() : m_shownGain; };
  // Only the user moves the fader: poll() sets it with signals blocked. The
  // gesture lasts until released, even before the first move.
  connect(m_fader, &GainFader::valueChanged, this, [this](double p) {
    const double g = GainFader::positionToGain(p);
    if(m_param)
      m_gesture.change(*m_param, g);
    setGainReadout(g);
    m_shownGain = g;
  });
  connect(m_fader, &GainFader::sliderMoved, this, [this] {
    if(m_param)
      m_gesture.begin(*m_param);
  });
  connect(m_fader, &GainFader::sliderReleased, this, [this] {
    if(m_param)
      m_gesture.end(m_context, *m_param);
  });
  m_fader->cancelled = [this] {
    if(m_param)
      m_gesture.revert(*m_param);
    poll();
  };

  param.get_node().about_to_be_deleted.connect<&PortStrip::onNodeRemoved>(*this);
  poll();
}

PortStrip::~PortStrip() = default;

bool PortStrip::shows(
    const ossia::audio_parameter& param, Meter meter,
    const std::vector<int>& channels) const
{
  return m_param == &param && m_meterKind == meter && m_portChannels == channels
         && m_address == Audio::portAddress(param);
}

double PortStrip::meterGain(int channel) const noexcept
{
  // The inputs are metered as the driver gives them: what the graph reads is
  // scaled by the port's gain, by /in/main's and by the channel's /in/N.
  if(m_meterKind != Meter::HardwareInputs || !m_param || channel < 0)
    return 1.;
  return m_param->read_gain(std::size_t(channel));
}

void PortStrip::poll()
{
  if(!m_param || m_gesture.active())
    return;
  // Called often: the widgets only change, and repaint, when the value does.
  const double g = m_param->gain();
  if(g == m_shownGain)
    return;
  m_shownGain = g;
  QSignalBlocker b{m_fader};
  m_fader->setValue(GainFader::gainToPosition(g));
  setGainReadout(g);
}

void PortStrip::onNodeRemoved(const ossia::net::node_base&)
{
  m_param = nullptr;
  setEnabled(false);
}

void PortStrip::fillContextMenu(QMenu& menu)
{
  // The channels of the card come with it.
  if(!m_param || !dynamic_cast<ossia::virtual_audio_parameter*>(m_param))
    return;

  auto address = Audio::portAddress(*m_param);
  auto routing = menu.addAction(tr("Routing..."));
  connect(routing, &QAction::triggered, this, [this, address] {
    Audio::showAudioRouting(m_context, address);
  });

  // The device keeps the cue bus, and makes it again when it reconnects.
  const bool cue = Audio::isCue(address);
  auto rename = menu.addAction(tr("Rename..."));
  rename->setEnabled(!cue);
  connect(rename, &QAction::triggered, this, [this, address] {
    Audio::showAudioRouting(m_context, address, Audio::RoutingFocus::BusName);
  });

  auto remove = menu.addAction(tr("Remove"));
  remove->setEnabled(!cue);
  connect(remove, &QAction::triggered, this, [this, address] {
    Audio::removeBus(m_context, address);
  });
}
}
