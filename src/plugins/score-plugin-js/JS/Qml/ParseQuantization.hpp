#pragma once
#include <QJSValue>
#include <QRegularExpression>
#include <QString>

#include <algorithm>

namespace JS
{
//! A quantization rate, in grid points per bar as IntervalModel's and the
//! engine's: "now" -> 0, "bar" / "1 bar" -> 1, "2 bars" -> 0.5, "1/4" -> 4,
//! "3/4" -> 4/3, numbers as they are; `fallback` for anything else.
inline double parseQuantization(const QJSValue& v, double fallback)
{
  if(v.isNumber())
    return std::max(0., v.toNumber());
  if(!v.isString())
    return fallback;
  const auto s = v.toString().trimmed().toLower();
  if(s == QLatin1String("now") || s.isEmpty())
    return 0.;
  if(s == QLatin1String("bar"))
    return 1.;
  // Rates count grid points per bar, as the inspector's quantization does.
  static const QRegularExpression bars{QStringLiteral(R"(^(\d+(?:\.\d+)?)\s*bars?$)")};
  if(auto m = bars.match(s); m.hasMatch() && m.captured(1).toDouble() > 0.)
    return 1. / m.captured(1).toDouble();
  static const QRegularExpression fraction{QStringLiteral(R"(^(\d+)\s*/\s*(\d+)$)")};
  if(auto m = fraction.match(s); m.hasMatch() && m.captured(1).toInt() > 0)
    return m.captured(2).toDouble() / m.captured(1).toDouble();
  bool ok{};
  if(double d = s.toDouble(&ok); ok)
    return std::max(0., d);
  return fallback;
}
}
