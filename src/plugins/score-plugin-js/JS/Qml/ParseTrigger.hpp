#pragma once
#include <State/Expression.hpp>

#include <QJSValue>

#include <optional>

namespace JS
{
//! What launches a clip or a scene: empty for null and "", nullopt if it cannot be
//! read.
inline std::optional<State::Expression> parseTrigger(const QJSValue& v)
{
  const auto text = v.isNull() || v.isUndefined() ? QString{} : v.toString();
  return text.isEmpty() ? State::Expression{} : State::parseExpression(text);
}
inline QString triggerError(const QString& what, const QJSValue& v)
{
  return QStringLiteral("cannot parse the %1 \"%2\": expected e.g. "
                        "\"{ %device:/address% > 0.5 }\"")
      .arg(what, v.toString());
}
}
