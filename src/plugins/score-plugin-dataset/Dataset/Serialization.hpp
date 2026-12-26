#pragma once
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <Dataset/Model.hpp>
#include <Dataset/Reader.hpp>
#include <Dataset/Table.hpp>

#include <score_plugin_dataset_export.h>

namespace Dataset
{
//! Tables under this many cells are written as JSON arrays, which stay
//! readable and diffable; larger ones as base64 of the little-endian blocks.
constexpr int64_t jsonArrayCellLimit = 4096;

//! Writes the table as a JSON object.
SCORE_PLUGIN_DATASET_EXPORT
void serializeTable(JSONReader& r, const Table& t);
//! nullptr when the object does not describe a consistent table.
SCORE_PLUGIN_DATASET_EXPORT
std::shared_ptr<Table> deserializeTable(const rapidjson::Value& v);

SCORE_PLUGIN_DATASET_EXPORT
void serializeTable(DataStreamReader& r, const Table& t);
SCORE_PLUGIN_DATASET_EXPORT
std::shared_ptr<Table> deserializeTable(DataStreamWriter& w);
}

template <>
SCORE_PLUGIN_DATASET_EXPORT void DataStreamReader::read(const Dataset::Recipe& r);
template <>
SCORE_PLUGIN_DATASET_EXPORT void DataStreamWriter::write(Dataset::Recipe& r);
template <>
SCORE_PLUGIN_DATASET_EXPORT void JSONReader::read(const Dataset::Recipe& r);
template <>
SCORE_PLUGIN_DATASET_EXPORT void JSONWriter::write(Dataset::Recipe& r);

template <>
SCORE_PLUGIN_DATASET_EXPORT void DataStreamReader::read(const Dataset::RowRange& r);
template <>
SCORE_PLUGIN_DATASET_EXPORT void DataStreamWriter::write(Dataset::RowRange& r);

template <>
SCORE_PLUGIN_DATASET_EXPORT void DataStreamReader::read(const Dataset::TimeScale& s);
template <>
SCORE_PLUGIN_DATASET_EXPORT void DataStreamWriter::write(Dataset::TimeScale& s);
template <>
SCORE_PLUGIN_DATASET_EXPORT void JSONReader::read(const Dataset::TimeScale& s);
template <>
SCORE_PLUGIN_DATASET_EXPORT void JSONWriter::write(Dataset::TimeScale& s);

namespace Dataset
{
//! The GPU outputs as a JSON array
SCORE_PLUGIN_DATASET_EXPORT
void writeGpuOutputs(JSONReader& r, const GpuOutputs& outs);
//! Normalised (normalizeGpuOutputs); empty when @p v is not an array
SCORE_PLUGIN_DATASET_EXPORT
GpuOutputs readGpuOutputs(const rapidjson::Value& v);
}
