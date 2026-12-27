#include "Operations.hpp"

#include <Process/Style/ScenarioStyle.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Inspector/Scene/SceneSettingsWidget.hpp>

#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Launcher/LauncherCopy.hpp>
#include <Clips/Track/Copy.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>

#include <QMimeData>

#include <algorithm>

namespace Clips::Launcher
{
namespace
{
constexpr auto empty_length = TimeVal::fromMsecs(8000.);

score::ColorRef laneColor(int index)
{
  constexpr score::Brush score::Skin::*colors[]
      = {&score::Skin::Base1, &score::Skin::Base4, &score::Skin::Emphasis3,
         &score::Skin::Base2, &score::Skin::Warn2, &score::Skin::Base3};
  return score::ColorRef{colors[index % std::size(colors)]};
}

template <typename Command_T>
void submit(Scenario::Command::Macro& macro, EditBuilder& edit)
{
  if(auto e = edit.finish(); !e.empty())
    macro.submit(new Command_T{std::move(e)});
}

int rowOf(const std::vector<Row>& rows, const Id<Process::Scene>& scene)
{
  const auto it = std::ranges::find(rows, scene, &Row::scene);
  return it != rows.end() ? int(it - rows.begin()) : -1;
}

int laneOf(const std::vector<Lane>& lanes, const Id<Lane>& lane)
{
  const auto it = std::ranges::find(lanes, lane, &Lane::id);
  return it != lanes.end() ? int(it - lanes.begin()) : -1;
}
}

QString parentQuantization(const LauncherClip& clip)
{
  const auto name = Scenario::sceneQuantizationName(clip, clip.scene());
  return name.isEmpty() ? QObject::tr("Parent") : QObject::tr("Parent (%1)").arg(name);
}

QString laneName(const std::vector<Lane>& lanes, const Lane& lane)
{
  return lane.name.isEmpty() ? QObject::tr("Lane %1").arg(laneOf(lanes, lane.id) + 1)
                             : lane.name;
}

void freeCell(EditBuilder& edit, const Model& launcher, const Id<LauncherClip>& id)
{
  const auto p = edit.placementOf(launcher, id);
  for(const auto& c : edit.clips(launcher))
    if(c.id != id && c.placement.lane == p.lane && c.placement.scene == p.scene)
      edit.remove(launcher, c.id);
}

Id<Lane> addLane(EditBuilder& edit, const Model& launcher, int index, QString name)
{
  auto lanes = edit.lanes(launcher);
  int32_t last = 0;
  for(const auto& l : lanes)
    last = std::max(last, l.id.val());

  Lane l;
  l.id = Id<Lane>{last + 1};
  l.name = name.isEmpty() ? QObject::tr("Lane %1").arg(last + 1) : std::move(name);
  l.color = laneColor(last);
  const auto at = ossia::valid_index(index, lanes) ? lanes.begin() + index : lanes.end();
  const auto id = lanes.insert(at, std::move(l))->id;
  edit.setLanes(launcher, std::move(lanes));
  return id;
}

void removeLane(EditBuilder& edit, const Model& launcher, const Id<Lane>& lane)
{
  auto lanes = edit.lanes(launcher);
  std::erase_if(lanes, [&](const Lane& l) { return l.id == lane; });
  edit.setLanes(launcher, std::move(lanes));
  for(const auto& c : edit.clips(launcher))
    if(c.placement.lane == lane)
      edit.remove(launcher, c.id);
}

void moveLane(EditBuilder& edit, const Model& launcher, const Id<Lane>& lane, int index)
{
  auto lanes = edit.lanes(launcher);
  const int from = laneOf(lanes, lane);
  if(from < 0)
    return;
  auto l = std::move(lanes[from]);
  lanes.erase(lanes.begin() + from);
  lanes.insert(
      lanes.begin() + std::clamp<int>(index, 0, int(lanes.size())), std::move(l));
  edit.setLanes(launcher, std::move(lanes));
}

Id<Lane> duplicateLane(EditBuilder& edit, const Model& launcher, const Id<Lane>& lane)
{
  const auto source = edit.lanes(launcher);
  const int from = laneOf(source, lane);
  if(from < 0)
    return lane;
  const auto id = addLane(edit, launcher, from + 1);
  changeLane(edit, launcher, id, [&](Lane& l) {
    l = source[from];
    l.id = id;
  });
  edit.copyPorts(launcher, lane, id);
  for(const auto& c : edit.clips(launcher))
  {
    if(c.placement.lane != lane || !c.source)
      continue;
    auto p = c.placement;
    p.lane = id;
    edit.copy(*c.source, launcher, p, CopiedCables::All);
  }
  return id;
}

void changeLane(
    EditBuilder& edit, const Model& launcher, const Id<Lane>& lane,
    const std::function<void(Lane&)>& change)
{
  auto lanes = edit.lanes(launcher);
  if(const int i = laneOf(lanes, lane); i >= 0)
  {
    change(lanes[i]);
    edit.setLanes(launcher, std::move(lanes));
  }
}

void keepPlaying(
    EditBuilder& edit, const Model& launcher, const Id<Lane>& lane,
    const Id<Process::Scene>& scene, bool keep)
{
  changeLane(edit, launcher, lane, [&](Lane& l) {
    std::erase(l.kept, scene);
    if(keep)
      l.kept.push_back(scene);
  });
}

CellIndex indexOf(const Model& launcher, const LauncherClip& clip)
{
  return {laneOf(launcher.lanes(), clip.lane()), rowOf(launcher.rows(), clip.scene())};
}

CellMap::CellMap(const Model& launcher)
    : m_launcher{&launcher}
    , m_rows{launcher.rows()}
{
  ossia::hash_map<int32_t, int> lanes, rows;
  lanes.reserve(launcher.lanes().size());
  for(int i = 0; i < std::ssize(launcher.lanes()); i++)
    lanes.emplace(launcher.lanes()[i].id.val(), i);
  rows.reserve(m_rows.size());
  for(int i = 0; i < std::ssize(m_rows); i++)
    rows.emplace(m_rows[i].scene.val(), i);

  const auto in = [](const auto& map, int32_t id) {
    const auto it = map.find(id);
    return it != map.end() ? it->second : -1;
  };
  m_cells.reserve(launcher.clips.size());
  m_clips.reserve(launcher.clips.size());
  for(const auto& clip : launcher.clips)
  {
    const CellIndex i{in(lanes, clip.lane().val()), in(rows, clip.scene().val())};
    m_cells.emplace(clip.id().val(), i);
    m_clips.emplace(key(i), clip.id());
  }
}

CellIndex CellMap::indexOf(const Id<LauncherClip>& clip) const noexcept
{
  const auto it = m_cells.find(clip.val());
  return it != m_cells.end() ? it->second : CellIndex{};
}

LauncherClip* CellMap::at(CellIndex cell) const noexcept
{
  if(cell.lane < 0 || cell.row < 0)
    return nullptr;
  const auto it = m_clips.find(key(cell));
  if(it == m_clips.end())
    return nullptr;
  const auto clip = m_launcher->clips.find(it->second);
  return clip != m_launcher->clips.end() ? &*clip : nullptr;
}

Grid::Grid(Scenario::Command::Macro& macro, const Model& launcher)
    : edit{launcher.context()}
    , m_macro{macro}
    , m_launcher{launcher}
{
}

Id<Lane> Grid::lane(int index)
{
  while(int(edit.lanes(m_launcher).size()) <= index)
    addLane(edit, m_launcher);
  return edit.lanes(m_launcher)[std::max(index, 0)].id;
}

Id<Process::Scene> Grid::scene(int index)
{
  auto rows = m_launcher.rows();
  while(int(rows.size()) <= index)
  {
    addScene(m_macro, m_launcher);
    const auto before = rows.size();
    rows = m_launcher.rows();
    SCORE_ASSERT(rows.size() > before);
  }
  return rows[std::max(index, 0)].scene;
}

CellIds addEmptyClip(Scenario::Command::Macro& macro, const Model& launcher, CellIndex at)
{
  Grid grid{macro, launcher};
  const auto [lane, scene] = grid.cell(at);
  const auto id = grid.edit.create(launcher, lane, scene, empty_length);
  auto p = grid.edit.placementOf(launcher, id);
  p.settings.end = EndMode::Loop;
  grid.edit.place(launcher, id, p);
  freeCell(grid.edit, launcher, id);
  submit<Command::AddClips>(macro, grid.edit);
  return {id};
}

CellIds drop(
    Scenario::Command::Macro& macro, const Model& launcher, CellIndex at,
    const QMimeData& mime, const Process::DropChooser& choose)
{
  if(mime.hasFormat(clipsMimeType))
    return pasteAt(macro, launcher, readJson(mime.data(clipsMimeType)), at);

  return drop(
      macro, launcher, at, Scenario::droppedProcesses(mime, launcher.context(), choose));
}

CellIds drop(
    Scenario::Command::Macro& macro, const Model& launcher, CellIndex at,
    const std::vector<Dropped>& dropped)
{
  CellIds res;
  for(const auto& d : dropped)
  {
    Grid grid{macro, launcher};
    const auto [lane, scene] = grid.cell(at);
    const auto id
        = grid.edit.create(launcher, lane, scene, d.clipLength(), [&](LauncherClip& clip) {
      if(!d.name.isEmpty())
        clip.metadata().setName(d.name);
      auto p = clip.placement();
      p.settings.end = EndMode::Loop;
      clip.setPlacement(p);
    });
    freeCell(grid.edit, launcher, id);
    submit<Command::AddClips>(macro, grid.edit);

    if(!fillContent(macro, launcher.clips.at(id).content(), d))
    {
      EditBuilder none{launcher.context()};
      none.remove(launcher, id);
      submit<Command::RemoveClips>(macro, none);
      continue;
    }
    const auto& clip = launcher.clips.at(id);
    if(const auto loop = isLoop(clip.content(), d); loop && !*loop)
    {
      EditBuilder once{launcher.context()};
      auto p = clip.placement();
      p.settings.end = EndMode::Stop;
      once.place(clip, p);
      submit<Command::SetClipsEnd>(macro, once);
    }
    res.push_back(id);
    at.row++;
  }
  return res;
}

CellIds moveClips(
    Scenario::Command::Macro& macro, const Model& launcher, const CellClips& clips,
    CellIndex by, bool copy)
{
  CellIds res;
  if(clips.empty() || by == CellIndex{0, 0})
    return res;

  // As far as the grid goes on the left and at the top
  const CellMap cells{launcher};
  std::vector<CellIndex> from;
  from.reserve(clips.size());
  for(auto c : clips)
  {
    from.push_back(cells.indexOf(c->id()));
    by.lane = std::max(by.lane, -from.back().lane);
    by.row = std::max(by.row, -from.back().row);
  }

  Grid grid{macro, launcher};
  for(std::size_t i = 0; i < clips.size(); i++)
  {
    auto p = clips[i]->placement();
    std::tie(p.lane, p.scene)
        = grid.cell({from[i].lane + by.lane, from[i].row + by.row});
    if(copy)
    {
      res.push_back(grid.edit.copy(*clips[i], launcher, p, CopiedCables::All));
    }
    else
    {
      grid.edit.place(*clips[i], p);
      res.push_back(clips[i]->id());
    }
  }
  // Those which move together do not replace each other.
  for(const auto& c : grid.edit.clips(launcher))
  {
    if(ossia::contains(res, c.id))
      continue;
    for(const auto& id : res)
    {
      const auto p = grid.edit.placementOf(launcher, id);
      if(p.lane == c.placement.lane && p.scene == c.placement.scene)
      {
        grid.edit.remove(launcher, c.id);
        break;
      }
    }
  }
  if(copy)
    submit<Command::DuplicateClips>(macro, grid.edit);
  else
    submit<Command::MoveClips>(macro, grid.edit);
  return res;
}

CellIds duplicateClips(
    Scenario::Command::Macro& macro, const Model& launcher, const CellClips& clips)
{
  const CellMap cells{launcher};
  std::vector<std::pair<const LauncherClip*, CellIndex>> from;
  from.reserve(clips.size());
  for(auto c : clips)
    from.emplace_back(c, cells.indexOf(c->id()));

  // Those of a scene stay in one.
  int by = 1;
  while(ossia::any_of(from, [&](const auto& c) {
    return cells.at({c.second.lane, c.second.row + by});
  }))
    by++;

  CellIds res;
  res.reserve(clips.size());
  Grid grid{macro, launcher};
  for(const auto& [clip, at] : from)
  {
    auto p = clip->placement();
    p.scene = grid.scene(at.row + by);
    res.push_back(grid.edit.copy(*clip, launcher, p, CopiedCables::All));
  }
  submit<Command::DuplicateClips>(macro, grid.edit);
  return res;
}

CellIds pasteAt(
    Scenario::Command::Macro& macro, const Model& launcher, const rapidjson::Value& copy,
    CellIndex at)
{
  if(!isCopy(copy))
    return {};

  std::vector<Lane> lanes;
  Process::SceneSettings scenes;
  if(auto it = copy.FindMember("Lanes"); it != copy.MemberEnd())
    lanes <<= JsonValue{it->value};
  if(auto it = copy.FindMember("Scenes"); it != copy.MemberEnd())
    scenes <<= JsonValue{it->value};

  at.lane = std::max(at.lane, 0);
  at.row = std::max(at.row, 0);
  Grid grid{macro, launcher};
  std::vector<int> below(std::max(copiedRows(copy), 1));
  const auto ids = loadCells(
      grid.edit, launcher, copy, [&](std::size_t i, const Cell& was) -> Cell {
    // From tracks: one below the other, a lane for each
    if(lanes.empty())
    {
      const int track = copiedRow(copy, i);
      return grid.cell({at.lane + track, at.row + below[track]++});
    }
    const int lane = std::max(laneOf(lanes, was.first), 0);
    const int row = std::max(scenes.indexOf(was.second), 0);
    return grid.cell({at.lane + lane, at.row + row});
  });
  submit<Command::PasteClips>(macro, grid.edit);
  return ids;
}

CellIds pasteByName(
    Scenario::Command::Macro& macro, const Model& launcher, const rapidjson::Value& copy)
{
  if(!isCopy(copy) || !copy.HasMember("Lanes") || !copy.HasMember("Scenes"))
    return pasteAt(macro, launcher, copy, {0, int(launcher.rows().size())});

  std::vector<Lane> lanes;
  Process::SceneSettings scenes;
  lanes <<= JsonValue{copy["Lanes"]};
  scenes <<= JsonValue{copy["Scenes"]};

  Process::SceneMapping mapping;
  if(const auto itv = launcher.scenesInterval())
  {
    auto cmd = new Scenario::Command::MergeScenes{*itv, scenes};
    mapping = cmd->mapping();
    macro.submit(cmd);
  }

  EditBuilder edit{launcher.context()};
  auto mine = edit.lanes(launcher);
  std::vector<std::pair<Id<Lane>, Id<Lane>>> laneMapping;
  for(const auto& l : lanes)
  {
    const auto it = std::ranges::find(mine, l.name, &Lane::name);
    if(it != mine.end())
    {
      laneMapping.emplace_back(l.id, it->id);
      continue;
    }
    const auto id = addLane(edit, launcher, -1, l.name);
    changeLane(edit, launcher, id, [&](Lane& n) {
      n.color = l.color;
      n.gain = l.gain;
      n.ignoresScenes = l.ignoresScenes;
    });
    laneMapping.emplace_back(l.id, id);
    mine = edit.lanes(launcher);
  }

  const auto ids
      = loadCells(edit, launcher, copy, [&](std::size_t, const Cell& was) -> Cell {
    Cell res = was;
    for(const auto& [from, to] : laneMapping)
      if(from == was.first)
        res.first = to;
    if(auto it = mapping.find(was.second); it != mapping.end())
      res.second = it->second;
    return res;
  });
  submit<Command::PasteClips>(macro, edit);
  return ids;
}

//! The scenes of the launcher for those of a copy: the same ones, or those which are
//! called the same. The missing ones are added.
static Process::SceneMapping scenesFor(
    Scenario::Command::Macro& macro, const Model& launcher,
    const Process::SceneSettings& scenes)
{
  Process::SceneMapping mapping;
  Process::SceneSettings missing;
  const auto src = Scenario::closestParentWithScenes(launcher);
  for(const auto& s : scenes.scenes)
  {
    const auto same = src ? src.settings->find(s.id) : nullptr;
    if(same && same->name == s.name)
      mapping.insert({s.id, s.id});
    else
      missing.scenes.push_back(s);
  }
  const auto itv = launcher.scenesInterval();
  if(!itv || missing.scenes.empty())
    return mapping;
  auto cmd = new Scenario::Command::MergeScenes{*itv, missing};
  for(const auto& [from, to] : cmd->mapping())
    mapping.insert({from, to});
  macro.submit(cmd);
  return mapping;
}

std::optional<Id<Lane>> pasteLane(
    Scenario::Command::Macro& macro, const Model& launcher, const rapidjson::Value& copy,
    int index)
{
  if(!isLaneCopy(copy))
    return std::nullopt;
  std::vector<Lane> lanes;
  Process::SceneSettings scenes;
  lanes <<= JsonValue{copy["Lanes"]};
  scenes <<= JsonValue{copy["Scenes"]};
  const auto mapping = scenesFor(macro, launcher, scenes);
  const auto sceneOf = [&](const Id<Process::Scene>& was) {
    const auto it = mapping.find(was);
    return it != mapping.end() ? it->second : was;
  };

  EditBuilder edit{launcher.context()};
  const auto id = addLane(edit, launcher, index);
  changeLane(edit, launcher, id, [&](Lane& l) {
    l = std::move(lanes.front());
    l.id = id;
    for(auto& scene : l.kept)
      scene = sceneOf(scene);
  });
  QString name;
  if(auto it = copy.FindMember("LaneName"); it != copy.MemberEnd())
    name <<= JsonValue{it->value};
  edit.addPorts(launcher, id, copy, name);
  loadCells(edit, launcher, copy, [&](std::size_t, const Cell& was) -> Cell {
    return {id, sceneOf(was.second)};
  });
  submit<Command::PasteClips>(macro, edit);
  return id;
}

std::unique_ptr<Scenario::Command::AddScene>
newScene(const Model& launcher, int index, QString name)
{
  const auto itv = launcher.scenesInterval();
  SCORE_ASSERT(itv);
  if(name.isEmpty())
  {
    const auto src = Scenario::closestParentWithScenes(launcher);
    name = QObject::tr("Scene %1").arg(src ? src.settings->scenes.size() : 0);
  }
  return std::make_unique<Scenario::Command::AddScene>(*itv, std::move(name), index);
}

Id<Process::Scene> addScene(
    Scenario::Command::Macro& macro, const Model& launcher, int index, QString name)
{
  auto cmd = newScene(launcher, index, std::move(name));
  const auto id = cmd->scene();
  macro.submit(cmd.release());
  return id;
}

static void
clearCells(EditBuilder& edit, const Model& launcher, const Id<Process::Scene>& scene)
{
  for(const auto& c : launcher.clips)
    if(c.scene() == scene)
      edit.remove(c);
  auto lanes = launcher.lanes();
  for(auto& l : lanes)
    std::erase(l.kept, scene);
  edit.setLanes(launcher, std::move(lanes));
}

void removeScene(
    Scenario::Command::Macro& macro, const Model& launcher,
    const Id<Process::Scene>& scene)
{
  EditBuilder edit{launcher.context()};
  clearCells(edit, launcher, scene);
  submit<Command::RemoveClips>(macro, edit);

  if(const auto src = Scenario::closestParentWithScenes(launcher);
     src && src.settings->find(scene))
    macro.submit(new Scenario::Command::RemoveScene{*src.interval, scene});
}

Id<Process::Scene> duplicateScene(
    Scenario::Command::Macro& macro, const Model& launcher,
    const Id<Process::Scene>& scene)
{
  const auto rows = launcher.rows();
  const int row = rowOf(rows, scene);
  if(row < 0)
    return scene;
  if(const auto itv = launcher.scenesInterval(); itv && rows[row].known)
    return Scenario::Command::duplicateScene(macro, *itv, scene).value_or(scene);

  const auto id = addScene(macro, launcher, -1);
  if(auto cmd = static_cast<const Process::SceneContent&>(launcher).copyScene(scene, id))
    macro.submit(cmd);
  return id;
}

score::Command*
Model::copyScene(const Id<Process::Scene>& from, const Id<Process::Scene>& to) const
{
  EditBuilder edit{context()};
  for(const auto& c : clips)
  {
    if(c.scene() != from)
      continue;
    auto p = c.placement();
    p.scene = to;
    edit.copy(c, *this, p, CopiedCables::All);
  }
  for(const auto& l : lanes())
    if(ossia::contains(l.kept, from))
      keepPlaying(edit, *this, l.id, to, true);
  auto e = edit.finish();
  return e.empty() ? nullptr : new Command::DuplicateClips{std::move(e)};
}

void Model::saveScene(JSONReader& r, const Id<Process::Scene>& scene) const
{
  copyCellsOf(r, *this, scene);
}

score::Command*
Model::loadScene(const rapidjson::Value& saved, const Id<Process::Scene>& to) const
{
  if(!isCopy(saved) || !saved.HasMember("Lanes"))
    return nullptr;
  std::vector<Lane> from;
  from <<= JsonValue{saved["Lanes"]};

  EditBuilder edit{context()};
  std::vector<std::pair<Id<Lane>, Id<Lane>>> mapping;
  mapping.reserve(from.size());
  for(const auto& l : from)
  {
    const auto called = [&](const Lane& mine) {
      return laneName(edit.lanes(*this), mine) == l.name;
    };
    const auto& mine = edit.lanes(*this);
    auto it = ossia::find_if(
        mine, [&](const Lane& m) { return m.id == l.id && called(m); });
    if(it == mine.end())
      it = ossia::find_if(mine, called);
    auto id = it != mine.end() ? it->id : Id<Lane>{};
    if(it == mine.end())
    {
      id = addLane(edit, *this, -1, l.name);
      changeLane(edit, *this, id, [&](Lane& n) {
        n.color = l.color;
        n.gain = l.gain;
        n.ignoresScenes = l.ignoresScenes;
      });
    }
    mapping.emplace_back(l.id, id);
    if(!l.kept.empty())
      keepPlaying(edit, *this, id, to, true);
  }
  loadCells(edit, *this, saved, [&](std::size_t, const Cell& was) -> Cell {
    const auto it = ossia::find_if(mapping, [&](auto& m) { return m.first == was.first; });
    return {it != mapping.end() ? it->second : was.first, to};
  });
  auto e = edit.finish();
  return e.empty() ? nullptr : new Command::PasteClips{std::move(e)};
}

score::Command* Model::clearScene(const Id<Process::Scene>& scene) const
{
  EditBuilder edit{context()};
  clearCells(edit, *this, scene);
  auto e = edit.finish();
  return e.empty() ? nullptr : new Command::RemoveClips{std::move(e)};
}

std::optional<Id<Process::Scene>>
captureScene(Scenario::Command::Macro& macro, const Model& launcher)
{
  CellClips playing;
  int row = -1;
  for(const auto& l : launcher.lanes())
  {
    const auto status = launcher.status(l.id);
    if(!status.playing)
      continue;
    const auto clip = launcher.clips.find(*status.playing);
    if(clip == launcher.clips.end())
      continue;
    playing.push_back(&*clip);
    row = std::max(row, indexOf(launcher, *clip).row);
  }
  if(playing.empty())
    return std::nullopt;

  const auto rows = launcher.rows();
  const bool after = ossia::valid_index(row + 1, rows) && rows[row + 1].known;
  const auto id = addScene(macro, launcher, after ? row + 1 : -1);
  EditBuilder edit{launcher.context()};
  for(auto c : playing)
  {
    auto p = c->placement();
    p.scene = id;
    edit.copy(*c, launcher, p, CopiedCables::All);
  }
  submit<Command::DuplicateClips>(macro, edit);
  return id;
}

void addUnknownScenes(Scenario::Command::Macro& macro, const Model& launcher)
{
  // Their identifiers change once the interval has scenes, see Model::matchScenes
  struct Unknown
  {
    QString name;
    CellIds clips;
    std::vector<Id<Lane>> kept;
  };
  std::vector<Unknown> unknown;
  EditBuilder apart{launcher.context()};
  auto names = launcher.sceneNames();
  names.names.clear();
  auto lanes = launcher.lanes();
  const bool matched = launcher.hasScenes();
  for(const auto& row : launcher.rows())
  {
    if(row.known)
      continue;
    const Id<Process::Scene> alone{Model::firstUnknownScene + int32_t(unknown.size())};
    auto& u = unknown.emplace_back(row.name);
    names.names.emplace_back(alone, row.name);
    for(const auto& c : launcher.clips)
      if(c.scene() == row.scene)
      {
        u.clips.push_back(c.id());
        auto p = c.placement();
        p.scene = alone;
        apart.place(c, p);
      }
    for(std::size_t i = 0; i < lanes.size(); i++)
      if(ossia::contains(launcher.lanes()[i].kept, row.scene))
      {
        u.kept.push_back(lanes[i].id);
        std::ranges::replace(lanes[i].kept, row.scene, alone);
      }
  }
  if(unknown.empty())
    return;
  // Undoing it is what brings the names back, once the interval has no scene
  if(!matched)
  {
    apart.setLanes(launcher, std::move(lanes));
    apart.setSceneNames(launcher, std::move(names));
    macro.submit(new Command::MoveClips{apart.finish()});
  }

  for(const auto& u : unknown)
  {
    const auto id = addScene(macro, launcher, -1, u.name);
    const_cast<Model&>(launcher).matchScenes();
    EditBuilder edit{launcher.context()};
    for(const auto& clip : u.clips)
    {
      const auto& c = launcher.clips.at(clip);
      auto p = c.placement();
      p.scene = id;
      if(p != c.placement())
        edit.place(c, p);
    }
    for(const auto& lane : u.kept)
      if(const auto l = launcher.lane(lane); l && !ossia::contains(l->kept, id))
        keepPlaying(edit, launcher, lane, id, true);
    submit<Command::MoveClips>(macro, edit);
  }
}

void ProcessFactory::begin(
    const Process::ProcessModel& proc,
    const std::function<void(score::Command*)>& submit) const
{
  constexpr int count = 2;
  const auto& launcher = safe_cast<const Model&>(proc);
  EditBuilder edit{launcher.context()};
  for(int i = 0; i < count; i++)
    addLane(edit, launcher);
  submit(new Command::EditLanes{edit.finish()});

  const auto itv = launcher.scenesInterval();
  if(!itv)
    return;
  const bool first = Scenario::Command::addFirstScene(*itv, submit);
  if(first)
    for(int i = 1; i < count; i++)
      submit(newScene(launcher).release());

  const auto src = Scenario::closestParentWithScenes(launcher);
  if(!src || src.settings->scenes.empty() || src.settings->onPlay
     || (!first
         && (src.settings->markerAt(TimeVal::zero())
             || src.interval->findChildren<const Model*>().size() > 1)))
    return;
  submit(new Scenario::Command::SetSceneOnPlay{
      *src.interval, src.settings->scenes.front().id});
}
}
