#include "Commands.hpp"

#include <Process/Dataflow/Port.hpp>

#include <score/model/path/PathSerialization.hpp>
#include <score/serialization/DataStreamVisitor.hpp>

#include <ossia/network/value/value_conversion.hpp>

namespace Gfx
{
namespace
{
// The camera controls among the inlets of the viewer
constexpr int yaw_inlet = 3;
constexpr int count = 4;

Process::ControlInlet* control(const GeometryViewer::Model& viewer, int i)
{
  const auto& inlets = viewer.inlets();
  const std::size_t k = yaw_inlet + i;
  return k < inlets.size() ? qobject_cast<Process::ControlInlet*>(inlets[k]) : nullptr;
}

std::array<ossia::value, 4> values(const SetGeometryViewerOrbit::View& v)
{
  return {v.yaw, v.pitch, v.zoom, v.centre};
}
}

SetGeometryViewerOrbit::View
SetGeometryViewerOrbit::current(const GeometryViewer::Model& viewer)
{
  View v;
  if(auto* c = control(viewer, 0))
    v.yaw = ossia::convert<float>(c->value());
  if(auto* c = control(viewer, 1))
    v.pitch = ossia::convert<float>(c->value());
  if(auto* c = control(viewer, 2))
    v.zoom = ossia::convert<float>(c->value());
  if(auto* c = control(viewer, 3))
    v.centre = ossia::convert<ossia::vec3f>(c->value());
  return v;
}

SetGeometryViewerOrbit::SetGeometryViewerOrbit(
    const GeometryViewer::Model& viewer, View view)
    : m_path{viewer}
    , m_new{values(view)}
{
  for(int i = 0; i < count; i++)
    if(auto* c = control(viewer, i))
      m_old[i] = c->value();
}

SetGeometryViewerOrbit::~SetGeometryViewerOrbit() = default;

void SetGeometryViewerOrbit::apply(
    const score::DocumentContext& ctx, const Values& vals) const
{
  auto* viewer = m_path.try_find(ctx);
  if(!viewer)
    return;
  for(int i = 0; i < count; i++)
    if(auto* c = control(*viewer, i); c && vals[i].valid())
      c->setValue(vals[i]);
}

void SetGeometryViewerOrbit::undo(const score::DocumentContext& ctx) const
{
  apply(ctx, m_old);
}

void SetGeometryViewerOrbit::redo(const score::DocumentContext& ctx) const
{
  apply(ctx, m_new);
}

void SetGeometryViewerOrbit::update(const GeometryViewer::Model&, View view)
{
  m_new = values(view);
}

void SetGeometryViewerOrbit::serializeImpl(DataStreamInput& stream) const
{
  stream << m_path;
  for(int i = 0; i < count; i++)
    stream << m_old[i] << m_new[i];
}

void SetGeometryViewerOrbit::deserializeImpl(DataStreamOutput& stream)
{
  stream >> m_path;
  for(int i = 0; i < count; i++)
    stream >> m_old[i] >> m_new[i];
}
}
