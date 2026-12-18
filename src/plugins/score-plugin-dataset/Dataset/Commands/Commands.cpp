#include "Commands.hpp"

#include <score/document/DocumentContext.hpp>
#include <State/ValueSerialization.hpp>

#include <cstring>

namespace Dataset
{
SetStorage::SetStorage(const ProcessModel& p, StorageMode s)
    : m_path{p}
    , m_old{p.storage()}
    , m_new{s}
{
  // The table embedded on one side: kept by the other. None yet when a file
  // being read is embedded (a drop): the table read is.
  if(m_new != m_old && !p.stream())
    m_embedded = p.table();
}

SetStorage::~SetStorage() = default;

void SetStorage::undo(const score::DocumentContext& ctx) const
{
  auto& p = m_path.find(ctx);
  p.setStorage(m_old);
  if(m_old == StorageMode::Embedded && m_embedded && p.table() != m_embedded)
    p.setTable(m_embedded);
}

void SetStorage::redo(const score::DocumentContext& ctx) const
{
  auto& p = m_path.find(ctx);
  p.setStorage(m_new);
  if(m_new == StorageMode::Embedded && m_embedded && p.table() != m_embedded)
    p.setTable(m_embedded);
}

void SetStorage::serializeImpl(DataStreamInput& s) const
{
  QByteArray table;
  if(m_embedded)
  {
    DataStreamReader r{&table};
    serializeTable(r, *m_embedded);
  }
  s << m_path << int8_t(m_old) << int8_t(m_new) << table;
}

void SetStorage::deserializeImpl(DataStreamOutput& s)
{
  int8_t o{}, n{};
  QByteArray table;
  s >> m_path >> o >> n >> table;
  m_old = o == 1 ? StorageMode::Embedded : StorageMode::Reference;
  m_new = n == 1 ? StorageMode::Embedded : StorageMode::Reference;
  m_embedded.reset();
  if(!table.isEmpty())
  {
    DataStreamWriter w{table};
    m_embedded = deserializeTable(w);
  }
}

EditCell::EditCell(const ProcessModel& p, int64_t row, int column, Cell value)
    : m_path{p}
    , m_row{row}
    , m_column{column}
    , m_new{std::move(value)}
{
  if(const auto& t = p.table())
    m_old = cellOf(*t, row, column);
}

EditCell::~EditCell() = default;

void EditCell::undo(const score::DocumentContext& ctx) const
{
  apply(m_old, ctx);
}

void EditCell::redo(const score::DocumentContext& ctx) const
{
  apply(m_new, ctx);
}

void EditCell::apply(const Cell& c, const score::DocumentContext& ctx) const
{
  auto& p = m_path.find(ctx);
  if(const auto& t = p.table())
    if(auto next = withCell(*t, m_row, m_column, c))
      p.setTable(std::move(next));
}

namespace
{
void writeCell(DataStreamInput& s, const Cell& c)
{
  s << QByteArray(
      reinterpret_cast<const char*>(c.floats.data()), qsizetype(c.floats.size() * sizeof(float)));
  s << c.value;
}

void readCell(DataStreamOutput& s, Cell& c)
{
  QByteArray floats;
  s >> floats;
  c.floats.resize(floats.size() / sizeof(float));
  if(!c.floats.empty())
    std::memcpy(c.floats.data(), floats.constData(), c.floats.size() * sizeof(float));
  s >> c.value;
}
}

void EditCell::serializeImpl(DataStreamInput& s) const
{
  s << m_path << m_row << m_column;
  writeCell(s, m_old);
  writeCell(s, m_new);
}

void EditCell::deserializeImpl(DataStreamOutput& s)
{
  s >> m_path >> m_row >> m_column;
  readCell(s, m_old);
  readCell(s, m_new);
}
}
