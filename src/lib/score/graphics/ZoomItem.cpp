#include "ZoomItem.hpp"

#include <score/graphics/GraphicWidgets.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/SetIcons.hpp>

#include <QGuiApplication>
#include <QIcon>

#include <wobjectimpl.h>

#include <algorithm>
#include <utility>
W_OBJECT_IMPL(score::ZoomItem)
namespace score
{
namespace
{
constexpr int iconSize = 20;
constexpr int smallestIcon = 12;
constexpr int zoom_button_gap = 4;
constexpr double margin = 8.;

constexpr int extent(int count, int icon)
{
  return count * (icon + zoom_button_gap) - zoom_button_gap;
}

//! As the zoom tools beside the document
QPixmap zoomIcon(const char* name, int size)
{
  const auto path = QStringLiteral(":/icons/zoom_%1_off.png").arg(name);
  return makeIcon(path).pixmap(QSize{size, size}, qGuiApp->devicePixelRatio());
}
}

ZoomItem::ZoomItem(QGraphicsItem* parent)
    : QGraphicsItem{parent}
{
  setFlag(ItemHasNoContents, true);

  const auto add = [&](const char* name, const QString& help, auto signal) {
    auto button = new score::QGraphicsPixmapButton{{}, {}, this};
    button->setToolTip(help);
    connect(button, &score::QGraphicsPixmapButton::clicked, this, signal);
    m_buttons.emplace_back(button, name);
  };
  add("in", tr("Zoom in"), &ZoomItem::zoom);
  add("out", tr("Zoom out"), &ZoomItem::dezoom);
  add("actual", tr("Actual size"), &ZoomItem::rescale);
  add("fit", tr("Fit everything in view"), &ZoomItem::recenter);
  arrange(int(m_buttons.size()), iconSize);

  con(score::Skin::instance(), &score::Skin::changed, this, &ZoomItem::loadIcons);
}

ZoomItem::~ZoomItem() { }

void ZoomItem::loadIcons()
{
  for(auto& [button, name] : m_buttons)
  {
    const auto icon = zoomIcon(name, m_icon);
    button->setPixmaps(icon, icon);
  }
}

void ZoomItem::arrange(int rows, int icon)
{
  if(rows == m_rows && icon == m_icon)
    return;
  prepareGeometryChange();
  m_rows = rows;
  // Below each other in the middle of their column
  const int left = (iconSize - icon) / 2;
  for(int i = 0; auto& [button, name] : m_buttons)
  {
    button->setPos(left + i / rows * (iconSize + zoom_button_gap), i % rows * (icon + zoom_button_gap));
    i++;
  }
  if(std::exchange(m_icon, icon) != icon)
    loadIcons();
}

double ZoomItem::reach() const noexcept
{
  return margin + boundingRect().width() + zoom_button_gap;
}

void ZoomItem::keepIn(const QRectF& area, const QRectF& shown)
{
  const QRectF visible = area.intersected(shown);
  if(visible.isEmpty())
    return;
  // Smaller, then side by side as long as most of the width is left
  const int count = int(m_buttons.size());
  int rows = count;
  while(rows > 1 && extent(rows, smallestIcon) > area.height()
        && 3. * (2. * margin + extent(2 * count / rows, iconSize)) <= visible.width())
    rows /= 2;
  const int icon = int(area.height() + zoom_button_gap) / rows - zoom_button_gap;
  arrange(rows, std::clamp(icon - icon % 2, smallestIcon, iconSize));
  const auto place = [](double from, double end, double length) {
    return std::max(std::min(from + margin, end - length), from);
  };
  const QRectF r = boundingRect();
  setPos(
      place(visible.left(), visible.right(), r.width()),
      place(visible.top(), visible.bottom(), r.height()));
}

QRectF ZoomItem::boundingRect() const
{
  const int count = int(m_buttons.size());
  return {0., 0., double(extent((count + m_rows - 1) / m_rows, iconSize)),
          double(extent(m_rows, m_icon))};
}

void ZoomItem::paint(
    QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
}

}
