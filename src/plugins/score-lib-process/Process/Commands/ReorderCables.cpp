#include <Process/Commands/ReorderCables.hpp>
#include <Process/Dataflow/Port.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/model/path/PathSerialization.hpp>

#include <ossia/detail/algorithms.hpp>

namespace Process
{
std::vector<Cable*> orderedCables(const Inlet& inlet, const score::DocumentContext& ctx)
{
  std::vector<Cable*> res;
  res.reserve(inlet.cables().size());
  for(const auto& path : inlet.cables())
    if(auto cable = path.try_find(ctx))
      res.push_back(cable);
  std::stable_sort(res.begin(), res.end(), [](const Cable* a, const Cable* b) {
    return a->order() < b->order();
  });
  return res;
}

ReorderCables::ReorderCables(
    const Inlet& inlet, const std::vector<Cable*>& bottomToTop,
    const score::DocumentContext& ctx)
{
  const auto current = orderedCables(inlet, ctx);
  m_cables.reserve(current.size());
  m_old.reserve(current.size());
  auto add = [this](const Cable& c) {
    m_cables.emplace_back(c);
    m_old.push_back(c.order());
  };
  for(auto c : current)
    if(!ossia::contains(bottomToTop, c))
      add(*c);
  for(auto c : bottomToTop)
    if(ossia::contains(current, c) && !ossia::contains(m_cables, Path<Cable>{*c}))
      add(*c);
}

void ReorderCables::undo(const score::DocumentContext& ctx) const
{
  for(std::size_t i = 0; i < m_cables.size(); i++)
    m_cables[i].find(ctx).setOrder(m_old[i]);
}

void ReorderCables::redo(const score::DocumentContext& ctx) const
{
  const int n = int(m_cables.size());
  for(int i = 0; i < n; i++)
    m_cables[i].find(ctx).setOrder(i - n);
}

void ReorderCables::serializeImpl(DataStreamInput& s) const
{
  s << m_cables << m_old;
}

void ReorderCables::deserializeImpl(DataStreamOutput& s)
{
  s >> m_cables >> m_old;
}
}
