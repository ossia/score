#pragma once
#include <ossia/math/safe_math.hpp>

#include <QJSValue>
#include <QString>

namespace JS
{
//! A quantization rate, in grid points per bar as IntervalModel's and the
//! engine's: "now" -> 0, "bar" / "1 bar" -> 1, "2 bars" -> 0.5, "1/4" -> 4,
//! "3/4" -> 4/3, numbers as they are; `fallback` for anything else, negative
//! and not finite rates included.
inline double parseQuantization(const QJSValue& v, double fallback)
{
  const auto checked = [fallback](double rate) {
    return ossia::safe_isfinite(rate) && rate >= 0. ? rate : fallback;
  };
  if(v.isNumber())
    return checked(v.toNumber());
  if(!v.isString())
    return fallback;
  const QString s = v.toString().trimmed().toLower();
  if(s == QLatin1String("now") || s.isEmpty())
    return 0.;
  if(s == QLatin1String("bar"))
    return 1.;

  bool ok{};
  for(const auto unit : {QLatin1String("bars"), QLatin1String("bar")})
  {
    if(!s.endsWith(unit))
      continue;
    const double bars = s.chopped(unit.size()).trimmed().toDouble(&ok);
    return ok && ossia::safe_isfinite(bars) && bars > 0. ? checked(1. / bars) : fallback;
  }
  if(const auto slash = s.indexOf(QLatin1Char('/')); slash >= 0)
  {
    const auto num = s.left(slash).trimmed().toUInt(&ok);
    if(!ok || num == 0)
      return fallback;
    const auto den = s.mid(slash + 1).trimmed().toUInt(&ok);
    return ok && den > 0 ? double(den) / double(num) : fallback;
  }
  const double rate = s.toDouble(&ok);
  return ok ? checked(rate) : fallback;
}
}
