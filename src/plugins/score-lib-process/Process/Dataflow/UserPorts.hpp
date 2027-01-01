#pragma once
#include <Process/Dataflow/PortType.hpp>

#include <score/model/Identifier.hpp>

#include <QString>

#include <score_lib_process_export.h>

#include <functional>
#include <vector>

class QObject;
namespace score
{
class Command;
struct DocumentContext;
}
namespace Process
{
class Outlet;
class Port;

/**
 * @brief The ports that the user gives to a process, besides those it has by
 * itself: ProcessModel::userPorts().
 */
class SCORE_LIB_PROCESS_EXPORT UserPorts
{
public:
  virtual ~UserPorts();

  virtual bool canAdd(bool input, PortType type) const noexcept = 0;
  virtual bool contains(const Port& port) const noexcept = 0;

  //! Whether the outlets are those of other nodes than the one of the process,
  //! made by its component. What they propagate then goes through the node of
  //! the process, whose audio always goes to the parent.
  virtual bool haveOwnNodes() const noexcept { return false; }
  //! Whether they are all for what is forwarded through the node of the process:
  //! its audio goes to the parent all the same without an outlet for it.
  virtual bool outletsForward() const noexcept { return false; }
  //! Whether the inlets are those of another node.
  virtual bool inletsHaveOwnNode() const noexcept { return false; }

  struct NewPort
  {
    QString text;
    //! As makeAdd.
    std::function<score::Command*()> make;
  };
  //! What a menu offers to add: the types of ports, or more when a port of a type
  //! can be for several things.
  virtual std::vector<NewPort> newPorts(bool input) const;

  //! Whether what is in the process leaves it by cables to a node of its outputs.
  virtual bool hasOutputs() const noexcept { return false; }
  //! Propagate for an outlet of a process that is directly in this one. False when it
  //! has no node of its outputs to cable it to.
  virtual bool setPropagates(
      const Outlet& inside, bool propagates, const score::DocumentContext& ctx) const;

  //! For the user, why a port it contains cannot be removed; empty when it can.
  virtual QString whyKept(const Port& port) const;

  //! Commands, for the caller to push. Null when it cannot be done.
  //! @{
  virtual score::Command* makeAdd(bool input, PortType type, QString name) const = 0;
  virtual score::Command* makeRemove(const Port& port) const = 0;
  virtual score::Command* makeRename(const Port& port, const QString& name) const = 0;
  //! @}
};

//! "Audio", "MIDI", "Value", "Texture", "Geometry"
SCORE_LIB_PROCESS_EXPORT QString portTypeKey(PortType type);

/**
 * @brief A port of any type, without knowing the plug-in that has it.
 *
 * Null when the application has no such type of port (textures and geometries
 * without the gfx plug-in).
 */
SCORE_LIB_PROCESS_EXPORT Port* makePort(
    bool input, PortType type, const QString& name, Id<Port> id, QObject* parent);
}
