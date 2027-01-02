#include "Cable.hpp"

#include <Process/Dataflow/Port.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/path/PathSerialization.hpp>

#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Process::Cable)
namespace Process
{

Cable::~Cable() { }

Cable::Cable(Id<Cable> c, QObject* parent)
    : IdentifiedObject{c, Metadata<ObjectKey_k, Process::Cable>::get(), parent}
    , m_type{CableType::ImmediateGlutton}
{
}

Cable::Cable(Id<Cable> c, const CableData& data, QObject* parent)
    : IdentifiedObject{c, Metadata<ObjectKey_k, Process::Cable>::get(), parent}
{
  m_type = data.type;
  m_order = data.order;
  m_enabled = data.enabled;
  m_source = data.source;
  m_sink = data.sink;
  m_source.unsafePath().resetCache();
  m_sink.unsafePath().resetCache();
}

void Cable::update(const CableData& data)
{
  m_type = data.type;
  m_order = data.order;
  m_enabled = data.enabled;
  m_source = data.source;
  m_sink = data.sink;
  m_source.unsafePath().resetCache();
  m_sink.unsafePath().resetCache();
}

CableData Cable::toCableData() const
{
  CableData c;
  c.type = m_type;
  c.order = m_order;
  c.enabled = m_enabled;
  c.source = m_source;
  c.sink = m_sink;

  return c;
}

bool operator==(const CableData& lhs, const CableData& rhs)
{
  return lhs.type == rhs.type && lhs.order == rhs.order && lhs.enabled == rhs.enabled
         && lhs.source == rhs.source && lhs.sink == rhs.sink;
}

CableType Cable::type() const
{
  return m_type;
}

Path<Process::Outlet> Cable::source() const
{
  return m_source;
}

Path<Process::Inlet> Cable::sink() const
{
  return m_sink;
}

void Cable::setType(CableType type)
{
  if(m_type == type)
    return;

  m_type = type;
  typeChanged(m_type);
}

void Cable::setOrder(int order)
{
  if(m_order == order)
    return;

  m_order = order;
  orderChanged(m_order);
}

void Cable::setEnabled(bool enabled)
{
  if(m_enabled == enabled)
    return;

  m_enabled = enabled;
  enabledChanged(m_enabled);
  notifySwitched();
}

void Cable::notifySwitched() const
{
  const auto doc = score::IDocument::try_documentFromObject(*this);
  if(!doc)
    return;
  if(auto source = m_source.try_find(doc->context()))
    source->cableSwitched();
  if(auto sink = m_sink.try_find(doc->context()))
    sink->cableSwitched();
}

void Cable::resetCache() const noexcept
{
  IdentifiedObject::resetCache();
  m_source.unsafePath().resetCache();
  m_sink.unsafePath().resetCache();
}
}
template <>
SCORE_LIB_PROCESS_EXPORT void
DataStreamReader::read(const Process::CableData& p)
{
  m_stream << p.type << p.order << p.enabled << p.source << p.sink << p.place.document
           << p.place.source << p.place.sink;
  insertDelimiter();
}
template <>
SCORE_LIB_PROCESS_EXPORT void
DataStreamWriter::write(Process::CableData& p)
{
  m_stream >> p.type >> p.order >> p.enabled >> p.source >> p.sink >> p.place.document
      >> p.place.source >> p.place.sink;
  checkDelimiter();
}

template <>
SCORE_LIB_PROCESS_EXPORT void
JSONReader::read(const Process::CableData& p)
{
  stream.StartObject();
  obj["Type"] = (int)p.type;
  obj["Source"] = p.source;
  obj["Sink"] = p.sink;
  if(p.order != 0)
    obj["Order"] = p.order;
  if(!p.enabled)
    obj["Enabled"] = false;
  stream.EndObject();
}
template <>
SCORE_LIB_PROCESS_EXPORT void
JSONWriter::write(Process::CableData& p)
{
  p.type = (Process::CableType)obj["Type"].toInt();
  p.source <<= obj["Source"];
  p.sink <<= obj["Sink"];
  if(auto it = obj.tryGet("Order"))
    p.order = it->toInt();
  if(auto it = obj.tryGet("Enabled"))
    p.enabled = it->toBool();
}

template <>
SCORE_LIB_PROCESS_EXPORT void
DataStreamReader::read(const Process::Cable& p)
{
  m_stream << p.toCableData();
}
template <>
SCORE_LIB_PROCESS_EXPORT void DataStreamWriter::write(Process::Cable& p)
{
  Process::CableData cd;
  m_stream >> cd;
  p.update(cd);
}
template <>
SCORE_LIB_PROCESS_EXPORT void JSONReader::read(const Process::Cable& p)
{
  obj["Type"] = (int)p.m_type;
  obj["Source"] = p.m_source;
  obj["Sink"] = p.m_sink;
  if(p.m_order != 0)
    obj["Order"] = p.m_order;
  if(!p.m_enabled)
    obj["Enabled"] = false;
}
template <>
SCORE_LIB_PROCESS_EXPORT void JSONWriter::write(Process::Cable& p)
{
  p.m_type = (Process::CableType)obj["Type"].toInt();
  p.m_source <<= obj["Source"];
  p.m_sink <<= obj["Sink"];
  if(auto it = obj.tryGet("Order"))
    p.m_order = it->toInt();
  if(auto it = obj.tryGet("Enabled"))
    p.m_enabled = it->toBool();
  p.m_source.unsafePath().resetCache();
  p.m_sink.unsafePath().resetCache();
}
