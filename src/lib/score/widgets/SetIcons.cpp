// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "SetIcons.hpp"

#include <score/application/ApplicationContext.hpp>
#include <score/widgets/CursorTheme.hpp>
#include <score/widgets/Pixmap.hpp>

#include <core/application/ApplicationSettings.hpp>

#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/math.hpp>
#include <ossia/detail/small_vector.hpp>

#include <QDebug>
#include <QApplication>
#include <QIconEngine>
#include <QPainter>
#include <QPixmapCache>
#include <score/widgets/ApplicationStyle.hpp>
#include <QDirIterator>
#include <QFile>
#include <QGuiApplication>
#include <QScreen>
// QtSvg is an optional Qt module (see src/lib/CMakeLists.txt). Guard on the
// header so score still builds against a Qt without it (e.g. a minimal wasm SDK).
#if __has_include(<QSvgRenderer>)
#include <QSvgRenderer>
#include <QtSvg>
#define SCORE_HAS_QTSVG 1
#else
#define SCORE_HAS_QTSVG 0
#endif

#include <cmath>

namespace std
{
template <>
struct hash<std::pair<QString, QString>>
{
  std::size_t operator()(const std::pair<QString, QString>& p) const noexcept
  {
    return qHash(p);
  }
};

template <>
struct hash<std::tuple<QString, QString, QString, QString>>
{
  std::size_t
  operator()(const std::tuple<QString, QString, QString, QString>& p) const noexcept
  {
    return qHash(std::get<0>(p)) ^ qHash(std::get<1>(p)) ^ qHash(std::get<2>(p))
           ^ qHash(std::get<3>(p));
  }
};
}
namespace
{
/**
 * Icons are drawn in score's default colours: an orange for on, a light grey
 * for off, a dark glyph on an orange tile for hover, a mid grey for disabled.
 * This puts them in the skin's own: the orange becomes its accent (darkened
 * or lightened until it reads on the skin's window), and the greys run from
 * black, or on a light skin its field colour, to its button text (the off
 * grey), so that a light skin gets dark glyphs and the default skin keeps
 * them as drawn. Other colours are kept.
 * Under the mouse an icon is drawn as at rest: the style puts a quiet tile
 * behind it, where the hover raster's solid tile was louder than the chosen
 * tool's. On a selected row or menu item the accent becomes the selection's
 * text colour, as an accent glyph on an accent-tinted row does not read.
 * Done when drawn, from the current palette, so a new skin applies at once.
 */
class TintedIconEngine final : public QIconEngine
{
public:
  explicit TintedIconEngine(QIcon base)
      : m_base{std::move(base)}
  {
  }

  QIconEngine* clone() const override { return new TintedIconEngine{m_base}; }

  void paint(QPainter* p, const QRect& rect, QIcon::Mode mode, QIcon::State state) override
  {
    const qreal dpr = p->device() ? p->device()->devicePixelRatioF() : 1.;
    p->drawPixmap(rect, tinted(rect.size(), mode, state, dpr));
  }

  QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override
  {
    return tinted(size, mode, state, 1.);
  }

  QPixmap
  scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State state, qreal scale) override
  {
#if QT_VERSION < QT_VERSION_CHECK(6, 8, 0)
    // Before 6.8, QIcon passes the size in device pixels here
    if(scale > 1.)
      return tinted(size / scale, mode, state, scale);
#endif
    return tinted(size, mode, state, scale);
  }

private:
  //! At `size` in device-independent pixels
  QPixmap tinted(const QSize& size, QIcon::Mode mode, QIcon::State state, qreal scale)
  {
    const bool selected = mode == QIcon::Selected;
    if(mode == QIcon::Active || selected)
      mode = QIcon::Normal;
    QPixmap src = m_base.pixmap(size, scale, mode, state);
    if(src.isNull())
      return src;
    const QPalette pal = QApplication::palette();
    const QColor acc = selected
                           ? score::selection(pal, pal.color(QPalette::Base)).ink
                           : score::accentInk(pal);
    const QColor high = pal.color(QPalette::ButtonText);
    const QColor low
        = pal.color(QPalette::Window).lightnessF() < 0.5 ? QColor{Qt::black} : pal.color(QPalette::Base);
    // One per palette: a skin change draws them again
    const auto key = std::tuple{src.cacheKey(), acc.rgba(), low.rgba(), high.rgba()};
    for(auto& [k, pix] : m_cache)
      if(k == key)
        return pix;

    QImage img = src.toImage().convertToFormat(QImage::Format_ARGB32);
    const auto mix = [](const QColor& a, const QColor& b, double t) {
      return qRgb(
          qRound(a.red() + (b.red() - a.red()) * t),
          qRound(a.green() + (b.green() - a.green()) * t),
          qRound(a.blue() + (b.blue() - a.blue()) * t));
    };
    for(int y = 0; y < img.height(); y++)
    {
      auto line = reinterpret_cast<QRgb*>(img.scanLine(y));
      for(int x = 0; x < img.width(); x++)
      {
        const QRgb px = line[x];
        const int a = qAlpha(px);
        if(a == 0)
          continue;
        const QColor c = QColor::fromRgb(px);
        const double sat = c.hslSaturationF();
        const double hue = c.hslHueF() * 360.;
        QRgb out;
        if(sat > 0.45 && hue >= 20. && hue <= 50.)
          out = acc.rgb();
        else if(sat < 0.15)
          // 0.94 is the off grey of the icons: it maps to the text exactly
          out = mix(low, high, std::clamp(c.lightnessF() / 0.94, 0., 1.));
        else
          continue;
        line[x] = qRgba(qRed(out), qGreen(out), qBlue(out), a);
      }
    }
    QPixmap res = QPixmap::fromImage(std::move(img));
    res.setDevicePixelRatio(src.devicePixelRatio());
    if(m_cache.size() > 16)
      m_cache.erase(m_cache.begin());
    m_cache.emplace_back(key, res);
    return res;
  }

public:
  QSize actualSize(const QSize& size, QIcon::Mode mode, QIcon::State state) override
  {
    return m_base.actualSize(size, mode, state);
  }

private:
  QIcon m_base;
  std::vector<std::pair<std::tuple<qint64, QRgb, QRgb, QRgb>, QPixmap>> m_cache;
};

QIcon tinted(QIcon icon)
{
  return QIcon{new TintedIconEngine{std::move(icon)}};
}
}

QIcon tintedIcon(QIcon icon)
{
  return tinted(std::move(icon));
}

//! Without a picture of its own, a button that is not available is as the others:
//! in the grey of their pictures
static QPixmap disabledIcon(
    const QString& iconDisabled, const QString& iconOff, const QPixmap& off)
{
  return iconDisabled == iconOff ? score::inked(off, QColor{0x80, 0x80, 0x80})
                                 : score::get_pixmap(iconDisabled);
}

static auto& iconMap()
{
  static ossia::hash_map<std::tuple<QString, QString, QString, QString>, QIcon> icons;
  return icons;
}

void setIcons(
    QAction* action, const QString& iconOn, const QString& iconOff,
    const QString& iconDisable, bool enableHover)
{
  auto& map = iconMap();
  auto pair = std::make_tuple(iconOn, iconOff, iconDisable, QString{});
  auto it = map.find(pair);
  if(it != map.end())
  {
    action->setIcon(it->second);
  }
  else
  {
    QIcon icon;
    QPixmap on = score::get_pixmap(iconOn);
    QPixmap off = score::get_pixmap(iconOff);
    QPixmap disable = disabledIcon(iconDisable, iconOff, off);
    icon.addPixmap(on, QIcon::Mode::Selected);
    if(enableHover)
    {
      icon.addPixmap(on, QIcon::Mode::Active);
      icon.addPixmap(on, QIcon::Mode::Active, QIcon::State::On);
    }
    icon.addPixmap(on, QIcon::Mode::Normal, QIcon::State::On);
    icon.addPixmap(disable, QIcon::Mode::Disabled);
    icon.addPixmap(disable, QIcon::Mode::Disabled, QIcon::State::On);
    icon.addPixmap(off, QIcon::Mode::Normal);
    icon = tinted(std::move(icon));
    action->setIcon(icon);

    map.insert(std::make_pair(std::move(pair), std::move(icon)));
  }
}
void setIcons(
    QAction* action, const QString& iconOn, const QString& iconHover,
    const QString& iconOff, const QString& iconDisable)
{
  auto& map = iconMap();
  auto pair = std::make_tuple(iconOn, iconOff, iconDisable, QString{});
  auto it = map.find(pair);
  if(it != map.end())
  {
    action->setIcon(it->second);
  }
  else
  {
    QIcon icon;
    QPixmap on = score::get_pixmap(iconOn);
    QPixmap off = score::get_pixmap(iconOff);
    QPixmap disable = disabledIcon(iconDisable, iconOff, off);
    QPixmap hover = score::get_pixmap(iconHover);
    icon.addPixmap(on, QIcon::Mode::Selected);
    icon.addPixmap(hover, QIcon::Mode::Active);
    icon.addPixmap(hover, QIcon::Mode::Active, QIcon::State::On);
    icon.addPixmap(on, QIcon::Mode::Normal, QIcon::State::On);
    icon.addPixmap(disable, QIcon::Mode::Disabled);
    icon.addPixmap(disable, QIcon::Mode::Disabled, QIcon::State::On);
    icon.addPixmap(off, QIcon::Mode::Normal);
    icon = tinted(std::move(icon));
    action->setIcon(icon);

    map.insert(std::make_pair(std::move(pair), std::move(icon)));
  }
}

QIcon makeIcon(const QString& icon)
{
  return genIconFromPixmaps(icon, icon, icon);
}

QIcon makeIcons(
    const QString& iconOn, const QString& iconOff, const QString& iconDisabled)
{
  return genIconFromPixmaps(iconOn, iconOff, iconDisabled);
}

QIcon makeIcons(
    const QString& iconOn, const QString& iconHover, const QString& iconOff,
    const QString& iconDisabled)
{
  return genIconFromPixmaps(iconOn, iconHover, iconOff, iconDisabled);
}

QIcon genIconFromPixmaps(
    const QString& iconOn, const QString& iconOff, const QString& iconDisabled)
{
  auto& map = iconMap();
  auto pair = std::make_tuple(iconOn, iconOff, iconDisabled, QString{});
  auto it = map.find(pair);
  if(it != map.end())
  {
    return it->second;
  }
  else
  {
    QIcon icon;
    QPixmap on(score::get_pixmap(iconOn));
    QPixmap off(score::get_pixmap(iconOff));
    QPixmap disabled = disabledIcon(iconDisabled, iconOff, off);

    icon.addPixmap(on, QIcon::Mode::Selected);
    icon.addPixmap(on, QIcon::Mode::Active);
    icon.addPixmap(on, QIcon::Mode::Normal, QIcon::State::On);
    icon.addPixmap(on, QIcon::Mode::Selected, QIcon::State::On);
    icon.addPixmap(on, QIcon::Mode::Active, QIcon::State::On);
    icon.addPixmap(off, QIcon::Mode::Normal);
    icon.addPixmap(disabled, QIcon::Mode::Disabled);
    icon.addPixmap(disabled, QIcon::Mode::Disabled, QIcon::State::On);

    icon = tinted(std::move(icon));
    map.insert(std::make_pair(std::move(pair), icon));
    return icon;
  }
}

QIcon genIconFromPixmaps(
    const QString& iconOn, const QString& iconHover, const QString& iconOff,
    const QString& iconDisabled)
{
  auto& map = iconMap();
  auto pair = std::make_tuple(iconOn, iconOff, iconDisabled, iconHover);
  auto it = map.find(pair);
  if(it != map.end())
  {
    return it->second;
  }
  else
  {
    QIcon icon;
    QPixmap on(score::get_pixmap(iconOn));
    QPixmap off(score::get_pixmap(iconOff));
    QPixmap disabled = disabledIcon(iconDisabled, iconOff, off);
    QPixmap hover(score::get_pixmap(iconHover));

    icon.addPixmap(on, QIcon::Mode::Selected);
    icon.addPixmap(hover, QIcon::Mode::Active);
    icon.addPixmap(hover, QIcon::Mode::Active, QIcon::State::On);
    icon.addPixmap(on, QIcon::Mode::Normal, QIcon::State::On);
    icon.addPixmap(on, QIcon::Mode::Selected, QIcon::State::On);
    icon.addPixmap(off, QIcon::Mode::Normal);
    icon.addPixmap(disabled, QIcon::Mode::Disabled);
    icon.addPixmap(disabled, QIcon::Mode::Disabled, QIcon::State::On);

    icon = tinted(std::move(icon));
    map.insert(std::make_pair(std::move(pair), icon));
    return icon;
  }
}
namespace score
{
static ossia::hash_map<QString, QString> svg_pixmap_map{};
static void init_svgmap()
{
  if(svg_pixmap_map.empty())
  {
    QDirIterator d{
        ":/",
        {"*.svg"},
        QDir::Files | QDir::NoDotAndDotDot,
        QDirIterator::Subdirectories};
    while(d.hasNext())
    {
      const auto& file = d.nextFileInfo();
      svg_pixmap_map[file.baseName()] = file.absoluteFilePath();
    }
  }
}

static QPixmap render_svg(const QString& svg, double scaleFactor)
{
#if SCORE_HAS_QTSVG
  QSvgRenderer renderer{svg};

  QSize baseSize = renderer.defaultSize();
  QSize targetSize = baseSize * scaleFactor;
  QPixmap img{targetSize};
  img.fill(Qt::transparent);

  QPainter painter{&img};
  painter.setRenderHint(QPainter::Antialiasing);
  renderer.render(&painter);
  painter.end();

  img.setDevicePixelRatio(scaleFactor);

  return img;
#else
  return {};
#endif
}

static QImage render_svg_image(const QString& svg, double scaleFactor)
{
#if SCORE_HAS_QTSVG
  QSvgRenderer renderer{svg};

  QSize baseSize = renderer.defaultSize();
  QSize targetSize = baseSize * scaleFactor;
  QImage img{targetSize, QImage::Format_ARGB32_Premultiplied};
  img.fill(Qt::transparent);

  QPainter painter{&img};
  painter.setRenderHint(QPainter::Antialiasing);
  renderer.render(&painter);
  painter.end();

  img.setDevicePixelRatio(scaleFactor);

  return img;
#else
  return {};
#endif
}

QPixmap get_pixmap(QString str, QString svg)
{
  init_svgmap();

  QPixmap img;
  const auto& appSettings = score::AppContext().applicationSettings;
  if(!appSettings.gui)
    return img;

  if(appSettings.vector_gui)
  {
    if(QFile::exists(svg))
    {
      return render_svg(svg, 4.);
    }
    else
    {
      QFileInfo f{str};
      if(auto it = svg_pixmap_map.find(f.baseName()); it != svg_pixmap_map.end())
      {
        img.load(it->second);
        return render_svg(it->second, 4.);
      }
    }
  }

  if(appSettings.vector_gui || qGuiApp->devicePixelRatio() >= 1.5)
  {
    auto newstr = str;
    newstr.replace(".png", "@2x.png", Qt::CaseInsensitive);
    if(QFile::exists(newstr))
    {
      img.setDevicePixelRatio(2.);
      str = newstr;
    }
    else
    {
      qDebug() << "hidpi pixmap not found: " << newstr;
    }
  }
  img.load(str);
  return img;
}

QPixmap inked(QPixmap pix, const QColor& c)
{
  if(pix.isNull())
    return pix;
  QPainter p{&pix};
  p.setCompositionMode(QPainter::CompositionMode_SourceIn);
  p.fillRect(QRectF{QPointF{}, pix.deviceIndependentSize()}, c);
  return pix;
}

//! With one pixel for `by` x `by`
static QPixmap reduced(const QPixmap& pix, int by)
{
  static ossia::hash_map<int64_t, ossia::small_vector<QPixmapCache::Key, 2>> known;
  auto& keys = known[pix.cacheKey()];
  if(!ossia::valid_index(by, keys))
    keys.resize(by + 1);
  auto& key = keys[by];

  QPixmap res;
  if(!QPixmapCache::find(key, &res))
  {
    res = pix.scaled(
        pix.size() / by, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    res.setDevicePixelRatio(pix.devicePixelRatio() / by);
    key = QPixmapCache::insert(res);
  }
  return res;
}

void drawIcon(QPainter& p, QPointF at, const QPixmap& pix)
{
  const bool smooth = p.testRenderHint(QPainter::SmoothPixmapTransform);
  const auto& t = p.deviceTransform();
  const double per_pixel = pix.devicePixelRatio() / t.m11();
  const double whole = std::round(per_pixel);
  const bool aligned = t.type() <= QTransform::TxScale && whole >= 1.
                       && whole <= pix.devicePixelRatio()
                       && std::abs(per_pixel - whole) < 1e-3
                       && std::abs(t.m22() - t.m11()) < 1e-3;
  p.setRenderHint(QPainter::SmoothPixmapTransform, !aligned);
  if(aligned)
  {
    const QPointF pixel = t.map(at);
    at += QPointF{
        (std::round(pixel.x()) - pixel.x()) / t.m11(),
        (std::round(pixel.y()) - pixel.y()) / t.m22()};
  }
  p.drawPixmap(at, aligned && whole > 1. ? reduced(pix, int(whole)) : pix);
  p.setRenderHint(QPainter::SmoothPixmapTransform, smooth);
}

QCursor get_cursor(QString str, double hotspot_x, double hotspot_y)
{
  const auto& appSettings = score::AppContext().applicationSettings;
  if(!appSettings.gui)
    return {};

  // The 1x bitmap gives the canvas, the 2x one the detail; both are drawn
  // at the size CursorTheme gives its own cursors.
  const QPixmap base{str};
  if(base.isNull())
    return {};

  // The hotspot names a pixel of the 1x bitmap: its centre clicks.
  const auto& theme = CursorTheme::instance();
  (void)theme.cursor(CursorArtwork::Pointer);
  const auto g = cursorGeometry(
      theme.platform(), base.size(), QPointF(int(hotspot_x) + 0.5, int(hotspot_y) + 0.5),
      theme.zoom(), theme.screenScale());

  auto detailed = str;
  detailed.replace(".png", "@2x.png", Qt::CaseInsensitive);
  const QPixmap source{QFile::exists(detailed) ? detailed : str};
  QPixmap img = source.size() == g.pixelSize
                    ? source
                    : source.scaled(
                          g.pixelSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
  img.setDevicePixelRatio(g.devicePixelRatio);
  return QCursor{img, g.hotspot.x(), g.hotspot.y()};
}

QImage get_image(QString str, QString svg)
{
  init_svgmap();

  QImage img;
  const auto& appSettings = score::AppContext().applicationSettings;
  if(!appSettings.gui)
    return img;

  if(appSettings.vector_gui)
  {
    if(QFile::exists(svg))
    {
      return render_svg_image(svg, 4.);
    }
    else
    {
      QFileInfo f{str};
      if(auto it = svg_pixmap_map.find(f.baseName()); it != svg_pixmap_map.end())
      {
        img.load(it->second);
        return render_svg_image(it->second, 4.);
      }
    }
  }

  if(appSettings.vector_gui || qGuiApp->devicePixelRatio() >= 2.0)
  {
    auto newstr = str;
    newstr.replace(".png", "@2x.png", Qt::CaseInsensitive);
    if(QFile::exists(newstr))
    {
      img.setDevicePixelRatio(2.);
      str = newstr;
    }
    else
    {
      qDebug() << "hidpi pixmap not found: " << newstr;
    }
  }
  img.load(str);
  return img;
}
}
