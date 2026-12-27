#include "SpinBoxes.hpp"

#include "DoubleSpinBox.hpp"
#include "InlineEdit.hpp"
#include "TimeSpinBox.hpp"

#include <score/model/Skin.hpp>
#include <score/tools/Cursor.hpp>
#include <score/tools/Debug.hpp>
#include <score/widgets/ControlWidgets.hpp>
#include <score/widgets/SignalUtils.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/flicks.hpp>

#include <QApplication>
#include <QKeyEvent>
#include <QPainter>
#include <QStyleOptionComplex>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>
#include <wobjectimpl.h>
W_OBJECT_IMPL(score::TimeSpinBox)
namespace score
{

static constexpr const auto barDuration = 4 * ossia::quarter_duration<int64_t>;
static constexpr const auto quarterDuration = ossia::quarter_duration<int64_t>;
static constexpr const auto semiquaverDuration = ossia::quarter_duration<int64_t> / 4;
static constexpr const auto centDuration = ossia::quarter_duration<int64_t> / 400;

//! Digits in the middle of their field: a line's own middle is lower than
//! theirs, since it counts the descent digits do not have
static void drawDigits(QPainter& p, QRect r, const QString& s, Qt::Alignment h)
{
  const QFontMetricsF fm{p.font()};
  const qreal baseline = r.top() + (r.height() + fm.capHeight()) / 2.;
  const qreal x = (h & Qt::AlignRight) ? r.left() + r.width() - fm.horizontalAdvance(s)
                                       : qreal(r.left());
  p.drawText(QPointF{x, baseline}, s);
}

//! The four fields of a time, laid out from the right of the field in its
//! font: each as wide as its widest value, one separator apart
struct TimeColumns
{
  //! Left edges of the fields after the first
  qreal left[3]{};
  //! The separators' widths before them
  qreal sep[3]{};
  QString seps[3];

  //! The separators lose their spaces when the first field would be cut
  TimeColumns(
      const QFont& f, QRect r, const QString& first, const QString (&widest)[3],
      const QString (&spaced)[3])
      : seps{spaced[0], spaced[1], spaced[2]}
  {
    const QFontMetricsF fm{f};
    place(fm, r, widest);
    if(left[0] - sep[0] - fm.horizontalAdvance(first) < r.left())
    {
      for(auto& s : seps)
        s = s.trimmed();
      place(fm, r, widest);
    }
  }

  //! What the narrowest layout needs
  static int
  narrowest(const QFont& f, const QString& first, const QString (&widest)[3],
            const QString (&spaced)[3])
  {
    const QFontMetricsF fm{f};
    qreal w = fm.horizontalAdvance(first);
    for(int i = 0; i < 3; i++)
      w += fm.horizontalAdvance(widest[i]) + fm.horizontalAdvance(spaced[i].trimmed());
    return int(std::ceil(w));
  }

  void place(const QFontMetricsF& fm, QRect r, const QString (&widest)[3])
  {
    qreal x = r.left() + r.width();
    for(int i = 2; i >= 0; i--)
    {
      x -= fm.horizontalAdvance(widest[i]);
      left[i] = x;
      sep[i] = fm.horizontalAdvance(seps[i]);
      x -= sep[i];
    }
  }

  //! Which field a click at x is on: the halves of a separator go to the
  //! fields on each side
  int field(qreal x) const noexcept
  {
    for(int i = 0; i < 3; i++)
      if(x < left[i] - sep[i] / 2.)
        return i;
    return 3;
  }

  void paint(QPainter& p, QRect r, const QString (&text)[4]) const
  {
    const auto box = [&](qreal l, qreal rgt) {
      return QRect{int(std::floor(l)), r.y(), int(std::ceil(rgt - l)), r.height()};
    };
    drawDigits(p, box(r.left(), left[0] - sep[0]), text[0], Qt::AlignRight);
    for(int i = 0; i < 3; i++)
    {
      const qreal end = i < 2 ? left[i + 1] - sep[i + 1] : r.left() + r.width();
      drawDigits(p, box(left[i] - sep[i], left[i]), seps[i], Qt::AlignLeft);
      drawDigits(p, box(left[i], end), text[i + 1], Qt::AlignRight);
    }
  }
};

struct BarSpinBox
{
  TimeSpinBox& self;
  static const QString (&seps())[3]
  {
    static const QString s[3]{
        QStringLiteral(" . "), QStringLiteral(" . "), QStringLiteral(" . ")};
    return s;
  }
  TimeColumns columns(QRect r) const
  {
    return TimeColumns{self.font(), r, first(), widest(), seps()};
  }
  static const QString (&widest())[3]
  {
    static const QString s[3]{
        QStringLiteral("0"), QStringLiteral("0"), QStringLiteral("00")};
    return s;
  }
  QString first() const
  {
    return QStringLiteral("%1%2")
        .arg(self.m_flicks < 0 ? "-" : "")
        .arg(self.m_barTime.bars);
  }
  int narrowest() const
  {
    return TimeColumns::narrowest(self.font(), first(), widest(), seps());
  }

  void paint(QPainter& p, QRect text_rect)
  {
    const auto& t = self.m_barTime;
    columns(text_rect).paint(
        p, text_rect,
        {first(), QString::number(t.quarters), QString::number(t.semiquavers),
         QStringLiteral("%1").arg(t.cents, 2, 10, QChar('0'))});
  }

  QString text() const noexcept
  {
    auto& m_barTime = self.m_barTime;
    return QString{"%1%2 . %3 . %4 . %5"}
        .arg(self.m_flicks < 0 ? "-" : "")
        .arg(m_barTime.bars)
        .arg(m_barTime.quarters)
        .arg(m_barTime.semiquavers)
        .arg(m_barTime.cents, 2, 10, QChar('0'));
  }

  static std::optional<int64_t> parseText(QString str) noexcept
  {
    str = str.trimmed();
    const bool negative = str.startsWith('-');
    if(negative)
      str.remove(0, 1);

    // Check for bad characters
    auto check = str;
    check.replace(QRegularExpression("[0-9]"), "");
    check.replace(' ', "");
    check.replace('.', "");
    if(!check.isEmpty())
      return {};

    int64_t time{};
    auto splitted = str.split(".");
    if(splitted.empty())
      return {};

    int cents = 0;
    int semiquavers = 0;
    int quarters = 0;
    int bars = 0;
    // Bar cents

    auto it = splitted.rbegin();
    if(it != splitted.rend())
    {
      cents = it->toInt();
      ++it;
    }
    if(it != splitted.rend())
    {
      semiquavers = it->toInt();
      ++it;
    }
    if(it != splitted.rend())
    {
      quarters = it->toInt();
      ++it;
    }
    if(it != splitted.rend())
    {
      bars = it->toInt();
      ++it;
    }

    time += barDuration * bars;
    time += quarterDuration * quarters;
    time += semiquaverDuration * semiquavers;
    time += centDuration * cents;

    return negative ? -time : time;
  }

  void mousePress(QRect text_rect, QMouseEvent* event)
  {
    self.m_origFlicks = self.m_flicks;
    self.m_travelledY = 0;
    self.m_prevY = event->globalPosition().y();
    static constexpr TimeSpinBox::GrabbedHandle fields[4]{
        TimeSpinBox::Bar, TimeSpinBox::Quarter, TimeSpinBox::Semiquaver,
        TimeSpinBox::Cent};
    self.m_grab = fields[columns(text_rect).field(event->position().x())];
    event->accept();
  }

  void mouseMove(QMouseEvent* event)
  {
    int pixelsTraveled = self.m_prevY - event->globalPosition().y();
    self.m_travelledY += pixelsTraveled;
    self.m_prevY = event->globalPosition().y();

    double subdivDelta = std::floor(self.m_travelledY / 6.);

    switch(self.m_grab)
    {
      case TimeSpinBox::Bar:
        self.m_flicks
            = self.m_origFlicks + subdivDelta * 4 * ossia::quarter_duration<int64_t>;
        break;
      case TimeSpinBox::Quarter:
        self.m_flicks
            = self.m_origFlicks + subdivDelta * ossia::quarter_duration<int64_t>;
        break;
      case TimeSpinBox::Semiquaver:
        self.m_flicks
            = self.m_origFlicks + subdivDelta * ossia::quarter_duration<int64_t> / 4;
        break;
      case TimeSpinBox::Cent:
        self.m_flicks
            = self.m_origFlicks + subdivDelta * ossia::quarter_duration<int64_t> / 400;
        break;
      default:
        break;
    }

    self.clampTime();

    event->accept();
  }

  void mouseRelease(QMouseEvent* event)
  {
    mouseMove(event);
    event->accept();
  }
};

//! A time in seconds mode: hours keep counting past a day, as on the
//! transport display, so a duration of months still reads and types back.
struct HoursMinutesSeconds
{
  int64_t hours{};
  int minutes{};
  int seconds{};
  int milliseconds{};

  static HoursMinutesSeconds fromFlicks(int64_t flicks) noexcept
  {
    const uint64_t magnitude = flicks < 0 ? 0 - uint64_t(flicks) : uint64_t(flicks);
    const uint64_t ms = magnitude / ossia::flicks_per_millisecond<uint64_t>;
    return {
        .hours = int64_t(ms / 3'600'000),
        .minutes = int((ms / 60'000) % 60),
        .seconds = int((ms / 1'000) % 60),
        .milliseconds = int(ms % 1'000)};
  }
};

//! A non-empty run of digits; saturates instead of overflowing
static std::optional<int64_t> parseDigits(QStringView str) noexcept
{
  if(str.isEmpty())
    return {};
  int64_t v = 0;
  for(const QChar c : str)
  {
    const char16_t u = c.unicode();
    if(u < u'0' || u > u'9')
      return {};
    const int d = u - u'0';
    if(v > (std::numeric_limits<int64_t>::max() - d) / 10)
      v = std::numeric_limits<int64_t>::max();
    else
      v = v * 10 + d;
  }
  return v;
}

struct SecondSpinBox
{
  TimeSpinBox& self;
  static const QString (&seps())[3]
  {
    static const QString s[3]{
        QStringLiteral(" : "), QStringLiteral(" : "), QStringLiteral(" . ")};
    return s;
  }
  TimeColumns columns(QRect r) const
  {
    return TimeColumns{self.font(), r, first(), widest(), seps()};
  }
  static const QString (&widest())[3]
  {
    static const QString s[3]{
        QStringLiteral("00"), QStringLiteral("00"), QStringLiteral("000")};
    return s;
  }
  QString first() const
  {
    return QStringLiteral("%1%2")
        .arg(self.m_flicks < 0 ? "-" : "")
        .arg(
            qlonglong(HoursMinutesSeconds::fromFlicks(self.m_flicks).hours), 2, 10,
            QChar('0'));
  }
  int narrowest() const
  {
    return TimeColumns::narrowest(self.font(), first(), widest(), seps());
  }

  void paint(QPainter& p, QRect text_rect)
  {
    const auto t = HoursMinutesSeconds::fromFlicks(self.m_flicks);
    columns(text_rect).paint(
        p, text_rect,
        {first(),
         QStringLiteral("%1").arg(t.minutes, 2, 10, QChar('0')),
         QStringLiteral("%1").arg(t.seconds, 2, 10, QChar('0')),
         QStringLiteral("%1").arg(t.milliseconds, 3, 10, QChar('0'))});
  }

  QString text() const noexcept
  {
    const auto t = HoursMinutesSeconds::fromFlicks(self.m_flicks);
    return QString{"%1%2:%3:%4.%5"}
        .arg(self.m_flicks < 0 ? "-" : "")
        .arg(qlonglong(t.hours), 2, 10, QChar('0'))
        .arg(t.minutes, 2, 10, QChar('0'))
        .arg(t.seconds, 2, 10, QChar('0'))
        .arg(t.milliseconds, 3, 10, QChar('0'));
  }

  //! h:m:s[.ms], any number of hours; minutes and seconds under 60.
  //! Beyond what a time holds, the largest one: the caller clamps it.
  static std::optional<int64_t> parseText(QString str) noexcept
  {
    str.remove(' ');
    const bool negative = str.startsWith('-');
    if(negative)
      str.remove(0, 1);
    auto splitted = str.split(".");
    if(splitted.size() == 0)
      return {};

    const auto hms = QStringView{splitted[0]}.split(u':');
    if(hms.size() != 3)
      return {};
    const auto hours = parseDigits(hms[0]);
    const auto minutes = parseDigits(hms[1]);
    const auto seconds = parseDigits(hms[2]);
    if(!hours || !minutes || !seconds || *minutes > 59 || *seconds > 59)
      return {};

    int millisecs = splitted.size() > 1 ? splitted[1].toInt() : 0;

    constexpr int64_t ms = ossia::flicks_per_millisecond<int64_t>;
    constexpr int64_t hour = 3600 * 1000 * ms;
    constexpr int64_t max = std::numeric_limits<int64_t>::max();
    // Room for 59:59 and any int of milliseconds (under 597 h) on top
    constexpr int64_t rest = 1000 * hour;
    if(*hours > (max - rest) / hour)
      return negative ? -max : max;

    int64_t flicks = *hours * hour;
    flicks += *minutes * 60 * 1000 * ms;
    flicks += *seconds * 1000 * ms;
    flicks += millisecs * ms;
    return negative ? -flicks : flicks;
  }

  void mousePress(QRect text_rect, QMouseEvent* event)
  {
    self.m_origFlicks = self.m_flicks;
    self.m_travelledY = 0;
    self.m_prevY = event->globalPosition().y();
    // Hours, minutes, seconds, milliseconds: the handles the bars mode names
    static constexpr TimeSpinBox::GrabbedHandle fields[4]{
        TimeSpinBox::Bar, TimeSpinBox::Quarter, TimeSpinBox::Semiquaver,
        TimeSpinBox::Cent};
    self.m_grab = fields[columns(text_rect).field(event->position().x())];
    event->accept();
  }

  void mouseMove(QMouseEvent* event)
  {
    int pixelsTraveled = self.m_prevY - event->globalPosition().y();
    self.m_travelledY += pixelsTraveled;
    self.m_prevY = event->globalPosition().y();

    double subdivDelta = std::floor(self.m_travelledY / 6.);

    switch(self.m_grab)
    {
      case TimeSpinBox::Bar: // Hour
        self.m_flicks
            = self.m_origFlicks
              + subdivDelta * 3600 * 1000 * ossia::flicks_per_millisecond<int64_t>;
        break;
      case TimeSpinBox::Quarter: // Minute
        self.m_flicks
            = self.m_origFlicks
              + subdivDelta * 60 * 1000 * ossia::flicks_per_millisecond<int64_t>;
        break;
      case TimeSpinBox::Semiquaver: // Second
        self.m_flicks = self.m_origFlicks
                        + subdivDelta * 1000 * ossia::flicks_per_millisecond<int64_t>;
        break;
      case TimeSpinBox::Cent: // ms
        self.m_flicks
            = self.m_origFlicks + subdivDelta * ossia::flicks_per_millisecond<int64_t>;
        break;
      default:
        break;
    }

    self.clampTime();

    event->accept();
  }

  void mouseRelease(QMouseEvent* event)
  {
    mouseMove(event);
    event->accept();
  }
};

struct FlicksSpinBox
{
  TimeSpinBox& self;
  void paint(QPainter& p, QRect text_rect) { }

  QString text() const noexcept { return QString{"%1"}.arg(self.m_flicks); }

  static std::optional<int64_t> parseText(QString str) noexcept
  {
    bool ok{};
    const auto v = str.trimmed().toLongLong(&ok);
    return ok ? std::optional<int64_t>{v} : std::nullopt;
  }

  void mousePress(QRect text_rect, QMouseEvent* event) { }

  void mouseMove(QMouseEvent* event) { }

  void mouseRelease(QMouseEvent* event) { }
};

static std::vector<TimeSpinBox*> spinBoxes;
static std::vector<SpeedSlider*> speedSliders;
TimeMode globalTimeMode = TimeMode::Bars;

TimeSpinBox::TimeSpinBox(QWidget* parent)
    : QWidget(parent)
{
  auto& skin = score::Skin::instance();
  setCursor(skin.CursorSpin);
  setFocusPolicy(Qt::TabFocus);
  spinBoxes.push_back(this);
}

TimeSpinBox::~TimeSpinBox()
{
  ossia::remove_one(spinBoxes, this);
}

void TimeSpinBox::setMinimumTime(ossia::time_value t)
{
  m_minimum = t.impl;
  if(m_flicks < m_minimum)
  {
    m_flicks = m_minimum;
    updateTime();
  }
}

void TimeSpinBox::setMaximumTime(ossia::time_value t)
{
  m_maximum = t.impl;
  if(m_flicks > m_maximum)
  {
    m_flicks = m_maximum;
    updateTime();
  }
}

void TimeSpinBox::clampTime() noexcept
{
  m_flicks = std::clamp(m_flicks, m_minimum, std::max(m_minimum, m_maximum));
}

void TimeSpinBox::setTime(ossia::time_value t)
{
  if(m_flicks != t.impl)
  {
    m_flicks = t.impl;
    updateTime();
  }
}

void TimeSpinBox::setPlaceholder(const QString& text)
{
  if(m_placeholder == text)
    return;
  m_placeholder = text;
  update();
}

void TimeSpinBox::updateTime()
{
  if(m_flicks > ossia::time_value::infinite_min)
    return;
  // Negative times (a negative minimum) show their magnitude, with a sign.
  const int64_t flicks = m_flicks < 0 ? -m_flicks : m_flicks;
  const int64_t bars = flicks / (barDuration);
  const int64_t quarters = (flicks - (bars * barDuration)) / quarterDuration;
  const int64_t semiquavers
      = (flicks - (bars * barDuration) - (quarters * quarterDuration))
        / semiquaverDuration;
  const int64_t cents = (flicks - (bars * barDuration) - (quarters * quarterDuration)
                         - (semiquavers * semiquaverDuration))
                        / centDuration;
  // A longer first field needs more room
  if((bars >= 10) != (m_barTime.bars >= 10) || (bars >= 100) != (m_barTime.bars >= 100))
    updateGeometry();
  m_barTime.bars = bars;
  m_barTime.quarters = quarters;
  m_barTime.semiquavers = semiquavers;
  m_barTime.cents = cents;
  update();
}

ossia::time_value TimeSpinBox::time() const noexcept
{
  return {m_flicks};
}

void TimeSpinBox::wheelEvent(QWheelEvent* event)
{
  event->ignore();
}

void TimeSpinBox::mousePressEvent(QMouseEvent* event)
{
  const auto text_rect = rect().adjusted(2, 2, -4, -2);

  m_startPos = score::globalPos(event);
  m_dragged = false;

  switch(globalTimeMode)
  {
    case Bars:
      BarSpinBox{*this}.mousePress(text_rect, event);
      break;
    case Seconds:
      SecondSpinBox{*this}.mousePress(text_rect, event);
      break;
    case Flicks:
      FlicksSpinBox{*this}.mousePress(text_rect, event);
      break;
  }

  // #if defined(__APPLE__)
  //     score::hideCursor(true);
  // #else
  //     QGuiApplication::setOverrideCursor(QCursor(Qt::BlankCursor));
  // #endif

  event->accept();
}

void TimeSpinBox::mouseMoveEvent(QMouseEvent* event)
{
  event->accept();
  if(m_grab == None || int64_t(event->globalPosition().y()) == m_prevY)
    return;
  m_dragged = true;

  const auto before = m_flicks;
  switch(globalTimeMode)
  {
    case Bars:
      BarSpinBox{*this}.mouseMove(event);
      break;
    case Seconds:
      SecondSpinBox{*this}.mouseMove(event);
      break;
    case Flicks:
      FlicksSpinBox{*this}.mouseMove(event);
      break;
  }

  // score::moveCursorPos(m_startPos);
  // score::hideCursor(true);
  if(m_flicks != before)
    m_placeholder.clear();
  updateTime();
  timeChanged({this->m_flicks});
}

void TimeSpinBox::mouseReleaseEvent(QMouseEvent* event)
{
  event->accept();
  // A click edits nothing
  if(m_grab == None
     || (!m_dragged && int64_t(event->globalPosition().y()) == m_prevY))
  {
    m_grab = None;
    return;
  }

  switch(globalTimeMode)
  {
    case Bars:
      BarSpinBox{*this}.mouseRelease(event);
      break;
    case Seconds:
      SecondSpinBox{*this}.mouseRelease(event);
      break;
    case Flicks:
      FlicksSpinBox{*this}.mouseRelease(event);
      break;
  }

  //  score::showCursor();
  //  score::setCursorPos(m_startPos);
  m_grab = None;
  updateTime();
  editingFinished();
}

QString TimeSpinBox::editedText() const
{
  auto& self = const_cast<TimeSpinBox&>(*this);
  switch(globalTimeMode)
  {
    case Bars:
      return BarSpinBox{self}.text();
    case Seconds:
      return SecondSpinBox{self}.text();
    case Flicks:
      return FlicksSpinBox{self}.text();
  }
  return {};
}

std::optional<int64_t> TimeSpinBox::parseEdited(const QString& text, TimeMode mode) const
{
  switch(mode)
  {
    case Bars:
      return BarSpinBox::parseText(text);
    case Seconds:
      return SecondSpinBox::parseText(text);
    case Flicks:
      return FlicksSpinBox::parseText(text);
  }
  return {};
}

void TimeSpinBox::openEditor(bool confirm)
{
  if(m_editor || !isEnabled())
    return;
  // The button is still down: it does not drag the time under its editor
  m_grab = None;

  auto* le = new InlineEdit{
      m_placeholder.isEmpty() ? editedText() : QString{},
      [this, confirm, mode = globalTimeMode](InlineEdit::End how) {
    const auto& le = static_cast<const InlineEdit&>(*m_editor);
    // The text is rounded: left as it is, it stands for the exact time
    std::optional<int64_t> flicks = m_flicks;
    if(le.edited())
      flicks = parseEdited(le.text(), mode);
    else if(!m_placeholder.isEmpty())
      flicks.reset();
    const bool confirmed = how == InlineEdit::End::Confirmed;
    if(how == InlineEdit::End::Cancelled || (confirm && !confirmed))
      flicks.reset();

    // Out of the way before anyone is told
    m_editor = nullptr;
    if(how != InlineEdit::End::Left)
      setFocus();

    const QPointer<TimeSpinBox> self{this};
    if(flicks)
      flicks = std::clamp(*flicks, m_minimum, std::max(m_minimum, m_maximum));
    if(flicks && (*flicks != m_flicks || !m_placeholder.isEmpty()))
    {
      m_flicks = *flicks;
      m_placeholder.clear();
      updateTime();
      timeChanged({m_flicks});
      if(self)
        editingFinished();
    }
    if(self)
      editorClosed(confirmed && flicks);
    return true;
  }, this};
  m_editor = le;
  le->setAccessibleName(accessibleName());
  le->setAlignment(Qt::AlignRight);
  le->setGeometry(rect());
  le->show();
  le->setFocus(Qt::MouseFocusReason);
}

void TimeSpinBox::mouseDoubleClickEvent(QMouseEvent* event)
{
  openEditor();
  event->accept();
}

void TimeSpinBox::keyPressEvent(QKeyEvent* event)
{
  if(event->key() == Qt::Key_F2 && event->modifiers() == Qt::NoModifier)
    openEditor();
  else
    QWidget::keyPressEvent(event);
}

void TimeSpinBox::initStyleOption(QStyleOptionFrame* option) const noexcept
{
  option->initFrom(this);
  option->rect = contentsRect();
  constexpr bool frame = true;
  option->lineWidth
      = frame ? style()->pixelMetric(QStyle::PM_DefaultFrameWidth, option, this) : 0;
  option->midLineWidth = 0;
  option->state |= QStyle::State_Sunken;
#ifdef QT_KEYPAD_NAVIGATION
  if(hasEditFocus())
    option->state |= QStyle::State_HasEditFocus;
#endif
  option->features = QStyleOptionFrame::None;
}

QSize TimeSpinBox::sizeHint() const
{
  return {150, 20};
}

QSize TimeSpinBox::minimumSizeHint() const
{
  auto& self = const_cast<TimeSpinBox&>(*this);
  int text{};
  switch(globalTimeMode)
  {
    case Bars:
      text = BarSpinBox{self}.narrowest();
      break;
    case Seconds:
      text = SecondSpinBox{self}.narrowest();
      break;
    case Flicks:
      break;
  }
  // The margins of the text, see paintEvent
  return {std::max(50, text + 7), 20};
}

void TimeSpinBox::paintEvent(QPaintEvent* event)
{
  QPainter p(this);
  QPalette pal = palette();

  QStyleOptionFrame panel;
  initStyleOption(&panel);
  style()->drawPrimitive(QStyle::PE_PanelLineEdit, &panel, &p, this);
  QRect r = style()->subElementRect(QStyle::SE_LineEditContents, &panel, this);
  // r = r.marginsRemoved(d->effectiveTextMargins());
  p.setClipRect(r);

  QFontMetrics fm = fontMetrics();

  const auto text_rect = rect().adjusted(2, 2, -4, -2);
  if(!m_placeholder.isEmpty())
  {
    p.setPen(pal.color(QPalette::PlaceholderText));
    p.drawText(text_rect, Qt::AlignRight | Qt::AlignVCenter, m_placeholder);
    return;
  }
  switch(globalTimeMode)
  {
    case Bars:
      BarSpinBox{*this}.paint(p, text_rect);
      break;
    case Seconds:
      SecondSpinBox{*this}.paint(p, text_rect);
      break;
    case Flicks:
      FlicksSpinBox{*this}.paint(p, text_rect);
      break;
  }
}

/* Speed goes from 0.01 to 5.01 */
static constexpr double valueFromSpeed(double speed)
{
  return (speed - 0.01) / 5.;
}
static constexpr double speedFromValue(double value)
{
  return value * 5. + 0.01;
}

SpeedSlider::SpeedSlider(QWidget* parent)
    : DoubleSlider{parent}
{
  speedSliders.push_back(this);
  setSpeed(1.0);
}

SpeedSlider::~SpeedSlider()
{
  ossia::remove_one(speedSliders, this);
}

void SpeedSlider::mouseDoubleClickEvent(QMouseEvent* event)
{
  // The speed slider has no declared domain -- its default is simply x1.
  m_grab = false;
  setSpeed(1.0);
  sliderMoved(value());
  sliderReleased();
  event->accept();
}

double SpeedSlider::speed() const noexcept
{
  return std::round(1000 * speedFromValue(value())) / 1000;
}

void SpeedSlider::setSpeed(double v)
{
  setValue(valueFromSpeed(v));
}

void SpeedSlider::setTempo(double t)
{
  setValue(valueFromSpeed(t / ossia::root_tempo));
}

void SpeedSlider::paintEvent(QPaintEvent*)
{
  QString text;
  text.reserve(16);
  text += (globalTimeMode == TimeMode::Bars) ? "" : (showText) ? "speed: × " : "× ";

  double v = speed();
  if(globalTimeMode == TimeMode::Bars)
  {
    v *= ossia::root_tempo;
    text += QString::number(v, 'f', 1);
    text += QStringLiteral(" BPM");
  }
  else
  {
    text += QString::number(v, 'f', 2);
  }

  paintWithText(text);
}

void SpeedSlider::mousePressEvent(QMouseEvent* ev)
{
  if(ev->button() == Qt::LeftButton)
    return DoubleSlider::mousePressEvent(ev);

  if(qGuiApp->keyboardModifiers() & Qt::CTRL)
  {
    setValue(valueFromSpeed(1.));
    sliderReleased();
  }
  else
  {
    QTimer::singleShot(
        0, [this, pos = ev->globalPosition().toPoint()] { createPopup(pos); });
  }
  ev->ignore();
}

void SpeedSlider::createPopup(QPoint pos)
{
  auto w = new score::DoubleSpinboxWithEnter;
  w->setWindowFlag(Qt::Tool);
  w->setWindowFlag(Qt::FramelessWindowHint);
  if(globalTimeMode == TimeMode::Bars)
  {
    w->setDecimals(1);
    w->setSuffix(QStringLiteral(" BPM"));
    w->setRange(
        speedFromValue(0.) * ossia::root_tempo, speedFromValue(1.) * ossia::root_tempo);
    w->setValue(speed() * ossia::root_tempo);

    QObject::connect(
        w, SignalUtils::QDoubleSpinBox_valueChanged_double(), this,
        [this](double v) { this->setValue(valueFromSpeed(v / ossia::root_tempo)); });
  }
  else
  {
    w->setDecimals(2);
    w->setRange(speedFromValue(0.), speedFromValue(1.));
    w->setValue(speed());

    QObject::connect(
        w, SignalUtils::QDoubleSpinBox_valueChanged_double(), this,
        [this](double v) { this->setValue(valueFromSpeed(v)); });
  }

  w->show();
  placeEditor(*w, *this, pos, Qt::Horizontal);
  QTimer::singleShot(5, w, [w] {
    w->activateWindow();
    w->setFocus();
    w->selectAll();
  });
  QObject::connect(
      w, &DoubleSpinboxWithEnter::editingFinished, this, [this, done = false]() mutable {
    if(!std::exchange(done, true))
      sliderReleased();
  });
  QObject::connect(
      w, &DoubleSpinboxWithEnter::editingFinished, w, &QObject::deleteLater);
}

void setGlobalTimeMode(TimeMode mode)
{
  globalTimeMode = mode;
  for(auto sb : spinBoxes)
  {
    sb->updateGeometry();
    sb->update();
  }
  for(auto sl : speedSliders)
  {
    sl->update();
  }
}

}
