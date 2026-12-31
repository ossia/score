#pragma once
#include <Audio/Settings/Model.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/graphics/GraphicsLayout.hpp>
#include <score/model/Skin.hpp>
#include <score/widgets/CursorTheme.hpp>

#include <QFlags>
#include <QGradient>
#include <QGraphicsItem>
#include <QGraphicsSceneDragDropEvent>
#include <QGraphicsSceneMouseEvent>
#include <QApplication>
#include <QDrag>
#include <QGraphicsSceneWheelEvent>
#include <QMimeData>
#include <QPixmap>
#include <QUrl>
#include <QWidget>
#include <QPainter>
#include <QPolygon>
#include <QTimer>
#include <QPointer>

#include <avnd/concepts/painter.hpp>
#include <avnd/wrappers/colors.hpp>
#include <halp/custom_widgets.hpp>
#include <halp/waveform_view.hpp>

#include <Crousti/UiEdits.hpp>
#include <Crousti/Waveform.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace oscr
{
//! What a drag of `payload` carries: its files as file URLs, and its own
//! data under its own type.
inline QMimeData* make_drag_mime(const halp::drag_payload& payload)
{
  auto mime = new QMimeData;
  QList<QUrl> urls;
  for(const auto& f : payload.files)
    urls.push_back(QUrl::fromLocalFile(QString::fromStdString(f)));
  if(!urls.empty())
    mime->setUrls(urls);
  if(!payload.mime.empty())
    mime->setData(
        QString::fromStdString(payload.mime),
        QByteArray(payload.data.data(), qsizetype(payload.data.size())));
  return mime;
}

struct rgba_color
{
  uint8_t r, g, b, a;
};
struct QPainterAdapter
{
  QPainter& painter;
  QGraphicsItem& item;
  QPainterPath path;
  score::Skin& skin = score::Skin::instance();

  //! What draw_waveform() draws with: set by the items that can.
  CustomItemWaveforms* waveforms{};
  double device_pixel_ratio{1.};

  //! Draws a sound file with score's waveform renderer, see halp::waveform_view.
  void draw_waveform(halp::waveform_view& view, double x, double y, double w, double h)
  {
    if(waveforms)
      waveforms->draw(painter, view, QRectF{x, y, w, h}, device_pixel_ratio);
  }

  void draw_waveform(halp::live_waveform_view view, double x, double y, double w, double h)
  {
    if(waveforms)
      waveforms->draw(painter, view, QRectF{x, y, w, h}, device_pixel_ratio);
  }

  void begin_path() { path = QPainterPath{}; }
  void close_path() { path.closeSubpath(); }
  void stroke() { painter.strokePath(path, painter.pen()); }
  void fill() { painter.fillPath(path, painter.brush()); }
  void update() { item.update(); }

  void move_to(double x, double y) { path.moveTo(x, y); }
  void line_to(double x, double y) { path.lineTo(x, y); }
  void arc_to(double x, double y, double w, double h, double start, double length)
  {
    path.arcTo(x, y, w, h, start, length);
  }

  void cubic_to(double c1x, double c1y, double c2x, double c2y, double endx, double endy)
  {
    path.cubicTo(c1x, c1y, c2x, c2y, endx, endy);
  }

  void quad_to(double x1, double y1, double x2, double y2)
  {
    path.quadTo(x1, y1, x2, y2);
  }

  void translate(double x, double y) { painter.translate(x, y); }
  void scale(double x, double y) { painter.scale(x, y); }
  void rotate(double a) { painter.rotate(a); }
  void reset_transform() { painter.resetTransform(); }

  // Colors:
  void unset_stroke() { painter.setPen(score::Skin::instance().NoPen); }

  rgba_color to_rgba(auto c)
  {
    const auto standard_color = avnd::get_color(c);
    static constexpr auto convert = [](QColor c) constexpr -> rgba_color {
      const auto rgba = c.rgba();
      return {
          (uint8_t)qRed(rgba),
          (uint8_t)qGreen(rgba),
          (uint8_t)qBlue(rgba),
          (uint8_t)qAlpha(rgba),
      };
    };

    using enum avnd::color_type;
    switch(standard_color)
    {
      case waveform:
        return convert(skin.Waveform1.color());
      case dark:
        return convert(skin.Dark.main.brush.color());
      case darker:
        return convert(skin.HalfDark.main.brush.color());
      case mid:
        return convert(skin.Gray.main.brush.color());
      case lighter:
        return convert(skin.HalfLight.main.brush.color());
      case light:
        return convert(skin.Light.main.brush.color());

      case background_darker:
        return convert(skin.Background2.darker300.brush.color());
      case background_dark:
        return convert(skin.Background2.darker.brush.color());
      case background_mid:
        return convert(skin.Background2.main.brush.color());
      case background_light:
        return convert(skin.Background2.lighter.brush.color());
      case background_lighter:
        return convert(skin.Background2.lighter180.brush.color());

      case runtime_value_dark:
        return convert(skin.Base4.darker.brush.color());
      case runtime_value_mid:
        return convert(skin.Base4.main.brush.color());
      case runtime_value_light:
        return convert(skin.Base4.lighter.brush.color());

      case editable_value_dark:
        return convert(skin.Emphasis2.darker.brush.color());
      case editable_value_mid:
        return convert(skin.Emphasis2.main.brush.color());
      case editable_value_light:
        return convert(skin.Emphasis2.lighter.brush.color());
    }

    return {};
  }

  void set_stroke_color(rgba_color c)
  {
    QPen p = painter.pen();
    p.setColor(QColor::fromRgb(c.r, c.g, c.b, c.a));
    painter.setPen(p);
  }

  template <typename E>
    requires std::is_enum_v<E>
  void set_stroke_color(E c)
  {
    set_stroke_color(to_rgba(c));
  }

  void set_stroke_width(double w)
  {
    QPen p = painter.pen();
    p.setWidth(w);
    painter.setPen(p);
  }

  void set_fill_color(rgba_color c)
  {
    painter.setBrush(QColor::fromRgb(c.r, c.g, c.b, c.a));
  }

  template <typename E>
    requires std::is_enum_v<E>
  void set_fill_color(E c)
  {
    set_fill_color(to_rgba(c));
  }

  void set_linear_gradient(
      double x1, double y1, double x2, double y2, rgba_color c1, rgba_color c2)
  {
    QLinearGradient gradient(QPointF(x1, y1), QPointF(x2, y2));
    gradient.setColorAt(0, QColor::fromRgb(c1.r, c1.g, c1.b, c1.a));
    gradient.setColorAt(1, QColor::fromRgb(c2.r, c2.g, c2.b, c2.a));
    painter.setBrush(gradient);
  }

  void set_radial_gradient(double cx, double cy, double cr, rgba_color c1, rgba_color c2)
  {
    QRadialGradient gradient(cx, cy, cr);
    gradient.setColorAt(0, QColor::fromRgb(c1.r, c1.g, c1.b, c1.a));
    gradient.setColorAt(1, QColor::fromRgb(c2.r, c2.g, c2.b, c2.a));
    painter.setBrush(gradient);
  }

  void set_conical_gradient(double x, double y, double a, rgba_color c1, rgba_color c2)
  {
    QConicalGradient gradient(x, y, a);
    gradient.setColorAt(0, QColor::fromRgb(c1.r, c1.g, c1.b, c1.a));
    gradient.setColorAt(1, QColor::fromRgb(c2.r, c2.g, c2.b, c2.a));
    painter.setBrush(gradient);
  }

  template <typename E>
    requires std::is_enum_v<E>
  void
  set_linear_gradient(double x1, double y1, double x2, double y2, E c1, rgba_color c2)
  {
    set_linear_gradient(x1, y1, x2, y2, to_rgba(c1), c2);
  }

  template <typename E>
    requires std::is_enum_v<E>
  void
  set_linear_gradient(double x1, double y1, double x2, double y2, rgba_color c1, E c2)
  {
    set_linear_gradient(x1, y1, x2, y2, c1, to_rgba(c2));
  }

  template <typename E1, typename E2>
    requires std::is_enum_v<E1> && std::is_enum_v<E2>
  void set_linear_gradient(double x1, double y1, double x2, double y2, E1 c1, E2 c2)
  {
    set_linear_gradient(x1, y1, x2, y2, to_rgba(c1), to_rgba(c2));
  }

  template <typename E>
    requires std::is_enum_v<E>
  void
  set_radial_gradient(double x1, double y1, double x2, double y2, E c1, rgba_color c2)
  {
    set_radial_gradient(x1, y1, x2, y2, to_rgba(c1), c2);
  }

  template <typename E>
    requires std::is_enum_v<E>
  void
  set_radial_gradient(double x1, double y1, double x2, double y2, rgba_color c1, E c2)
  {
    set_radial_gradient(x1, y1, x2, y2, c1, to_rgba(c2));
  }

  template <typename E1, typename E2>
    requires std::is_enum_v<E1> && std::is_enum_v<E2>
  void set_radial_gradient(double x1, double y1, double x2, double y2, E1 c1, E2 c2)
  {
    set_radial_gradient(x1, y1, x2, y2, to_rgba(c1), to_rgba(c2));
  }

  template <typename E>
    requires std::is_enum_v<E>
  void
  set_conical_gradient(double x1, double y1, double x2, double y2, E c1, rgba_color c2)
  {
    set_conical_gradient(x1, y1, x2, y2, to_rgba(c1), c2);
  }

  template <typename E>
    requires std::is_enum_v<E>
  void
  set_conical_gradient(double x1, double y1, double x2, double y2, rgba_color c1, E c2)
  {
    set_conical_gradient(x1, y1, x2, y2, c1, to_rgba(c2));
  }

  template <typename E1, typename E2>
    requires std::is_enum_v<E1> && std::is_enum_v<E2>
  void set_conical_gradient(double x1, double y1, double x2, double y2, E1 c1, E2 c2)
  {
    set_conical_gradient(x1, y1, x2, y2, to_rgba(c1), to_rgba(c2));
  }

  // Text:
  void set_font(std::string_view f)
  {
    auto font = painter.font();
    font.setFamily(QString::fromUtf8(f.data(), f.size()));
    painter.setFont(font);
  }

  //! In pixels, like the skin fonts
  void set_font_size(double f)
  {
    auto font = painter.font();
    font.setPixelSize(std::max(1, (int)std::lround(f)));
    painter.setFont(font);
  }

  void draw_text(double x, double y, std::string_view str)
  {
    path.addText(x, y, painter.font(), QString::fromUtf8(str.data(), str.size()));
  }

  //! The width the text takes in the current font.
  double text_width(std::string_view str) const
  {
    return painter.fontMetrics().horizontalAdvance(
        QString::fromUtf8(str.data(), str.size()));
  }

  void draw_text(double x, double y, double w, double h, std::string_view str)
  {
    QRectF rect{x, y, w, h};
    const auto& m = painter.fontMetrics();
    auto txt = QString::fromUtf8(str.data(), str.size());
    auto text_rect = m.boundingRect(txt);
    const auto pos = rect.center() - QRectF{text_rect}.center();
    path.addText(pos.x(), pos.y(), painter.font(), txt);
  }

  // Drawing
  void draw_line(double x1, double y1, double x2, double y2)
  {
    path.moveTo(x1, y1);
    path.lineTo(x2, y2);
  }

  //          x1, y1, x2 , y2, x3, y3
  void draw_triangle(double x1, double y1, double x2, double y2, double x3, double y3)
  {
    path.moveTo(x1, y1);
    path.lineTo(x2, y2);
    path.lineTo(x3, y3);
    path.lineTo(x1, y1);
    painter.drawPath(path);
  }

  //          x , y , w  , h
  //! Align both edges of an axis-aligned bar to the device grid. Keep the
  //! normal antialiasing for text, handles and transformed paths.
  void draw_pixel_rect(double x, double y, double w, double h)
  {
    const auto transform = painter.deviceTransform();
    if(transform.type() > QTransform::TxScale || w <= 0. || h <= 0.)
      return draw_rect(x, y, w, h);
    bool ok{};
    const auto inverse = transform.inverted(&ok);
    if(!ok)
      return;
    const auto rect = transform.mapRect(QRectF{x, y, w, h});
    const auto l = std::round(rect.left());
    const auto t = std::round(rect.top());
    path.addRect(inverse.mapRect(QRectF{
        l, t, std::max(1., std::round(rect.right()) - l),
        std::max(1., std::round(rect.bottom()) - t)}));
  }

  void draw_rect(double x, double y, double w, double h) { path.addRect(x, y, w, h); }

  //                  x , y , w  , h
  void draw_rounded_rect(double x, double y, double w, double h, double r)
  {
    path.addRoundedRect(x, y, w, h, r, r);
  }

  //            x , y , filename
  void draw_pixmap(double x, double y, const QString& str)
  {
    painter.drawPixmap(x, y, str);
  }

  //             x , y , w  , h
  void draw_ellipse(double x, double y, double w, double h)
  {
    path.addEllipse(x, y, w, h);
  }

  //            cx, cy, radius
  void draw_circle(double cx, double cy, double cr)
  {
    path.addEllipse(QPointF{cx, cy}, cr, cr);
  }

  //          tab, count
  void draw_polygon(const double* tab, int count)
  {
    QPolygonF poly;
    double x, y;
    for(int i = 0; i < count * 2; i += 2)
    {
      x = tab[i];
      y = tab[i + 1];
      poly << QPointF(x, y);
    }
    path.addPolygon(poly);
  }

  void draw_bytes(
      int x, int y, int w, int h, const unsigned char* image, int img_w, int img_h,
      bool smooth = false)
  {
    auto img = QImage(image, img_w, img_h, QImage::Format_RGBA8888);
    auto prev = painter.renderHints() & QPainter::SmoothPixmapTransform;
    painter.setRenderHint(QPainter::SmoothPixmapTransform, smooth);
    painter.drawImage(
        QRect(x, y, w, h), img, QRect(0, 0, img_w, img_h), Qt::ImageConversionFlags{});

    painter.setRenderHint(QPainter::SmoothPixmapTransform, prev);
  }
  void draw_bytes(
      int x, int y, int w, int h, const float* image, int img_w, int img_h,
      bool smooth = false)
  {
    auto img
        = QImage((const unsigned char*)image, img_w, img_h, QImage::Format_RGBA32FPx4);
    auto prev = painter.renderHints() & QPainter::SmoothPixmapTransform;
    painter.setRenderHint(QPainter::SmoothPixmapTransform, smooth);
    painter.drawImage(
        QRect(x, y, w, h), img, QRect(0, 0, img_w, img_h), Qt::ImageConversionFlags{});

    painter.setRenderHint(QPainter::SmoothPixmapTransform, prev);
  }
};
static_assert(avnd::painter<QPainterAdapter>);

template <typename Item, typename Control = void>
class CustomItem
    : public QGraphicsItem
    , public score::FillsWidth
{
public:
  // Item may be T::item_type or T&
  using item_type = std::decay_t<Item>;
  static constexpr bool groups_wheel
      = requires(const item_type& item, item_type& editable) {
          { item.wheel_target(0., 0.) } -> std::same_as<int>;
          { editable.wheel(0., 0., 0.) } -> std::same_as<bool>;
          { editable.finish_wheel() } -> std::same_as<void>;
        };

  // // Case T::item_type
  // explicit CustomItem() { init(); }

  // Case T&
  explicit CustomItem(Item t)
      : impl{t}
      , m_waveforms{*this}
  {
    this->setFlag(QGraphicsItem::ItemClipsToShape);
    this->setFlag(QGraphicsItem::ItemClipsChildrenToShape);

    if constexpr(requires { this->impl.update = [this] {}; })
    {
      this->impl.update = [this] {
        if constexpr(has_preferred_height)
        {
          const qreal height = impl.preferred_height();
          if(height != m_height)
          {
            // boundingRect must still report the old size during notification.
            this->prepareGeometryChange();
            m_height = height;
            score::GraphicsLayout::relayoutAround(this);
          }
        }
        this->update();
      };
    }
    if constexpr(requires {
                   this->impl.request_poll = std::function<void()>{};
                   { this->impl.poll() } -> std::same_as<bool>;
                 })
    {
      // Only active while asynchronous custom-item work is pending. All access
      // to impl, including completion delivery, remains on the GUI thread.
      m_pollTimer = std::make_unique<QTimer>();
      m_pollTimer->setInterval(16);
      QObject::connect(m_pollTimer.get(), &QTimer::timeout, m_pollTimer.get(), [this] {
        if(!this->impl.poll())
          m_pollTimer->stop();
      });
      this->impl.request_poll = [timer = QPointer<QTimer>{m_pollTimer.get()}] {
        if(timer && !timer->isActive())
          timer->start();
      };
      // The item outlives its widget when the UI is rebuilt in place: what it
      // asked the widget before to poll for is taken by this one.
      m_pollTimer->start();
    }
    if constexpr(requires { this->impl.sample_rate = 0.; })
    {
      // The rate of the audio device, until the item learns another one, e.g.
      // from its processor while it plays
      if(auto* audio = score::AppContext().findSettings<Audio::Settings::Model>())
      {
        this->impl.sample_rate = audio->getRate();
        m_settingsContext = std::make_unique<QObject>();
        QObject::connect(
            audio, &Audio::Settings::Model::RateChanged, m_settingsContext.get(),
            [this](int rate) {
          this->impl.sample_rate = rate;
          this->update();
        });
      }
    }
    if constexpr(accepts_drops)
      this->setAcceptDrops(true);
  }

  ~CustomItem() override { finishWheel(); }

  QRectF boundingRect() const override
  {
    if constexpr(has_preferred_height)
      return {0., 0., impl.width(), m_height};
    else
      return {0., 0., impl.width(), item_type::height()};
  }

  //! An item with set_width(double) and a width() of its own takes the width
  //! of its column; set_width keeps it above the item's smallest.
  void fillWidth(qreal width) override
  {
    if constexpr(requires { this->impl.set_width(width); })
    {
      if(width == this->impl.width())
        return;
      this->prepareGeometryChange();
      this->impl.set_width(width);
      this->update();
    }
  }

  //! The document the sound files drawn with draw_waveform() are looked up in.
  void setDocument(const score::DocumentContext& doc) noexcept
  {
    m_waveforms.setDocument(&doc);
  }

  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override
  {
    auto& skin = score::Skin::instance();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setPen(skin.Dark.main.pen1);
    // Views set DontSavePainterState: else the previous item's font leaks
    painter->setFont(skin.Medium8Pt);
    impl.paint(QPainterAdapter{
        *painter, *this, {}, skin, &m_waveforms,
        widget ? widget->devicePixelRatioF() : 1.});
    painter->setRenderHint(QPainter::Antialiasing, false);
  }

  struct custom_mouse_event
  {
    enum button
    {
      no_button,
      left = (1 << 1),
      right = (1 << 2),
      middle = (1 << 3)
    };
    friend button& operator|=(button& lhs, button rhs) noexcept
    {
      return (
          enum button&)(reinterpret_cast<std::underlying_type_t<enum button>&>(lhs) |= reinterpret_cast<std::underlying_type_t<enum button>&>(rhs));
    }
    enum modifier
    {
      no_modifier,
      shift = (1 << 1),
      ctrl = (1 << 2),
      alt = (1 << 3),
      meta = (1 << 4)
    };
    friend modifier& operator|=(modifier& lhs, modifier rhs) noexcept
    {
      return (
          enum modifier&)(reinterpret_cast<std::underlying_type_t<enum modifier>&>(lhs) |= reinterpret_cast<std::underlying_type_t<enum modifier>&>(rhs));
    }

    float x, y;

    enum button button = {};
    enum button held_buttons = {};
    enum modifier modifiers = {};
  };

protected:
  //! Derived controls call this before their transaction bindings go away.
  void finishWheel()
  {
    if constexpr(groups_wheel)
      if(m_wheel)
        m_wheel->finish();
  }

  QVariant itemChange(GraphicsItemChange change, const QVariant& value) override
  {
    if constexpr(groups_wheel)
    {
      if(change == ItemSceneChange
         || (change == ItemVisibleChange && !value.toBool())
         || (change == ItemEnabledChange && !value.toBool()))
        finishWheel();
    }
    return QGraphicsItem::itemChange(change, value);
  }

  void focusOutEvent(QFocusEvent* event) override
  {
    finishWheel();
    QGraphicsItem::focusOutEvent(event);
  }

  void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override
  {
    finishWheel();
    QGraphicsItem::contextMenuEvent(event);
  }

  static custom_mouse_event make_event(QGraphicsSceneMouseEvent* event) noexcept
  {
    custom_mouse_event p;

    p.x = event->pos().x();
    p.y = event->pos().y();

    if(event->button() == Qt::LeftButton)
      p.button = custom_mouse_event::left;
    else if(event->button() == Qt::RightButton)
      p.button = custom_mouse_event::right;
    else if(event->button() == Qt::MiddleButton)
      p.button = custom_mouse_event::middle;

    if(event->buttons() & Qt::LeftButton)
      p.held_buttons |= p.left;
    if(event->buttons() & Qt::RightButton)
      p.held_buttons |= p.right;
    if(event->buttons() & Qt::MiddleButton)
      p.held_buttons |= p.middle;

    if(event->modifiers() & Qt::ShiftModifier)
      p.modifiers |= p.shift;
    if(event->modifiers() & Qt::AltModifier)
      p.modifiers |= p.alt;
    if(event->modifiers() & Qt::ControlModifier)
      p.modifiers |= p.ctrl;
    if(event->modifiers() & Qt::MetaModifier)
      p.modifiers |= p.meta;

    return p;
  }

  void mousePressEvent(QGraphicsSceneMouseEvent* event) override
  {
    finishWheel();
    if constexpr(requires { impl.mouse_press(0, 0); })
    {
      if(impl.mouse_press(event->pos().x(), event->pos().y()))
        event->accept();
    }
    else if constexpr(requires { impl.mouse_press(custom_mouse_event{}); })
    {
      if(impl.mouse_press(make_event(event)))
        event->accept();
    }
    else
    {
      event->ignore();
    }
    update();
  }

  //! An item with a drag_payload(x, y) starts a drag of what it returns once
  //! the mouse has moved far enough with the left button held, the way files
  //! are dragged out of a file manager.
  bool startDrag(QGraphicsSceneMouseEvent* event)
  {
    if constexpr(requires { impl.drag_payload(0., 0.).empty(); })
    {
      if(!(event->buttons() & Qt::LeftButton) || !event->widget())
        return false;
      const auto down = event->buttonDownScreenPos(Qt::LeftButton);
      if((event->screenPos() - down).manhattanLength() < QApplication::startDragDistance())
        return false;

      const auto press = event->buttonDownPos(Qt::LeftButton);
      auto payload = impl.drag_payload(press.x(), press.y());
      if(payload.empty())
        return false;

      auto mime = make_drag_mime(payload);

      QPixmap pixmap(boundingRect().size().toSize());
      pixmap.fill(Qt::transparent);
      {
        QPainter p{&pixmap};
        paint(&p, nullptr, nullptr);
      }

      // The drag takes the release: the item gets it once the drag is over,
      // at the last position it saw. Its own event loop may delete the item.
      auto release = make_event(event);
      release.button = custom_mouse_event::left;
      release.held_buttons = custom_mouse_event::no_button;
      if(!m_alive)
        m_alive = std::make_shared<char>();
      std::weak_ptr<char> alive = m_alive;

      auto drag = new QDrag(event->widget());
      drag->setMimeData(mime);
      drag->setPixmap(pixmap.scaledToWidth(std::min(160, pixmap.width())));
      drag->setHotSpot(QPoint(5, 5));
      score::CursorTheme::instance().setDragCursors(*drag);
      drag->exec(Qt::CopyAction);

      if(alive.expired())
        return true;
      if constexpr(requires { impl.mouse_release(0, 0); })
        impl.mouse_release(release.x, release.y);
      else if constexpr(requires { impl.mouse_release(custom_mouse_event{}); })
        impl.mouse_release(release);
      update();
      return true;
    }
    return false;
  }

  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override
  {
    if(startDrag(event))
    {
      event->accept();
      return;
    }

    if constexpr(requires { impl.mouse_move(0, 0); })
    {
      impl.mouse_move(event->pos().x(), event->pos().y());
      event->accept();
    }
    else if constexpr(requires { impl.mouse_move(custom_mouse_event{}); })
    {
      impl.mouse_move(make_event(event));
      event->accept();
    }
    else
    {
      event->ignore();
    }
    update();
  }

  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override
  {
    if constexpr(requires { impl.mouse_double_click(0., 0.); })
    {
      if(impl.mouse_double_click(event->pos().x(), event->pos().y()))
        event->accept();
      else
        event->ignore();
    }
    else if constexpr(requires { impl.mouse_double_click(custom_mouse_event{}); })
    {
      if(impl.mouse_double_click(make_event(event)))
        event->accept();
      else
        event->ignore();
    }
    else
    {
      QGraphicsItem::mouseDoubleClickEvent(event);
    }
    update();
  }

  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override
  {
    if constexpr(requires { impl.mouse_release(0, 0); })
    {
      impl.mouse_release(event->pos().x(), event->pos().y());
      event->accept();
    }
    else if constexpr(requires { impl.mouse_release(custom_mouse_event{}); })
    {
      impl.mouse_release(make_event(event));
      event->accept();
    }
    else
    {
      event->ignore();
    }
    update();
  }

  //! Widgets that define drop(paths) take files dropped on them: drop() gets
  //! their local paths and returns whether it used them.
  static constexpr bool accepts_drops
      = requires(Item i) { i.drop(std::vector<std::string>{}); };

  void dragEnterEvent(QGraphicsSceneDragDropEvent* event) override
  {
    if(accepts_drops && event->mimeData()->hasUrls())
      event->acceptProposedAction();
    else
      event->ignore();
  }

  void dragMoveEvent(QGraphicsSceneDragDropEvent* event) override
  {
    dragEnterEvent(event);
  }

  void dropEvent(QGraphicsSceneDragDropEvent* event) override
  {
    if constexpr(accepts_drops)
    {
      std::vector<std::string> paths;
      for(const auto& url : event->mimeData()->urls())
        if(url.isLocalFile())
          paths.push_back(url.toLocalFile().toStdString());
      if(!paths.empty() && impl.drop(paths))
      {
        event->acceptProposedAction();
        update();
        return;
      }
    }
    event->ignore();
  }

  //! A bool wheel() result can leave unhandled positions to the view's
  //! scrolling. Existing void handlers consume the event unconditionally.
  void wheelEvent(QGraphicsSceneWheelEvent* event) override
  {
    if constexpr(groups_wheel)
    {
      if(!m_wheel)
        m_wheel = std::make_unique<WheelGesture>(*this, [](QGraphicsItem& item) {
          static_cast<CustomItem&>(item).impl.finish_wheel();
        });
      const auto target = std::as_const(impl).wheel_target(
          event->pos().x(), event->pos().y());
      // End phases often carry no delta and may be outside a supported target.
      // They must close the transaction before either rejection below.
      m_wheel->prepare(*event, target);
      if(target < 0 || event->delta() == 0)
      {
        event->ignore();
        return;
      }
      const bool handled
          = impl.wheel(event->pos().x(), event->pos().y(), event->delta());
      if(!handled || event->phase() == Qt::ScrollEnd)
        finishWheel();
      if(handled)
      {
        event->accept();
        update();
      }
      else
      {
        event->ignore();
      }
    }
    else if constexpr(requires { impl.wheel(0., 0., 0.); })
    {
      if constexpr(std::is_same_v<decltype(impl.wheel(0., 0., 0.)), bool>)
      {
        if(!impl.wheel(event->pos().x(), event->pos().y(), event->delta()))
        {
          event->ignore();
          return;
        }
      }
      else
      {
        impl.wheel(event->pos().x(), event->pos().y(), event->delta());
      }
      event->accept();
      update();
    }
    else
    {
      event->ignore();
    }
  }

protected:
  Item impl;

private:
  static constexpr bool has_preferred_height
      = requires(const item_type& it) { it.preferred_height(); };
  struct FixedHeight {};
  [[no_unique_address]] std::conditional_t<has_preferred_height, qreal, FixedHeight>
      m_height = [this] {
        if constexpr(has_preferred_height)
          return qreal(impl.preferred_height());
        else
          return FixedHeight{};
      }();
  //! Expires with the item: tells a drag's event loop that it was deleted
  std::shared_ptr<char> m_alive;
  CustomItemWaveforms m_waveforms;
  std::unique_ptr<QTimer> m_pollTimer;
  //! Context of the connections to the application's settings
  std::unique_ptr<QObject> m_settingsContext;
  std::unique_ptr<WheelGesture> m_wheel;
};

//! A custom item editing one control through its halp::transaction: a
//! gesture is one undo step, in the ui's edits (see UiEdits)
template <typename Item>
class CustomControl : public CustomItem<Item>
{
public:
  template <typename Port>
  explicit CustomControl(
      Item item_init, Port& ctl, const score::DocumentContext& ctx, UiEdits& edits)
      : CustomItem<Item>{item_init}
      , m_edits{edits}
  {
    this->setDocument(ctx);
    if constexpr(requires { this->impl.transaction; })
    {
      this->impl.transaction.start = [this] {
        if(!m_active)
          m_edits.beginGesture();
        m_active = true;
      };
      this->impl.transaction.update = [this, &ctl](const auto& value) {
        m_edits.set(ctl, oscr::to_ossia_value(value));
        this->impl.value = value;
        this->update();
      };
      this->impl.transaction.commit = [this] {
        if(m_active)
          m_edits.endGesture();
        m_active = false;
      };
      this->impl.transaction.rollback = [this] {
        if(m_active)
          m_edits.rollback();
        m_active = false;
      };
    }
  }

  ~CustomControl()
  {
    this->finishWheel();
    if(m_active)
      m_edits.endGesture();
  }

private:
  UiEdits& m_edits;
  bool m_active{};
};
}
