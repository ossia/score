#pragma once
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/UserPorts.hpp>

#include <ossia/detail/json.hpp>

#include <score_plugin_scenario_export.h>

#include <vector>

namespace Process
{
class ProcessModel;
}
class DataStreamReader;
class DataStreamWriter;
class JSONReader;
class JSONWriter;
namespace Dataflow
{
/**
 * @brief The ports added by the user to a process of this plug-in or of one
 * that depends on it.
 *
 * They come after the process's own ports. A saved process only mentions them
 * when it has some.
 */
class SCORE_PLUGIN_SCENARIO_EXPORT UserPortList : public Process::UserPorts
{
public:
  //! \p in and \p out are those of the process.
  UserPortList(
      Process::ProcessModel& proc, Process::Inlets& in, Process::Outlets& out);
  ~UserPortList() override;

  const Process::Inlets& inlets() const noexcept { return m_inlets; }
  const Process::Outlets& outlets() const noexcept { return m_outlets; }
  bool empty() const noexcept { return m_inlets.empty() && m_outlets.empty(); }

  bool canAdd(bool input, Process::PortType type) const noexcept override;
  bool contains(const Process::Port& port) const noexcept override;
  score::Command*
  makeAdd(bool input, Process::PortType type, QString name) const override;
  score::Command* makeRemove(const Process::Port& port) const override;
  score::Command*
  makeRename(const Process::Port& port, const QString& name) const override;

  //! The port that hands over inside of the process what this one receives, or
  //! the reverse; null without one.
  virtual Process::Port* counterpart(const Process::Port& port) const noexcept;
  //! All of them, when several things inside of the process each have one.
  virtual std::vector<Process::Port*> counterparts(const Process::Port& port) const;

  //! The inlets that \p inside, which is in the process, can hear, and new ones
  //! for it: some processes have different ones for each of their parts.
  //! @{
  virtual Process::Inlets inletsFor(const QObject& inside) const;
  virtual std::vector<NewPort> newInletsFor(const QObject& inside) const;
  virtual score::Command*
  makeInletFor(const QObject& inside, Process::PortType type, QString name) const;
  //! @}
  //! The same for the outlets it can send to
  //! @{
  virtual std::vector<NewPort> newOutletsFor(const QObject& inside) const;
  virtual score::Command*
  makeOutletFor(const QObject& inside, Process::PortType type, QString name) const;
  //! @}
  virtual bool canAddFor(
      const QObject& inside, bool input, Process::PortType type) const noexcept;

  //! For a process that has outputs, see hasOutputs(): the port of this
  //! type that \p inside, which is directly there, is cabled to to leave; null until it
  //! is made.
  //! @{
  virtual const Process::Inlet*
  output(const QObject& inside, Process::PortType type) const noexcept;
  //! What makes it, a command to submit before asking again; null once it is there.
  virtual score::Command*
  makeOutput(const QObject& inside, Process::PortType type) const;
  //! @}
  //! In the node of the inputs or of the outputs, the port for the audio that the process
  //! has by itself. What shows it, null when it is there and for a process without one.
  virtual score::Command* makeOwnPortInside(bool input) const { return nullptr; }
  //! For commands
  virtual void setOwnPortInside(bool input, bool there) { }
  bool setPropagates(
      const Process::Outlet& inside, bool propagates,
      const score::DocumentContext& ctx) const override;

  //! Whether what \p inside, somewhere in the process, propagates goes on to
  //! the parent of the process.
  virtual bool passes(const QObject& inside, Process::PortType type) const noexcept;
  //! The outlets inside of the process whose output leaves by \p outlet
  virtual std::vector<const Process::Outlet*>
  leavingBy(const Process::Outlet& outlet) const;

  //! What comes back inside of the process when \p port, removed, comes back.
  //! @{
  virtual QByteArray saveCounterpart(const Process::Port& port) const;
  virtual void
  loadCounterpart(bool input, int position, const QByteArray& data);
  //! @}

  //! The ports with these ids have a meaning for the process, whatever name the
  //! user gives them. newId() leaves them out.
  static constexpr int32_t firstReservedId = 1 << 16;
  Id<Process::Port> newId() const noexcept;
  int position(const Process::Port& port) const noexcept;
  Process::Port* find(bool input, const Id<Process::Port>& id) const noexcept;

  //! For commands. The process says that its ports changed.
  //! @{
  void insert(Process::Port& port, int position);
  void remove(Process::Port& port);
  //! @}

  void write(DataStreamReader& s) const;
  void write(JSONReader& s) const;
  void load(DataStreamWriter& s);
  void load(JSONWriter& s);
  //! After load(), once the process has its own ports: puts them after these.
  void attach();

  //! Those under "Ports" in the preset of a process, in place of the ones there
  //! are: whatever is cabled to these was removed if they are not the same.
  //! @{
  bool sameAsPreset(const rapidjson::Value& preset) const;
  void replaceFromPreset(const rapidjson::Value& preset);
  //! @}

protected:
  //! After the port is in the list, before the process says so.
  virtual void inserted(Process::Port& port);
  virtual void removed(Process::Port& port);
  //! No longer in the list, but not deleted
  void take(Process::Port& port);
  //! The same ones in another order
  void arrange(Process::Inlets inlets);
  void arrange(Process::Outlets outlets);

  Process::ProcessModel& m_process;

private:
  Process::Inlets& m_allInlets;
  Process::Outlets& m_allOutlets;
  Process::Inlets m_inlets;
  Process::Outlets m_outlets;
};

//! At most one outlet for each of MIDI, textures and geometries: what is
//! propagated inside of the process leaves there.
class SCORE_PLUGIN_SCENARIO_EXPORT ForwardedOutlets : public UserPortList
{
public:
  using UserPortList::UserPortList;
  ~ForwardedOutlets() override;
  bool canAdd(bool input, Process::PortType type) const noexcept override;
  std::vector<const Process::Outlet*>
  leavingBy(const Process::Outlet& outlet) const override;
};

//! The outlets of this type, at any depth, whose output leaves \p content.
SCORE_PLUGIN_SCENARIO_EXPORT std::vector<const Process::Outlet*>
outletsLeaving(const QObject& content, Process::PortType type);
}
