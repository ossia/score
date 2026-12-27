#include "Edit.hpp"

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/PortSerialization.hpp>
#include <Process/Process.hpp>
#include <Process/TimeValueSerialization.hpp>

#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Commands/Scenario/PasteAnchors.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Clips/ClipPorts.hpp>
#include <Clips/Commands/Forwarding.hpp>
#include <Clips/Track/Copy.hpp>
#include <Clips/Track/TrackModel.hpp>
#include <Dataflow/Commands/CableHelpers.hpp>
#include <Dataflow/UserPorts.hpp>
#include <Nodal/Ports.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/EntityMapSerialization.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/serialization/VariantSerialization.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>

#include <algorithm>
#include <optional>

namespace Clips
{
namespace
{
template <typename T>
QByteArray save(const T& clip)
{
  QByteArray res;
  DataStream::Serializer s{&res};
  s.readFrom(clip);
  return res;
}

template <typename T>
std::unique_ptr<T>
load(const QByteArray& data, const score::DocumentContext& ctx, QObject* parent)
{
  DataStream::Deserializer s{data};
  return std::make_unique<T>(s, ctx, parent);
}

template <typename T>
std::unique_ptr<T>
clone(const T& source, const score::DocumentContext& ctx, QObject* parent)
{
  auto res = load<T>(save(source), ctx, parent);
  forgetCables(*res);
  return res;
}

template <typename Owner>
QObject* parentIn(const Owner& owner) noexcept
{
  return const_cast<Owner*>(&owner);
}

bool isIn(const ObjectPath& path, const ObjectPath& parent)
{
  const auto& p = path.vec();
  const auto& q = parent.vec();
  return p.size() > q.size() && std::equal(q.begin(), q.end(), p.begin());
}

ObjectPath replaced(const ObjectPath& path, const ObjectPath& from, const ObjectPath& to)
{
  std::vector<ObjectIdentifier> vec{to.vec().begin(), to.vec().end()};
  vec.insert(vec.end(), path.vec().begin() + from.vec().size(), path.vec().end());
  return ObjectPath{std::move(vec)};
}

template <typename Owner>
ObjectPath pathIn(const Owner& owner, const Id<ClipOf<Owner>>& id)
{
  return score::IDocument::path(owner).extend(id).unsafePath();
}

Placement bounded(Placement p) noexcept
{
  p.start = std::max(p.start, TimeVal::zero());
  p.settings = p.settings.bounded();
  return p;
}

void write(DataStreamInput& s, const ClipSettings& c)
{
  s << c.contentStart << c.length << c.loopStart << c.loopLength << c.fadeIn << c.fadeOut << c.fadeInBefore
    << c.fadeInAfter << c.fadeOutBefore << c.fadeOutAfter << c.fadeInBend
        << c.fadeOutBend << c.gain
    << (int32_t)c.end << c.crossfade;
}

void read(DataStreamOutput& s, ClipSettings& c)
{
  int32_t end{};
  s >> c.contentStart >> c.length >> c.loopStart >> c.loopLength >> c.fadeIn >> c.fadeOut >> c.fadeInBefore
      >> c.fadeInAfter >> c.fadeOutBefore >> c.fadeOutAfter >> c.fadeInBend
        >> c.fadeOutBend >> c.gain >> end
      >> c.crossfade;
  c.end = EndMode{end};
}

void write(DataStreamInput& s, const Placement& p)
{
  s << p.start << p.layer << p.muted;
  write(s, p.settings);
}

void read(DataStreamOutput& s, Placement& p)
{
  s >> p.start >> p.layer >> p.muted;
  read(s, p.settings);
}

template <typename Owner>
void write(DataStreamInput& s, const ClipsEdit<Owner>& e)
{
  s << e.owner << (int32_t)e.changed.size();
  for(const auto& c : e.changed)
  {
    s << c.id;
    write(s, c.before);
    write(s, c.after);
  }
  s << e.removed << e.added;
}

template <typename Owner>
void read(DataStreamOutput& s, ClipsEdit<Owner>& e)
{
  int32_t changes{};
  s >> e.owner >> changes;
  e.changed.resize(changes);
  for(auto& c : e.changed)
  {
    s >> c.id;
    read(s, c.before);
    read(s, c.after);
  }
  s >> e.removed >> e.added;
}

template <typename Owner>
bool isEmpty(const ClipsEdit<Owner>& e) noexcept
{
  return e.changed.empty() && e.removed.empty() && e.added.empty();
}

template <typename Owner>
void removeClips(Owner& owner, const std::vector<typename ClipsEdit<Owner>::Saved>& clips)
{
  for(const auto& [id, data] : clips)
    owner.clips.remove(id);
}

Process::Port* loadPort(const QByteArray& saved, bool input, QObject* parent)
{
  DataStream::Deserializer s{saved};
  if(input)
    return Process::load_inlet(s, parent).release();
  return Process::load_outlet(s, parent).release();
}

void addOutlets(const TrackEdit& e, const score::DocumentContext& ctx)
{
  auto& owner = e.owner.find(ctx);
  auto& ports = static_cast<Dataflow::UserPortList&>(*owner.userPorts());
  for(const auto& [id, type] : e.outlets)
  {
    if(!ports.canAdd(false, type))
      continue;
    const auto port = Process::makePort(
        false, type, Process::portTypeKey(type) + QStringLiteral(" Out"), id, &owner);
    if(!port)
      continue;
    // It still goes where it went without this outlet
    static_cast<Process::Outlet*>(port)->setPropagate(true);
    ports.insert(*port, -1);
  }
  for(const auto& p : e.ports)
    if(!ports.find(p.input, p.id))
      if(const auto port = loadPort(p.saved, p.input, &owner))
        ports.insert(*port, -1);
}

void removeOutlets(const TrackEdit& e, const score::DocumentContext& ctx)
{
  auto& ports = static_cast<Dataflow::UserPortList&>(*e.owner.find(ctx).userPorts());
  for(const auto& [id, type] : e.outlets)
    if(auto port = ports.find(false, id))
      ports.remove(*port);
  for(const auto& p : e.ports)
    if(auto port = ports.find(p.input, p.id))
      ports.remove(*port);
}

template <typename T>
QByteArray savePort(const T& port)
{
  const auto save = [](const T& o) {
    QByteArray res;
    DataStream::Serializer s{&res};
    s.readFrom(o);
    return res;
  };
  auto res = save(port);
  if(port.cables().empty())
    return res;
  // They are restored after the port.
  QObject parent;
  DataStream::Deserializer s{res};
  const auto copy = [&] {
    if constexpr(std::is_same_v<T, Process::Inlet>)
      return Process::load_inlet(s, &parent);
    else
      return Process::load_outlet(s, &parent);
  }();
  if(copy)
  {
    forgetCables(parent);
    res = save(*copy);
  }
  return res;
}

QByteArray saveAnyPort(const Process::Port& port)
{
  if(const auto in = qobject_cast<const Process::Inlet*>(&port))
    return savePort(*in);
  return savePort(static_cast<const Process::Outlet&>(port));
}

template <typename Owner>
void addClips(
    Owner& owner, const std::vector<typename ClipsEdit<Owner>::Saved>& clips,
    const score::DocumentContext& ctx)
{
  for(const auto& [id, data] : clips)
    owner.clips.add(load<ClipOf<Owner>>(data, ctx, &owner).release());
}

//! The gain can have changed since without a command, from a device: it is only set by
//! what changed it.
template <typename Clip, typename Place>
void setPlacement(Clip& clip, Place to, const Place& from)
{
  if(to.settings.gain == from.settings.gain)
    to.settings.gain = clip.clip().settings().gain;
  clip.setPlacement(to);
}

template <typename Owner>
void redoChanges(const ClipsEdit<Owner>& e, const score::DocumentContext& ctx)
{
  auto& owner = e.owner.find(ctx);
  // What follows a clip may remove another
  for(const auto& c : e.changed)
    if(const auto it = owner.clips.find(c.id); it != owner.clips.end())
      setPlacement(*it, c.after, c.before);
  removeClips(owner, e.removed);
}

template <typename Owner>
void undoChanges(const ClipsEdit<Owner>& e, const score::DocumentContext& ctx)
{
  auto& owner = e.owner.find(ctx);
  addClips(owner, e.removed, ctx);
  for(const auto& c : e.changed)
    setPlacement(owner.clips.at(c.id), c.before, c.after);
}
}

bool Edit::empty() const noexcept
{
  return ossia::all_of(tracks, [](const auto& t) { return isEmpty(t); });
}

bool Edit::changesNothing() const noexcept
{
  const auto same = [](const auto& c) { return c.before == c.after; };
  const auto none = [&](const auto& e) {
    return e.added.empty() && e.removed.empty() && ossia::all_of(e.changed, same);
  };
  return ossia::all_of(
      tracks, [&](const auto& t) { return none(t) && t.outlets.empty() && t.ports.empty(); });
}

void Edit::redo(const score::DocumentContext& ctx) const
{
  Dataflow::removeCables(removedCables, ctx);
  for(const auto& t : tracks)
  {
    redoChanges(t, ctx);
    addOutlets(t, ctx);
  }
  for(const auto& t : tracks)
    addClips(t.owner.find(ctx), t.added, ctx);
  (void)Dataflow::restoreCables(addedCables, ctx);
  for(const auto& t : tracks)
    t.owner.find(ctx).clipsChanged();
}

void Edit::undo(const score::DocumentContext& ctx) const
{
  Dataflow::removeCables(addedCables, ctx);
  for(const auto& t : tracks)
    removeClips(t.owner.find(ctx), t.added);
  for(const auto& t : tracks)
    undoChanges(t, ctx);
  for(const auto& t : tracks)
    removeOutlets(t, ctx);
  (void)Dataflow::restoreCables(removedCables, ctx);
  for(const auto& t : tracks)
    t.owner.find(ctx).clipsChanged();
}

void Edit::write(DataStreamInput& s) const
{
  s << (int32_t)tracks.size() << int32_t{0};
  for(const auto& t : tracks)
  {
    Clips::write(s, t);
    s << (int32_t)t.outlets.size();
    for(const auto& [id, type] : t.outlets)
      s << id << (int32_t)type;
    s << (int32_t)t.ports.size();
    for(const auto& p : t.ports)
      s << p.id << p.saved << p.input;
  }
  s << removedCables << addedCables;
}

void Edit::read(DataStreamOutput& s)
{
  int32_t n{}, reserved{};
  s >> n >> reserved;
  tracks.resize(n);
  for(auto& t : tracks)
  {
    Clips::read(s, t);
    int32_t outlets{};
    s >> outlets;
    t.outlets.resize(outlets);
    for(auto& [id, type] : t.outlets)
    {
      int32_t v{};
      s >> id >> v;
      type = Process::PortType{v};
    }
    int32_t ports{};
    s >> ports;
    t.ports.resize(ports);
    for(auto& p : t.ports)
      s >> p.id >> p.saved >> p.input;
  }
  s >> removedCables >> addedCables;
}

template <typename Owner>
struct EditBuilder::Planned
{
  Id<ClipOf<Owner>> id;
  //! In the document
  const ClipOf<Owner>* existing{};
  //! What it becomes, when it is not only placed elsewhere
  std::unique_ptr<ClipOf<Owner>> made;
  Origin origin{};
  PlaceOf<Owner> placement;
  bool removed{};

  const ClipOf<Owner>* object() const noexcept { return made ? made.get() : existing; }
};

template <typename Owner>
struct EditBuilder::PlannedOwner
{
  const Owner* owner{};
  std::vector<Planned<Owner>> clips;
  ossia::hash_map<int32_t, std::size_t> index;
  int32_t lastId{};

  Planned<Owner>& at(const Id<ClipOf<Owner>>& id)
  {
    auto it = index.find(id.val());
    SCORE_ASSERT(it != index.end());
    return clips[it->second];
  }

  Planned<Owner>& add(Planned<Owner> p)
  {
    lastId = std::max(lastId, p.id.val());
    index[p.id.val()] = clips.size();
    return clips.emplace_back(std::move(p));
  }
};

EditBuilder::EditBuilder(const score::DocumentContext& ctx)
    : m_ctx{ctx}
{
}

EditBuilder::~EditBuilder() = default;

bool EditBuilder::canMove(const TrackClip& clip, const Track::Model& to) noexcept
{
  return !Scenario::Command::ReparentProcess::isInside(to, clip);
}

const Track::Model& EditBuilder::owner(const TrackClip& clip)
{
  return *safe_cast<const Track::Model*>(clip.parent());
}

template <typename Owner>
auto EditBuilder::plans() const -> Plans<Owner>&
{
  return m_tracks;
}

template <typename Owner>
auto EditBuilder::plan(const Owner& owner) const -> PlannedOwner<Owner>&
{
  auto& all = plans<Owner>();
  for(auto& t : all)
    if(t->owner == &owner)
      return *t;

  auto& t = *all.emplace_back(std::make_unique<PlannedOwner<Owner>>());
  t.owner = &owner;
  t.clips.reserve(owner.clips.size() + 8);
  t.index.reserve(owner.clips.size() + 8);
  for(const auto& clip : owner.clips)
    t.add({.id = clip.id(), .existing = &clip, .made = {}, .placement = clip.placement()});
  return t;
}

template <typename Owner>
auto EditBuilder::clips(const Owner& owner) const -> std::vector<PlacedClip<Owner>>
{
  std::vector<PlacedClip<Owner>> res;
  const auto& t = plan(owner);
  res.reserve(t.clips.size());
  for(const auto& c : t.clips)
    if(!c.removed)
      res.push_back({c.id, c.object(), c.placement});
  return res;
}

template <typename Owner>
PlaceOf<Owner>
EditBuilder::placementOf(const Owner& owner, const Id<ClipOf<Owner>>& id) const
{
  return plan(owner).at(id).placement;
}

template <typename Owner>
void EditBuilder::place(
    const Owner& owner, const Id<ClipOf<Owner>>& id, const PlaceOf<Owner>& p)
{
  auto next = bounded(p);
  auto& placed = plan(owner).at(id).placement;
  placed = std::move(next);
}

template <typename Owner>
void EditBuilder::remove(const Owner& owner, const Id<ClipOf<Owner>>& id)
{
  plan(owner).at(id).removed = true;
}

template <typename T>
EditBuilder::Origin EditBuilder::originOf(const T& clip) const
{
  const auto& from = owner(clip);
  auto& planned = plan(from);
  const auto it = planned.index.find(clip.id().val());
  // One that was kept aside, as those of a record can be
  if(it == planned.index.end() || planned.clips[it->second].object() != &clip)
    return {};
  const auto& c = planned.clips[it->second];
  if(c.existing)
    return {c.existing, pathIn(from, clip.id())};
  return c.origin;
}

template <typename Owner>
bool EditBuilder::gives(const Planned<Owner>& clip, Process::PortType type) const
{
  if(leaves(clip.object()->content(), type))
    return true;
  if(clip.existing && isCabledOut(clip.existing->clip(), type))
    return true;
  if(const auto from = qobject_cast<const TrackClip*>(clip.origin.clip))
    return isCabledOut(from->clip(), type);

  const auto port = clip.made ? output(clip.made->clip(), type) : nullptr;
  return port && ossia::any_of(m_loadedCables, [&](const Process::CableData& c) {
    const auto& sink = c.sink.unsafePath();
    return isIn(sink, clip.origin.path) && sink.vec().back().id() == port->id().val();
  });
}

template <typename Owner>
Id<ClipOf<Owner>> EditBuilder::insert(
    const Owner& owner, std::unique_ptr<ClipOf<Owner>> clip, Origin origin,
    const Fill<Owner>& fill, bool keepId)
{
  auto& t = plan(owner);
  auto id = clip->id();
  const auto same = t.index.find(id.val());
  if(!keepId || (same != t.index.end() && !t.clips[same->second].removed))
    id = Id<ClipOf<Owner>>{t.lastId + 1};
  clip->setId(id);
  if(fill)
    fill(*clip);
  const auto p = clip->placement();
  t.add({.id = id, .made = std::move(clip), .origin = std::move(origin), .placement = p});
  return id;
}

Id<TrackClip> EditBuilder::create(
    const Track::Model& track, TimeVal start, TimeVal contentDuration,
    const Fill<Track::Model>& fill)
{
  const Id<TrackClip> id{plan(track).lastId + 1};
  return insert(
      track,
      std::make_unique<TrackClip>(id, start, contentDuration, m_ctx, parentIn(track)),
      {}, fill);
}

template <typename Owner>
Id<ClipOf<Owner>> EditBuilder::load(
    const Owner& owner, const rapidjson::Value& clip, const ObjectPath& from,
    const Fill<Owner>& fill, bool keepId)
{
  JSONObject::Deserializer s{clip};
  const auto id = insert(
      owner, std::make_unique<ClipOf<Owner>>(s, m_ctx, parentIn(owner)), {nullptr, from},
      fill, keepId);
  m_copies.push_back({from, pathIn(owner, id), true});
  return id;
}

template <typename T, typename Owner>
Id<ClipOf<Owner>> EditBuilder::copy(
    const T& source, const Owner& to, const PlaceOf<Owner>& p, CopiedCables cables,
    const Fill<Owner>& fill)
{
  auto origin = originOf(source);
  std::unique_ptr<ClipOf<Owner>> clip;
  if constexpr(std::is_same_v<T, ClipOf<Owner>>)
    clip = clone(source, m_ctx, parentIn(to));
  else
    clip = std::make_unique<ClipOf<Owner>>(
        Id<ClipOf<Owner>>{0}, source.clip(), source.metadata(), m_ctx, parentIn(to));
  const auto id = insert(to, std::move(clip), origin, [&](ClipOf<Owner>& c) {
    c.setPlacement(p);
    if(fill)
      fill(c);
  });
  if(origin.clip)
    m_copied.emplace_back(origin.clip, cables);
  if(!origin.path.vec().empty())
    m_copies.push_back({origin.path, pathIn(to, id), !origin.clip});
  return id;
}

template <typename T, typename Owner>
Id<ClipOf<Owner>>
EditBuilder::move(const T& source, const Owner& to, const PlaceOf<Owner>& p)
{
  std::unique_ptr<ClipOf<Owner>> clip;
  if constexpr(std::is_same_v<T, ClipOf<Owner>>)
    clip = clone(source, m_ctx, parentIn(to));
  else
    clip = std::make_unique<ClipOf<Owner>>(
        Id<ClipOf<Owner>>{0}, source.clip(), source.metadata(), m_ctx, parentIn(to));
  clip->setPlacement(p);
  remove(source);
  const auto id = insert(
      to, std::move(clip), {&source, pathIn(owner(source), source.id())}, {});
  m_moves.emplace_back(pathIn(owner(source), source.id()), pathIn(to, id));
  return id;
}

template <typename T>
void EditBuilder::modify(
    const T& source, const std::type_identity_t<std::function<void(T&)>>& fill)
{
  const auto& in = owner(source);
  auto& c = plan(in).at(source.id());
  if(!c.made)
  {
    c.made = clone(source, m_ctx, parentIn(in));
    const auto path = pathIn(in, source.id());
    m_moves.emplace_back(path, path);
  }
  fill(*c.made);
}

void EditBuilder::addCopied(const rapidjson::Value& copy)
{
  m_loadedCables = copiedCables(copy);
  m_loadedFromHere = Scenario::copiedFromHere(copy, m_ctx);
}

namespace
{
const Dataflow::UserPortList& portListOf(const Track::Model& t)
{
  return t.forwardedPorts();
}
}

template <typename Owner, typename E>
void EditBuilder::matchPorts(
    const PlannedOwner<Owner>& plan, E& edit, Edit::Cables& cables,
    std::vector<Process::CableData>& created, bool input) const
{
  const auto& owner = *plan.owner;
  const auto here = score::IDocument::path(owner).unsafePath();
  // Inside of the clips, the inlets are heard from outlets.
  const auto inside = [&](auto& data) -> auto& {
    return (input ? data.source : data.sink).unsafePath();
  };
  const auto outside = [&](auto& data) -> auto& {
    return (input ? data.sink : data.source).unsafePath();
  };
  const auto forCables = [&](auto f) {
    for(auto& [id, data] : cables)
      f(data);
    for(auto& data : created)
      f(data);
  };
  struct Port
  {
    Id<Process::Port> id;
    Process::PortType type{};
  };
  auto& added = edit.ports;
  std::vector<Port> isAdded;
  isAdded.reserve(added.size());
  for(const auto& p : added)
  {
    QObject parent;
    const auto port = p.input == input ? loadPort(p.saved, input, &parent) : nullptr;
    if(!port || !isInClips(*port))
      continue;
    isAdded.push_back({p.id, port->type()});
  }
  const auto portsOfPlace = [&] {
    std::vector<Port> res;
    const auto take = [&](const auto& all) {
      for(const auto p : all)
        res.push_back({p->id(), p->type()});
    };
    take(portsInClips(owner.forwardedPorts(), input));
    res.insert(res.end(), isAdded.begin(), isAdded.end());
    return res;
  };
  const auto hasOutlet = [&](Process::PortType type) {
    return ossia::any_of(
               owner.forwardedPorts().outlets(),
               [&](const Process::Outlet* o) { return o->type() == type; })
           || ossia::any_of(
               edit.outlets, [&](const auto& o) { return o.second == type; });
  };
  const auto count = [&] {
    return edit.outlets.size() + added.size();
  };

  for(auto& c : plan.clips)
  {
    if(c.removed || !c.made)
      continue;
    auto block = portsOf(c.made->clip(), input, m_ctx);
    const auto resave = [&] {
      const auto saved
          = ossia::find_if(edit.added, [&](const auto& a) { return a.first == c.id; });
      if(saved != edit.added.end())
        saved->second = save(*c.made);
    };
    if(!input)
      for(const auto type : clipOutputTypes)
        if(const auto port = output(c.made->clip(), type); port && !hasOutlet(type))
          block.remove(*port);
    const auto node = block.node();
    if(!node)
    {
      resave();
      continue;
    }

    const auto there = portsOfPlace();
    const auto& from = c.origin.path.vec();
    const bool same
        = c.existing
          || (from.size() == here.vec().size() + 1
              && std::equal(here.vec().begin(), here.vec().end(), from.begin()));
    ossia::small_vector<Id<Process::Port>, 8> taken;
    ossia::small_vector<std::pair<Process::Port*, Id<Process::Port>>, 8> matched;
    const auto match = [&](Process::Port* port, auto accept) {
      const auto it = ossia::find_if(there, [&](const Port& p) {
        return p.type == port->type() && !ossia::contains(taken, p.id) && accept(p);
      });
      if(it == there.end())
        return false;
      taken.push_back(it->id);
      matched.emplace_back(port, it->id);
      return true;
    };

    // 1. The ports it had, then the others in their order
    std::vector<Process::Port*> left;
    const auto take = [&](const auto& all) {
      for(const auto port : all)
        if(port->id().val() < Dataflow::UserPortList::firstReservedId
           && !(same && match(port, [&](const Port& p) { return p.id == port->id(); })))
          left.push_back(port);
    };
    if(input)
      take(node->outlets());
    else
      take(node->inlets());
    std::vector<Process::Port*> lost;
    for(const auto port : left)
      if(!match(port, [](const Port&) { return true; }))
        lost.push_back(port);

    // 2. New ones for what is used
    for(const auto port : lost)
    {
      const auto path = score::IDocument::path(*port).unsafePath();
      bool used = false;
      forCables([&](const auto& data) { used |= inside(data) == path; });
      if(!used)
      {
        block.remove(*port);
        continue;
      }
      const Id<Process::Port> id{portListOf(owner).newId().val() + int32_t(count())};
      auto name = port->name();
      QObject parent;
      const auto made = Process::makePort(input, port->type(), name, id, &parent);
      if(!made)
        continue;

      const auto source = c.existing ? c.existing : c.origin.clip;
      const auto process
          = source ? qobject_cast<Process::ProcessModel*>(source->parent()) : nullptr;
      const auto ports
          = process ? dynamic_cast<const Dataflow::UserPortList*>(process->userPorts())
                    : nullptr;
      if(const auto was = ports ? ports->find(input, port->id()) : nullptr)
      {
        made->setAddress(was->address());
        auto to = here.vec();
        to.emplace_back(made->objectName(), id.val());
        const ObjectPath end{std::move(to)};
        for(const auto& cable : was->cables())
          if(const auto model = cable.try_find(m_ctx))
          {
            auto data = model->toCableData();
            outside(data) = end;
            created.push_back(std::move(data));
          }
      }
      added.push_back({id, saveAnyPort(*made), input});
      isAdded.push_back({id, port->type()});
      matched.emplace_back(port, id);
    }

    // 3. The ports get the identifiers of what they are for
    std::vector<std::pair<ObjectPath, ObjectPath>> moved;
    for(const auto& [port, id] : matched)
    {
      if(port->id() == id)
        continue;
      auto before = score::IDocument::path(*port).unsafePath();
      port->setId(id);
      moved.emplace_back(std::move(before), score::IDocument::path(*port).unsafePath());
    }
    if(!moved.empty())
      forCables([&](auto& data) {
        auto& path = inside(data);
        const auto it
            = ossia::find_if(moved, [&](const auto& m) { return m.first == path; });
        if(it != moved.end())
          path = it->second;
      });

    resave();
  }
}

Edit EditBuilder::finish()
{
  Edit res;

  // 1. The clips
  QObjectList gone;
  std::vector<ObjectPath> gonePaths;
  std::vector<std::pair<ObjectPath, ObjectPath>> moved;
  moved.reserve(m_copies.size() + m_moves.size());
  for(const auto& c : m_copies)
    moved.emplace_back(c.from, c.to);
  moved.insert(moved.end(), m_moves.begin(), m_moves.end());

  const auto forEach = [&](auto f) {
    for(auto& t : m_tracks)
      f(*t, res.tracks);
  };

  forEach([&](auto& plan, auto& edits) {
    auto& e = edits.emplace_back();
    e.owner = *plan.owner;
    for(auto& c : plan.clips)
    {
      if(c.existing && (c.removed || c.made))
      {
        gone.push_back(parentIn(*c.existing));
        gonePaths.push_back(pathIn(*plan.owner, c.id));
      }
      if(!c.removed && c.made)
      {
        c.made->setPlacement(c.placement);
        if(!moved.empty())
        {
          const bool loaded = !c.existing && !c.origin.clip;
          Scenario::remapCopiedAnchors(*c.made, {moved, !loaded || m_loadedFromHere});
        }
        e.added.emplace_back(c.id, save(*c.made));
      }
      else if(!c.removed && c.existing && c.placement != c.existing->placement())
      {
        e.changed.push_back({c.id, c.existing->placement(), c.placement});
      }
    }

    if constexpr(requires { e.outlets; })
    {
      const auto& ports = plan.owner->forwardedPorts();
      for(auto type : clipOutputTypes)
        if(ports.canAdd(false, type) && ossia::any_of(plan.clips, [&](const auto& c) {
             return !c.removed && !c.existing && c.made && gives(c, type);
           }))
          e.outlets.emplace_back(
              Id<Process::Port>{ports.newId().val() + int32_t(e.outlets.size())}, type);
    }
  });

  // 2. The cables which go with them
  if(!gone.empty())
    res.removedCables = Dataflow::saveCables(gone, m_ctx);

  {
    std::size_t track = 0;
    forEach([&](auto& plan, auto& edits) {
      auto& e = edits[track++];
      for(auto& c : plan.clips)
        if(c.existing && (c.removed || c.made))
          e.removed.emplace_back(
              c.id, res.removedCables.empty()
                        ? save(*c.existing)
                        : save(*clone(*c.existing, m_ctx, parentIn(*plan.owner))));
    });
  }
  ossia::remove_erase_if(res.tracks, [](const auto& e) { return isEmpty(e); });

  const auto after = [&](const ObjectPath& p) -> std::optional<ObjectPath> {
    for(const auto& [from, to] : m_moves)
      if(isIn(p, from))
        return replaced(p, from, to);
    for(const auto& from : gonePaths)
      if(p == from || isIn(p, from))
        return std::nullopt;
    return p;
  };

  std::vector<Process::CableData> created;
  for(const auto& [id, data] : res.removedCables)
  {
    auto source = after(data.source.unsafePath());
    auto sink = after(data.sink.unsafePath());
    if(source && sink)
    {
      auto cable = data;
      cable.source.unsafePath() = std::move(*source);
      cable.sink.unsafePath() = std::move(*sink);
      res.addedCables.emplace_back(id, std::move(cable));
    }
  }

  // 3. Those of the copies
  const auto connectCopies = [&](const Process::CableData& data, bool loaded, bool outside) {
    const auto& source = data.source.unsafePath();
    const auto& sink = data.sink.unsafePath();
    const auto add = [&](ObjectPath a, ObjectPath b) {
      auto cable = data;
      cable.source.unsafePath() = std::move(a);
      cable.sink.unsafePath() = std::move(b);
      created.push_back(std::move(cable));
    };
    const auto in = [&](const ObjectPath& p) {
      return [&, loaded](const Copied& c) {
        return c.loaded == loaded && isIn(p, c.from);
      };
    };
    const bool sourceIn = ossia::any_of(m_copies, in(source));
    // What was copied several times at both ends goes by pairs
    std::vector<const Copied*> sinks;
    for(const auto& c : m_copies)
      if(in(sink)(c))
        sinks.push_back(&c);
    std::size_t nth = 0;
    for(const auto& c : m_copies)
    {
      if(c.loaded != loaded)
        continue;
      const auto& [from, to, _] = c;
      if(isIn(source, from))
      {
        if(isIn(sink, from))
          add(replaced(source, from, to), replaced(sink, from, to));
        else if(!sinks.empty())
        {
          const auto& other = *sinks[std::min(nth++, sinks.size() - 1)];
          add(replaced(source, from, to), replaced(sink, other.from, other.to));
        }
        else if(outside)
        {
          if(auto end = after(sink))
            add(replaced(source, from, to), std::move(*end));
        }
      }
      else if(isIn(sink, from) && !sourceIn && outside)
      {
        if(auto end = after(source))
          add(std::move(*end), replaced(sink, from, to));
      }
    }
  };

  if(!m_copied.empty())
  {
    QObjectList copied;
    bool outside = false;
    for(auto [clip, cables] : m_copied)
    {
      if(!copied.contains(const_cast<QObject*>(clip)))
        copied.push_back(const_cast<QObject*>(clip));
      outside |= cables == CopiedCables::All;
    }
    for(const auto& [id, data] : Dataflow::saveCables(copied, m_ctx))
      connectCopies(data, false, outside);
  }
  for(const auto& data : m_loadedCables)
    connectCopies(data, true, false);

  for(const auto& plan : m_tracks)
    for(auto& e : res.tracks)
      if(e.owner == Path<Track::Model>{*plan->owner})
        for(const bool input : {true, false})
          matchPorts(*plan, e, res.addedCables, created, input);

  if(!created.empty())
  {
    auto& doc = score::IDocument::modelDelegate<Scenario::ScenarioDocumentModel>(
        m_ctx.document);
    const auto ids = getStrongIdRange<Process::Cable>(created.size(), doc.cables);
    for(auto& cable : created)
      cable.place = {};
    for(std::size_t i = 0; i < created.size(); i++)
      res.addedCables.emplace_back(ids[i], std::move(created[i]));
  }

  m_tracks.clear();
  return res;
}

#define CLIPS_OF(Owner)                                                               \
  template SCORE_PLUGIN_CLIPS_EXPORT std::vector<EditBuilder::PlacedClip<Owner>>       \
  EditBuilder::clips(const Owner&) const;                                             \
  template SCORE_PLUGIN_CLIPS_EXPORT PlaceOf<Owner> EditBuilder::placementOf(          \
      const Owner&, const Id<ClipOf<Owner>>&) const;                                  \
  template SCORE_PLUGIN_CLIPS_EXPORT void EditBuilder::place(                          \
      const Owner&, const Id<ClipOf<Owner>>&, const PlaceOf<Owner>&);                 \
  template SCORE_PLUGIN_CLIPS_EXPORT void EditBuilder::remove(                         \
      const Owner&, const Id<ClipOf<Owner>>&);                                        \
  template SCORE_PLUGIN_CLIPS_EXPORT Id<ClipOf<Owner>> EditBuilder::load(              \
      const Owner&, const rapidjson::Value&, const ObjectPath&, const Fill<Owner>&,   \
      bool);                                                                          \
  template SCORE_PLUGIN_CLIPS_EXPORT void EditBuilder::modify(                         \
      const ClipOf<Owner>&, const std::function<void(ClipOf<Owner>&)>&);
CLIPS_OF(Track::Model)
#undef CLIPS_OF

#define CLIPS_FROM_TO(T, Owner)                                                       \
  template SCORE_PLUGIN_CLIPS_EXPORT Id<ClipOf<Owner>> EditBuilder::copy(              \
      const T&, const Owner&, const PlaceOf<Owner>&, CopiedCables, const Fill<Owner>&); \
  template SCORE_PLUGIN_CLIPS_EXPORT Id<ClipOf<Owner>> EditBuilder::move(              \
      const T&, const Owner&, const PlaceOf<Owner>&);
CLIPS_FROM_TO(TrackClip, Track::Model)
#undef CLIPS_FROM_TO
}
