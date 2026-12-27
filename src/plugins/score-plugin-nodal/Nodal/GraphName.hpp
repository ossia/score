#pragma once
#include <ossia/detail/hash_map.hpp>

#include <QString>

#include <cstdint>

namespace Process
{
class ProcessModel;
}
namespace Nodal
{
/**
 * The name that a pad or a lane was given is that of its graph as well, and the other way
 * round, wherever it is typed.
 *
 * A graph that nobody named keeps the name that it has: it is in the addresses of what is
 * inside. What is seen then is the name of its pad or lane, see ProcessHost::childName.
 * The graph of a second one with the same name has a number after it, as any object that
 * has the name of a sibling.
 */
class GraphNames
{
public:
  //! \p own: the name of the pad or lane, empty when it has none. For all of them, once
  //! they and their graphs agree.
  void keep(const Process::ProcessModel& graph, const QString& own);

  //! The pad or lane has another name
  void give(Process::ProcessModel& graph, const QString& own) const;
  //! The graph has another name: that of its pad or lane from now on
  [[nodiscard]] QString own(const Process::ProcessModel& graph) const;

  //! As they were saved: one can have a name that the other has not
  [[nodiscard]] static QString
  loaded(const Process::ProcessModel& graph, const QString& own);

private:
  //! Of a graph that nobody named: undoing gives them back
  struct Unnamed
  {
    QString graph;
    QString own;
  };
  ossia::hash_map<int32_t, Unnamed> m_unnamed;
};
}
