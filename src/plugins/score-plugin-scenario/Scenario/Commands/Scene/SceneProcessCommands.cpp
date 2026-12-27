#include "SceneProcessCommands.hpp"

#include <Process/ProcessList.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/plugins/SerializableHelpers.hpp>
#include <score/serialization/MapSerialization.hpp>
#include <score/tools/IdentifierGeneration.hpp>

namespace Scenario::Command
{
AddSceneProcess::AddSceneProcess(
    const SceneModel& scene, UuidKey<Process::ProcessModel> process, QString data)
    : m_path{scene}
    , m_process{process}
    , m_data{std::move(data)}
    , m_id{getStrongId(scene.processes)}
{
}

void AddSceneProcess::undo(const score::DocumentContext& ctx) const
{
  m_path.find(ctx).processes.remove(m_id);
}

void AddSceneProcess::redo(const score::DocumentContext& ctx) const
{
  auto& scene = m_path.find(ctx);
  scene.processes.add(ctx.app.interfaces<Process::ProcessFactoryList>()
                          .get(m_process)
                          ->make(TimeVal::zero(), m_data, m_id, ctx, &scene));
}

void AddSceneProcess::serializeImpl(DataStreamInput& s) const
{
  s << m_path << m_process << m_data << m_id;
}

void AddSceneProcess::deserializeImpl(DataStreamOutput& s)
{
  s >> m_path >> m_process >> m_data >> m_id;
}

RemoveSceneProcess::RemoveSceneProcess(const Process::ProcessModel& process)
    : m_path{*safe_cast<const SceneModel*>(process.parent())}
    , m_id{process.id()}
    , m_data{score::marshall<DataStream>(process)}
{
}

void RemoveSceneProcess::undo(const score::DocumentContext& ctx) const
{
  auto& scene = m_path.find(ctx);
  DataStream::Deserializer s{m_data};
  const auto proc = deserialize_interface(
      ctx.app.interfaces<Process::ProcessFactoryList>(), s, ctx, &scene);
  SCORE_ASSERT(proc);
  scene.processes.add(proc);
}

void RemoveSceneProcess::redo(const score::DocumentContext& ctx) const
{
  m_path.find(ctx).processes.remove(m_id);
}

void RemoveSceneProcess::serializeImpl(DataStreamInput& s) const
{
  s << m_path << m_id << m_data;
}

void RemoveSceneProcess::deserializeImpl(DataStreamOutput& s)
{
  s >> m_path >> m_id >> m_data;
}

void saveSceneProcesses(JSONReader& r, const SceneModel& scene)
{
  r.stream.StartArray();
  for(const auto& process : scene.processes)
    r.readFrom(process);
  r.stream.EndArray();
}

LoadSceneProcesses::LoadSceneProcesses(const SceneModel& scene, QByteArray saved)
    : m_path{scene}
    , m_saved{std::move(saved)}
{
}

void LoadSceneProcesses::undo(const score::DocumentContext& ctx) const
{
  m_path.find(ctx).processes.clear();
}

void LoadSceneProcesses::redo(const score::DocumentContext& ctx) const
{
  auto& scene = m_path.find(ctx);
  const auto json = readJson(m_saved);
  if(!json.IsArray())
    return;
  for(const auto& saved : json.GetArray())
  {
    JSONObject::Deserializer s{saved};
    if(const auto proc = deserialize_interface(
           ctx.app.interfaces<Process::ProcessFactoryList>(), s, ctx, &scene))
      scene.processes.add(proc);
  }
}

void LoadSceneProcesses::serializeImpl(DataStreamInput& s) const
{
  s << m_path << m_saved;
}

void LoadSceneProcesses::deserializeImpl(DataStreamOutput& s)
{
  s >> m_path >> m_saved;
}
}
