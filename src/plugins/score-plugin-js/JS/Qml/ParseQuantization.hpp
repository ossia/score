#pragma once
#include <ossia/math/safe_math.hpp>

#include <QJSValue>
#include <QString>
#include <QStringView>

#include <optional>

namespace JS
{
constexpr auto quantizationHelp
    = "\"now\", \"bar\", \"N bars\", \"1/4\" or a rate, 0 or more, in grid points per "
      "bar "
      "(4 for quarter notes)";

//! A quantization rate, in grid points per bar as IntervalModel's and the
//! engine's: "now" -> 0, "bar" / "1 bar" -> 1, "2 bars" -> 0.5, "1/4" -> 4,
//! "3/4" -> 4/3, numbers as they are; nothing for anything else.
inline std::optional<double> parseQuantization(const QJSValue& v)
{
  const auto rate = [](double d) -> std::optional<double> {
    if(ossia::safe_isfinite(d) && d >= 0.)
      return d;
    return std::nullopt;
  };
  if(v.isNumber())
    return rate(v.toNumber());
  if(!v.isString())
    return std::nullopt;
  const auto lower = v.toString().toLower();
  auto s = QStringView{lower}.trimmed();
  if(s == QLatin1String("now") || s.isEmpty())
    return 0.;
  if(s == QLatin1String("bar"))
    return 1.;

  bool ok{};
  if(const auto slash = s.indexOf(QLatin1Char('/')); slash >= 0)
  {
    const int num = s.first(slash).trimmed().toInt(&ok);
    const int denom = ok ? s.sliced(slash + 1).trimmed().toInt(&ok) : 0;
    if(!ok || num <= 0 || denom <= 0)
      return std::nullopt;
    return double(denom) / num;
  }
  for(const QLatin1String unit : {QLatin1String("bars"), QLatin1String("bar")})
  {
    if(!s.endsWith(unit))
      continue;
    const double bars = s.chopped(unit.size()).trimmed().toDouble(&ok);
    if(!ok || !ossia::safe_isfinite(bars) || bars <= 0.)
      return std::nullopt;
    return 1. / bars;
  }
  const double d = s.toDouble(&ok);
  return ok ? rate(d) : std::nullopt;
}
}
