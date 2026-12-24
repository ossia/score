#include <score/model/Skin.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/Notifications.hpp>

#include <core/view/NotificationStack.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>

#include <QAbstractButton>
#include <QAccessible>
#include <QApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <QTimerEvent>
#include <QVBoxLayout>

#include <algorithm>

namespace score
{
namespace
{
constexpr int cardWidth = 330;
constexpr int cardMargin = 12;
constexpr int cardGap = 8;
constexpr int tileSize = 26;
constexpr int tickMs = 200;
constexpr int maxText = 280;

//! How long it stays, 0 for as long as nobody closes it
int duration(NotificationKind k) noexcept
{
  switch(k)
  {
    case NotificationKind::Information:
      return 6000;
    case NotificationKind::Warning:
      return 12000;
    case NotificationKind::Error:
    case NotificationKind::Progress:
      break;
  }
  return 0;
}

//! What has to be seen first when there is no room for all
int rank(NotificationKind k) noexcept
{
  switch(k)
  {
    case NotificationKind::Error:
      return 3;
    case NotificationKind::Progress:
      return 2;
    case NotificationKind::Warning:
      return 1;
    case NotificationKind::Information:
      break;
  }
  return 0;
}

QColor tint(NotificationKind k, const QPalette& pal)
{
  QColor c;
  switch(k)
  {
    case NotificationKind::Error:
      c = QColor{0xe0, 0x4f, 0x4f};
      break;
    case NotificationKind::Warning:
      c = accent(pal);
      break;
    case NotificationKind::Information:
    case NotificationKind::Progress:
      c = QColor{0x4f, 0xa8, 0xa8};
      break;
  }
  return readable(c, surfaces(pal).popup, 3.);
}

//! Its text, that a path without any space can be folded in
QString shownText(const QString& text)
{
  QString s = text.trimmed();
  if(s.size() > maxText)
    s = s.left(maxText - 1).trimmed() + QChar(0x2026);
  const QChar fold{0x200B};
  s.replace(QLatin1Char('/'), QLatin1Char('/') + QString{fold});
  s.replace(QLatin1Char('\\'), QLatin1Char('\\') + QString{fold});
  return s;
}

//! A text or a cross that is clicked, out of the way of the focus until Tab
class CardButton final : public QAbstractButton
{
public:
  CardButton(const QString& text, bool cross, QWidget* parent)
      : QAbstractButton{parent}
      , m_cross{cross}
  {
    setText(text);
    setAccessibleName(text);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::TabFocus);
    setAttribute(Qt::WA_Hover);
    if(cross)
      setToolTip(text);
  }

  QSize sizeHint() const override
  {
    if(m_cross)
      return {20, 20};
    const auto fm = fontMetrics();
    return {fm.horizontalAdvance(text()) + 2, fm.height() + 6};
  }

private:
  void keyPressEvent(QKeyEvent* ev) override
  {
    if(ev->key() == Qt::Key_Return || ev->key() == Qt::Key_Enter)
      click();
    else
      QAbstractButton::keyPressEvent(ev);
  }

  void paintEvent(QPaintEvent*) override
  {
    const auto pal = QApplication::palette();
    const auto surface = surfaces(pal).popup;
    const bool hot = underMouse() || hasFocus();
    QPainter p{this};
    if(m_cross)
    {
      p.setRenderHint(QPainter::Antialiasing);
      const auto ink = pal.color(QPalette::WindowText);
      if(hot)
      {
        p.setPen(Qt::NoPen);
        p.setBrush(mix(surface, ink, isDown() ? 0.2 : 0.1));
        p.drawRoundedRect(rect(), 4, 4);
      }
      p.setPen(QPen{mix(surface, ink, hot ? 1. : 0.65), 1.3});
      const QPointF c = QRectF{rect()}.center();
      p.drawLine(c - QPointF{3.5, 3.5}, c + QPointF{3.5, 3.5});
      p.drawLine(c - QPointF{3.5, -3.5}, c + QPointF{3.5, -3.5});
      return;
    }
    QFont f = font();
    f.setUnderline(hot);
    p.setFont(f);
    p.setPen(readable(accent(pal), surface, 4.5));
    p.drawText(rect(), Qt::AlignLeft | Qt::AlignVCenter, text());
  }

  bool m_cross{};
};

class ProgressLine final : public QWidget
{
public:
  explicit ProgressLine(QWidget* parent)
      : QWidget{parent}
  {
    setFixedHeight(4);
  }
  void setValue(double v)
  {
    if(v == m_value)
      return;
    m_value = v;
    update();
  }
  //! Without a known end, a part of the line goes along it
  void advance()
  {
    if(m_value >= 0. || !isVisible())
      return;
    m_phase = (m_phase + 1) % 20;
    update();
  }

private:
  void paintEvent(QPaintEvent*) override
  {
    const auto pal = QApplication::palette();
    QPainter p{this};
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    QRectF r{rect()};
    p.setBrush(mix(surfaces(pal).popup, pal.color(QPalette::WindowText), 0.2));
    p.drawRoundedRect(r, 2, 2);
    if(m_value >= 0.)
      r.setWidth(r.width() * std::min(m_value, 1.));
    else
      r = QRectF{r.width() * 0.8 * m_phase / 19., 0, r.width() * 0.2, r.height()};
    p.setBrush(tint(NotificationKind::Progress, pal));
    p.drawRoundedRect(r, 2, 2);
  }

  double m_value{-1.};
  int m_phase{};
};
}

class NotificationCard final : public QWidget
{
public:
  NotificationCard(const Notifications::Item& item, QWidget* parent)
      : QWidget{parent}
      , m_id{item.content.id}
      , m_title{new QLabel{this}}
      , m_text{new QLabel{this}}
      , m_progress{new ProgressLine{this}}
      , m_links{new QHBoxLayout}
  {
    setObjectName("NotificationCard");
    setAttribute(Qt::WA_NoSystemBackground);
    setCursor(Qt::ArrowCursor);

    for(auto l : {m_title, m_text})
    {
      l->setTextFormat(Qt::PlainText);
      l->setWordWrap(true);
    }

    auto row = new QHBoxLayout{this};
    row->setContentsMargins(12 + tileSize + 10, 10, 8, 10);
    row->setSpacing(6);
    auto column = new QVBoxLayout;
    column->setContentsMargins(0, 2, 0, 0);
    column->setSpacing(4);
    column->addWidget(m_title);
    column->addWidget(m_text);
    column->addWidget(m_progress);
    m_links->setContentsMargins(0, 2, 0, 0);
    m_links->setSpacing(16);
    m_links->addStretch(1);
    column->addLayout(m_links);
    row->addLayout(column, 1);

    auto close = new CardButton{QObject::tr("Close"), true, this};
    QObject::connect(close, &QAbstractButton::clicked, this, [this] {
      dismissNotification(m_id);
    });
    row->addWidget(close, 0, Qt::AlignTop);

    set(item);
    onSkinChange(this, [this] { updateColors(); });
    updateColors();
  }

  const QString& id() const noexcept { return m_id; }

  void set(const Notifications::Item& item)
  {
    if(m_serial == item.serial)
      return;
    m_serial = item.serial;
    m_shownFor = 0;

    const auto& n = item.content;
    const bool newKind = !m_set || n.kind != m_kind;
    m_kind = n.kind;
    m_stays = n.stays;
    m_title->setText(
        item.count > 1 ? QStringLiteral("%1 (%2×)").arg(n.title).arg(item.count)
                       : n.title);
    m_text->setText(shownText(n.text));
    m_text->setToolTip(n.text.size() > maxText ? n.text : QString{});
    m_text->setVisible(!n.text.isEmpty());
    m_progress->setVisible(n.kind == NotificationKind::Progress);
    m_progress->setValue(n.progress);
    setAccessibleName(n.title);
    setAccessibleDescription(n.text);
    setLinks(n.actions);
    m_set = true;

    if(newKind)
    {
      update();
      QAccessibleEvent ev{this, QAccessible::Alert};
      QAccessible::updateAccessibility(&ev);
    }
  }

  //! Whether it has been there for long enough
  bool elapse(int ms, double scale)
  {
    m_progress->advance();
    const int d = duration(m_kind);
    if(d == 0 || m_stays)
      return false;
    if(underMouse() || isAncestorOf(QApplication::focusWidget()))
    {
      m_shownFor = 0;
      return false;
    }
    m_shownFor += ms;
    return m_shownFor >= d * scale;
  }

private:
  void setLinks(const std::vector<NotificationAction>& actions)
  {
    // Kept when they say the same: the focus or the mouse may be on them
    const bool same
        = actions.size() == m_buttons.size()
          && std::equal(
              actions.begin(), actions.end(), m_buttons.begin(),
              [](const auto& a, const auto* b) { return a.text == b->text(); });
    m_actions = actions;
    if(same)
      return;
    for(auto b : m_buttons)
    {
      b->hide();
      b->deleteLater();
    }
    m_buttons.clear();
    for(std::size_t i = 0; i < actions.size(); i++)
    {
      auto b = new CardButton{actions[i].text, false, this};
      QObject::connect(b, &QAbstractButton::clicked, this, [this, i] { run(i); });
      m_links->insertWidget(int(i), b);
      m_buttons.push_back(b);
    }
  }

  void run(std::size_t i)
  {
    if(!ossia::valid_index(i, m_actions))
      return;
    // It may open a dialog, during which this card can go
    QTimer::singleShot(0, qApp, m_actions[i].run);
    // An error stays until it is solved; what is under way until it ends
    if(m_kind == NotificationKind::Information || m_kind == NotificationKind::Warning)
      dismissNotification(m_id);
  }

  void updateColors()
  {
    const auto pal = QApplication::palette();
    const auto surface = surfaces(pal).popup;
    const auto ink = pal.color(QPalette::WindowText);
    QPalette t = pal;
    t.setColor(QPalette::WindowText, ink);
    m_title->setPalette(t);
    t.setColor(QPalette::WindowText, mix(ink, surface, 0.25));
    m_text->setPalette(t);
    QFont f = QApplication::font();
    f.setBold(hasBold(f));
    m_title->setFont(f);
    update();
  }

  void mousePressEvent(QMouseEvent* ev) override { ev->accept(); }

  void paintEvent(QPaintEvent*) override
  {
    const auto pal = QApplication::palette();
    const auto s = surfaces(pal);
    QPainter p{this};
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen{mix(s.popupEdge, pal.color(QPalette::WindowText), 0.15), 1.});
    p.setBrush(s.popup);
    p.drawRoundedRect(QRectF{rect()}.adjusted(0.5, 0.5, -0.5, -0.5), 7, 7);

    const QColor c = tint(m_kind, pal);
    const QRectF tile{12, 12, tileSize, tileSize};
    p.setPen(Qt::NoPen);
    p.setBrush(mix(s.popup, c, 0.25));
    p.drawRoundedRect(tile, 6, 6);

    p.setPen(QPen{c, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin});
    p.setBrush(Qt::NoBrush);
    p.translate(tile.center());
    switch(m_kind)
    {
      case NotificationKind::Error:
        p.drawEllipse(QPointF{}, 7., 7.);
        p.drawLine(QPointF{0, -3.5}, QPointF{0, 0.5});
        p.drawPoint(QPointF{0, 3.6});
        break;
      case NotificationKind::Warning:
        p.drawPolygon(QPolygonF{{{0, -7}, {7.5, 6}, {-7.5, 6}}});
        p.drawLine(QPointF{0, -2}, QPointF{0, 1.2});
        p.drawPoint(QPointF{0, 3.8});
        break;
      case NotificationKind::Information:
        p.drawEllipse(QPointF{}, 7., 7.);
        p.drawLine(QPointF{0, -0.5}, QPointF{0, 3.5});
        p.drawPoint(QPointF{0, -3.6});
        break;
      case NotificationKind::Progress:
        p.drawLine(QPointF{0, -6.5}, QPointF{0, 2.5});
        p.drawPolyline(QPolygonF{{{-3.5, -1}, {0, 2.5}, {3.5, -1}}});
        p.drawLine(QPointF{-6, 6}, QPointF{6, 6});
        break;
    }
  }

  QString m_id;
  std::vector<NotificationAction> m_actions;
  std::vector<CardButton*> m_buttons;
  QLabel* m_title{};
  QLabel* m_text{};
  ProgressLine* m_progress{};
  QHBoxLayout* m_links{};
  uint64_t m_serial{};
  int m_shownFor{};
  NotificationKind m_kind{};
  bool m_set{};
  bool m_stays{};
};

//! "4 more", above the cards
class NotificationMore final : public QWidget
{
public:
  NotificationMore(QWidget* parent, std::function<void()> f)
      : QWidget{parent}
  {
    setObjectName("NotificationMore");
    setAttribute(Qt::WA_NoSystemBackground);
    setCursor(Qt::ArrowCursor);
    auto lay = new QHBoxLayout{this};
    lay->setContentsMargins(12, 2, 12, 2);
    m_button = new CardButton{{}, false, this};
    lay->addWidget(m_button);
    QObject::connect(m_button, &QAbstractButton::clicked, this, std::move(f));
  }
  void setText(const QString& s)
  {
    m_button->setText(s);
    m_button->setAccessibleName(s);
    m_button->updateGeometry();
  }

private:
  void mousePressEvent(QMouseEvent* ev) override { ev->accept(); }
  void paintEvent(QPaintEvent*) override
  {
    const auto s = surfaces(QApplication::palette());
    QPainter p{this};
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen{s.popupEdge, 1.});
    p.setBrush(s.popup);
    p.drawRoundedRect(QRectF{rect()}.adjusted(0.5, 0.5, -0.5, -0.5), 7, 7);
  }
  CardButton* m_button{};
};

NotificationStack::NotificationStack(QWidget& window, QWidget& corner)
    : QObject{&window}
    , m_window{window}
    , m_corner{corner}
{
  m_window.installEventFilter(this);
  m_corner.installEventFilter(this);
  connect(
      &Notifications::instance(), &Notifications::changed, this,
      &NotificationStack::refresh);
  refresh();
}

NotificationStack::~NotificationStack() = default;

std::vector<QWidget*> NotificationStack::cards() const
{
  std::vector<QWidget*> shown;
  shown.reserve(m_cards.size());
  for(auto it = m_cards.rbegin(); it != m_cards.rend(); ++it)
    if((*it)->isVisibleTo(&m_window))
      shown.push_back(*it);
  return shown;
}

void NotificationStack::refresh()
{
  const auto& items = Notifications::instance().active();

  std::erase_if(m_cards, [&](NotificationCard* c) {
    if(ossia::any_of(items, [&](const auto& i) { return i.content.id == c->id(); }))
      return false;
    c->hide();
    // Its own button may be what closes it
    c->deleteLater();
    return true;
  });

  // The cards are in the order of the notifications, whose new ones come last
  for(std::size_t i = 0; i < items.size(); i++)
  {
    if(i < m_cards.size())
      m_cards[i]->set(items[i]);
    else
      m_cards.push_back(new NotificationCard{items[i], &m_window});
  }

  if(m_cards.size() <= std::size_t(maxCards))
    m_expanded = false;
  if(!m_expanded || m_first >= m_cards.size())
    m_first = 0;
  place();

  if(m_cards.empty())
    m_timer.stop();
  else if(!m_timer.isActive())
    m_timer.start(tickMs, this);
}

void NotificationStack::place()
{
  const auto& items = Notifications::instance().active();
  if(m_cards.size() != items.size())
    return;

  const QRect area{m_corner.mapTo(&m_window, QPoint{}), m_corner.size()};
  const int w = std::min(cardWidth, area.width() - 2 * cardMargin);
  const int top = area.top() + cardMargin;
  int bottom = area.top() + area.height() - cardMargin;
  const int right = area.left() + area.width() - cardMargin;

  // Those with a place: the most serious, then the last ones
  std::vector<std::size_t> order(m_cards.size());
  for(std::size_t i = 0; i < order.size(); i++)
    order[i] = i;
  std::sort(order.begin(), order.end(), [&](auto a, auto b) {
    const int ra = rank(items[a].content.kind), rb = rank(items[b].content.kind);
    return ra != rb ? ra > rb : a > b;
  });
  std::rotate(order.begin(), order.begin() + m_first, order.end());
  const std::size_t most = m_expanded ? order.size() : std::size_t(maxCards);

  const auto height = [w](NotificationCard* c) {
    auto lay = c->layout();
    lay->activate();
    return std::max(lay->heightForWidth(w), tileSize + 24);
  };

  std::vector<bool> shown(m_cards.size());
  std::size_t count = 0;
  int room = bottom - top;
  for(const std::size_t i : order)
  {
    if(count >= most)
      break;
    const int h = height(m_cards[i]) + cardGap;
    // At least one, however small the window
    if(count > 0 && h > room)
      break;
    room -= h;
    shown[i] = true;
    count++;
  }

  for(std::size_t i = 0; i < m_cards.size(); i++)
  {
    auto c = m_cards[i];
    if(shown[i])
    {
      const int h = height(c);
      c->setGeometry(right - w, bottom - h, w, h);
      bottom -= h + cardGap;
    }
    c->setVisible(shown[i]);
  }

  const std::size_t hidden = m_cards.size() - count;
  if(hidden > 0)
  {
    if(!m_more)
      m_more = new NotificationMore{&m_window, [this] { showMore(); }};
    m_more->setText(QObject::tr("%n more", nullptr, int(hidden)));
    m_more->layout()->activate();
    const auto s = m_more->sizeHint();
    m_more->setGeometry(right - s.width(), bottom - s.height(), s.width(), s.height());
  }
  if(m_more)
    m_more->setVisible(hidden > 0);
  raise();
}

void NotificationStack::showMore()
{
  const auto before = cards();
  if(!m_expanded)
  {
    m_expanded = true;
    place();
    if(cards() != before)
      return;
  }
  // No room for more of them: the next ones instead
  m_first += before.size();
  if(m_first >= m_cards.size())
    m_first = 0;
  place();
}

void NotificationStack::raise()
{
  for(auto c : m_cards)
    if(c->isVisibleTo(&m_window))
      c->raise();
  if(m_more && m_more->isVisibleTo(&m_window))
    m_more->raise();
}

bool NotificationStack::eventFilter(QObject* obj, QEvent* ev)
{
  if(!m_cards.empty()
     && (ev->type() == QEvent::Resize || ev->type() == QEvent::Move
         || ev->type() == QEvent::Show))
    place();
  return QObject::eventFilter(obj, ev);
}

void NotificationStack::timerEvent(QTimerEvent* ev)
{
  if(ev->timerId() != m_timer.timerId())
    return QObject::timerEvent(ev);

  // The start screen covers the window, and comes above its other children
  QWidget* last{};
  const auto& children = m_window.children();
  for(auto it = children.rbegin(); it != children.rend() && !last; ++it)
    if(auto w = qobject_cast<QWidget*>(*it); w && !w->isWindow() && !w->isHidden())
      last = w;
  if(last != m_more && !ossia::contains(m_cards, last))
    raise();

  // Nobody can reach them under a dialog
  if(!m_window.isVisible() || m_window.isMinimized() || QApplication::activeModalWidget())
    return;

  std::vector<QString> done;
  for(auto c : m_cards)
    if(c->isVisible() && c->elapse(tickMs, m_timeScale))
      done.push_back(c->id());
  for(const auto& id : done)
    Notifications::instance().dismiss(id);
}
}
