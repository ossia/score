#include <Process/Style/Pixmaps.hpp>

#include <score/model/Skin.hpp>
#include <score/widgets/Pixmap.hpp>

#include <QApplication>
#include <QPainter>
#include <QPainterPath>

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

Pixmaps::Pixmaps() noexcept { }

void Pixmaps::reloadIcons()
{
  show_ui_off = score::get_pixmap(":/icons/undock_on.png");
  show_ui_on = score::get_pixmap(":/icons/undock_off.png");

  full_view_off = score::get_pixmap(":/icons/full_view_off.png");
  full_view_on = score::get_pixmap(":/icons/full_view_on.png");

  show_script_off = score::get_pixmap(":/icons/process_script_on_16.png");
  show_script_on = score::get_pixmap(":/icons/process_script_off_16.png");

  preset_off = score::get_pixmap(":/icons/process_preset_icon.png");
  preset_on = score::get_pixmap(":/icons/process_preset_icon.png");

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

  // Skin::load() and setGlobalScaleFactor() both bump LoadIndex, which are
  // the only two things that invalidate any of this.
  if(const int idx = score::Skin::instance().LoadIndex; p.m_loadIndex != idx)
  {
    p.m_loadIndex = idx;
    if(const double dpr = qApp->devicePixelRatio(); p.m_dpr != dpr)
    {
      p.m_dpr = dpr;
      p.reloadIcons();
    }
    p.reloadSkin();
  }
  return p;
}
}
