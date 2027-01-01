#pragma once
#include <Process/Dataflow/Port.hpp>
#include <Process/Style/Signals.hpp>

#include <Clips/Launcher/Launch.hpp>

#include <Dataflow/UserPorts.hpp>

#include <score_plugin_clips_export.h>

#include <optional>
#include <utility>
#include <vector>

namespace Clips
{
class LauncherClip;
}
namespace Clips::Launcher
{
class Model;

/**
 * @brief The ports of the lanes of a launcher.
 *
 * Each lane has an outlet for each type of what its clips play. They are made by
 * the edits that bring the clips (see EditBuilder), and stay as long as the lane
 * does. They are in the order of the lanes. Without outlet, what a lane plays
 * goes to the parent of the launcher.
 *
 * It has any number of inlets, and of outlets for values, which come in each of
 * its clips. Outside, they are called like the lane, then as in the clips.
 */
class SCORE_PLUGIN_CLIPS_EXPORT LanePorts final : public Dataflow::UserPortList
{
public:
  LanePorts(Model& launcher, Process::Inlets& in, Process::Outlets& out);
  ~LanePorts() override;

  //! What leaves the clips by itself, from bottom to top in the list of outlets
  static constexpr Process::PortType types[]{
      Process::PortType::Audio, Process::PortType::Midi, Process::PortType::Texture,
      Process::PortType::Geometry};

  //! Null if there is none
  [[nodiscard]] Process::Outlet*
  find(const Id<Lane>& lane, Process::PortType type) const noexcept;
  using UserPortList::find;
  [[nodiscard]] Process::Outlets of(const Id<Lane>& lane) const;
  //! Those for what leaves the clips by itself
  [[nodiscard]] Process::Outlets forwardedBy(const Id<Lane>& lane) const;
  //! Those which come in its clips: its inlets, else its outlets
  [[nodiscard]] std::vector<Process::Port*>
  inClipsOf(const Id<Lane>& lane, bool input) const;
  [[nodiscard]] Process::Inlets inletsOf(const Id<Lane>& lane) const;
  //! The types of all its ports
  [[nodiscard]] Process::Signals signalsOf(const Id<Lane>& lane) const noexcept;
  [[nodiscard]] std::optional<Id<Lane>> laneOf(const Process::Port& port) const noexcept;

  //! For an outlet, in the first lane that lacks one, those whose clips play this
  //! type first. For an inlet, in the first lane.
  bool canAdd(bool input, Process::PortType type) const noexcept override;
  score::Command*
  makeAdd(bool input, Process::PortType type, QString name) const override;
  //! \p name: for one which comes in the clips, the one it has there
  score::Command*
  makeAdd(const Id<Lane>& lane, bool input, Process::PortType type, QString name) const;
  //! For the outlets, one for each lane and type that has none yet.
  std::vector<NewPort> newPorts(bool input) const override;
  [[nodiscard]] std::vector<NewPort> newInlets(const Id<Lane>& lane) const;
  score::Command* makeRemove(const Process::Port& port) const override;
  bool haveOwnNodes() const noexcept override { return true; }
  bool hasOutputs() const noexcept override { return true; }
  const Process::Inlet*
  output(const QObject& inside, Process::PortType type) const noexcept override;

  Process::Inlets inletsFor(const QObject& inside) const override;
  std::vector<NewPort> newInletsFor(const QObject& inside) const override;
  score::Command* makeInletFor(
      const QObject& inside, Process::PortType type, QString name) const override;
  std::vector<NewPort> newOutletsFor(const QObject& inside) const override;
  score::Command* makeOutletFor(
      const QObject& inside, Process::PortType type, QString name) const override;
  bool canAddFor(
      const QObject& inside, bool input, Process::PortType type) const noexcept override;

  std::vector<Process::Port*> counterparts(const Process::Port& port) const override;
  QByteArray saveCounterpart(const Process::Port& port) const override;
  void loadCounterpart(bool input, int position, const QByteArray& data) override;

  bool passes(const QObject& inside, Process::PortType type) const noexcept override;
  std::vector<const Process::Outlet*>
  leavingBy(const Process::Outlet& outlet) const override;

  //! For commands
  void insert(Process::Port& port, const Id<Lane>& lane);
  //! After the lanes of the launcher changed
  void sort();
  //! For a clip which comes in its lane
  void addPortsTo(const LauncherClip& clip) const;
  //! It was moved there with its content: what leaves it by itself is as the lane.
  void changedLane(const LauncherClip& clip) const;

  void write(DataStreamReader& s) const;
  void write(JSONReader& s) const;
  //! Once the launcher has its lanes
  void load(DataStreamWriter& s);
  void load(JSONWriter& s);

private:
  void inserted(Process::Port& port) override;
  void removed(Process::Port& port) override;
  //! Of the ports of a list
  [[nodiscard]] std::vector<Id<Lane>> lanes(const auto& ports) const;
  void setLanes(const auto& ports, const std::vector<Id<Lane>>& lanes);
  [[nodiscard]] std::pair<std::ptrdiff_t, std::ptrdiff_t>
  rank(const Process::Port& port) const noexcept;
  [[nodiscard]] std::optional<Id<Lane>> laneAround(const QObject& inside) const noexcept;
  void addPort(const LauncherClip& clip, const Process::Port& port, int position) const;
  //! What a port is called in the clips of its lane
  [[nodiscard]] QString insideName(const Process::Port& port, const Lane& lane) const;

  const Model& m_launcher;
  std::vector<std::pair<const Process::Port*, Id<Lane>>> m_lanes;
  //! Of the port that comes back
  std::optional<Id<Lane>> m_laneBack;
};

//! What the outlet of a lane is called when nobody named it: like the lane, with
//! its type for those which are not the first one.
[[nodiscard]] QString
outletName(const QString& lane, Process::PortType type, bool first);
//! What a port which comes in the clips of a lane is called outside of them.
[[nodiscard]] QString outerName(const QString& lane, const QString& inside);
//! The reverse
[[nodiscard]] QString nameInside(const QString& lane, const QString& outside);
}
