#include <score/graphics/DefaultGraphicsSliderImpl.hpp>
#include <score/graphics/TypeInWidget.hpp>
#include <score/graphics/widgets/QGraphicsMultiSlider.hpp>
#include <score/model/Skin.hpp>
#include <score/serialization/StringConstants.hpp>
#include <score/tools/Debug.hpp>

#include <ossia/detail/math.hpp>
#include <ossia/network/domain/domain.hpp>
#include <ossia/network/domain/domain_functions.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QGraphicsSceneMouseEvent>
#include <QPainter>

#include <wobjectimpl.h>

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <vector>
W_OBJECT_IMPL(score::QGraphicsMultiSlider);

namespace score
{
template <typename T>
struct ValueAssigner;

//! The position, from 0 to 1, of a value in the range of the slider
template <>
struct ValueAssigner<float>
{
  float& value;
  QGraphicsMultiSlider::Range range{};

  float at(double position) const noexcept
  {
    return range.min + position * (range.max - range.min);
  }
  operator double() const noexcept
  {
    const double span = range.max - range.min;
    return span == 0. ? 0. : (value - range.min) / span;
  }
  float& operator=(double position) { return value = at(position); }

  // Without what going to the range and back rounds
  friend bool operator==(float position, const ValueAssigner& self) noexcept
  {
    return self.at(position) == self.value;
  }
};
template <>
struct ValueAssigner<int>
{
  int& value;
  operator double() const { return value; }
  int& operator=(double d) { return value = d; }
};
template <>
struct ValueAssigner<ossia::value>
{
  ossia::value& value;
  operator double() const { return ossia::convert<float>(value); }
  ossia::value& operator=(double d) { return value = float(d); }
};
template <typename T>
struct SliderWrapper
{
  QGraphicsMultiSlider& parent;
  ValueAssigner<T> m_value{};
  ValueAssigner<T> m_execValue{};

  QRectF rect{defaultSliderSize};

  RightClickImpl* impl{};

  double min = m_value.range.min;
  double max = m_value.range.max;

  bool& m_hasExec{parent.m_hasExec};

  // FIXME this needs to call the underlying widgets
  double from01(double v) const noexcept { return v; }
  double unmap(double v) const noexcept { return (v - min) / (max - min); }
  double map(double v) const noexcept { return (v * (max - min)) + min; }

  QGraphicsScene* scene() { return parent.scene(); }

  bool m_grab{};
  // TODO refactor with QGraphicsSliderBase
  // A value can be out of the range: the handle is not
  double getHandleX() const noexcept
  {
    return sliderRect().width() * std::clamp(double(m_value), 0., 1.);
  }
  double getExecHandleX() const noexcept
  {
    return sliderRect().width() * std::clamp(double(m_execValue), 0., 1.);
  }
  QRectF sliderRect() const noexcept
  {
    return QRectF{rect.x(), rect.y(), rect.width(), 8};
  }

  bool isInHandle(QPointF p) const noexcept { return rect.contains(p); }

  QRectF handleRect() const noexcept
  {
    auto r = sliderRect();
    r.setWidth(std::max(0., getHandleX()));
    return r;
  }
  QRectF execHandleRect() const noexcept { return {0, 6, getExecHandleX(), 2}; }

  QRectF boundingRect() const noexcept { return rect; }

  void update() const noexcept { parent.update(); }

  void sliderMoved() const noexcept { parent.sliderMoved(); }

  void sliderReleased() const noexcept { parent.sliderReleased(); }

  QGraphicsMultiSlider* operator&() const noexcept { return &parent; }
};

namespace
{
constexpr QRectF listRect{0., 0., 160., 64.};
using SliderList = std::vector<ossia::value>;

int listColumn(double x, int count)
{
  return std::clamp(int(x * count / listRect.width()), 0, count - 1);
}

// A multi-slider list has a common numeric domain. Keep integer entries integers.
void setListEntry(ossia::value& entry, double value)
{
  if(auto* num = entry.target<float>())
    *num = value;
  else if(auto* num = entry.target<int>())
    *num = int(std::round(value));
}
}

struct PaintVisitor
{
  QGraphicsMultiSlider& self;
  QPainter& painter;
  QWidget* widget;
  score::Skin& skin = score::Skin::instance();

  template <std::size_t N>
  void operator()(std::array<float, N>& v) const noexcept
  {
    for(std::size_t i = 0; i < N; i++)
    {
      // FIXME: exec Value isn't handled properly here.
      SliderWrapper<float> slider{self, {v[i], self.ranges[i]}, {v[i], self.ranges[i]}};
      slider.rect.moveTop(i * (defaultSliderSize.height() + 4));
      DefaultGraphicsSliderImpl::paint(
          slider, skin, score::toNumber(v[i]), &painter, widget);
    }
  }

  void operator()(const SliderList& v) const noexcept
  {
    painter.fillRect(listRect, skin.Emphasis2);
    if(v.empty())
      return;
    const auto [lo, hi] = self.ranges.front();
    const double dx = listRect.width() / v.size();
    for(std::size_t i = 0; i < v.size(); ++i)
    {
      const double x = ossia::convert<float>(v[i]);
      const double h
          = hi == lo ? 0. : std::clamp((x - lo) / (hi - lo), 0., 1.) * listRect.height();
      painter.fillRect(
          QRectF{i * dx, listRect.height() - h, dx > 2. ? dx - 1. : dx, h},
          self.m_grab == int(i) ? skin.Base4.lighter180.brush : skin.Base4.main.brush);
    }
  }
  void operator()(float v) const noexcept { SCORE_TODO; }
  void operator()(int v) const noexcept { SCORE_TODO; }
  template <typename T>
  void operator()(const T&) const noexcept
  {
    SCORE_TODO;
  }
  void operator()() const noexcept { }
};

struct SizeVisitor
{
  const QGraphicsMultiSlider& self;
  template <std::size_t N>
  QRectF operator()(const std::array<float, N>& v) const noexcept
  {
    return {0, 0, 100, N * (defaultSliderSize.height() + 4)};
  }

  QRectF operator()(const std::vector<ossia::value>& v) const noexcept
  {
    return listRect;
  }
  QRectF operator()(float v) const noexcept { return defaultSliderSize; }
  QRectF operator()(int v) const noexcept { return defaultSliderSize; }
  template <typename T>
  QRectF operator()(const T&) const noexcept
  {
    return defaultSliderSize;
  }
  QRectF operator()() const noexcept { return defaultSliderSize; }
};

template <typename F>
struct ComponentsVisitor
{
  F f;

  template <std::size_t N>
  void operator()(std::array<float, N>& v) const
  {
    f(std::span<float>{v});
  }
  template <typename T>
  void operator()(const T&) const noexcept
  {
  }
  void operator()() const noexcept { }
};

template <auto Event>
struct EventVisitor
{
  QGraphicsMultiSlider& self;
  QGraphicsSceneMouseEvent& event;

  template <std::size_t N>
  void operator()(std::array<float, N>& v) const noexcept
  {
    for(int64_t i = 0; i < int64_t(N); i++)
    {
      // FIXME: exec Value isn't handled properly here.
      SliderWrapper<float> slider{self, {v[i], self.ranges[i]}, {v[i], self.ranges[i]}};
      slider.m_grab = (self.m_grab == i);
      bool had_grab{slider.m_grab};
      slider.rect.moveTop(i * (defaultSliderSize.height() + 4));
      Event(slider, &event);

      if(slider.m_grab)
      {
        self.m_grab = i;
      }
      else
      {
        if(had_grab)
          self.m_grab = -1;
      }
    }
  }

  void operator()(SliderList& v) const noexcept
  {
    if(v.empty() || event.button() == Qt::RightButton)
      return;
    if(event.type() == QEvent::GraphicsSceneMouseRelease)
    {
      if(std::exchange(self.m_grab, -1) >= 0)
      {
        self.update();
        self.sliderReleased();
      }
      return;
    }
    if(!(event.buttons() & Qt::LeftButton))
      return;
    const int next = listColumn(event.pos().x(), v.size());
    const int last = std::exchange(self.m_grab, next);
    const auto [lo, hi] = self.ranges.front();
    const double target = std::lerp(
        lo, hi, std::clamp(1. - event.pos().y() / listRect.height(), 0., 1.));
    if(ossia::valid_index(last, v) && last != next)
    {
      const double from = ossia::convert<float>(v[last]);
      const int step = next > last ? 1 : -1;
      for(int j = last + step; j != next; j += step)
        setListEntry(v[j], std::lerp(from, target, double(j - last) / (next - last)));
    }
    setListEntry(v[next], target);
    event.accept();
    self.update();
    self.sliderMoved();
  }
  void operator()(float v) const noexcept { SCORE_TODO; }
  void operator()(int v) const noexcept { SCORE_TODO; }
  template <typename U>
  void operator()(const U&) const noexcept
  {
    SCORE_TODO;
  }
  void operator()() const noexcept { }
};

QGraphicsMultiSlider::QGraphicsMultiSlider(QGraphicsItem* parent)
{
  auto& skin = score::Skin::instance();
  setCursor(skin.CursorPointingHand);
  this->setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton);
}

QGraphicsMultiSlider::~QGraphicsMultiSlider()
{
  closeTypeInBox(m_typeIn);
}

void QGraphicsMultiSlider::setPoint(const QPointF& r)
{
  SCORE_TODO;
}

void QGraphicsMultiSlider::paint(
    QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
  m_value.apply(PaintVisitor{*this, *painter, widget});
}

ossia::value QGraphicsMultiSlider::value() const
{
  return m_value;
}

void QGraphicsMultiSlider::setRange(const ossia::value& min, const ossia::value& max)
{
  setRange(ossia::make_domain(min, max));
}

void QGraphicsMultiSlider::setRange(const ossia::domain& dom)
{
  std::array<std::optional<float>, std::tuple_size_v<decltype(ranges)>> min, max;

  const auto per_component = [&]<std::size_t N>(const ossia::vecf_domain<N>* d) {
    if(d)
    {
      std::copy(d->min.begin(), d->min.end(), min.begin());
      std::copy(d->max.begin(), d->max.end(), max.begin());
    }
    return d != nullptr;
  };
  const auto from_list = [](const std::vector<ossia::value>& list, auto& bounds) {
    for(std::size_t i = 0; i < std::min(list.size(), bounds.size()); i++)
      if(list[i].valid())
        bounds[i] = ossia::convert<float>(list[i]);
  };

  if(auto list = dom.v.target<ossia::vector_domain>())
  {
    from_list(list->min, min);
    from_list(list->max, max);
  }
  else if(
      !per_component(dom.v.target<ossia::vecf_domain<2>>())
      && !per_component(dom.v.target<ossia::vecf_domain<3>>())
      && !per_component(dom.v.target<ossia::vecf_domain<4>>()))
  {
    const auto [lo, hi] = ossia::get_float_minmax(dom);
    min.fill(lo);
    max.fill(hi);
  }

  for(std::size_t i = 0; i < ranges.size(); i++)
  {
    auto& r = ranges[i];
    r = {};
    if(min[i])
      r.min = *min[i];
    if(max[i])
      r.max = *max[i];
    if(min[i] && !max[i] && r.min >= r.max)
      r.max = r.min + 1.;
    if(max[i] && !min[i] && r.max <= r.min)
      r.min = r.max - 1.;
  }
  update();
}

void QGraphicsMultiSlider::setValue(ossia::value v)
{
  prepareGeometryChange();
  m_value = v;
  update();
}

void QGraphicsMultiSlider::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  m_value.apply(
      EventVisitor<&DefaultGraphicsSliderImpl::mousePressEvent<SliderWrapper<float>>>{
          *this, *event});
}

void QGraphicsMultiSlider::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  m_value.apply(
      EventVisitor<&DefaultGraphicsSliderImpl::mouseMoveEvent<SliderWrapper<float>>>{
          *this, *event});
}

void QGraphicsMultiSlider::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  if(event->button() == Qt::RightButton)
  {
    if(m_grab == -1)
      showTypeIn(event->scenePos());
    event->accept();
    return;
  }
  m_value.apply(
      EventVisitor<&DefaultGraphicsSliderImpl::mouseReleaseEvent<SliderWrapper<float>>>{
          *this, *event});
}

void QGraphicsMultiSlider::showTypeIn(QPointF scenePos)
{
  auto* sc = scene();
  if(!sc)
    return;

  if(auto* list = m_value.target<SliderList>())
  {
    if(list->empty())
      return;
    const int idx = listColumn(mapFromScene(scenePos).x(), list->size());
    const auto [lo, hi] = std::minmax(ranges.front().min, ranges.front().max);
    m_typeIn = showTypeInBox(
        *sc, scenePos,
        {{QString::number(idx + 1), lo, hi, ossia::convert<float>((*list)[idx])}},
        [this, idx](int, double typed) {
      auto* v = m_value.target<SliderList>();
      if(!v || !ossia::valid_index(idx, *v))
        return;
      setListEntry((*v)[idx], typed);
      update();
      sliderMoved();
    }, [this] { sliderReleased(); });
    return;
  }
  static constexpr std::array names{"x", "y", "z", "w"};
  std::vector<TypeInField> fields;
  m_value.apply(ComponentsVisitor{[&](std::span<float> v) {
    fields.reserve(v.size());
    for(std::size_t i = 0; i < v.size(); i++)
      fields.push_back({names[i], ranges[i].min, ranges[i].max, v[i]});
  }});

  m_typeIn = showTypeInBox(*sc, scenePos, fields, [this](int i, double typed) {
    m_value.apply(ComponentsVisitor{[&](std::span<float> v) {
      if(!ossia::valid_index(i, v))
        return;
      // The box has the bounds of when it was opened, rounded
      const auto [min, max] = std::minmax(ranges[i].min, ranges[i].max);
      v[i] = std::clamp(typed, min, max);
    }});
    const QPointer self{this};
    sliderMoved();
    if(self)
      update();
  }, [this] { sliderReleased(); });
}

//! QEvent::UngrabMouse: the scene took the implicit grab away and there will be
//! no release to end the drag on. See DefaultGraphicsSliderImpl for what goes
//! wrong if the edit is left open. Not routed through the visitor above: there
//! is no mouse event to hand the per-sub-slider handlers.
bool QGraphicsMultiSlider::sceneEvent(QEvent* event)
{
  if(event->type() == QEvent::UngrabMouse)
  {
    if(m_grab != -1)
    {
      m_grab = -1;
      sliderReleased();
    }
  }
  return QGraphicsItem::sceneEvent(event);
}

QRectF QGraphicsMultiSlider::boundingRect() const
{
  return m_value.apply(SizeVisitor{*this});
}
}
