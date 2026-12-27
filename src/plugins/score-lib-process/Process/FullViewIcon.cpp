#include "FullViewIcon.hpp"

#include <Process/Style/Pixmaps.hpp>
#include <Process/TextEditor.hpp>

#include <Effect/EffectLayer.hpp>

#include <score/graphics/TextInBox.hpp>
#include <score/graphics/widgets/QGraphicsPixmapButton.hpp>

#include <QApplication>
#include <QCursor>
#include <QFont>
#include <QFontMetricsF>
#include <QGraphicsItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QImage>
#include <QMetaObject>
#include <QPainter>
#include <QTextLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace Process
{
namespace
{
//! What is drawn of the icon, in the middle of it
constexpr double drawn = 10.;
constexpr double inset = (headerIconSize - drawn) / 2.;
constexpr double gap = titleIconWidth - drawn;
//! Of a name that is shortened: a few letters
constexpr double least_text = 20.;
}

TitleLine titleLine(const QFont& font, const QRectF& where, const QString& text)
{
  return {
      .corner = where.topLeft(),
      .font = &font,
      .text = text,
      .right = where.right(),
      .box = where};
}

namespace
{
//! The pixels that the letters go over, from the corner of a text
struct Letters
{
  //! Of a capital
  double top{}, bottom{};
  double right{};
};

struct LettersKey
{
  QFont font;
  QString text;
  //! Of a pixel, before the corner
  QPointF fraction;
  QSizeF scale;
  bool image{};
  bool operator==(const LettersKey&) const = default;
};

QRect drawnIn(const QImage& img)
{
  constexpr int seen = 40;
  QRect res;
  for(int y = 0; y < img.height(); y++)
  {
    const auto line = reinterpret_cast<const QRgb*>(img.constScanLine(y));
    for(int x = 0; x < img.width(); x++)
      if(qAlpha(line[x]) > seen)
        res |= QRect{x, y, 1, 1};
  }
  return res;
}

// How the letters are fitted to the pixels is up to the font engine: they are drawn as
// the title is, to be looked at.
Letters measure(const LettersKey& k)
{
  const QFontMetricsF m{k.font};
  const auto draw = [&](const QString& text) {
    const QSizeF size{m.horizontalAdvance(text) + 4., m.height() + 4.};
    QImage img{
        int(std::ceil(size.width() * k.scale.width())),
        int(std::ceil(size.height() * k.scale.height())),
        QImage::Format_ARGB32_Premultiplied};
    img.fill(Qt::transparent);
    QPainter p{&img};
    p.setPen(Qt::white);
    p.translate(k.fraction);
    p.scale(k.scale.width(), k.scale.height());
    if(k.image)
    {
      QTextLayout layout{text, k.font};
      layout.beginLayout();
      layout.createLine();
      layout.endLayout();
      for(const auto& run : layout.glyphRuns())
        p.drawGlyphRun({}, run);
    }
    else
    {
      p.setFont(k.font);
      p.drawText(QPointF{0., m.ascent()}, text);
    }
    p.end();
    return drawnIn(img);
  };
  const auto capital = draw(QStringLiteral("H"));
  const auto all = draw(k.text);
  return {
      double(capital.y()), double(capital.y() + capital.height()),
      double(all.x() + all.width())};
}

const Letters& lettersOf(const LettersKey& key)
{
  // One title is pointed at
  static std::pair<LettersKey, Letters> last;
  if(last.first != key)
    last = {key, measure(key)};
  return last.second;
}
}

std::optional<TitleIcon> placeTitleIcon(const TitleLine& title, const QTransform& toPixels)
{
  auto line = title;
  if(line.box)
    line.corner
        = score::textIn(*line.font, toPixels, *line.box, Qt::AlignLeft, line.text)
          - QPointF{0., QFontMetricsF{*line.font}.ascent()};
  const double sx = toPixels.m11(), sy = toPixels.m22();
  const auto corner = toPixels.map(line.corner);
  // An image is drawn for the screen, then put on it: the raster engine drops the
  // fraction unless it scales
  const double ratio = line.image ? qApp->devicePixelRatio() : 1.;
  const auto start = [&](double at, double scale) {
    return line.image && scale != 1. ? std::round(at) : std::floor(at);
  };
  const QPointF from{start(corner.x(), sx), start(corner.y(), sy)};
  const auto& letters = lettersOf(
      line.image
          ? LettersKey{*line.font, line.text, {}, {ratio, ratio}, true}
          : LettersKey{*line.font, line.text, corner - from, {sx, sy}, false});
  // Of the image, on the screen
  const double kx = line.image ? sx / ratio : 1., ky = line.image ? sy / ratio : 1.;

  const double text = (from.x() + letters.right * kx - corner.x()) / sx;
  const double room = line.right - line.corner.x() - titleIconWidth;
  const bool shortened = text > room;
  if(shortened && room < least_text)
    return std::nullopt;

  const double middle = from.y() + (letters.top + letters.bottom) * ky / 2.;
  const double left = shortened
                          ? std::floor(toPixels.map(QPointF{line.right, 0.}).x() - drawn * sx)
                          : std::round(from.x() + letters.right * kx + gap * sx);
  const double half = headerIconSize / 2. * sy;
  const double top = line.icons
                         ? std::round(toPixels.map(QPointF{0., *line.icons}).y() - half)
                         : std::floor(middle - half);
  const QPointF at{left - inset * sx, top};
  return TitleIcon{
      .pos = toPixels.inverted().map(at),
      .text = shortened ? std::optional{room} : std::nullopt};
}

TitleZone::TitleZone(QGraphicsItem* parent, std::function<void()> changed)
    : QGraphicsItem{parent}
    , m_changed{std::move(changed)}
{
  setAcceptedMouseButtons(Qt::NoButton);
  setAcceptHoverEvents(true);
  setFlag(ItemHasNoContents, true);
  // Not that of what is beside it
  setCursor(Qt::ArrowCursor);
}

void TitleZone::setRect(const QRectF& r)
{
  if(r == m_rect)
    return;
  prepareGeometryChange();
  m_rect = r;
}

void TitleZone::hoverEnterEvent(QGraphicsSceneHoverEvent*)
{
  m_pointed = true;
  m_changed();
}

void TitleZone::hoverLeaveEvent(QGraphicsSceneHoverEvent*)
{
  m_pointed = false;
  m_changed();
}

FullViewIcon::FullViewIcon(
    QGraphicsItem& over, std::function<std::optional<TitleLine>()> title,
    std::function<void()> open)
    : m_button{makeFullViewButton(&over)}
    , m_title{std::move(title)}
{
  m_button->setVisible(false);
  m_button->setZValue(20.);
  // A drag may begin on it
  m_button->setReleasedInside(true);
  QObject::connect(
      m_button, &score::QGraphicsPixmapButton::clicked, m_button, std::move(open));
}

FullViewIcon::~FullViewIcon()
{
  delete m_button.data();
}

std::optional<TitleIcon> FullViewIcon::place() const
{
  const auto line = m_title();
  if(!line)
    return std::nullopt;
  const auto over = m_button ? m_button->parentItem() : nullptr;
  if(!over)
    return std::nullopt;
  if(const auto scene = over->scene())
  {
    const auto name = line->box.value_or(
        QRectF{line->corner, QSizeF{1., QFontMetricsF{*line->font}.ascent()}});
    if(isTextEdited(*scene, over->mapRectToScene(name)))
      return std::nullopt;
  }
  auto toPixels = over->sceneTransform();
  if(const auto views = over->scene() ? over->scene()->views() : QList<QGraphicsView*>{};
     !views.empty())
  {
    const auto& view = *views.front();
    const double ratio = view.devicePixelRatioF();
    toPixels = toPixels * view.viewportTransform() * QTransform::fromScale(ratio, ratio);
  }
  return placeTitleIcon(*line, toPixels);
}

void FullViewIcon::refresh()
{
  if(!m_button)
    return;
  const auto now = place();
  if(now == m_place)
    return;
  m_place = now;
  if(now)
    m_button->setPos(now->pos);
  m_button->setVisible(now.has_value());
  // The text is shortened, or whole again
  auto over = m_button->parentItem();
  if(over && over->flags().testFlag(QGraphicsItem::ItemHasNoContents))
    over = over->parentItem();
  if(over)
    over->update();
}

void FullViewIcon::painted() const
{
  if(m_button && place() != m_place)
    QMetaObject::invokeMethod(
        m_button, [self = const_cast<FullViewIcon*>(this)] { self->refresh(); },
        Qt::QueuedConnection);
}

std::optional<double> FullViewIcon::textWidth() const noexcept
{
  return m_place ? m_place->text : std::nullopt;
}

score::QGraphicsPixmapButton* FullViewIcon::button() const noexcept
{
  return m_button;
}
}
