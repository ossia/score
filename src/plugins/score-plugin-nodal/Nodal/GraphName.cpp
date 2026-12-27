#include "GraphName.hpp"

#include <Process/Process.hpp>

#include <score/tools/Metadata.hpp>

#include <ossia-qt/name_utils.hpp>

#include <Nodal/Process.hpp>

#include <algorithm>

namespace Nodal
{
//! Whether a graph has this name, or the same with a number
static bool isNamed(const QString& name, QString own)
{
  ossia::net::sanitize_name(own);
  if(!name.startsWith(own))
    return false;
  const auto rest = QStringView{name}.sliced(own.size());
  return rest.isEmpty()
         || (rest.size() > 1 && rest.front() == u'.'
             && std::ranges::all_of(
                 rest.sliced(1), [](QChar c) { return c.isDigit(); }));
}

void GraphNames::keep(const Process::ProcessModel& graph, const QString& own)
{
  if(const auto& meta = graph.metadata(); !meta.touchedName())
    m_unnamed[graph.id().val()] = {.graph = meta.getName(), .own = own};
}

void GraphNames::give(Process::ProcessModel& graph, const QString& own) const
{
  auto& meta = graph.metadata();
  const auto it = m_unnamed.find(graph.id().val());
  if(it != m_unnamed.end() && it->second.own == own)
    meta.restoreName(it->second.graph, false);
  else if(!own.isEmpty())
    meta.setName(own);
  else
    meta.restoreName(
        QStringLiteral("%1.%2")
            .arg(Metadata<PrettyName_k, Nodal::Model>::get())
            .arg(graph.id().val()),
        false);
}

QString GraphNames::own(const Process::ProcessModel& graph) const
{
  const auto& meta = graph.metadata();
  if(meta.touchedName())
    return meta.getName();
  const auto it = m_unnamed.find(graph.id().val());
  return it != m_unnamed.end() && it->second.graph == meta.getName() ? it->second.own
                                                                     : QString{};
}

QString GraphNames::loaded(const Process::ProcessModel& graph, const QString& own)
{
  const auto& meta = graph.metadata();
  if(!meta.touchedName() || (!own.isEmpty() && isNamed(meta.getName(), own)))
    return own;
  return meta.getName();
}
}
