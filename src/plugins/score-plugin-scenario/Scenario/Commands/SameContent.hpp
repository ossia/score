#pragma once
#include <score/model/ModelMetadata.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <QByteArray>

#include <score_plugin_scenario_export.h>

namespace Scenario
{
//! The JSON of an object without how it is shown: zoom, racks, sizes...
//! Two that are the same here play the same.
SCORE_PLUGIN_SCENARIO_EXPORT
QByteArray playedContent(const rapidjson::Value& saved);

template <typename T>
[[nodiscard]] QByteArray playedContent(const T& object)
  requires(!std::is_base_of_v<rapidjson::Value, T>)
{
  JSONReader r;
  r.readFrom(object);
  return playedContent(readJson(r.toByteArray()));
}

SCORE_PLUGIN_SCENARIO_EXPORT
void copyMetadata(score::ModelMetadata& to, const score::ModelMetadata& from);
}
