#pragma once
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/UserPorts.hpp>

#include <QObject>

#include <score/model/Identifier.hpp>
#include <score/serialization/DataStreamVisitor.hpp>

#include <Nodal/PortsBlock.hpp>

#include <score_plugin_clips_export.h>

#include <utility>
#include <vector>

class QMenu;
namespace Dataflow
{
class UserPortList;
}
namespace Clips
{
class ClipModel;

//! What leaves the clips by itself, from bottom to top in the list of outlets
inline constexpr Process::PortType clipOutputTypes[]{
      Process::PortType::Audio, Process::PortType::Midi, Process::PortType::Texture,
      Process::PortType::Geometry};

/**
 * What comes in the inlets that the user gave to a track, or to the lane of a
 * launcher, is in each of their clips: the node of the inputs of the content has
 * ports with the same ids. The outlets for values are the same, in the node of
 * the outputs.
 *
 * The other types leave the clips by propagation, and what is cabled to their port
 * in the outputs as well. There is one for each type, with an id of its own: it is
 * the same in a clip wherever it goes.
 */
[[nodiscard]] Nodal::PortsBlock
portsOf(const ClipModel& clip, bool input, const score::DocumentContext& ctx);
[[nodiscard]] inline Nodal::PortsBlock
portsOf(const ClipModel& clip, const Process::Port& like, const score::DocumentContext& ctx)
{
  return portsOf(clip, qobject_cast<const Process::Inlet*>(&like) != nullptr, ctx);
}

//! Of a track or of a launcher: whether its clips have the port with its id
[[nodiscard]] bool isInClips(const Process::Port& port) noexcept;
//! \p input: the inlets, else the outlets
[[nodiscard]] std::vector<Process::Port*>
portsInClips(const Dataflow::UserPortList& ports, bool input);

//! What stands in the clips for a port of their track or lane
class PortInside
{
public:
  explicit PortInside(const Process::Port& port);
  ~PortInside();
  operator const Process::Port&() const noexcept { return *m_port; }

private:
  QObject m_parent;
  const Process::Port* m_port{};
};

//! Of what leaves by itself, null without one
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT Process::Inlet*
output(const ClipModel& clip, Process::PortType type) noexcept;
//! What is cabled to it leaves the clip, whether it propagates or not.
[[nodiscard]] bool isCabledOut(const ClipModel& clip, Process::PortType type) noexcept;

//! Those of a clip for the ports of its track or lane
//! @{
[[nodiscard]] Process::Port* findPort(
    const ClipModel& clip, const Process::Port& port, const score::DocumentContext& ctx);
//! \p position: among those with their ids. The clip has it once at most.
void addPort(
    const ClipModel& clip, const Process::Port& port, const QString& name, int position,
    const score::DocumentContext& ctx);
void removePort(
    const ClipModel& clip, const Process::Port& port, const score::DocumentContext& ctx);
//! @}

//! Among the inputs of a clip, the level of its fades: from 0 to 1. For the clip
//! alone, what has it has no such port.
extern const Id<Process::Port> fadePortId;
//! Null when the clip does not have it.
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT Process::Outlet*
fadePort(const ClipModel& clip) noexcept;
//! Adds it, or removes it. Null when there is nothing to change.
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT score::Command*
makeSetFadePort(const ClipModel& clip, bool there);
//! Null when \p inside is not in a clip
[[nodiscard]] const ClipModel* clipAround(const QObject& inside) noexcept;
//! What a menu offers to add in the clip that \p inside is in
void offerFade(std::vector<Process::UserPorts::NewPort>& ports, const QObject& inside);

//! To add or remove the port of one clip
SCORE_PLUGIN_CLIPS_EXPORT void
addFadeAction(QMenu& menu, const ClipModel& clip, const score::DocumentContext& ctx);

//! For the counterparts of a port in several clips: see Dataflow::UserPortList.
//! @{
template <typename Clips, typename F>
QByteArray saveInClips(
    const Clips& clips, const Process::Port& port, const score::DocumentContext& ctx,
    F has)
{
  std::vector<std::pair<int32_t, QByteArray>> saved;
  const PortInside inside{port};
  for(auto& c : clips)
    if(has(c))
      if(auto data = portsOf(c.clip(), port, ctx).save(inside); !data.isEmpty())
        saved.emplace_back(c.id().val(), std::move(data));
  QByteArray res;
  if(!saved.empty())
  {
    DataStream::Serializer s{&res};
    s.stream() << saved;
  }
  return res;
}

template <typename Clips>
void loadInClips(
    Clips& clips, bool input, const QByteArray& data, const score::DocumentContext& ctx)
{
  if(data.isEmpty())
    return;
  std::vector<std::pair<int32_t, QByteArray>> saved;
  DataStream::Deserializer s{data};
  s.stream() >> saved;
  for(auto& c : clips)
    for(const auto& [id, port] : saved)
      if(c.id().val() == id)
        portsOf(c.clip(), input, ctx).load(port);
}
//! @}
}
