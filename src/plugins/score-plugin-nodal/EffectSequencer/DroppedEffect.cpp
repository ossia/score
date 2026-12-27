#include "DroppedEffect.hpp"

#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Scenario/Application/Drops/DropLayerInInterval.hpp>
#include <Scenario/Application/Drops/DroppedProcesses.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioEditor.hpp>

#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/path/PathSerialization.hpp>

#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QFileInfo>
#include <QMimeData>

namespace EffectSequencer
{
using Scenario::Command::Macro;
using Scenario::Command::PasteChildProcesses;
using Scenario::Command::ReparentProcess;

const Process::ProcessModel*
draggedProcess(const QMimeData& mime, const score::DocumentContext& ctx)
{
  if(!mime.hasFormat(score::mime::layerdata()))
    return nullptr;
  return Scenario::draggedFromHere(readJson(mime.data(score::mime::layerdata())), ctx);
}

bool canDropIn(
    const Process::ProcessModel& host, const QMimeData& mime,
    const score::DocumentContext& ctx)
{
  if(const auto proc = draggedProcess(mime, ctx))
    return ReparentProcess::canMove(*proc, host);
  // Nothing here opens a folder
  if(const auto urls = mime.urls();
     !urls.empty() && ossia::all_of(urls, [](const QUrl& url) {
       return QFileInfo{url.toLocalFile()}.isDir();
     }))
    return false;
  return Scenario::canDropProcesses(mime, ctx);
}

NewEffect fromFile(
    const Process::ProcessDropHandler::ProcessDrop& drop, const QString& name,
    bool (*playsByItself)(const Process::ProcessModel&))
{
  auto data = drop.creation;
  if(data.prettyName.isEmpty())
    data.prettyName = name;
  return {
      drop.creation.key, drop.creation.customData, nullptr,
      [drop, data, playsByItself](Macro& m, const Process::ProcessModel& host, QPointF pos)
          -> Process::ProcessModel* {
    auto p = m.createChildProcess(host, data, pos);
    if(!p)
      return nullptr;
    score::Dispatcher_T disp{m};
    if(drop.setup)
      drop.setup(*p, disp);
    if(drop.duration && *drop.duration > TimeVal::zero() && playsByItself(*p))
    {
      m.setProperty<Process::ProcessModel::p_loopDuration>(*p, *drop.duration);
      m.setProperty<Process::ProcessModel::p_loops>(*p, true);
    }
    return p;
  }};
}

static Process::ProcessModel*
childOf(const Process::ProcessModel& host, const Id<Process::ProcessModel>& id)
{
  auto& children = const_cast<Process::ProcessModel&>(host).asHost()->childProcesses();
  const auto it = children.find(id);
  return it != children.end() ? &*it : nullptr;
}

std::optional<NewEffect> fromLayer(rapidjson::Value& layer)
{
  auto copy = std::make_shared<rapidjson::Document>();
  if(const auto several = Scenario::draggedCopy(layer))
    copy->CopyFrom(*several, copy->GetAllocator());
  else
    *copy = Scenario::draggedAsCopy(layer);
  if(!copy->IsObject())
    return {};
  const auto processes = copy->FindMember("Processes");
  if(processes == copy->MemberEnd() || !processes->value.IsArray()
     || processes->value.Size() != 1 || !processes->value[0].IsObject()
     || !processes->value[0].HasMember("uuid"))
    return {};
  UuidKey<Process::ProcessModel> key;
  key <<= JsonValue{processes->value[0]["uuid"]};
  return NewEffect{
      key, {}, nullptr,
      [copy](Macro& m, const Process::ProcessModel& host, QPointF pos)
          -> Process::ProcessModel* {
    auto paste = std::make_unique<PasteChildProcesses>(*copy, host, pos);
    if(paste->processIds().size() != 1)
      return nullptr;
    const auto id = paste->processIds().front();
    m.submit(paste.release());
    auto p = childOf(host, id);
    if(p)
      m.setProperty<Process::ProcessModel::p_position>(*p, pos);
    return p;
  }};
}

NewEffect fromHere(
    const Process::ProcessModel& proc, std::vector<const Process::Port*> ports,
    const score::DocumentContext& ctx)
{
  return {
      proc.concreteKey(), {}, nullptr,
      [&proc, &ctx, ports = std::move(ports)](
          Macro& m, const Process::ProcessModel& host, QPointF pos)
          -> Process::ProcessModel* {
    while(auto link = Scenario::closeChain(proc, ctx))
      m.submit(link);
    auto& doc = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document);
    for(const auto port : ports)
    {
      const auto cables = port->cables();
      for(auto& cable : cables)
        m.removeCable(doc, cable.find(ctx));
    }
    auto move = new ReparentProcess{proc, host, pos};
    const auto id = move->newProcessId();
    m.submit(move);
    return childOf(host, id);
  }};
}
}
