#pragma once
#include <ossia/detail/math.hpp>
#include <ossia/math/safe_math.hpp>

#include <QJSValue>
#include <QJSValueIterator>
#include <QString>
#include <QStringList>

#include <cmath>
#include <initializer_list>
#include <limits>
#include <optional>

namespace JS
{
//! What is wrong with the options of a call, or nothing: they are an object
//! holding only `keys`.
inline QString
optionsError(const QJSValue& options, std::initializer_list<const char*> keys)
{
  if(options.isUndefined() || options.isNull())
    return {};
  QStringList names;
  names.reserve(keys.size());
  for(auto k : keys)
    names.push_back(QLatin1String(k));
  if(!options.isObject() || options.isQObject() || options.isArray()
     || options.isCallable())
    return QStringLiteral("the options are an object with %1")
        .arg(names.join(QStringLiteral(", ")));
  QJSValueIterator it{options};
  while(it.next())
    if(!names.contains(it.name()))
      return QStringLiteral("unknown option %1; the options are %2")
          .arg(it.name(), names.join(QStringLiteral(", ")));
  return {};
}

inline bool hasOption(const QJSValue& options, const char* key)
{
  if(!options.isObject())
    return false;
  const auto v = options.property(QLatin1String(key));
  return !v.isUndefined() && !v.isNull();
}

//! Nothing for what is not a finite number.
inline std::optional<double> finiteNumber(const QJSValue& v)
{
  if(v.isNumber())
    if(const double d = v.toNumber(); ossia::safe_isfinite(d))
      return d;
  return std::nullopt;
}

//! Nothing for what is not a whole number that an int holds: QJSValue::toInt
//! gives 0 for NaN, drops the fraction, and wraps.
inline std::optional<int> wholeNumber(const QJSValue& v)
{
  const auto d = finiteNumber(v);
  if(!d || *d < std::numeric_limits<int>::min() || *d > std::numeric_limits<int>::max()
     || *d != std::trunc(*d))
    return std::nullopt;
  return int(*d);
}

//! The place in `list` that a number names, or -1.
inline int placeIn(const QJSValue& v, const auto& list)
{
  const int i = wholeNumber(v).value_or(-1);
  return ossia::valid_index(i, list) ? i : -1;
}
}
