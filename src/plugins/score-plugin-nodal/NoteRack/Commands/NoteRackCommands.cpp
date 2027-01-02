#include "NoteRackCommands.hpp"

#include <Process/Commands/Properties.hpp>
#include <Process/Commands/SetControlValue.hpp>
#include <Process/Dataflow/CableCopy.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/PortSerialization.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Scenario/PasteAnchors.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioEditor.hpp>

#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <EffectSequencer/LaneChain.hpp>
#include <Nodal/Process.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/tools/ProjectFiles.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <NoteRack/PadEvents.hpp>
#include <NoteRack/PadPorts.hpp>
#include <NoteRack/Sampler.hpp>

#include <algorithm>

namespace NoteRack
{
using EffectSequencer::NewEffect;

Id<Process::Port> EditPads::newOutletId(const Model& model) const
{
  int32_t id = model.outletList().newOwnId().val();
  for(const auto& o : m_added)
    id = std::max(id, o.id.val() + 1);
  return Id<Process::Port>{id};
}

void EditPads::addOutlet(
    const Model& model, int32_t pad, const JsonValue& copy, bool named)
{
  JSONWriter w{copy.obj};
  const auto outlet = Process::load_outlet(w, nullptr);
  if(!outlet)
    return;
  const auto id = newOutletId(model);
  outlet->setId(Id<Process::Port>{id});
  OutletEdit o{
      .id = id,
      .pad = pad,
      .type = outlet->type(),
      .name = {},
      .saved = {},
      .named = named};
  DataStreamReader s{&o.saved};
  s.readFrom(*outlet);
  m_added.push_back(std::move(o));
}

void EditPads::addOutlet(
    const Model& model, int32_t pad, Process::PortType type, QString name)
{
  const auto id = newOutletId(model);
  const bool named = name.isEmpty();
  if(named)
    if(const auto p = model.pad(pad))
      name = ownOutletName(model.padName(*p), type);
  m_added.push_back(
      {.id = id,
       .pad = pad,
       .type = type,
       .name = std::move(name),
       .saved = {},
       .named = named});
}

void EditPads::removeOutlet(const Model& model, const Process::Outlet& outlet)
{
  OutletEdit o{
      .id = outlet.id(),
      .pad = model.outletList().padOf(outlet),
      .type = outlet.type(),
      .name = {},
      .saved = {},
      .named = model.outletList().isNamedAfterPad(outlet)};
  DataStreamReader s{&o.saved};
  s.readFrom(outlet);
  m_removed.push_back(std::move(o));

  const auto cables = Dataflow::saveCables(
      {const_cast<Process::Outlet*>(&outlet)}, score::IDocument::documentContext(model));
  m_cables.insert(m_cables.end(), cables.begin(), cables.end());
}

static void removeOutlets(Model& model, const std::vector<OutletEdit>& outlets)
{
  auto& list = model.outletList();
  for(const auto& o : outlets)
    if(auto port = list.find(false, o.id))
      list.remove(*port);
}

static Process::ControlInlet* rootNote(
    const Model& model, const Pad& pad, const score::DocumentContext& ctx)
{
  const auto graph = qobject_cast<const Nodal::Model*>(model.graph(pad));
  if(!graph || !pad.source)
    return nullptr;
  const auto source = graph->nodes.find(*pad.source);
  return source != graph->nodes.end()
             ? ctx.app.interfaces<PadSamplerList>().rootNote(*source)
             : nullptr;
}

//! The sound of a pad keeps its pitch when the note of the pad is another one: this
//! has to have it too, unless it was something else than the note before.
static Process::ControlInlet* rootToMove(
    const Model& model, const Pad& pad, uint8_t before, const score::DocumentContext& ctx)
{
  if(pad.sends || pad.note == before)
    return nullptr;
  const auto root = rootNote(model, pad, ctx);
  return root && ossia::convert<int>(root->value()) == before ? root : nullptr;
}

static void submitRootNote(
    Scenario::Command::Macro& m, const Model& model, const Pad& pad, uint8_t before,
    const score::DocumentContext& ctx)
{
  if(const auto root = rootToMove(model, pad, before, ctx))
    m.submit(new Process::SetControlValue{*root, int(pad.note)});
}

EditPads::EditPads(const Model& model, std::vector<Pad> pads)
    : m_model{model}
    , m_old{model.pads()}
    , m_new{std::move(pads)}
{
  const auto& ctx = score::IDocument::documentContext(model);
  for(const auto& pad : m_old)
    if(!pad.sends)
      if(const auto root = rootNote(model, pad, ctx);
         root && ossia::convert<int>(root->value()) == pad.note)
        m_roots.push_back(pad.id);
}

static const Pad* findPad(const std::vector<Pad>& pads, int32_t id)
{
  const auto it = ossia::find_if(pads, [id](auto& p) { return p.id == id; });
  return it != pads.end() ? &*it : nullptr;
}

void EditPads::setPads(
    Model& model, const std::vector<Pad>& pads, const score::DocumentContext& ctx) const
{
  const auto from = model.pads();
  model.setPads(pads);
  for(const auto id : m_roots)
  {
    const auto before = findPad(from, id), now = findPad(pads, id);
    if(!before || !now || before->note == now->note)
      continue;
    if(const auto root = rootNote(model, *now, ctx))
      root->setValue(int(now->sends ? findPad(m_old, id)->note : now->note));
  }
}

void EditPads::undo(const score::DocumentContext& ctx) const
{
  auto& model = m_model.find(ctx);
  removeOutlets(model, m_added);
  setPads(model, m_old, ctx);
  for(const auto& o : m_removed)
  {
    DataStreamWriter s{o.saved};
    if(auto port = Process::load_outlet(s, &model))
      model.outletList().insert(*port.release(), o.pad, o.named);
  }
  (void)Dataflow::restoreCables(m_cables, ctx);
}

void EditPads::redo(const score::DocumentContext& ctx) const
{
  auto& model = m_model.find(ctx);
  Dataflow::removeCables(m_cables, ctx);
  removeOutlets(model, m_removed);
  setPads(model, m_new, ctx);
  for(const auto& o : m_added)
  {
    if(!o.saved.isEmpty())
    {
      DataStreamWriter s{o.saved};
      if(auto port = Process::load_outlet(s, &model))
        model.outletList().insert(*port.release(), o.pad, o.named);
      continue;
    }
    auto port = Process::makePort(false, o.type, o.name, o.id, &model);
    if(auto outlet = qobject_cast<Process::Outlet*>(port))
    {
      outlet->setPropagate(o.type != Process::PortType::Message);
      model.outletList().insert(*outlet, o.pad, o.named);
    }
  }
}

static DataStreamInput& operator<<(DataStreamInput& s, const std::vector<OutletEdit>& v)
{
  s << int32_t(v.size());
  for(const auto& o : v)
    s << o.id << o.pad << o.type << o.name << o.saved << o.named;
  return s;
}

static DataStreamOutput& operator>>(DataStreamOutput& s, std::vector<OutletEdit>& v)
{
  int32_t n{};
  s >> n;
  v.resize(std::max(0, n));
  for(auto& o : v)
    s >> o.id >> o.pad >> o.type >> o.name >> o.saved >> o.named;
  return s;
}

void EditPads::serializeImpl(DataStreamInput& s) const
{
  s << m_model << m_old << m_new << m_cables << m_roots;
  NoteRack::operator<<(s, m_added);
  NoteRack::operator<<(s, m_removed);
}

void EditPads::deserializeImpl(DataStreamOutput& s)
{
  s >> m_model >> m_old >> m_new >> m_cables >> m_roots;
  NoteRack::operator>>(s, m_added);
  NoteRack::operator>>(s, m_removed);
}

static std::vector<Pad> withPad(const Model& model, int index, Pad p)
{
  auto pads = model.pads();
  if(index < 0 || index > std::ssize(pads))
    index = int(pads.size());
  pads.insert(pads.begin() + index, std::move(p));
  return pads;
}

static std::vector<Pad> withPad(const Model& model, const Pad& p)
{
  auto pads = model.pads();
  if(const auto it = ossia::find_if(pads, [&](auto& o) { return o.id == p.id; });
     it != pads.end())
    *it = p;
  return pads;
}

static void
submit(const Model& model, std::vector<Pad> pads, const score::DocumentContext& ctx)
{
  if(pads != model.pads())
    CommandDispatcher<>{ctx.commandStack}.submit(new EditPads{model, std::move(pads)});
}

//! The port of a Nodal of this type, as the processes in it see it. Made if it
//! is not there.
static const Process::Port* innerPort(
    Scenario::Command::Macro& m, const Nodal::Model& graph, bool input,
    Process::PortType type)
{
  const auto find = [&]() -> const Process::Port* {
    const auto ports = padPorts(graph);
    const Process::Port* port{};
    if(input)
      port = ports.notes;
    else if(const auto& outs = ports.of(type); !outs.empty())
      port = outs.front();
    const auto block = graph.portsNode(input);
    return port && block ? block->find(port->id()) : nullptr;
  };
  if(auto p = find())
    return p;
  if(auto cmd = graph.userPortList().makeAdd(input, type, {}))
    m.submit(cmd);
  return find();
}

//! One that takes what it makes: there is no cable to its controls.
static const Process::Inlet*
effectInlet(const Process::ProcessModel& process, Process::PortType type)
{
  if(type == Process::PortType::Midi || padPorts(process).of(type).empty())
    return nullptr;
  const auto it = ossia::find_if(process.inlets(), [&](const Process::Inlet* in) {
    return in->type() == type && !qobject_cast<const Process::ControlInlet*>(in);
  });
  return it != process.inlets().end() ? *it : nullptr;
}

//! From what the source was cabled to, to the process that takes its place.
static void replaceSource(
    Scenario::Command::Macro& m, const Nodal::Model& graph,
    const Process::ProcessModel& source, const Process::ProcessModel& process,
    const score::DocumentContext& ctx)
{
  auto& doc = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document);
  constexpr auto glutton = Process::CableType::ImmediateGlutton;
  const auto before = padPorts(source);
  const auto ports = padPorts(process);
  if(ports.notes)
  {
    bool cabled = false;
    if(before.notes)
    {
      const auto cables = before.notes->cables();
      for(auto& path : cables)
      {
        m.createCable(
            doc, path.find(ctx).source().find(ctx), *ports.notes, glutton);
        cabled = true;
      }
    }
    if(!cabled)
      if(auto notes = innerPort(m, graph, true, Process::PortType::Midi))
        m.createCable(doc, *notes, *ports.notes, glutton);
  }
  for(const auto type : outputTypes)
  {
    const auto& outs = ports.of(type);
    if(outs.empty())
      continue;
    std::vector<const Process::Port*> sinks;
    for(auto out : before.of(type))
      for(auto& path : out->cables())
        if(auto& sink = path.find(ctx).sink().find(ctx); !ossia::contains(sinks, &sink))
          sinks.push_back(&sink);
    if(sinks.empty())
      if(auto to = innerPort(m, graph, false, type))
        sinks.push_back(to);
    for(auto out : outs)
      for(auto sink : sinks)
        m.createCable(doc, *out, *sink, glutton);
  }
  m.submit(new Scenario::Command::RemoveChildProcess{graph, source});
}

//! The outputs stay on the right of what was added.
static void makeRoom(
    Scenario::Command::Macro& m, const Nodal::Model& graph,
    const Process::ProcessModel& added, const score::DocumentContext& ctx)
{
  const double right
      = added.position().x() + Scenario::nodeRect(added, ctx).right() + 40.;
  for(auto& child : graph.nodes)
    if(graph.ownsChild(child) && !child.inlets().empty()
       && child.position().x() < right)
      m.setProperty<Process::ProcessModel::p_position>(
          child, QPointF{right, child.position().y()});
}

//! Those that process nothing of the others: what controls them does not count.
static std::vector<const Process::ProcessModel*>
startsOf(const Nodal::Model& graph, const score::DocumentContext& ctx)
{
  std::vector<const Process::ProcessModel*> res;
  const auto fromAnother = [&](const Process::ProcessModel& child) {
    return ossia::any_of(child.inlets(), [&](const Process::Inlet* in) {
      return in->type() != Process::PortType::Message
             && ossia::any_of(in->cables(), [&](auto& path) {
        const auto from = qobject_cast<const Process::ProcessModel*>(
            path.find(ctx).source().find(ctx).parent());
        return from && from->parent() == &graph && !graph.ownsChild(*from);
      });
    });
  };
  for(auto& child : graph.nodes)
    if(!graph.ownsChild(child) && !fromAnother(child))
      res.push_back(&child);
  return res;
}

static bool makeTheSame(const PadPorts& a, const PadPorts& b) noexcept
{
  return ossia::any_of(
      outputTypes, [&](auto type) { return !a.of(type).empty() && !b.of(type).empty(); });
}

struct Inserted
{
  Process::ProcessModel* process{};
  OptionalId<Process::ProcessModel> replaced;
};

//! @p sources: what it may take the place of, the first ones first.
static Inserted insert(
    Scenario::Command::Macro& m, const Nodal::Model& graph, const NewEffect& made,
    const score::DocumentContext& ctx,
    const std::vector<const Process::ProcessModel*>& sources = {}, bool chosen = false)
{
  constexpr double margin = 40.;
  constexpr double column = 280.;
  double y = margin;
  for(auto& child : graph.nodes)
    if(!graph.ownsChild(child))
      y = std::max(y, child.position().y() + child.size().height() + margin);
  const auto process
      = EffectSequencer::createEffect(m, graph, made, QPointF{column / 2, y});
  if(!process)
    return {};
  const auto ports = padPorts(*process);
  const bool effect
      = !ports.notes && ossia::any_of(sources, [&](const auto* source) {
          const auto before = padPorts(*source);
          return ossia::any_of(outputTypes, [&](auto type) {
            return !before.of(type).empty() && effectInlet(*process, type);
          });
        });
  if(!effect)
  {
    const auto it = ossia::find_if(sources, [&](const auto* source) {
      return chosen || makeTheSame(padPorts(*source), ports);
    });
    if(it != sources.end())
    {
      const auto& source = **it;
      const auto id = source.id();
      m.setProperty<Process::ProcessModel::p_position>(*process, source.position());
      replaceSource(m, graph, source, *process, ctx);
      makeRoom(m, graph, *process, ctx);
      return {process, id};
    }
  }

  auto& doc = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document);
  constexpr auto glutton = Process::CableType::ImmediateGlutton;
  if(ports.notes)
    if(auto notes = innerPort(m, graph, true, Process::PortType::Midi))
      m.createCable(doc, *notes, *ports.notes, glutton);

  for(const auto type : outputTypes)
  {
    const auto& outs = ports.of(type);
    if(outs.empty())
      continue;
    const auto to = innerPort(m, graph, false, type);
    if(!to)
      continue;
    // One that takes what it makes goes after what is there.
    if(const auto takes = effectInlet(*process, type))
    {
      const auto cables = to->cables();
      for(auto& path : cables)
      {
        auto& cable = path.find(ctx);
        auto& from = cable.source().find(ctx);
        m.removeCable(doc, cable);
        m.createCable(doc, from, *takes, glutton);
      }
    }
    for(auto out : outs)
      m.createCable(doc, *out, *to, glutton);
  }
  makeRoom(m, graph, *process, ctx);
  return {process, {}};
}

//! The graph of the pad, made if there is none.
static Process::ProcessModel*
graphOf(Scenario::Command::Macro& m, const Model& model, const Pad& pad)
{
  if(auto g = model.graph(pad))
    return g;
  const auto made = m.createChildProcess(
      model, Metadata<ConcreteKey_k, Nodal::Model>::get(), {}, QPointF{});
  if(const auto graph = qobject_cast<const Nodal::Model*>(made))
  {
    innerPort(m, *graph, true, Process::PortType::Midi);
    addDefaultEvents(m, *graph);
  }
  return made;
}

static bool exists(const NewEffect& made, const score::DocumentContext& ctx)
{
  return ctx.app.interfaces<Process::ProcessFactoryList>().get(made.key);
}

static int32_t addPad(
    Scenario::Command::Macro& m, const Model& model, int index, uint8_t note,
    const NewEffect& made, const score::DocumentContext& ctx)
{
  if(std::ssize(model.pads()) >= Model::maxPads || !exists(made, ctx))
    return 0;
  Pad p;
  p.id = model.newPadId();
  p.note = note & 0x7F;
  const auto graph = graphOf(m, model, p);
  if(!graph)
    return 0;
  p.graph = graph->id();
  const auto process
      = insert(m, static_cast<const Nodal::Model&>(*graph), made, ctx).process;
  if(!process)
    return 0;
  p.source = process->id();
  const auto id = p.id;
  m.submit(new EditPads{model, withPad(model, index, std::move(p))});
  return id;
}

int32_t addPad(
    Scenario::Command::Macro& m, const Model& model, int index, uint8_t note)
{
  if(std::ssize(model.pads()) >= Model::maxPads)
    return 0;
  Pad p;
  p.id = model.newPadId();
  p.note = note & 0x7F;
  const auto id = p.id;
  m.submit(new EditPads{model, withPad(model, index, std::move(p))});
  return id;
}

int32_t
addPad(const Model& model, int index, uint8_t note, const score::DocumentContext& ctx)
{
  Scenario::Command::Macro m{new AddPadMacro, ctx};
  const auto id = addPad(m, model, index, note);
  if(id != 0)
    m.commit();
  return id;
}

int32_t addPad(
    Scenario::Command::Macro& m, const Model& model, int index, uint8_t note,
    const UuidKey<Process::ProcessModel>& key, const QString& data,
    const score::DocumentContext& ctx)
{
  const NewEffect made{key, data};
  return addPad(m, model, index, note, made, ctx);
}

int32_t addPad(
    const Model& model, int index, uint8_t note,
    const UuidKey<Process::ProcessModel>& key, const QString& data,
    const score::DocumentContext& ctx)
{
  Scenario::Command::Macro m{new AddPadMacro, ctx};
  const auto id = addPad(m, model, index, note, key, data, ctx);
  if(id != 0)
    m.commit();
  return id;
}

std::vector<const Process::ProcessModel*>
sourcesOf(const Model& model, const Pad& pad, const score::DocumentContext& ctx)
{
  const auto graph = qobject_cast<const Nodal::Model*>(model.graph(pad));
  if(!graph)
    return {};
  if(pad.source)
    if(const auto it = graph->nodes.find(*pad.source); it != graph->nodes.end())
      return {&*it};
  return startsOf(*graph, ctx);
}

static Process::ProcessModel* placeInPad(
    Scenario::Command::Macro& m, const Model& model, Pad pad, const NewEffect& made,
    const PadSource& where, const score::DocumentContext& ctx)
{
  const auto graph = qobject_cast<const Nodal::Model*>(graphOf(m, model, pad));
  if(!graph)
    return nullptr;
  std::vector<const Process::ProcessModel*> sources;
  if(!where)
  {
    sources = startsOf(*graph, ctx);
    if(const auto first = pad.source ? graph->nodes.find(*pad.source) : graph->nodes.end();
       first != graph->nodes.end())
    {
      ossia::remove_erase(sources, &*first);
      sources.insert(sources.begin(), &*first);
    }
  }
  else if(*where)
  {
    sources.push_back(*where);
  }
  const bool known
      = pad.source && graph->nodes.find(*pad.source) != graph->nodes.end();
  const auto [process, replaced] = insert(m, *graph, made, ctx, sources, bool(where));
  if(!process)
    return nullptr;
  if(pad.graph != graph->id() || (replaced && (!known || replaced == pad.source)))
  {
    pad.graph = graph->id();
    pad.source = process->id();
    m.submit(new EditPads{model, withPad(model, pad)});
  }
  return process;
}

bool placeInPad(
    Scenario::Command::Macro& m, const Model& model, int32_t id, const NewEffect& made,
    const PadSource& where, const score::DocumentContext& ctx)
{
  const auto pad = model.pad(id);
  return pad && exists(made, ctx) && placeInPad(m, model, *pad, made, where, ctx);
}

bool placeInPad(
    const Model& model, int32_t id, const NewEffect& made,
    const score::DocumentContext& ctx)
{
  Scenario::Command::Macro m{new InsertInPadMacro, ctx};
  if(!placeInPad(m, model, id, made, {}, ctx))
    return false;
  m.commit();
  return true;
}

int32_t placeInNewPad(
    Scenario::Command::Macro& m, const Model& model, uint8_t note, const NewEffect& made,
    const score::DocumentContext& ctx)
{
  return addPad(m, model, -1, note, made, ctx);
}

static Process::ProcessModel* insertInPad(
    const Model& model, int32_t id, const NewEffect& made,
    const score::DocumentContext& ctx)
{
  const auto pad = model.pad(id);
  if(!pad || !exists(made, ctx))
    return nullptr;
  Scenario::Command::Macro m{new InsertInPadMacro, ctx};
  if(const auto process = placeInPad(m, model, *pad, made, nullptr, ctx))
  {
    m.commit();
    return process;
  }
  return nullptr;
}

Process::ProcessModel* insertInPad(
    const Model& model, int32_t pad, const UuidKey<Process::ProcessModel>& key,
    const QString& data, const score::DocumentContext& ctx)
{
  return insertInPad(model, pad, NewEffect{key, data}, ctx);
}

Process::ProcessModel* insertInPad(
    const Model& model, int32_t pad, const Process::Preset& preset,
    const score::DocumentContext& ctx)
{
  return insertInPad(model, pad, EffectSequencer::fromPreset(preset), ctx);
}

static EditPads* withoutPad(const Model& model, int32_t id)
{
  auto pads = model.pads();
  ossia::remove_erase_if(pads, [&](auto& p) { return p.id == id; });
  for(auto& p : pads)
    ossia::remove_erase(p.cuts, id);

  auto edit = std::make_unique<EditPads>(model, std::move(pads));
  for(auto outlet : model.outletList().own(id))
    edit->removeOutlet(model, *outlet);
  return edit.release();
}

score::Command* Model::forgetChild(const Process::ProcessModel& child) const
{
  const auto it
      = ossia::find_if(m_pads, [&](const Pad& p) { return graph(p) == &child; });
  return it != m_pads.end() ? withoutPad(*this, it->id) : nullptr;
}

void removePad(Scenario::Command::Macro& m, const Model& model, int32_t id)
{
  const auto pad = model.pad(id);
  if(!pad)
    return;
  const auto graph = model.graph(*pad);
  m.submit(withoutPad(model, id));
  if(graph)
    m.submit(new Scenario::Command::RemoveChildProcess{model, *graph});
}

void removePad(const Model& model, int32_t id, const score::DocumentContext& ctx)
{
  if(!model.pad(id))
    return;
  Scenario::Command::Macro m{new RemovePadMacro, ctx};
  removePad(m, model, id);
  m.commit();
}

void setPad(const Model& model, Pad pad, const score::DocumentContext& ctx)
{
  const auto before = model.pad(pad.id);
  if(!before)
    return;
  pad.graph = before->graph;
  submit(model, withPad(model, pad), ctx);
}

void swapNotes(
    const Model& model, int32_t a, int32_t b, const score::DocumentContext& ctx)
{
  auto pads = model.pads();
  const auto find = [&](int32_t id) {
    return ossia::find_if(pads, [&](auto& p) { return p.id == id; });
  };
  const auto x = find(a), y = find(b);
  if(x == pads.end() || y == pads.end())
    return;
  std::swap(x->note, y->note);
  submit(model, std::move(pads), ctx);
}

void addPadOutlet(
    const Model& model, int32_t pad, Process::PortType type,
    const score::DocumentContext& ctx)
{
  if(!model.pad(pad) || model.outletList().own(pad, type))
    return;
  auto edit = std::make_unique<EditPads>(model, model.pads());
  edit->addOutlet(model, pad, type, {});
  CommandDispatcher<>{ctx.commandStack}.submit(edit.release());
}

void removePadOutlet(
    const Model& model, int32_t pad, Process::PortType type,
    const score::DocumentContext& ctx)
{
  const auto outlet = model.outletList().own(pad, type);
  if(!outlet)
    return;
  auto edit = std::make_unique<EditPads>(model, model.pads());
  edit->removeOutlet(model, *outlet);
  CommandDispatcher<>{ctx.commandStack}.submit(edit.release());
}

Process::Preset
savePad(const Model& model, int32_t id, const score::DocumentContext& ctx)
{
  Process::Preset p;
  const auto found = model.pad(id);
  if(!found)
    return p;
  auto pad = *found;
  pad.cuts.clear();
  pad.solo = false;

  p.name = model.padName(pad);
  p.key = {Metadata<ConcreteKey_k, Model>::get(), {}};

  std::vector<const Process::ProcessModel*> graphs;
  if(const auto graph = model.graph(pad))
    graphs.push_back(graph);
  JSONReader r;
  r.stream.StartObject();
  r.obj["OnePad"] = true;
  r.obj["Pads"] = std::vector<Pad>{pad};
  r.stream.Key("Nodes");
  r.stream.StartArray();
  for(const auto graph : graphs)
    r.readFrom(*graph);
  r.stream.EndArray();
  // From the rack, as for all of it
  r.obj["Cables"] = Process::cablesToCopy(
      graphs, std::vector<Path<Process::ProcessModel>>(graphs.size(), model), ctx);
  r.stream.EndObject();
  p.data = r.toByteArray();
  return p;
}

bool isPadPreset(const Process::Preset& preset)
{
  if(preset.key.key != Metadata<ConcreteKey_k, Model>::get())
    return false;
  const auto doc = readJson(preset.data);
  return doc.IsObject() && doc.HasMember("OnePad");
}

int32_t loadPad(
    Scenario::Command::Macro& m, const Model& model, int32_t id,
    std::optional<uint8_t> note, const Process::Preset& preset)
{
  auto entered = preset;
  entered.enterProject(
      score::pathRoots(score::IDocument::documentContext(model)));
  const auto doc = readJson(entered.data);
  std::vector<Pad> saved;
  if(doc.IsObject())
    if(const auto v = JSONWriter{doc}.obj.tryGet("Pads"); v && v->obj.IsArray())
      saved <<= *v;
  if(saved.empty())
    return 0;
  auto pad = std::move(saved.front());
  const auto before = pad.note;

  auto pads = model.pads();
  const auto there = ossia::find_if(pads, [&](const Pad& p) { return p.id == id; });
  if(there == pads.end() && std::ssize(pads) >= Model::maxPads)
    return 0;

  std::unique_ptr<Scenario::Command::PasteChildProcesses> paste;
  if(pad.graph)
  {
    paste = EffectSequencer::pasteGraph(model, doc, *pad.graph);
    if(!paste)
      return 0;
    pad.graph = paste->processIds().front();
  }

  const Process::ProcessModel* replaced{};
  if(there != pads.end())
  {
    replaced = model.graph(*there);
    pad.id = there->id;
    pad.note = there->note;
    pad.cuts = there->cuts;
    pad.solo = there->solo;
    *there = pad;
  }
  else
  {
    pad.id = model.newPadId();
    pad.note = model.freePlace(note.value_or(pad.note));
    pads.push_back(pad);
  }
  if(paste)
    m.submit(paste.release());
  submitRootNote(m, model, pad, before, score::IDocument::documentContext(model));
  m.submit(new EditPads{model, std::move(pads)});
  if(replaced)
    m.submit(new Scenario::Command::RemoveChildProcess{model, *replaced});
  return pad.id;
}

QByteArray copyPads(
    const Model& model, const std::vector<int32_t>& ids,
    const score::DocumentContext& ctx)
{
  std::vector<Pad> pads;
  std::vector<const Process::ProcessModel*> graphs;
  for(const auto& p : model.pads())
  {
    if(!ossia::contains(ids, p.id))
      continue;
    pads.push_back(p);
    if(auto g = model.graph(p))
      graphs.push_back(g);
  }

  JSONReader r;
  r.stream.StartObject();
  r.obj["Pads"] = pads;
  r.stream.Key("Processes");
  r.stream.StartArray();
  for(auto g : graphs)
    r.readFrom(*g);
  r.stream.EndArray();
  r.obj["Cables"] = Process::cablesToCopy(graphs, ctx);
  r.stream.Key("Outlets");
  r.stream.StartArray();
  for(const auto& p : pads)
    for(const auto outlet : model.outletList().own(p.id))
    {
      r.stream.StartObject();
      r.obj["Pad"] = p.id;
      r.obj["Named"] = model.outletList().isNamedAfterPad(*outlet);
      r.stream.Key("Port");
      r.readFrom(*outlet);
      r.stream.EndObject();
    }
  r.stream.EndArray();
  r.obj["OriginDocument"] = score::IDocument::copyOrigin(ctx.document);
  r.obj["Rack"] = score::IDocument::unsafe_path(model);
  r.stream.EndObject();
  return r.toByteArray();
}

//! The pads that a copy names are those of this rack
static bool isCopiedFrom(
    const rapidjson::Document& copy, const Model& model, const score::DocumentContext& ctx)
{
  if(!Scenario::copiedFromHere(copy, ctx))
    return false;
  const JSONWriter w{copy};
  const auto rack = w.obj.tryGet("Rack");
  if(!rack)
    return false;
  ObjectPath path;
  path <<= *rack;
  return path == score::IDocument::unsafe_path(model);
}

std::vector<int32_t> pastePads(
    const Model& model, int index, const QByteArray& copy,
    const score::DocumentContext& ctx, std::optional<uint8_t> note)
{
  std::vector<int32_t> res;
  auto doc = readJson(copy);
  if(!doc.IsObject())
    return res;
  std::vector<Pad> pads;
  const auto processes = doc.FindMember("Processes");
  {
    const JSONWriter w{doc};
    if(auto v = w.obj.tryGet("Pads"); v && v->obj.IsArray())
      pads <<= *v;
  }
  if(pads.empty() || processes == doc.MemberEnd() || !processes->value.IsArray()
     || model.pads().size() + pads.size() > std::size_t(Model::maxPads))
    return res;

  Scenario::Command::Macro m{new PastePadsMacro, ctx};
  int32_t next = model.newPadId();
  std::vector<std::pair<int32_t, int32_t>> renamed;
  for(const auto& p : pads)
    renamed.emplace_back(p.id, next++);

  for(auto& p : pads)
  {
    // One at a time, as one that is unknown here is left out.
    JSONReader one;
    one.stream.StartObject();
    one.stream.Key("Processes");
    one.stream.StartArray();
    for(const auto& node : processes->value.GetArray())
      if(node.IsObject() && node.HasMember("id") && node["id"].IsInt() && p.graph
         && node["id"].GetInt() == p.graph->val())
        node.Accept(one.stream);
    one.stream.EndArray();
    if(const auto cables = doc.FindMember("Cables"); cables != doc.MemberEnd())
    {
      one.stream.Key("Cables");
      cables->value.Accept(one.stream);
    }
    one.stream.EndObject();

    p.graph = {};
    if(auto content = readJson(one.toByteArray()); !content["Processes"].Empty())
    {
      auto paste = std::make_unique<Scenario::Command::PasteChildProcesses>(
          content, model, QPointF{});
      if(paste->processIds().size() == 1)
      {
        p.graph = paste->processIds().front();
        m.submit(paste.release());
      }
    }
  }

  auto all = model.pads();
  const bool here = isCopiedFrom(doc, model, ctx);
  index = index < 0 ? int(all.size()) : std::min(index, int(all.size()));
  const auto free = [&](int from) {
    for(int i = 0; i < 128; i++)
    {
      const auto n = uint8_t((from + i) & 0x7F);
      if(!ossia::any_of(all, [n](auto& o) { return o.note == n; }))
        return n;
    }
    return uint8_t(from);
  };
  for(auto& p : pads)
  {
    const auto it = ossia::find_if(renamed, [&](auto& r) { return r.first == p.id; });
    p.id = it->second;
    const auto before = p.note;
    p.note = free(note ? *std::exchange(note, {}) : p.note);
    submitRootNote(m, model, p, before, ctx);
    for(auto& c : p.cuts)
    {
      const auto r = ossia::find_if(renamed, [&](auto& r) { return r.first == c; });
      if(r != renamed.end())
        c = r->second;
      else if(!here || !model.pad(c))
        c = 0;
    }
    ossia::remove_erase(p.cuts, 0);
    res.push_back(p.id);
    all.insert(all.begin() + index++, p);
  }
  auto edit = std::make_unique<EditPads>(model, std::move(all));
  if(const auto outlets = doc.FindMember("Outlets");
     outlets != doc.MemberEnd() && outlets->value.IsArray())
    for(const auto& outlet : outlets->value.GetArray())
    {
      const JSONWriter w{outlet};
      const auto pad = w.obj.tryGet("Pad"), port = w.obj.tryGet("Port"),
                 named = w.obj.tryGet("Named");
      if(!pad || !port)
        continue;
      const auto it = ossia::find_if(
          renamed, [id = pad->toInt()](auto& r) { return r.first == id; });
      if(it != renamed.end())
        edit->addOutlet(model, it->second, *port, named && named->toBool());
    }
  m.submit(edit.release());
  m.commit();
  return res;
}
}
