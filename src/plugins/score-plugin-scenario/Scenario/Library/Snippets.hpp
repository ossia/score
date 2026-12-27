#pragma once
#include <QPointF>
#include <QString>

#include <score/serialization/JSONVisitor.hpp>

#include <score_plugin_scenario_export.h>

#include <functional>
#include <optional>
#include <vector>

class QMimeData;
class QWidget;
class QMenu;
namespace score
{
struct DocumentContext;
}
namespace Process
{
class Cable;
struct PresetFile;
class ProcessModel;
}
namespace Scenario
{
class ScenarioPresenter;
class IntervalModel;
class ProcessModel;
class StateModel;
namespace Command
{
class Macro;
}

//! Saves what is selected in the focused timeline as a snippet of the user
//! library, under a name the user gives ("Folder/Name" makes a folder).
//! Returns the file written, if any.
SCORE_PLUGIN_SCENARIO_EXPORT
std::optional<QString>
saveSelectionAsSnippet(const score::DocumentContext& ctx, QWidget* parent);

//! "Folder/Name": each part a name the library can give a file
SCORE_PLUGIN_SCENARIO_EXPORT
bool isValidSnippetName(const QString& name);

//! Writes a snippet file from the timeline content `json` (the copy format):
//! asks before replacing one of the same name. Nothing for a name that is not
//! valid. `from`: the document it is copied from, for the files it uses.
SCORE_PLUGIN_SCENARIO_EXPORT
std::optional<QString> writeSnippet(
    const QByteArray& json, const QString& libraryPath, const QString& name,
    QWidget* parent, const score::DocumentContext* from = nullptr);

//! The files used by what was copied in `json` from the document: elements of a
//! timeline, processes, or one with its layer.
std::vector<Process::PresetFile>
copiedFiles(const rapidjson::Value& json, const score::DocumentContext& ctx);

//! What a snippet or a layer file has, its files named for the document. Null if it
//! cannot be read.
rapidjson::Document
readContentFile(const QString& path, const score::DocumentContext& ctx);

//! Pastes the snippet at `path` in the timeline of `pres`, its start at `pos`
//! in the scenario view's coordinates.
SCORE_PLUGIN_SCENARIO_EXPORT
bool insertSnippet(const ScenarioPresenter& pres, QPointF pos, const QString& path);

//! The file of the snippet that is dragged, empty if it is something else
SCORE_PLUGIN_SCENARIO_EXPORT QString draggedSnippet(const QMimeData& mime);

//! As the insertions below, but with Ctrl held a menu asks whether the snippet is
//! added or replaces what is there. True when it is done, or given up in the menu.
//! @{
SCORE_PLUGIN_SCENARIO_EXPORT
bool dropSnippet(const ScenarioPresenter& pres, QPointF pos, const QString& path);
SCORE_PLUGIN_SCENARIO_EXPORT
bool dropSnippetInInterval(
    const score::DocumentContext& ctx, const IntervalModel& interval, QPointF nodePos,
    const QString& path);
SCORE_PLUGIN_SCENARIO_EXPORT
bool dropSnippetInHost(
    const score::DocumentContext& ctx, const Process::ProcessModel& host,
    QPointF nodePos, const QString& path);
//! @}

//! The snippet at `path` in a new box starting from `state`'s event, at
//! the height `y`: what the menu of a state, event or time sync adds. The
//! state itself starts it when nothing starts from it yet.
SCORE_PLUGIN_SCENARIO_EXPORT
bool insertSnippetAfter(
    const score::DocumentContext& ctx, const Scenario::ProcessModel& scenario,
    const StateModel& state, double y, const QString& path);

//! Adds the processes of every box of the snippet at `path` to `interval`,
//! with the cables between them: what the node view shows of a snippet. Their
//! nodes keep their layout, its top-left corner at `nodePos` or as close to it
//! as the nodes already there allow.
SCORE_PLUGIN_SCENARIO_EXPORT
bool insertSnippetInInterval(
    const score::DocumentContext& ctx, const IntervalModel& interval, QPointF nodePos,
    const QString& path);

//! Same, with what else the macro does
SCORE_PLUGIN_SCENARIO_EXPORT
bool insertSnippetInInterval(
    Command::Macro& m, const score::DocumentContext& ctx, const IntervalModel& interval,
    QPointF nodePos, const QString& path);

//! As insertSnippetInInterval, in the node view of a process that hosts others.
SCORE_PLUGIN_SCENARIO_EXPORT
bool insertSnippetInHost(
    const score::DocumentContext& ctx, const Process::ProcessModel& host,
    QPointF nodePos, const QString& path);

//! The snippet at `path` put on `cable`, in the interval of its source: its
//! processes at `nodePos`, or in between the two ends when there is none.
SCORE_PLUGIN_SCENARIO_EXPORT
bool insertSnippetInCable(
    const score::DocumentContext& ctx, const Process::Cable& cable, const QString& path,
    std::optional<QPointF> nodePos = std::nullopt);

//! The snippets of the library in `menu`, their folders as sub-menus: picking
//! one calls `insert` with its file.
SCORE_PLUGIN_SCENARIO_EXPORT
void fillSnippetsMenu(QMenu& menu, std::function<void(const QString&)> insert);
}
