#include "CableHelpers.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>

#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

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
      ports.insert(p);
    for(auto p : obj->findChildren<Process::Port*>())
      ports.insert(p);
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

//! Where a port lists a cable, or -1
static int indexOnPort(const Process::Port& port, int32_t id)
{
  const auto& cables = port.cables();
  const auto it = ossia::find_if(cables, [id](const Path<Process::Cable>& path) {
    const auto& vec = path.unsafePath().vec();
    return !vec.empty() && vec.back().id() == id;
  });
  return it != cables.end() ? int(it - cables.begin()) : -1;
}

static Process::CableData
savedAt(const Process::Cable& cable, int place, const score::DocumentContext& ctx)
{
  auto data = cable.toCableData();
  data.place.document = place;
  if(auto source = cable.source().try_find(ctx))
    data.place.source = indexOnPort(*source, cable.id().val());
  if(auto sink = cable.sink().try_find(ctx))
    data.place.sink = indexOnPort(*sink, cable.id().val());
  return data;
}

Process::CableData
saveCable(const Process::Cable& cable, const score::DocumentContext& ctx)
{
  auto& doc = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document);
  return savedAt(cable, doc.cables.map().position(cable.id()), ctx);
}

SerializedCables saveCables(QObjectList objs, const score::DocumentContext& ctx)
{
  const auto found = getCablesInChildObjects(objs, ctx);
  SerializedCables cables;
  if(found.empty())
    return cables;

  auto& doc = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document);
  cables.reserve(found.size());
  int place = 0;
  for(auto& cable : doc.cables)
  {
    if(ossia::contains(found, &cable))
      cables.emplace_back(cable.id(), savedAt(cable, place, ctx));
    place++;
  }
  return cables;
}

SerializedCables
saveOwnCables(const Process::ProcessModel& process, const score::DocumentContext& ctx)
{
  QObjectList ports;
  for(auto port : process.findChildren<Process::Port*>())
  {
    // A port of a port (the gain of an audio outlet) is the process's own; a
    // port of a process inside this one is not.
    const QObject* owner = port->parent();
    while(owner && !qobject_cast<const Process::ProcessModel*>(owner))
      owner = owner->parent();
    if(owner == &process)
      ports.push_back(port);
  }
  return saveCables(ports, ctx);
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

SerializedCables
existingCables(const SerializedCables& cables, const score::DocumentContext& ctx)
{
  auto& doc = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document);
  SerializedCables ret;
  ret.reserve(cables.size());
  for(auto& c : cables)
    if(doc.cables.find(c.first) != doc.cables.end())
      ret.push_back(c);
  return ret;
}

ossia::small_vector<Process::Cable*, 4>
restoreCablesQuietly(const SerializedCables& cables, const score::DocumentContext& ctx)
{
  ossia::small_vector<Process::Cable*, 4> ret;
  Scenario::ScenarioDocumentModel& doc
      = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document);

  // Each place counts the cables before it; those without one go last.
  std::vector<const SerializedCables::value_type*> sorted;
  sorted.reserve(cables.size());
  for(const auto& c : cables)
    sorted.push_back(&c);
  std::ranges::stable_sort(
      sorted, {}, [](auto* c) { return uint32_t(c->second.place.document); });

  std::vector<std::pair<Process::Cable*, const Process::CablePlace*>> added;
  added.reserve(cables.size());
  for(const auto* cable : sorted)
  {
    const auto& [id, data] = *cable;
    if(!isValidCable(data, ctx))
    {
      detachInvalidCable(id, data, ctx);
      continue;
    }
    if(doc.cables.find(id) != doc.cables.end())
    {
      qDebug() << "Warning: trying to add existing cable " << id;
      continue;
    }

    auto c = new Process::Cable{id, data, &doc};
    doc.cables.add_quiet(c);
    doc.cables.unsafe_map().setPosition(id, data.place.document);
    ret.push_back(c);
    added.push_back({c, &data.place});
  }

  // The places on a port need not be in the order of the document.
  const auto addTo = [&](auto portOf, int32_t Process::CablePlace::* place) {
    std::ranges::stable_sort(
        added, {}, [&](const auto& c) { return uint32_t(c.second->*place); });
    for(const auto& [cable, places] : added)
      if(auto& port = portOf(*cable); indexOnPort(port, cable->id().val()) < 0)
        port.addCable(*cable, places->*place);
  };
  addTo([&](auto& c) -> Process::Port& {
    return c.sink().find(ctx);
  }, &Process::CablePlace::sink);
  addTo([&](auto& c) -> Process::Port& {
    return c.source().find(ctx);
  }, &Process::CablePlace::source);
  return ret;
}

ossia::small_vector<Process::Cable*, 4>
restoreCables(const SerializedCables& cables, const score::DocumentContext& ctx)
{
  auto ret = restoreCablesQuietly(cables, ctx);
  notifyAddedCables(ret, ctx);
  return ret;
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

//! Those of the process, then those that it does not show for now
template <typename Ports>
static Ports allPorts(const Process::ProcessModel& process, const Ports& shown)
{
  Ports res = shown;
  for(auto port :
      process.findChildren<typename Ports::value_type>(Qt::FindDirectChildrenOnly))
    if(!ossia::contains(shown, port))
      res.push_back(port);
  return res;
}

void restorePorts(
    const std::vector<SavedPort>& inlets, const std::vector<SavedPort>& outlets,
    Process::ProcessModel& process)
{
  const auto restore = [&](const std::vector<SavedPort>& saved, const auto& shown) {
    const auto all = allPorts(process, shown);
    for(std::size_t i = 0; i < saved.size(); i++)
    {
      auto it = ossia::find_if(
          all, [&](const auto* p) { return p->id().val() == saved[i].id; });
      // A script may have made it again with another id
      if(it == all.end() && ossia::valid_index(i, shown))
        it = all.begin() + i;
      if(it != all.end() && (*it)->type() == saved[i].type)
        (*it)->loadData(saved[i].data);
      else
        qWarning() << "The port" << saved[i].name << "of" << process.prettyName()
                   << "did not come back";
    }
  };
  restore(inlets, process.inlets());
  restore(outlets, process.outlets());
}

SerializedCables retargetCablesToPorts(
    const SerializedCables& cables, Process::ProcessModel& process,
    const score::DocumentContext& ctx)
{
  auto& doc = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document);
  const ObjectPath processPath = score::IDocument::path(process).unsafePath();

  auto inlets = allPorts(process, process.inlets());
  const auto outlets = allPorts(process, process.outlets());
  // The gain and the pan of an audio outlet
  for(const auto* outlet : outlets)
    for(auto inlet : outlet->findChildren<Process::Inlet*>())
      inlets.push_back(inlet);
  const auto holder = [](const auto& ports, int32_t id) -> Process::Port* {
    const auto it
        = ossia::find_if(ports, [&](auto* p) { return indexOnPort(*p, id) >= 0; });
    return it != ports.end() ? *it : nullptr;
  };

  SerializedCables ret;
  ret.reserve(cables.size());
  for(const auto& [id, data] : cables)
  {
    Process::Port* src = holder(outlets, id.val());
    Process::Port* snk = holder(inlets, id.val());
    if(!src && !snk)
      continue;

    // An end that was on this process and that no port of it holds any more
    // has nothing left to connect to.
    // A port of a process hosted by this one is under its path too, but was
    // not rebuilt: it resolves, to a port of that other process.
    const auto here = [&](const Path<Process::Port>& port) {
      if(!startsWith(port.unsafePath(), processPath))
        return false;
      const QObject* owner = port.try_find(ctx);
      while(owner && !qobject_cast<const Process::ProcessModel*>(owner))
        owner = owner->parent();
      return !owner || owner == &process;
    };
    const bool srcHere = here(data.source);
    const bool snkHere = here(data.sink);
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
  return restoreCablesQuietly(retargetCablesToPorts(oldCables, process, ctx), ctx);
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
