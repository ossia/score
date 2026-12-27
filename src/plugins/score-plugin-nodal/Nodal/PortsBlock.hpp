#pragma once
#include <Process/Process.hpp>

#include <score/model/EntityMap.hpp>

#include <score_plugin_nodal_export.h>

namespace score
{
struct DocumentContext;
}
namespace Nodal
{
class PortsModel;

/**
 * @brief The node of the inputs, or of the outputs, among the processes of what
 * was given ports: a graph, or the content of a clip.
 *
 * It is made with the first port and goes away with the last one. Each of its
 * ports has the id, the type and the name of the port it stands for.
 */
class SCORE_PLUGIN_NODAL_EXPORT PortsBlock
{
public:
  using Processes = score::EntityMap<Process::ProcessModel, true>;

  //! \p parent: what has these processes.
  PortsBlock(
      Processes& processes, QObject& parent, bool inputs,
      const score::DocumentContext& ctx);

  //! Null without ports
  [[nodiscard]] PortsModel* node() const noexcept;
  //! Null too when it is not of the same type
  [[nodiscard]] Process::Port* find(const Process::Port& port) const noexcept;

  //! \p position: among the ports of the node.
  Process::Port* insert(
      const Process::Port& port, const QString& name, int position,
      const TimeVal& duration);
  void remove(const Process::Port& port);

  //! What remove() takes away. Empty if there is nothing.
  [[nodiscard]] QByteArray save(const Process::Port& port) const;
  //! Where it was
  void load(const QByteArray& data);

  //! Where the node goes among these processes when it is made
  [[nodiscard]] static QPointF
  place(const Processes& processes, bool inputs, const score::DocumentContext& ctx);

private:
  Processes& m_processes;
  QObject& m_parent;
  const score::DocumentContext& m_context;
  bool m_inputs{};
};

//! The one of these processes, null without one.
[[nodiscard]] SCORE_PLUGIN_NODAL_EXPORT PortsModel*
portsNode(const PortsBlock::Processes& processes, bool inputs) noexcept;
}
