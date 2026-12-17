#include "Commands.hpp"

#include <score/document/DocumentContext.hpp>
namespace Dataset
{
SetStorage::SetStorage(const ProcessModel& p, StorageMode s)
    : m_path{p}
    , m_old{p.storage()}
    , m_new{s}
{
  if(m_old == StorageMode::Embedded && m_new != m_old)
    m_embedded = p.table();
}

SetStorage::~SetStorage() = default;

void SetStorage::undo(const score::DocumentContext& ctx) const
{
  auto& p = m_path.find(ctx);
  p.setStorage(m_old);
  if(m_embedded && p.table() != m_embedded)
    p.setTable(m_embedded);
}

void SetStorage::redo(const score::DocumentContext& ctx) const
{
  m_path.find(ctx).setStorage(m_new);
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
}
