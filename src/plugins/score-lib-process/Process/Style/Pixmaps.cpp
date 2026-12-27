#include <Process/LiveTake.hpp>
#include <Process/Style/Pixmaps.hpp>

#include <score/model/Skin.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/Pixmap.hpp>

#include <QAbstractButton>
#include <QApplication>
#include <QEvent>
#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QToolButton>

#include <utility>

namespace Process
{
template <typename Fun>
static QPixmap drawPath(Fun fun)
{
  double dpr = qApp->devicePixelRatio();
  QImage img(10 * dpr, 10 * dpr, QImage::Format_ARGB32_Premultiplied);
  img.fill(Qt::transparent);

  QPainter p(&img);
  QPainterPath path;
  fun(path, dpr);
  path.closeSubpath();

  p.setRenderHint(QPainter::Antialiasing, true);
  p.fillPath(path, score::Skin::instance().Gray);
  p.end();

  img.setDevicePixelRatio(dpr);
  return QPixmap::fromImage(img);
}

namespace
{
/**
 * The buttons of the processes' headers are drawn in a cyan of the default
 * skin. Another skin gets that cyan made readable on its nodes, or, if its
 * emphasis has no colour (a grey skin), that emphasis instead.
 */
struct CyanTint
{
  QColor background;
  QColor emphasis;
  bool keepHue{};

  CyanTint()
  {
    const auto& skin = score::Skin::instance();
    background = skin.Emphasis5.color();
    emphasis = skin.Emphasis1.color();
    keepHue = emphasis.hslSaturationF() > 0.3;
  }

  QColor on() const
  {
    return score::readable(keepHue ? QColor{3, 195, 221} : emphasis, background, 3.);
  }

  QPixmap operator()(const QPixmap& src) const
  {
    if(src.isNull())
      return src;
    QImage img = src.toImage().convertToFormat(QImage::Format_ARGB32);
    const QColor grey = score::readable(emphasis, background, 3.);
    for(int y = 0; y < img.height(); y++)
    {
      auto line = reinterpret_cast<QRgb*>(img.scanLine(y));
      for(int x = 0; x < img.width(); x++)
      {
        const QRgb px = line[x];
        if(qAlpha(px) == 0)
          continue;
        const QColor c = QColor::fromRgb(px);
        const double hue = c.hslHueF() * 360.;
        if(c.hslSaturationF() < 0.45 || hue < 170. || hue > 205.)
          continue;
        const QColor out = keepHue ? score::readable(c, background, 3.) : grey;
        line[x] = qRgba(out.red(), out.green(), out.blue(), qAlpha(px));
      }
    }
    QPixmap res = QPixmap::fromImage(img);
    res.setDevicePixelRatio(src.devicePixelRatio());
    return res;
  }
};
}

//! In the middle of the place of an icon
static QPixmap headerIcon(const QPixmap& icon)
{
  const double dpr = icon.devicePixelRatio();
  QPixmap res{(QSizeF{headerIconSize, headerIconSize} * dpr).toSize()};
  res.setDevicePixelRatio(dpr);
  res.fill(Qt::transparent);
  const auto size = icon.deviceIndependentSize();
  QPainter p{&res};
  p.drawPixmap(
      QPointF{(headerIconSize - size.width()) / 2., (headerIconSize - size.height()) / 2.},
      icon);
  return res;
}

QColor iconColor(IconState state, const QColor& ground) noexcept
{
  const auto& pixmaps = Pixmaps::instance();
  return score::readable(state == IconState::On ? pixmaps.on : pixmaps.off, ground, 2.);
}

QColor addColor(const QColor& ground) noexcept
{
  return score::readable(Pixmaps::instance().plus, ground, 2.);
}

namespace
{
class AddButtonLook final : public QObject
{
public:
  explicit AddButtonLook(QAbstractButton& button)
      : QObject{&button}
      , m_button{button}
      , m_named{button.text().startsWith(QStringLiteral("+ "))}
  {
    if(m_named)
    {
      button.setAccessibleName(button.text());
      button.setText(button.text().mid(2));
      if(auto tool = qobject_cast<QToolButton*>(&button))
        tool->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    }
    connect(&score::Skin::instance(), &score::Skin::changed, this, [this] { apply(); });
    button.installEventFilter(this);
    apply();
  }

private:
  bool eventFilter(QObject* watched, QEvent* event) override
  {
    if(event->type() == QEvent::Enter || event->type() == QEvent::Leave)
    {
      m_hovered = event->type() == QEvent::Enter;
      apply();
    }
    return QObject::eventFilter(watched, event);
  }

  void apply()
  {
    const auto base = QApplication::palette();
    const auto color = addColor(base.color(QPalette::Window));
    auto palette = m_button.palette();
    for(auto group : {QPalette::Active, QPalette::Inactive})
      for(auto role : {QPalette::ButtonText, QPalette::WindowText})
        palette.setColor(
            group, role, !m_named || m_hovered ? color : base.color(group, role));
    m_button.setPalette(palette);
    if(!m_named)
      return;

    // That of the grids, which has its own margin
    const auto plus = score::inked(Pixmaps::instance().add, color);
    m_button.setIconSize(plus.deviceIndependentSize().toSize());
    m_button.setIcon(QIcon{plus});
  }

  QAbstractButton& m_button;
  const bool m_named;
  bool m_hovered{};
};
}

void paintLinked(QPainter& p, QPointF c, const QColor& color, bool linked)
{
  constexpr double half = 2.3, end = 3.6;
  const double open = linked ? 0.9 : 2.6;
  p.save();
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setPen(QPen{color, 1.3, Qt::SolidLine, Qt::FlatCap});
  p.setBrush(Qt::NoBrush);
  p.translate(c);
  p.rotate(-45.);
  for(const double side : {-1., 1.})
  {
    QPainterPath link;
    link.moveTo(side * open, -half);
    link.lineTo(side * end, -half);
    link.arcTo(
        QRectF{side * end - half, -half, 2. * half, 2. * half}, 90., side * -180.);
    link.lineTo(side * open, half);
    p.drawPath(link);
  }
  if(linked)
    p.drawLine(QPointF{-2.6, 0.}, QPointF{2.6, 0.});
  p.restore();
}

void paintClapper(QPainter& p, QPointF c, const QColor& color, bool shut)
{
  p.save();
  p.translate(c);
  if(shut)
  {
    p.setRenderHint(QPainter::Antialiasing, false);
    p.fillRect(QRectF{-5.5, -0.5, 11., 6.}, color);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    for(const double x : {-5.5, -1.8, 1.9})
      p.drawPolygon(QPolygonF{
          {{x, -5.5}, {x + 2., -5.5}, {x + 3.6, -1.7}, {x + 1.6, -1.7}}});
  }
  else
  {
    p.setRenderHint(QPainter::Antialiasing, false);
    for(const QRectF& r :
        {QRectF{-5.5, -0.5, 11., 1.}, QRectF{-5.5, 4.5, 11., 1.},
         QRectF{-5.5, -0.5, 1., 6.}, QRectF{4.5, -0.5, 1., 6.}})
      p.fillRect(r, color);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawPolygon(QPolygonF{{{-5.5, -3.4}, {4.8, -5.7}, {5.2, -4.1}, {-5.1, -1.8}}});
  }
  p.restore();
}

void showAsAdd(QAbstractButton& button)
{
  new AddButtonLook{button};
}

Pixmaps::Pixmaps() noexcept { }

void Pixmaps::reloadIcons()
{
  show_ui_off = score::get_pixmap(":/icons/undock_on.png");
  show_ui_on = score::get_pixmap(":/icons/undock_off.png");

  full_view = score::get_pixmap(":/icons/full_view.png");
  full_view_off = score::get_pixmap(":/icons/full_view_off.png");
  full_view_on = score::get_pixmap(":/icons/full_view_on.png");

  // The arrow of the document's header, in the place of the button above
  const auto centred = [this](const QPixmap& arrow) {
    QPixmap res{full_view_on.size()};
    res.setDevicePixelRatio(full_view_on.devicePixelRatio());
    res.fill(Qt::transparent);
    const auto room = res.deviceIndependentSize() - arrow.deviceIndependentSize();
    QPainter{&res}.drawPixmap(QPointF{room.width() / 2., room.height() / 2.}, arrow);
    return res;
  };
  leave_full_view_off = centred(score::get_pixmap(":/icons/arrow_left_off.png"));
  leave_full_view_on = centred(score::get_pixmap(":/icons/arrow_left_on.png"));

  show_script_off = score::get_pixmap(":/icons/process_script_on_16.png");
  show_script_on = score::get_pixmap(":/icons/process_script_off_16.png");

  preset = score::get_pixmap(":/icons/process_preset_icon.png");

  record_off = score::get_pixmap(":/icons/process_record_off.png");
  record_on = score::get_pixmap(":/icons/process_record_on.png");

  snapshot_off = score::get_pixmap(":/icons/preset_snapshot_off.png");
  snapshot_on = score::get_pixmap(":/icons/preset_snapshot_on.png");

  close_off = score::get_pixmap(":/icons/close_on.png");
  close_on = score::get_pixmap(":/icons/close_off.png");

  nodal_off = score::get_pixmap(":/icons/nodal_off.png");
  nodal_on = score::get_pixmap(":/icons/nodal_on.png");

  timeline_off = score::get_pixmap(":/icons/timeline_off.png");
  timeline_on = score::get_pixmap(":/icons/timeline_on.png");

  node_on = score::get_pixmap(":/icons/process_run_on.png");
  node_muted = score::get_pixmap(":/icons/process_mute_on.png");
  node_bypassed = score::get_pixmap(":/icons/process_bypass_on.png");
  unmuted = score::get_pixmap(":/icons/process_interval_on.png");
  muted = score::get_pixmap(":/icons/process_interval_off.png");

  play = score::get_pixmap(":/icons/play_off.png").scaled(15, 15);
  stop = score::get_pixmap(":/icons/stop_off.png").scaled(15, 15);

  unroll = score::get_pixmap(":/icons/rack_button_off.png");
  unroll_selected = score::get_pixmap(":/icons/rack_button_off_selected.png");
  roll = score::get_pixmap(":/icons/rack_button_on.png");
  roll_selected = score::get_pixmap(":/icons/rack_button_on_selected.png");

  unroll_small = score::get_pixmap(":/icons/rack_button_small_off.png");
  roll_small = score::get_pixmap(":/icons/rack_button_small_on.png");

  add = score::get_pixmap(":/icons/process_add_off.png");
  interval_play = score::get_pixmap(":/icons/process_interval_play.png");
  interval_stop = score::get_pixmap(":/icons/process_interval_stop.png");

  const CyanTint tint;
  for(QPixmap* pix :
      {&show_ui_off, &show_ui_on, &show_script_off, &show_script_on, &preset,
       &full_view, &close_off, &close_on, &unroll_small, &roll_small})
    *pix = tint(*pix);

  on = tint.on();
  off = score::readable(
      score::Skin::instance().LightGray.color(), tint.background, 3.);

  for(QPixmap* pix :
      {&node_on})
    *pix = score::inked(*pix, on);
  for(QPixmap* pix :
      {&node_muted, &node_bypassed})
    *pix = score::inked(*pix, off);

  // That of the "+" of the toolbars
  plus = score::readable(
      score::readable(QColor{246, 160, 25}, tint.background, 3.),
      score::Skin::instance().Background1.color(), 3.);
  add = score::inked(add, plus);
}

void Pixmaps::reloadSkin()
{
  metricHandle = drawPath([](QPainterPath& path, double dpr) {
    path.lineTo(10 * dpr, 0);
    path.lineTo(0, 10 * dpr);
    path.lineTo(0, 0);
  });
  portHandleClosed = drawPath([](QPainterPath& path, double dpr) {
    path.lineTo(10 * dpr, 5 * dpr);
    path.lineTo(0, 10 * dpr);
  });
  portHandleOpen = drawPath([](QPainterPath& path, double dpr) {
    path.lineTo(5 * dpr, 10 * dpr);
    path.lineTo(10 * dpr, 0);
  });
}

Pixmaps::~Pixmaps() { }

const Pixmaps& Pixmaps::instance() noexcept
{
  static Pixmaps p;

  // Skin::load() and setGlobalScaleFactor() both bump LoadIndex; the skin
  // editor changes the tint's colours without it.
  const auto& skin = score::Skin::instance();
  const QRgb background = skin.Emphasis5.color().rgba();
  const QRgb emphasis = skin.Emphasis1.color().rgba();
  if(const int idx = skin.LoadIndex; p.m_loadIndex != idx
                                     || p.m_tintBackground != background
                                     || p.m_tintEmphasis != emphasis)
  {
    p.m_loadIndex = idx;
    p.m_tintBackground = background;
    p.m_tintEmphasis = emphasis;
    p.reloadIcons();
    p.reloadSkin();
  }
  return p;
}
}
