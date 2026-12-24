// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com

#include "InsertContentInInterval.hpp"

#include <Process/Dataflow/PortVisibility.hpp>
#include <Process/ExpandMode.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Commands/Scenario/ScenarioPaste.hpp>
#include <Scenario/Document/Interval/IntervalDurations.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Slot.hpp>
#include <Scenario/Process/Algorithms/ProcessPolicy.hpp>
#include <Scenario/Settings/ScenarioSettingsModel.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/EntityMap.hpp>
#include <score/model/path/Path.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/plugins/SerializableHelpers.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/serialization/MapSerialization.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <functional>
#include <utility>
#include <vector>

namespace Scenario
{
namespace Command
{

//! As Process::ProcessModel::folded()
static bool savedFolded(const rapidjson::Value& process)
{
  if(const auto mode = process.FindMember("FoldMode");
     mode != process.MemberEnd() && mode->value.IsInt())
  {
    switch(Process::FoldMode(mode->value.GetInt()))
    {
      case Process::FoldMode::Folded:
        return true;
      case Process::FoldMode::Unfolded:
        return false;
      default:
        break;
    }
  }
  const auto inlets = process.FindMember("Inlets");
  return inlets != process.MemberEnd() && inlets->value.IsArray()
         && int(inlets->value.Size()) > Process::MaxUnpaginatedControls;
}

//! The size the node of the copied process `i` is drawn at when folded: the
//! smallest one when the copy does not have it.
static QSizeF copiedFoldedSize(const rapidjson::Value& copy, std::size_t i)
{
  const auto it = copy.FindMember("FoldedSizes");
  if(it == copy.MemberEnd() || !it->value.IsArray() || i >= it->value.Size())
    return minimumNodeFootprint;
  const auto& size = it->value[i];
  if(!size.IsArray() || size.Size() != 2 || !size[0].IsNumber() || !size[1].IsNumber())
    return minimumNodeFootprint;
  return QSizeF{size[0].GetDouble(), size[1].GetDouble()}.expandedTo(
      minimumNodeFootprint);
}

QRectF copiedProcessesRect(const rapidjson::Value& copy)
{
  const auto sourceProcesses = copy["Processes"].GetArray();
  QPointF top_left{1e8, 1e8}, bottom_right{-1e8, -1e8};
  for(std::size_t i = 0; i < sourceProcesses.Size(); i++)
  {
    const auto& process = sourceProcesses[i];
    const auto& obj = process.GetObject();
    auto pos = obj["Pos"].GetArray();
    auto sz = obj["Size"].GetArray();
    double x = pos[0].GetDouble();
    double y = pos[1].GetDouble();
    // The size saved is the unfolded one
    const QSizeF size = savedFolded(process)
                            ? copiedFoldedSize(copy, i)
                            : QSizeF{sz[0].GetDouble(), sz[1].GetDouble()};
    const double w = size.width();
    const double h = size.height();
    if(x < top_left.x())
      top_left.rx() = x;
    if(y < top_left.y())
      top_left.ry() = y;
    if(x + w > bottom_right.x())
      bottom_right.rx() = x + w;
    if(y + h > bottom_right.y())
      bottom_right.ry() = y + h;
  }
  return QRectF{top_left, bottom_right};
}

PasteProcessesInInterval::PasteProcessesInInterval(
    rapidjson::Value& copy, const IntervalModel& targetInterval, ExpandMode mode,
    QPointF p)
    : // m_cables{clone(sourceCables)}
    m_target{std::move(targetInterval)}
    , m_mode{mode}
    , m_origin{p}
{
  auto& ctx = targetInterval.context();
  m_oldRack = targetInterval.smallView();
  m_oldFullRack = targetInterval.fullView();
  m_oldSmallVisible = targetInterval.smallViewVisible();

  auto sourceProcesses = copy["Processes"].GetArray();
  auto sourceCables = copy["Cables"].GetArray();

  // Generate new ids for each cloned process.
  ProcessesBeingCopied copied{
      std::as_const(copy)["Processes"].GetArray(), targetInterval, ctx};
  copied.remapAnchors(copy, targetInterval, ctx);
  auto& processes = copied.processes;
  auto& processes_ids = copied.processes_ids;

  // Generate new ids for cables to create
  auto cables = Scenario::cableDataFromCablesJson(sourceCables);
  m_cables.cables
      = mapCopiedCables(ctx, cables, processes, processes_ids, targetInterval);

  // Compute the rect of the objects
  QRectF copyRect = copiedProcessesRect(copy);
  QPointF copyRect_topleft = copyRect.topLeft();
  QPointF center_relative = copyRect.center() - copyRect.topLeft();

  // Adjust the deserialized processes
  int i = 0;
  for(Process::ProcessModel* obj : processes)
  {
    // Adapt the id
    obj->setId(processes_ids[i]);

    // Put in the updated rect
    double x = obj->position().x();
    double y = obj->position().y();
    double w = obj->size().width();
    double h = obj->size().height();
    QRectF itemRect{x, y, w, h};

    double nx = p.x() + x - copyRect_topleft.x() - center_relative.x();
    double ny = p.y() + y - copyRect_topleft.y() - center_relative.y();

    obj->setPosition(QPointF{nx, ny});

    i++;
  }

  m_ids_processes.reserve(processes.size());
  m_json_processes.reserve(processes.size());
  for(auto elt : processes)
  {
    m_ids_processes.push_back(elt->id());
    m_json_processes.push_back(score::marshall<DataStream>(*elt));

    delete elt;
  }
}

void PasteProcessesInInterval::undo(const score::DocumentContext& ctx) const
{
  auto& trg_interval = m_target.find(ctx);
  // We just have to remove what we added
  // TODO Remove the added slots, etc.

  // Remove the cables
  m_cables.undo(ctx);

  // Replace the slots
  trg_interval.replaceSmallView(m_oldRack);
  trg_interval.replaceFullView(m_oldFullRack);

  // Remove the processes
  for(const auto& proc_id : m_ids_processes)
  {
    RemoveProcess(trg_interval, proc_id);
  }

  trg_interval.setSmallViewVisible(m_oldSmallVisible);
}

void PasteProcessesInInterval::redo(const score::DocumentContext& ctx) const
{
  auto& pl = ctx.app.components.interfaces<Process::ProcessFactoryList>();
  auto& trg_interval = m_target.find(ctx);
  std::vector<std::pair<Id<Process::ProcessModel>, double>> processesToPutInSlot;

  for(const auto& proc : m_json_processes)
  {
    DataStream::Deserializer deserializer{proc};
    auto newproc = deserialize_interface(pl, deserializer, ctx, &trg_interval);
    if(newproc)
    {
      AddProcess(trg_interval, newproc);

      if(!(newproc->flags() & Process::ProcessFlags::TimeIndependent))
      {
        const double h = Scenario::getNewLayerHeight(ctx.app, *newproc);
        processesToPutInSlot.emplace_back(newproc->id(), h);
      }

      // Resize the processes according to the new interval.
      if(m_mode == ExpandMode::Scale)
      {
        newproc->setParentDuration(
            ExpandMode::Scale, trg_interval.duration.defaultDuration());
      }
      else if(m_mode == ExpandMode::GrowShrink)
      {
        newproc->setParentDuration(
            ExpandMode::ForceGrow, trg_interval.duration.defaultDuration());
      }
    }
    else
      SCORE_TODO;
  }

  for(auto& [p, h] : processesToPutInSlot)
  {
    Slot s{{p}, p, h};
    trg_interval.addSlot(s);
  }
  if(m_json_processes.size() > 0 && !trg_interval.smallViewVisible())
    trg_interval.setSmallViewVisible(true);

  // Add cables
  m_cables.redo(ctx);

  std::vector<QObject*> pasted;
  for(const auto& id : m_ids_processes)
    if(auto it = trg_interval.processes.find(id); it != trg_interval.processes.end())
      pasted.push_back(&*it);
  followPasted(ctx, pasted);
}

void PasteProcessesInInterval::serializeImpl(DataStreamInput& s) const
{
  s << m_target << (int)m_mode << m_origin << m_ids_processes << m_json_processes
    << m_oldRack << m_oldFullRack << m_oldSmallVisible << m_cables.cables;
}

void PasteProcessesInInterval::deserializeImpl(DataStreamOutput& s)
{
  int mode{};
  s >> m_target >> mode >> m_origin >> m_ids_processes >> m_json_processes >> m_oldRack
      >> m_oldFullRack >> m_oldSmallVisible >> m_cables.cables;
  m_mode = static_cast<ExpandMode>(mode);
}
}
}
