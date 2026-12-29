#include <Scenario/Application/Drops/DropLayerInInterval.hpp>
#include <Scenario/Application/ScenarioEditionSettings.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/InsertContentInInterval.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Commands/Scenario/PasteAnchors.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioEditor.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Library/Snippets.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Process/ProcessHost.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/path/PathSerialization.hpp>

#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>
#include <ossia/detail/small_vector.hpp>
#include <ossia/detail/thread.hpp>

#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QUrl>

namespace Scenario
{
rapidjson::Value* draggedCopy(rapidjson::Value& json)
{
  if(!json.IsObject())
    return nullptr;
  auto it = json.FindMember("Copy");
  if(it == json.MemberEnd() || !it->value.IsObject())
    return nullptr;
  auto& copy = it->value;
  if(!copy.HasMember("Processes") || !copy["Processes"].IsArray()
     || !copy.HasMember("Cables") || !copy["Cables"].IsArray())
    return nullptr;
  return &copy;
}

bool isProcessesDrag(const QMimeData& mime)
{
  if(!mime.hasFormat(score::mime::layerdata()))
    return false;
  auto json = readJson(mime.data(score::mime::layerdata()));
  return draggedCopy(json);
}

bool isSlotDrag(const QMimeData& mime)
{
  return mime.hasFormat(score::mime::layerdata())
         && readJson(mime.data(score::mime::layerdata())).HasMember("SlotIndex");
}

std::vector<const Process::ProcessModel*>
draggedProcesses(const rapidjson::Value& json, const score::DocumentContext& ctx)
{
  std::vector<const Process::ProcessModel*> res;
  auto copy = draggedCopy(const_cast<rapidjson::Value&>(json));
  if(!copy || !copiedFromHere(*copy, ctx))
    return res;
  auto paths = copy->FindMember("ProcessPaths");
  if(paths == copy->MemberEnd() || !paths->value.IsArray())
    return res;
  for(const auto& p : paths->value.GetArray())
  {
    ObjectPath path;
    path <<= JsonValue{p};
    if(auto proc = path.try_find<Process::ProcessModel>(ctx))
      res.push_back(proc);
  }
  return res;
}


static bool sameDocument(const rapidjson::Value& json, const score::DocumentContext& ctx)
{
  if(!json.HasMember("PID") || !json.HasMember("Document"))
    return false;
  bool same_doc = (ossia::get_pid() == json["PID"].GetInt());
  // Document identifiers repeat across open documents
  if(json.HasMember("OriginDocument"))
    same_doc &= copiedFromHere(json, ctx);
  else
    same_doc &= (ctx.document.id().val() == json["Document"].GetInt());
  return same_doc;
}

void removeEmptiedBox(Scenario::Command::Macro& m, const IntervalModel& itv)
{
  if(!itv.processes.empty())
    return;
  if(auto sm = dynamic_cast<Scenario::ProcessModel*>(itv.parent()))
  {
    auto& es = Scenario::endState(itv, *sm);
    if(es.empty() && !es.nextInterval())
      m.removeElements(*sm, Selection{const_cast<IntervalModel*>(&itv), &es});
  }
}

const Process::ProcessModel*
draggedFromHere(const rapidjson::Value& json, const score::DocumentContext& ctx)
{
  if(!json.IsObject() || json.HasMember("Copy") || !json.HasMember("Path")
     || !sameDocument(json, ctx))
    return nullptr;
  auto path = JsonValue{json["Path"]}.to<Path<Process::ProcessModel>>();
  return path.try_find(ctx);
}

rapidjson::Document draggedAsCopy(const rapidjson::Value& json)
{
  rapidjson::Document copy;
  if(!json.IsObject() || !json.HasMember("Process") || !json["Process"].IsObject())
    return copy;
  copy.SetObject();
  auto& alloc = copy.GetAllocator();
  rapidjson::Value procs(rapidjson::kArrayType);
  procs.PushBack(rapidjson::Value(json["Process"], alloc), alloc);
  copy.AddMember("Processes", procs, alloc);
  if(json.HasMember("Cables") && json["Cables"].IsArray())
    copy.AddMember("Cables", rapidjson::Value(json["Cables"], alloc), alloc);
  if(json.HasMember("Path"))
  {
    rapidjson::Value paths(rapidjson::kArrayType);
    paths.PushBack(rapidjson::Value(json["Path"], alloc), alloc);
    copy.AddMember("ProcessPaths", paths, alloc);
  }
  return copy;
}

bool DropLayerInInterval::perform(
    const IntervalModel& interval, const score::DocumentContext& ctx,
    Scenario::Command::Macro& m, const rapidjson::Document& json)
{
  bool same_doc = false;

  if(!json.HasMember("Path") || !json.HasMember("Cables"))
  {
    // TODO this is the "move the nodal slot" case
    return false;
  }
  same_doc = sameDocument(json, ctx);

  if(same_doc)
  {
    bool moved = false;
    auto old_p = JsonValue{json["Path"]}.to<Path<Process::ProcessModel>>();
    if(auto obj = old_p.try_find(ctx))
    {
      if(Command::ReparentProcess::isInside(interval, *obj))
        return false;
      // Out of a host: it keeps its cables, there is nothing to reload.
      if(Process::asHost(obj->parent()))
      {
        if(Command::ReparentProcess::canMove(*obj, interval))
        {
          m.submit(new Command::ReparentProcess{*obj, interval, std::nullopt});
          m.showRack(interval);
          ctx.selectionStack.pushNewSelection({obj});
          return true;
        }
        return false;
      }
      if(auto itv = qobject_cast<IntervalModel*>(obj->parent()))
      {
        const int slot_index
            = json.HasMember("SlotIndex") ? json["SlotIndex"].GetInt() : -1;
        if(slot_index == -1)
        {
          // A node dragged out of its view and back into its own interval.
          if(itv == &interval)
            return false;
          // Case of a nodal process, which wasn't in a slot.
          m.moveProcess(*itv, interval, obj->id());
        }
        else
        {
          // Process without a layer, just a preset
          // Move a slot from an interval to another
          const bool small_view = json.HasMember("View")
                                      ? JsonValue{json["View"]}.toString() == "Small"
                                      : true;

          if(small_view && (qApp->keyboardModifiers() & Qt::ALT))
          {
            const auto& slots = itv->smallView();
            if(ossia::valid_index(slot_index, slots)
               && ossia::any_of(slots[slot_index].processes, [&](const auto& id) {
                 const auto it = itv->processes.find(id);
                 return it != itv->processes.end()
                        && Command::ReparentProcess::isInside(interval, *it);
               }))
              return false;
            m.moveSlot(*itv, interval, slot_index);
          }
          else
          {
            // Move a process from an interval to another
            m.moveProcess(*itv, interval, obj->id());
          }

          removeEmptiedBox(m, *itv);
        }
        // A move keeps the cables: there is nothing to reload.
        m.showRack(interval);
        ctx.selectionStack.pushNewSelection({obj});
        moved = true;
      }
    }
    return moved;
  }
  else
  {
    // Just create a new process
    bool created = false;
    if(auto proc = json.FindMember(score::StringConstant().Process);
       proc != json.MemberEnd())
    {
      if(proc->value.IsObject())
      {
        if(proc->value.HasMember(score::StringConstant().uuid))
        {
          // As a paste: anchors between objects of the process move to the
          // copy's, those to other objects are kept in the same document
          rapidjson::Document copy;
          copy.SetObject();
          auto& alloc = copy.GetAllocator();
          rapidjson::Value procs(rapidjson::kArrayType);
          procs.PushBack(rapidjson::Value(proc->value, alloc), alloc);
          copy.AddMember("Processes", procs, alloc);
          rapidjson::Value paths(rapidjson::kArrayType);
          paths.PushBack(rapidjson::Value(json["Path"], alloc), alloc);
          copy.AddMember("ProcessPaths", paths, alloc);
          if(same_doc)
          {
            const auto origin
                = score::IDocument::copyOrigin(ctx.document).toStdString();
            copy.AddMember(
                "OriginDocument", rapidjson::Value(origin.c_str(), alloc), alloc);
          }

          std::vector<std::pair<int32_t, int32_t>> ids;
          auto pasted = loadCopiedProcesses(m, interval, copy, ids, ctx);
          if(pasted.empty())
            return false;
          m.submit(new Command::FollowPasted{std::move(pasted)});
          created = true;
        }
      }
    }
    if(!created)
      return false;
  }

  // Reload cables
  if(json.HasMember("Cables"))
  {
    auto new_path = score::IDocument::path(interval).unsafePath();

    // !!! FIXME this looks like it's not valid, use
    // serializedCablesFromCableJson instead, no ?
    auto cables = JsonValue{json["Cables"]}.to<Dataflow::SerializedCables>();

    auto& document
        = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document);

    // One new identifier per cable: the document's cables do not change
    // while they are being numbered.
    const auto new_ids
        = getStrongIdRange<Process::Cable>(cables.size(), document.cables);
    for(std::size_t i = 0; i < cables.size(); i++)
      cables[i].first = new_ids[i];
    m.loadCables(new_path, cables);
  }

  // Finally we show the newly created rack
  m.showRack(interval);
  return true;
}

//! Drops the layer `json` describes, its nodes at `pos`. A drop elsewhere than
//! in the node view has no position: they keep theirs. False if there was nothing
//! to drop.
static bool dropLayer(
    const IntervalModel& interval, const score::DocumentContext& ctx,
    Scenario::Command::Macro& m, const rapidjson::Document& json, QPointF pos)
{
  ossia::small_vector<Id<Process::ProcessModel>, 16> before;
  before.reserve(interval.processes.size());
  for(const Process::ProcessModel& proc : interval.processes)
    before.push_back(proc.id());

  if(!DropLayerInInterval::perform(interval, ctx, m, json))
    return false;
  if(pos.isNull())
    return true;

  ossia::small_vector<const Process::ProcessModel*, 4> added;
  for(const Process::ProcessModel& proc : interval.processes)
    if(!ossia::contains(before, proc.id()))
      added.push_back(&proc);
  placeNodesNear(m, interval, pos, added);
  return true;
}

//! Where to paste the processes of `copy` for a drop at `pos`, which is their
//! center: as close to it as the nodes of `interval` allow.
static QPointF
pasteCenter(rapidjson::Value& copy, const IntervalModel& interval, QPointF pos)
{
  const auto procs = copy["Processes"].GetArray();
  if(pos.isNull() || procs.Empty())
    return pos;
  const QSizeF size = Command::copiedProcessesRect(copy).size();
  const QPointF half{size.width() / 2., size.height() / 2.};
  return freeProcessPositionNear(interval, pos - half, size) + half;
}

bool DropLayerInInterval::canDrop(
    const score::DocumentContext&, const IntervalModel&,
    const QMimeData& mime) const
{
  return mime.hasFormat(score::mime::layerdata())
         || ossia::any_of(mime.urls(), [](const QUrl& u) {
    return QFileInfo{u.toLocalFile()}.suffix() == "layer";
  });
}

bool DropLayerInInterval::drop(
    const score::DocumentContext& ctx, const IntervalModel& interval, QPointF p,
    const QMimeData& mime)
{
  if(mime.hasFormat(score::mime::layerdata()))
  {
    auto json = readJson(mime.data(score::mime::layerdata()));
    if(auto copy = draggedCopy(json))
    {
      Command::Macro m{new Command::PasteProcessesMacro, ctx};
      m.pasteProcesses(
          interval, *copy, pasteExpandMode(ctx), pasteCenter(*copy, interval, p));
      m.commit();
      return true;
    }

    Scenario::Command::Macro m{new Scenario::Command::DropProcessInIntervalMacro, ctx};
    if(dropLayer(interval, ctx, m, json, p))
      m.commit();
    return true;
  }
  else if(mime.hasUrls())
  {
    Scenario::Command::Macro m{new Scenario::Command::DropProcessInIntervalMacro, ctx};
    bool ok = false;
    for(const QUrl& u : mime.urls())
    {
      auto path = u.toLocalFile();
      if(QFileInfo{path}.suffix() != "layer")
        continue;
      if(const auto json = readContentFile(path, ctx); json.IsObject())
      {
        ok |= dropLayer(interval, ctx, m, json, p);
      }
    }

    if(ok)
    {
      m.commit();
      return true;
    }
  }

  return false;
}

}
