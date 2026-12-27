#pragma once
#include <Process/Dataflow/Port.hpp>

#include <score/graphics/WidgetPresentation.hpp>
#include <score/graphics/widgets/QGraphicsXYSpinbox.hpp>
#include <score/graphics/widgets/QGraphicsXYZSpinbox.hpp>
#include <score/tools/Debug.hpp>

#include <ossia/detail/math.hpp>
#include <ossia/network/domain/domain.hpp>
#include <ossia/network/value/value_conversion.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QDoubleSpinBox>
#include <QSignalBlocker>
#include <QSpinBox>

#include <algorithm>
#include <array>
#include <optional>
#include <type_traits>

namespace WidgetFactory
{

template <typename T>
static constexpr auto getMin(auto& slider) noexcept
{
  if constexpr(requires { slider.getMin(); })
    return slider.getMin();
  else
    return slider.domain().get().template convert_min<T>();
}

template <typename T>
static constexpr auto getMax(auto& slider) noexcept
{
  if constexpr(requires { slider.getMax(); })
    return slider.getMax();
  else
    return slider.domain().get().template convert_max<T>();
}

template <typename T>
static constexpr auto getInit(auto& slider) noexcept
{
  if constexpr(requires { slider.getInit(); })
    return slider.getInit();
  else if constexpr(requires { slider.init(); })
    return ossia::convert<T>(slider.init());
  else
    return getMin<T>(slider);
}

struct LinearNormalizer
{
  static constexpr double to01(double min, double range, double val) noexcept
  {
    return (val - min) / range;
  }

  static constexpr double from01(double min, double range, double val) noexcept
  {
    return min + val * range;
  }

  template <typename T>
  static double to01(const T& slider, double val) noexcept
  {
    auto min = getMin<double>(slider);
    auto max = getMax<double>(slider);
    if(max - min == 0)
      max = min + 1;
    return to01(min, max - min, val);
  }

  template <typename T>
  static double from01(const T& slider, double val) noexcept
  {
    auto min = getMin<double>(slider);
    auto max = getMax<double>(slider);
    if(max - min == 0)
      max = min + 1;
    return from01(min, max - min, val);
  }

  template <typename T>
  static std::array<double, 2> to01(const T& slider, ossia::vec2f val) noexcept
  {
    std::array<double, 2> res;
    const auto min = getMin<ossia::vec2f>(slider);
    const auto max = getMax<ossia::vec2f>(slider);
    res[0] = to01(min[0], double(max[0]) - double(min[0]), val[0]);
    res[1] = to01(min[1], double(max[1]) - double(min[1]), val[1]);
    return res;
  }

  template <typename T>
  static ossia::vec2f from01(const T& slider, std::array<double, 2> val) noexcept
  {
    ossia::vec2f res;
    const auto min = getMin<ossia::vec2f>(slider);
    const auto max = getMax<ossia::vec2f>(slider);
    res[0] = from01(min[0], double(max[0]) - double(min[0]), val[0]);
    res[1] = from01(min[1], double(max[1]) - double(min[1]), val[1]);
    return res;
  }

  template <typename T>
  static std::array<double, 3> to01(const T& slider, ossia::vec3f val) noexcept
  {
    std::array<double, 3> res;
    const auto min = getMin<ossia::vec3f>(slider);
    const auto max = getMax<ossia::vec3f>(slider);
    res[0] = to01(min[0], double(max[0]) - double(min[0]), val[0]);
    res[1] = to01(min[1], double(max[1]) - double(min[1]), val[1]);
    res[2] = to01(min[2], double(max[2]) - double(min[2]), val[2]);
    return res;
  }

  template <typename T>
  static ossia::vec3f from01(const T& slider, std::array<double, 3> val) noexcept
  {
    ossia::vec3f res;
    const auto min = getMin<ossia::vec3f>(slider);
    const auto max = getMax<ossia::vec3f>(slider);
    res[0] = from01(min[0], double(max[0]) - double(min[0]), val[0]);
    res[1] = from01(min[1], double(max[1]) - double(min[1]), val[1]);
    res[2] = from01(min[2], double(max[2]) - double(min[2]), val[2]);
    return res;
  }

  template <typename T>
  static std::array<double, 4> to01(const T& slider, ossia::vec4f val) noexcept
  {
    std::array<double, 4> res;
    const auto min = getMin<ossia::vec4f>(slider);
    const auto max = getMax<ossia::vec4f>(slider);
    res[0] = to01(min[0], double(max[0]) - double(min[0]), val[0]);
    res[1] = to01(min[1], double(max[1]) - double(min[1]), val[1]);
    res[2] = to01(min[2], double(max[2]) - double(min[2]), val[2]);
    res[3] = to01(min[3], double(max[3]) - double(min[3]), val[3]);
    return res;
  }

  template <typename T>
  static ossia::vec4f from01(const T& slider, std::array<double, 4> val) noexcept
  {
    ossia::vec4f res;
    const auto min = getMin<ossia::vec4f>(slider);
    const auto max = getMax<ossia::vec4f>(slider);
    res[0] = from01(min[0], double(max[0]) - double(min[0]), val[0]);
    res[1] = from01(min[1], double(max[1]) - double(min[1]), val[1]);
    res[2] = from01(min[2], double(max[2]) - double(min[2]), val[2]);
    res[3] = from01(min[3], double(max[3]) - double(min[3]), val[3]);
    return res;
  }

  template <typename T, std::size_t N>
  static std::array<float, N> from01(const T& slider, std::array<double, N> val) noexcept
  {
    std::array<float, N> res;
    const auto min = getMin<std::array<double, N>>(slider);
    const auto max = getMax<std::array<double, N>>(slider);
    for(std::size_t i = 0; i < N; i++)
      res[i] = from01(min[i], double(max[i]) - double(min[i]), val[i]);
    return res;
  }
};

struct LogNormalizer
{
  static double to01(double min, double range, double val) noexcept
  {
    return ossia::log_to_normalized(min, range, val);
  }

  static double from01(double min, double range, double val) noexcept
  {
    return ossia::normalized_to_log(min, range, val);
  }

  template <typename T>
  static double to01(const T& slider, double val) noexcept
  {
    auto min = getMin<double>(slider);
    auto max = getMax<double>(slider);
    if(max - min == 0)
      max = min + 1;
    return to01(min, max - min, val);
  }

  template <typename T>
  static double from01(const T& slider, double val) noexcept
  {
    auto min = getMin<double>(slider);
    auto max = getMax<double>(slider);
    if(max - min == 0)
      max = min + 1;
    return from01(min, max - min, val);
  }
};

//! A LinearNormalizer seen through an avendish mapper (halp::log_mapper,
//! halp::pow_mapper...): the position on the widget is map() of the linear
//! position of the value in its range.
template <typename Mapper>
struct MappedNormalizer
{
  static double to01(double min, double range, double val) noexcept
  {
    return Mapper::map(ossia::clamp((val - min) / range, 0., 1.));
  }

  static double from01(double min, double range, double val) noexcept
  {
    return min + Mapper::unmap(ossia::clamp(val, 0., 1.)) * range;
  }

  template <typename T>
  static double to01(const T& slider, double val) noexcept
  {
    auto min = getMin<double>(slider);
    auto max = getMax<double>(slider);
    if(max - min == 0)
      max = min + 1;
    return to01(min, max - min, val);
  }

  template <typename T>
  static double from01(const T& slider, double val) noexcept
  {
    auto min = getMin<double>(slider);
    auto max = getMax<double>(slider);
    if(max - min == 0)
      max = min + 1;
    return from01(min, max - min, val);
  }
};

template <typename Norm_T>
struct FixedNormalizer
{
  double min{};
  double max{};
  template <typename T>
  FixedNormalizer(const T& slider)
  {
    min = getMin<double>(slider);
    max = getMax<double>(slider);
    if(max - min == 0)
      max = min + 1;
  }

  constexpr double to01(double val) const noexcept
  {
    return Norm_T::to01(min, max - min, val);
  }

  constexpr double from01(double val) const noexcept
  {
    return Norm_T::from01(min, max - min, val);
  }
};

template <typename Norm_T, typename Slider_T>
struct UpdatingNormalizer
{
  const Slider_T& slider;

  UpdatingNormalizer(const Slider_T& sl)
      : slider{sl}
  {
  }

  constexpr double to01(double val) const noexcept { return Norm_T::to01(slider, val); }

  constexpr double from01(double val) const noexcept
  {
    return Norm_T::from01(slider, val);
  }
};

template <typename Control_T, typename Widget_T>
static void initWidgetProperties(Control_T& inlet, Widget_T& widget)
{
  if constexpr(requires { widget.setNoValueChangeOnMove(true); })
    widget.setNoValueChangeOnMove(inlet.noValueChangeOnMove);
  if constexpr(requires { widget.setSuffix(inlet.valueSuffix()); })
    widget.setSuffix(inlet.valueSuffix());

  if constexpr(
      std::is_base_of_v<Process::Inlet, Control_T>
      && std::is_base_of_v<QGraphicsItem, Widget_T>)
  {
    const auto update = [&inlet, &widget] {
      score::setExecutedNumber(widget, inlet.sceneFollow());
    };
    update();
    QObject::connect(&inlet, &Process::Inlet::sceneFollowChanged, &widget, update);
  }
}

template <typename Widget_T>
static void setRange(Widget_T& widget, auto&& min, auto&& max, auto&& init)
{
  widget.setRange(min, max, init);
}

static inline void setRange(QSpinBox& widget, auto&& min, auto&& max, auto&& init)
{
  widget.setRange(min, max);
}

static inline void setRange(QDoubleSpinBox& widget, auto&& min, auto&& max, auto&& init)
{
  widget.setRange(min, max);
}

template <typename T, typename Control_T, typename Widget_T>
static void bindFloatDomain(const T& slider, Control_T& inlet, Widget_T& widget)
{
  auto min = getMin<float>(slider);
  auto max = getMax<float>(slider);
  if(max - min == 0)
    max = min + 1;

  setRange(widget, min, max, getInit<float>(slider));

  if constexpr(std::is_base_of_v<Process::ControlInlet, T>)
  {
    SCORE_ASSERT(&slider == &inlet);
    QObject::connect(&inlet, &Control_T::domainChanged, &widget,
        [&slider, &inlet, &widget] {
      auto min = getMin<float>(slider);
      auto max = getMax<float>(slider);
      if(max - min == 0)
        max = min + 1;

      if constexpr(std::is_base_of_v<QAbstractSpinBox, Widget_T>)
      {
        // A value out of the range is clamped in the spin box, not in the port
        const QSignalBlocker block{widget};
        setRange(widget, min, max, getInit<float>(slider));
        widget.setValue(ossia::convert<float>(inlet.value()));
      }
      else
      {
        setRange(widget, min, max, getInit<float>(slider));
      }
    });
  }
}

template <typename T, typename Control_T, typename Widget_T>
static void bindIntDomain(const T& slider, Control_T& inlet, Widget_T& widget)
{
  auto min = getMin<int>(slider);
  auto max = getMax<int>(slider);
  if(max - min == 0)
    max = min + 1;

  setRange(widget, min, max, getInit<int>(slider));

  if constexpr(std::is_base_of_v<Process::ControlInlet, T>)
  {
    SCORE_ASSERT(&slider == &inlet);
    QObject::connect(&inlet, &Control_T::domainChanged, &widget,
        [&slider, &inlet, &widget] {
      auto min = getMin<int>(slider);
      auto max = getMax<int>(slider);
      if(max - min == 0)
        max = min + 1;

      if constexpr(std::is_base_of_v<QAbstractSpinBox, Widget_T>)
      {
        // A value out of the range is clamped in the spin box, not in the port
        const QSignalBlocker block{widget};
        setRange(widget, min, max, getInit<int>(slider));
        widget.setValue(ossia::convert<int>(inlet.value()));
      }
      else
      {
        setRange(widget, min, max, getInit<int>(slider));
      }
    });
  }
}

//! The bound of each component: they all have the same one if it is a single number
template <std::size_t N>
static std::optional<std::array<double, N>> vecBound(const ossia::value& v)
{
  std::array<double, N> res;
  if(auto f = v.target<float>())
    res.fill(*f);
  else if(auto i = v.target<int>())
    res.fill(*i);
  else if(auto vec = v.target<std::array<float, N>>())
    std::copy(vec->begin(), vec->end(), res.begin());
  else
    return std::nullopt;
  return res;
}

template <std::size_t N, typename Widget_T>
static void setVecRange(
    Widget_T& widget, const std::array<double, N>& min, const std::array<double, N>& max,
    const std::array<float, N>& init)
{
  // The integer spin boxes take doubles: a float does not hold every integer
  using Bound = std::conditional_t<
      requires { widget.setRange(min, max, min); }, double, float>;

  std::array<Bound, N> lo, hi, def;
  for(std::size_t i = 0; i < N; i++)
  {
    lo[i] = min[i];
    hi[i] = max[i];
    if(hi[i] - lo[i] == 0)
      hi[i] = lo[i] + 1;
    // A double-click goes there, the port accepts any value
    def[i] = std::max(lo[i], std::min(Bound(init[i]), hi[i]));
  }
  widget.setRange(lo, hi, def);
}

template <std::size_t N, typename Widget_T>
static void showVecValue(Widget_T& widget, const std::array<float, N>& value)
{
  if constexpr(
      std::is_same_v<Widget_T, score::QGraphicsXYSpinboxChooser>
      || std::is_same_v<Widget_T, score::QGraphicsXYZSpinboxChooser>)
    widget.setValue(LinearNormalizer::to01(widget, value));
  else
    widget.setValue(value);
}

template <std::size_t N, typename T, typename Control_T, typename Widget_T>
static void bindVecDomain(const T& slider, Control_T& inlet, Widget_T& widget)
{
  using vec = std::array<float, N>;
  auto update_range = [&widget, &inlet, &slider] {
    const auto min = vecBound<N>(ossia::get_min(inlet.domain()));
    const auto max = vecBound<N>(ossia::get_max(inlet.domain()));
    if(min && max)
      setVecRange<N>(widget, *min, *max, getInit<vec>(slider));

    // The spin boxes hold a position in the range: with another range, it is
    // another value, which an edit of one component would send for the others
    if(!widget.moving)
      showVecValue<N>(widget, ossia::convert<vec>(inlet.value()));
  };

  update_range();

  if constexpr(std::is_base_of_v<Process::ControlInlet, T>)
  {
    SCORE_ASSERT(&slider == &inlet);
    QObject::connect(&inlet, &Control_T::domainChanged, &widget, update_range);
  }
}

template <typename T, typename Control_T, typename Widget_T>
static void bindVec2Domain(const T& slider, Control_T& inlet, Widget_T& widget)
{
  bindVecDomain<2>(slider, inlet, widget);
}

template <typename T, typename Control_T, typename Widget_T>
static void bindVec3Domain(const T& slider, Control_T& inlet, Widget_T& widget)
{
  bindVecDomain<3>(slider, inlet, widget);
}
}
