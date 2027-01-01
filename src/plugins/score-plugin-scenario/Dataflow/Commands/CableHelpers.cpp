#include "CableHelpers.hpp"

#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/IdentifierDebug.hpp>

#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/ptr_set.hpp>

#include <QDebug>

#include <algorithm>

namespace Dataflow
{
static bool startsWith(const ObjectPath& object, const ObjectPath& parent)
{
  if(object.vec().size() < parent.vec().size())
    return false;

  for(std::size_t i = 0; i < parent.vec().size(); i++)
  {
    if(!(object.vec()[i] == parent.vec()[i]))
      return false;
  }

  return true;
}

std::vector<Process::Cable*>
getCablesInChildObjects(QObjectList objs, const score::DocumentContext& ctx)
{
  std::vector<Process::Cable*> cables;

  ossia::ptr_set<Process::Port*> ports;
  for(auto obj : objs)
  {
    if(auto p = qobject_cast<Process::Port*>(obj))
    {
      ports.insert(p);
    }
    else
    {
      for(auto p : obj->findChildren<Process::Port*>())
      {
        ports.insert(p);
      }
    }
  }

  cables.reserve(0.05 * ports.size()); // totally empiric
  for(auto p : ports)
  {
    for(auto& cbl : p->cables())
    {
      auto* c = &cbl.find(ctx);
      if(!ossia::contains(cables, c))
        cables.push_back(c);
    }
  }

  return cables;
}
SerializedCables saveCables(QObjectList objs, const score::DocumentContext& ctx)
{
  SerializedCables cables;

  ossia::ptr_set<Process::Port*> ports;
  for(auto obj : objs)
  {
    if(auto p = qobject_cast<Process::Port*>(obj))
    {
      ports.insert(p);
    }
    else
    {
      for(auto p : obj->findChildren<Process::Port*>())
      {
        ports.insert(p);
      }
    }
  }

  cables.reserve(0.05 * ports.size()); // totally empiric
  for(auto p : ports)
  {
    for(auto& cbl : p->cables())
    {
      Process::Cable& c = cbl.find(ctx);
      auto it
          = ossia::find_if(cables, [&c](auto& pair) { return pair.first == c.id(); });
      if(it == cables.end())
      {
        cables.push_back({c.id(), c.toCableData()});
      }
    }
  }

  return cables;
}

SerializedCables serializedCablesFromCableJson(
    const ObjectPath& old_path, const ObjectPath& new_path,
    const rapidjson::Document::Array& arr)
{
  SerializedCables cables;

  cables.reserve(arr.Size());
  for(const auto& element : arr)
  {
    Process::CableData cd;
    if(element.IsObject() && element.HasMember("ObjectName"))
    {
      Id<Process::Cable> id;
      id <<= JsonValue{element["id"]};
      cd <<= JsonValue{element};

      if(auto& p = cd.source.unsafePath(); startsWith(p, old_path))
        replacePathPart(old_path, new_path, p);

      if(auto& p = cd.sink.unsafePath(); startsWith(p, old_path))
        replacePathPart(old_path, new_path, p);

      cables.emplace_back(std::move(id), std::move(cd));
    }
  }

  return cables;
}

SerializedCables serializedCablesFromCableJson(
    const ObjectPath& old_path, const rapidjson::Document::Array& arr)
{
  return serializedCablesFromCableJson(old_path, ObjectPath{}, arr);
}

void removeCables(const SerializedCables& cables, const score::DocumentContext& ctx)
{
  Scenario::ScenarioDocumentModel& doc
      = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document);

  for(const auto& cid : cables)
  {
    try
    {
      auto cable_it = doc.cables.find(cid.first);
      if(cable_it != doc.cables.end())
      {
        auto& cable = *cable_it;
        if(auto c = cable.source().try_find(ctx))
          c->removeCable(cable);

        if(auto c = cable.sink().try_find(ctx))
          c->removeCable(cable);

        doc.cables.remove(cid.first);
      }
      else
      {
        qWarning() << "cable " << cid.first << "not found";
      }
    }
    catch(std::exception& e)
    {
    }
    catch(...)
    {
    }
  }
}

bool isValidCable(const Process::CableData& cable, const score::DocumentContext& ctx)
{
  auto src = qobject_cast<Process::Outlet*>(cable.source.try_find(ctx));
  auto snk = qobject_cast<Process::Inlet*>(cable.sink.try_find(ctx));
  return src && snk && src->type() == snk->type();
}

void detachInvalidCable(
    const Id<Process::Cable>& id, const Process::CableData& cable,
    const score::DocumentContext& ctx)
{
  qWarning() << "Dropping a cable between ports that no longer match:"
             << cable.source.unsafePath().toString() << "->"
             << cable.sink.unsafePath().toString();
  auto& doc = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document);
  const auto path = Path<Scenario::ScenarioDocumentModel>{doc}.extend(id);
  if(auto src = cable.source.try_find(ctx))
    src->removeCable(path);
  if(auto snk = cable.sink.try_find(ctx))
    snk->removeCable(path);
}

ossia::small_vector<Process::Cable*, 4>
restoreCables(const SerializedCables& cables, const score::DocumentContext& ctx)
{
  ossia::small_vector<Process::Cable*, 4> ret;
  Scenario::ScenarioDocumentModel& doc
      = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document);

  for(const auto& [id, data] : cables)
  {
    if(!isValidCable(data, ctx))
    {
      detachInvalidCable(id, data, ctx);
      continue;
    }
    if(doc.cables.find(id) == doc.cables.end())
    {
      auto c = new Process::Cable{id, data, &doc};
      doc.cables.add(c);
      c->source().find(ctx).addCable(*c);
      c->sink().find(ctx).addCable(*c);
      ret.push_back(c);
    }
    else
    {
      qDebug() << "Warning: trying to add existing cable " << id;
    }
  }
  return ret;
}

std::vector<Id<Process::Cable>> cableOrder(const score::DocumentContext& ctx)
{
  const auto& doc = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document);
  std::vector<Id<Process::Cable>> order;
  order.reserve(doc.cables.size());
  for(const auto& cable : doc.cables)
    order.push_back(cable.id());
  return order;
}

void restoreCablesInOrder(
    const SerializedCables& cables, std::span<const Id<Process::Cable>> order,
    const score::DocumentContext& ctx)
{
  ossia::hash_map<Id<Process::Cable>, std::size_t> ranks;
  ranks.reserve(order.size());
  for(const auto& id : order)
    ranks.emplace(id, ranks.size());
  const auto rank = [&](const Id<Process::Cable>& id) {
    const auto it = ranks.find(id);
    return it != ranks.end() ? it->second : order.size();
  };

  auto sorted = cables;
  std::ranges::stable_sort(sorted, {}, [&](const auto& c) { return rank(c.first); });
  (void)restoreCables(sorted, ctx);

  auto& doc = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document);
  auto all = doc.cables.map().as_vec();
  std::ranges::stable_sort(all, {}, [&](const auto* c) { return rank(c->id()); });

  auto& map = doc.cables.unsafe_map();
  map.clear();
  for(auto* cable : all)
    map.insert(cable);
}

static bool portListsCable(const Process::Port& port, int32_t id)
{
  for(auto& cbl : port.cables())
  {
    auto& vec = cbl.unsafePath().vec();
    if(!vec.empty() && vec.back().id() == id)
      return true;
  }
  return false;
}

static bool portHasCable(const Process::Port& port, const Process::Cable& c)
{
  return portListsCable(port, c.id().val());
}

void reattachCablesToPorts(
    std::span<Process::Cable*> cbl, const score::DocumentContext& ctx)
{
  for(auto* cable : cbl)
  {
    if(auto src = cable->source().try_find(ctx); src && !portHasCable(*src, *cable))
      src->addCable(*cable);
    if(auto snk = cable->sink().try_find(ctx); snk && !portHasCable(*snk, *cable))
      snk->addCable(*cable);
  }
}

void notifyAddedCables(std::span<Process::Cable*> cbl, const score::DocumentContext& ctx)
{
  Scenario::ScenarioDocumentModel& doc
      = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document);

  for(auto cable : cbl)
  {
    doc.cables.mutable_added(*cable);
    doc.cables.added(*cable);
  }
}

ossia::small_vector<Process::Cable*, 4> restoreCablesWithoutTouchingPorts(
    const SerializedCables& cables, const score::DocumentContext& ctx)
{
  ossia::small_vector<Process::Cable*, 4> ret;
  Scenario::ScenarioDocumentModel& doc
      = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document);

  for(const auto& [id, data] : cables)
  {
    if(!isValidCable(data, ctx))
    {
      detachInvalidCable(id, data, ctx);
      continue;
    }
    if(doc.cables.find(id) == doc.cables.end())
    {
      auto c = new Process::Cable{id, data, &doc};
      doc.cables.add_quiet(c);
      ret.push_back(c);
    }
    else
    {
      qDebug() << "Warning: trying to add existing cable " << id;
    }
  }

  return ret;
}

// TODO keep a single way of doing
void loadCables(
    const ObjectPath& old_path, const ObjectPath& new_path,
    Dataflow::SerializedCables& cables, const score::DocumentContext& ctx)
{
  for(auto& c : cables)
  {
    if(auto& p = c.second.source.unsafePath(); startsWith(p, old_path))
      replacePathPart(old_path, new_path, p);

    if(auto& p = c.second.sink.unsafePath(); startsWith(p, old_path))
      replacePathPart(old_path, new_path, p);
  }

  Dataflow::restoreCables(cables, ctx);
}

void unstripCables(const ObjectPath& p, SerializedCables& cables)
{
  for(auto& c : cables)
  {
    c.second.source.unsafePath().vec().insert(
        c.second.source.unsafePath().vec().begin(), p.vec().begin(), p.vec().end());
    c.second.sink.unsafePath().vec().insert(
        c.second.sink.unsafePath().vec().begin(), p.vec().begin(), p.vec().end());
  }
}

SerializedCables retargetCablesToPorts(
    const SerializedCables& cables, Process::ProcessModel& process,
    const score::DocumentContext& ctx)
{
  auto& doc = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document);
  const ObjectPath processPath = score::IDocument::path(process).unsafePath();

  const auto holder = [](const auto& ports, int32_t id) -> Process::Port* {
    for(auto* p : ports)
      if(portListsCable(*p, id))
        return p;
    return nullptr;
  };

  SerializedCables ret;
  ret.reserve(cables.size());
  for(const auto& [id, data] : cables)
  {
    Process::Port* src = holder(process.outlets(), id.val());
    Process::Port* snk = holder(process.inlets(), id.val());
    if(!src && !snk)
      continue;

    // An end that was on this process and that no port of it holds any more
    // has nothing left to connect to.
    const bool srcHere = startsWith(data.source.unsafePath(), processPath);
    const bool snkHere = startsWith(data.sink.unsafePath(), processPath);
    if((srcHere && !src) || (snkHere && !snk))
    {
      const auto path = Path<Scenario::ScenarioDocumentModel>{doc}.extend(id);
      if(src)
        src->removeCable(path);
      if(snk)
        snk->removeCable(path);
      continue;
    }

    Process::CableData d = data;
    if(src)
      d.source = *src;
    if(snk)
      d.sink = *snk;
    ret.emplace_back(id, std::move(d));
  }
  return ret;
}

ossia::small_vector<Process::Cable*, 4> reloadPortsInNewProcess(
    const std::vector<SavedPort>& oldInlets, const std::vector<SavedPort>& oldOutlets,
    const SerializedCables& oldCables, Process::ProcessModel& process,
    Process::PortLoadDataFlags flags, const score::DocumentContext& ctx,
    std::span<const int> oldInletIds, std::span<const int> oldOutletIds)
{
  // Ordinary ports match position and name; keyed rows match persistent IDs.

  const auto reload
      = [&](const auto& oldPorts, const auto& newPorts, std::span<const int> oldIds) {
    std::vector<bool> taken(oldPorts.size());
    for(std::size_t i = 0; i < newPorts.size(); ++i)
    {
      auto* new_p = newPorts[i];
      std::size_t oldIndex = i;
      if(new_p->stableIdentity)
      {
        auto it = std::find(oldIds.begin(), oldIds.end(), new_p->id().val());
        if(it == oldIds.end())
          continue;
        oldIndex = it - oldIds.begin();
      }
      else if(
          oldIndex >= oldPorts.size() || taken[oldIndex]
          || oldPorts[oldIndex].name != new_p->name())
      {
        // The port moved in the new program: match it by name and type
        oldIndex = oldPorts.size();
        for(std::size_t j = 0; j < oldPorts.size(); ++j)
          if(!taken[j] && oldPorts[j].name == new_p->name()
             && oldPorts[j].type == new_p->type())
          {
            oldIndex = j;
            break;
          }
      }
      if(oldIndex >= oldPorts.size())
        continue;
      const auto& old_p = oldPorts[oldIndex];
      if(new_p->type() == old_p.type
         && (new_p->stableIdentity || new_p->name() == old_p.name))
      {
        taken[oldIndex] = true;
        new_p->loadData(old_p.data, flags);
      }
    }
  };
  reload(oldInlets, process.inlets(), oldInletIds);
  reload(oldOutlets, process.outlets(), oldOutletIds);

  // The saved cables name the old ports; a port rebuilt with another id
  // holds them now.
  auto ret = restoreCablesWithoutTouchingPorts(
      retargetCablesToPorts(oldCables, process, ctx), ctx);
  reattachCablesToPorts(ret, ctx);
  return ret;
}

ossia::small_vector<Process::Cable*, 4> restorePortsOfProcess(
    const std::vector<SavedPort>& inlets, const std::vector<SavedPort>& outlets,
    const SerializedCables& cables, Process::ProcessModel& process,
    const score::DocumentContext& ctx)
{
  // As many ports is not enough: the script that stays may have them in
  // another order.
  const auto same = [](const std::vector<SavedPort>& saved, const auto& ports) {
    return std::ranges::equal(
        saved, ports, [](const SavedPort& s, const Process::Port* p) {
      return s.type == p->type() && (p->stableIdentity || s.name == p->name());
    });
  };
  if(!same(inlets, process.inlets()) || !same(outlets, process.outlets()))
    return reloadPortsInNewProcess(
        inlets, outlets, cables, process, Process::PortLoadDataFlags{}, ctx, {}, {});

  // The same ports: their data is reloaded identically
  for(std::size_t i = 0; i < inlets.size(); i++)
    process.inlets()[i]->loadData(inlets[i].data);
  for(std::size_t i = 0; i < outlets.size(); i++)
    process.outlets()[i]->loadData(outlets[i].data);

  // Recreate the old cables; the ports at the other end lost them too
  auto ret = restoreCablesWithoutTouchingPorts(
      retargetCablesToPorts(cables, process, ctx), ctx);
  reattachCablesToPorts(ret, ctx);
  return ret;
}

QStringList reloadPortsInNewProcess(
    const std::vector<SavedPort>& oldInlets, const std::vector<SavedPort>& oldOutlets,
    Process::ProcessModel& process, std::vector<int>* inletMatches,
    std::vector<int>* outletMatches)
{
  // Values come back here, unlike the overload above. This one exists for a
  // process whose spec drifted -- an add-on gained or lost a port since the
  // document was saved -- where the ports are rebuilt from the new spec and
  // the user's saved values are the only thing left to preserve. Without the
  // flag, loadData restores cables and addresses and silently drops every
  // value, so the whole process came back at its defaults.
  //
  // The preset and script-edit callers pass no flag on purpose: there the new
  // values are the point and an old one restored over them would be wrong.
  constexpr auto flags = Process::PortLoadDataFlags::ReloadValue;

  // Match on (name, type), consuming each saved port once and in order, so
  // that a port added or removed in the middle of the list does not desync
  // everything after it. Duplicate names stay in their relative order.
  QStringList unmatched;
  const auto restore = [&](const std::vector<SavedPort>& saved, const auto& ports,
                           std::vector<int>* matches) {
    std::vector<bool> used(saved.size(), false);
    if(matches)
      matches->assign(ports.size(), -1);
    for(std::size_t i = 0; i < ports.size(); i++)
    {
      auto* new_p = ports[i];
      for(std::size_t j = 0; j < saved.size(); j++)
      {
        if(used[j])
          continue;
        if(new_p->type() != saved[j].type || new_p->name() != saved[j].name)
          continue;
        new_p->loadData(saved[j].data, flags);
        used[j] = true;
        if(matches)
          (*matches)[i] = int(j);
        break;
      }
    }

    for(std::size_t j = 0; j < saved.size(); j++)
      if(!used[j])
        unmatched.push_back(saved[j].name);
  };

  restore(oldInlets, process.inlets(), inletMatches);
  restore(oldOutlets, process.outlets(), outletMatches);

  return unmatched;
}
}
