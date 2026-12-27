#pragma once
#include <State/Address.hpp>

#include <Process/Dataflow/CableData.hpp>

#include <score/model/IdentifiedObject.hpp>
#include <score/model/path/Path.hpp>
#include <score/selection/Selectable.hpp>

#include <score_lib_process_export.h>

#include <verdigris>

namespace ossia
{
class graph_node;
struct outlet;
struct inlet;
struct graph_edge;
using node_ptr = std::shared_ptr<graph_node>;
using outlet_ptr = outlet*;
using inlet_ptr = inlet*;
using edge_ptr = std::shared_ptr<graph_edge>;
}
namespace Dataflow
{
class DocumentPlugin;
}
namespace Process
{
class Node;
class Port;
class Outlet;
class Inlet;
class Cable;

class SCORE_LIB_PROCESS_EXPORT Cable final : public IdentifiedObject<Cable>
{
  W_OBJECT(Cable)
  SCORE_SERIALIZE_FRIENDS

public:
  Selectable selection{this};
  Cable() = delete;
  ~Cable();
  Cable(const Cable&) = delete;
  Cable(Id<Cable> c, QObject* parent);

  template <typename T>
  Cable(T&& vis, QObject* parent)
      : IdentifiedObject{vis, parent}
  {
    vis.writeTo(*this);
  }
  Cable(Id<Cable> c, const CableData& data, QObject* parent);

  void update(const CableData&);

  CableData toCableData() const;

  CableType type() const;
  Path<Process::Outlet> source() const;
  Path<Process::Inlet> sink() const;

  void setType(CableType type);

  //! Where the cable stands among those of its sink, from the lowest to the
  //! highest: textures are drawn, and geometries merged, from bottom to top,
  //! and the lowest goes first for MIDI messages and values of the same date.
  //! 0 when it was never set: above those the user ordered, which are
  //! negative.
  int order() const noexcept { return m_order; }
  void setOrder(int order);

  //! Off, it is kept but carries nothing: for its two ports, it is as if it was
  //! not there.
  bool enabled() const noexcept { return m_enabled; }
  void setEnabled(bool enabled);
  //! Tells the ports, see Port::cableSwitched.
  void notifySwitched() const;
  void resetCache() const noexcept override;

public:
  void typeChanged(CableType type) E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, typeChanged, type)
  void orderChanged(int order) E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, orderChanged, order)
  void enabledChanged(bool enabled)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, enabledChanged, enabled)

private:
  CableType m_type{};
  int m_order{};
  bool m_enabled{true};
  Path<Process::Outlet> m_source;
  Path<Process::Inlet> m_sink;

  W_PROPERTY(Path<Process::Inlet>, sink READ sink)

  W_PROPERTY(Path<Process::Outlet>, source READ source)

  W_PROPERTY(CableType, type READ type WRITE setType NOTIFY typeChanged)

  W_PROPERTY(int, order READ order WRITE setOrder NOTIFY orderChanged)

public:
  PROPERTY(bool, enabled W_READ enabled W_WRITE setEnabled W_NOTIFY enabledChanged)
};
}

DEFAULT_MODEL_METADATA(Process::Cable, "Cable")

W_REGISTER_ARGTYPE(Id<Process::Cable>)
W_REGISTER_ARGTYPE(Process::CableType)
