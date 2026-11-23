#pragma once
#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/math.hpp>
#include <ossia/network/value/value.hpp>

#include <ossia-qt/js_utilities.hpp>

#include <QJSValue>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QVariantMap>

#include <score_plugin_js_export.h>

#include <memory>
#include <thread>
#include <vector>
#include <verdigris>

class QJSEngine;
namespace Process
{
class Port;
}
namespace Execution
{
struct EditionCommandQueue;
struct ExecutionCommandQueue;
}
namespace ossia
{
class graph_node;
class scenario;
class time_interval;
class time_process;
class time_sync;
struct child_processes;
struct outlet;
}

namespace JS
{
class ControlWrites;

struct ExecTreePort
{
  QString name;
  //! "audio", "midi", "value", or "other"
  QString type;
  //! The model port; only dereferenced on the GUI thread.
  QPointer<Process::Port> model;
  //! The execution port of an outlet, to read what it last produced. Only
  //! dereferenced while the node of the process still has it: a script change
  //! replaces the ports of a node that stays.
  ossia::outlet* outlet{};
  //! The last known value of a control, or what a script last read of a value
  //! outlet; none for the other ports. Written on the execution thread only.
  std::shared_ptr<ossia::value> value;
  //! Of a control, the values the script set that the model has not applied
  //! yet: what the model reports meanwhile is older, and does not replace
  //! them.
  std::shared_ptr<int> pendingSets;
  bool control{};
  //! A control whose every value counts, as a button
  bool event{};
  //! A control whose value makes and removes ports of its process: only a
  //! command keeps their cables.
  bool changesPorts{};
};

struct ExecTreeSync
{
  QString name;
  std::shared_ptr<ossia::time_sync> sync;
  int32_t id{};
  //! It waits for a trigger.
  bool trigger{};
};

//! An object of the document as an execution script sees it.
struct ExecTreeNode
{
  enum Class : uint8_t
  {
    Interval,
    State,
    Process
  };
  //! The object's path in the document: stable across undo and redo.
  QString key;
  //! The model object; never dereferenced on the execution thread.
  const QObject* object{};
  //! "Interval", "State", "Scenario", or the name of the process kind.
  QString kind;
  QString name;
  QVariantMap tags;
  int32_t id{};
  int parent{-1};
  std::vector<int> children;
  //! How long the content plays (a sound file, a video...), in ms; 0 when it
  //! has no length of its own. For an interval, its longest process's.
  double contentDuration{};

  // Interval
  std::shared_ptr<ossia::time_interval> interval;
  //! Its launch quantization, as its play button uses; 0 is at once.
  double quantization{};

  // Process
  std::shared_ptr<ossia::time_process> process;
  std::shared_ptr<ossia::graph_node> node;
  std::shared_ptr<ossia::scenario> scenario;
  //! The children of a process hosting processes; lives in `process`.
  ossia::child_processes* hosted{};
  std::vector<ExecTreeSync> syncs;
  std::vector<ExecTreePort> inlets;
  std::vector<ExecTreePort> outlets;

  Class cls{};
  //! Of an interval: the one that holds the whole document.
  bool root{};
};

//! The whole document, from its root interval: built on the GUI thread,
//! then read on the execution thread, which alone uses the ossia objects.
struct ExecTree
{
  std::vector<ExecTreeNode> nodes;
  ossia::hash_map<QString, int> byKey;
  //! The nodes that are scenarios.
  std::vector<int> scenarios;
  std::weak_ptr<Execution::ExecutionCommandQueue> execution;
  //! Where the controls that scripts set wait for the interface: the same for
  //! every script and every tree of an execution.
  std::shared_ptr<ControlWrites> writes;
  //! How many controls a script can set
  std::size_t controls{};
  //! Its scenarios record what happens to their intervals. Only used on the
  //! execution thread, by the first script the tree reaches.
  mutable bool recording{};
  //! The graph runs nodes on several threads: what another node's outlet
  //! holds cannot be read while it may be writing it.
  bool parallel{};

  const ExecTreeNode* find(const QString& key) const noexcept
  {
    auto it = byKey.find(key);
    return it != byKey.end() ? &nodes[it->second] : nullptr;
  }
};

class ExecObject;

/**
 * @brief What an execution script holds of the tree: `Self` and the objects
 * reached from it.
 *
 * Objects are named by their path, so a script can keep one across edits;
 * when the object is removed it reports `exists` false and its actions throw.
 */
class SCORE_PLUGIN_JS_EXPORT ExecTreeView final : public QObject
{
public:
  ExecTreeView(
      QJSEngine& engine, QString selfKey,
      std::weak_ptr<Execution::EditionCommandQueue> edition, QObject* parent);
  ~ExecTreeView() override;

  //! Replaces the tree; the previous one is returned, to be released on the
  //! GUI thread.
  std::shared_ptr<const ExecTree> update(std::shared_ptr<const ExecTree> tree);

  ControlWrites* writes() const noexcept { return m_tree ? m_tree->writes.get() : nullptr; }

  //! At the start of each run of the script: events read in the previous run
  //! are not given again.
  void beginTick();

  ExecObject* self();
  ExecObject* object(const QString& key);
  bool parallel() const noexcept { return m_tree && m_tree->parallel; }
  std::weak_ptr<Execution::ExecutionCommandQueue> execution() const noexcept
  {
    return m_tree ? m_tree->execution : std::weak_ptr<Execution::ExecutionCommandQueue>{};
  }
  //! False until the first tree arrives, at the latest before the first tick.
  bool hasTree() const noexcept { return bool(m_tree); }
  //! Whether this is the thread the script runs its ticks on.
  bool onExecutionThread() const noexcept
  {
    return std::this_thread::get_id() == m_executionThread;
  }
  const ExecTreeNode* find(const QString& key) const noexcept
  {
    return m_tree ? m_tree->find(key) : nullptr;
  }
  const ExecTreeNode* node(int index) const noexcept
  {
    return m_tree && ossia::valid_index(index, m_tree->nodes) ? &m_tree->nodes[index]
                                                              : nullptr;
  }

  QJSEngine& engine() const noexcept { return m_engine; }
  const std::weak_ptr<Execution::EditionCommandQueue>& edition() const noexcept
  {
    return m_edition;
  }

  //! The events of a scenario not yet given to this script.
  QJSValue events(const ExecTreeNode& scenario);

private:
  QJSEngine& m_engine;
  QString m_selfKey;
  std::weak_ptr<Execution::EditionCommandQueue> m_edition;
  std::shared_ptr<const ExecTree> m_tree;
  std::thread::id m_executionThread{};
  ossia::hash_map<QString, ExecObject*> m_objects;

  struct EventMark
  {
    //! The execution scenario the sequence numbers are of: an undo or a redo
    //! makes a new one behind the same path, which counts from 1 again.
    const ossia::scenario* scenario{};
    uint64_t from{};
    uint64_t to{};
  };
  ossia::hash_map<QString, EventMark> m_marks;
};

/**
 * @brief An object of the document in an execution script: an interval, a
 * state, or a process of any kind.
 *
 * @code
 * Self.children                  // the processes this one hosts
 * Self.parent.parent             // ... up to the root interval
 * const fx = Self.child("fx");   // by name or id
 * fx.start(); fx.set("Gain", 0.5);
 * const clips = Self.child("clips");
 * clips.launch("A", { quantize: "bar" });
 * for(const ev of clips.events) ...
 * @endcode
 *
 * Everything here acts through the execution, never through the undo stack.
 */
class SCORE_PLUGIN_JS_EXPORT ExecObject final : public QObject
{
  W_OBJECT(ExecObject)
public:
  ExecObject(ExecTreeView& view, QString key);
  ~ExecObject() override;

  bool exists() const noexcept;
  W_PROPERTY(bool, exists READ exists)

  //! "Interval", "State", "Scenario", "Nodal", "Sound file", ...
  QString kind() const noexcept;
  W_PROPERTY(QString, kind READ kind)
  QString name() const noexcept;
  W_PROPERTY(QString, name READ name)
  int id() const noexcept;
  W_PROPERTY(int, id READ id)
  QJSValue tags() const;
  W_PROPERTY(QJSValue, tags READ tags)
  //! The object's path in the document.
  QString path() const noexcept;
  W_PROPERTY(QString, path READ path)

  //! What contains it, or null for the root interval.
  QObject* parentObject() const;
  W_PROPERTY(QObject*, parent READ parentObject)
  //! A process's hosted processes, an interval's or a state's processes, a
  //! scenario's intervals and states.
  QVariantList childObjects() const;
  W_PROPERTY(QVariantList, children READ childObjects)
  //! The children that are processes.
  QVariantList processes() const;
  W_PROPERTY(QVariantList, processes READ processes)
  //! The children that are intervals.
  QVariantList intervals() const;
  W_PROPERTY(QVariantList, intervals READ intervals)
  //! A child by name, or by id given a number, the first that matches; null
  //! if there is none. In a scenario, an id names an interval before a state.
  QObject* child(QJSValue nameOrId) const;
  W_INVOKABLE(child)

  bool running() const noexcept;
  W_PROPERTY(bool, running READ running)
  //! In ms, in the object's own time.
  double position() const noexcept;
  W_PROPERTY(double, position READ position)
  //! An interval's nominal duration in ms; undefined otherwise.
  QJSValue duration() const;
  W_PROPERTY(QJSValue, duration READ duration)
  //! How long a process's content plays, in ms: a sound file at its tempo, a
  //! video file as long as it is; for an interval, its longest process's. 0
  //! when there is none. As it was when the document was last edited.
  double contentDuration() const noexcept;
  W_PROPERTY(double, contentDuration READ contentDuration)
  double speed() const noexcept;
  W_PROPERTY(double, speed READ speed)
  //! An interval's launch quantization, in grid points per bar.
  double quantization() const noexcept;
  W_PROPERTY(double, quantization READ quantization)
  //! How many times an interval has started.
  double runs() const noexcept;
  W_PROPERTY(double, runs READ runs)
  //! An interval asked to start that waits for its date, or a hosted process
  //! that waits for the next tick or for its host to play.
  bool startPending() const noexcept;
  W_PROPERTY(bool, startPending READ startPending)
  bool stopPending() const noexcept;
  W_PROPERTY(bool, stopPending READ stopPending)

  //! [{name, type, control, inlet}] and [{name, type, control, outlet}], the
  //! last being the port's index: an entry names its port in get and set.
  QJSValue inlets() const;
  W_PROPERTY(QJSValue, inlets READ inlets)
  QJSValue outlets() const;
  W_PROPERTY(QJSValue, outlets READ outlets)

  /**
   * Starts the object.
   * - A process hosted by a Javascript process: it runs from the next buffer,
   *   its own time starting there. It takes no options.
   * - An interval of a scenario: as its play button, with `options`
   *   `quantize` ("now", "bar", "2 bars", "1/4", or grid points per bar;
   *   default: the interval's own), `at` (a date of the scenario), `after`
   *   (an interval of the same scenario: when it reaches its end, not when it
   *   is stopped), `fadeIn` (its audio), `from` (how far into the interval),
   *   `legatoFrom` (an interval whose position, modulo this one's duration,
   *   is where this one starts).
   *
   * Times are numbers of ms or durations with their unit ("2s", "500ms",
   * "1:30"). Of `quantize`, `at` and `after` one says when; `from` and
   * `legatoFrom` do not go together, nor `legatoFrom` with `after`. Options
   * that are unknown, negative, not finite or that name no interval throw,
   * and nothing is started then.
   */
  void start(QJSValue options);
  W_INVOKABLE(start, (QJSValue))
  void start() { start(QJSValue{}); }
  W_INVOKABLE(start, ())

  /**
   * Stops the object: a hosted process at once, without options; an interval
   * with `options` `quantize` or `at` as for start, `fadeOut` (a time: its
   * audio fades out, then it stops), `mode` "stop" (default, nothing follows),
   * "finish" (it ends there and what follows plays), "loopEnd" (it finishes at
   * the end of its current loop). On a scenario, `stop(interval, options)`
   * stops one of its intervals. Options are checked as for start.
   */
  void stop(QJSValue a, QJSValue b);
  W_INVOKABLE(stop, (QJSValue, QJSValue))
  void stop(QJSValue a) { stop(a, QJSValue{}); }
  W_INVOKABLE(stop, (QJSValue))
  void stop() { stop(QJSValue{}, QJSValue{}); }
  W_INVOKABLE(stop, ())

  //! Forgets an interval's launches and stops not carried out yet; on a
  //! scenario, those of one of its intervals.
  void cancel(QJSValue interval);
  W_INVOKABLE(cancel, (QJSValue))
  void cancel() { cancel(QJSValue{}); }
  W_INVOKABLE(cancel, ())

  //! An interval's speed: a number, 0 or more.
  void setSpeed(double speed);
  W_INVOKABLE(setSpeed)

  //! Sets a control of a process, by name, index or `{inlet: nameOrIndex}`: it reaches the model
  //! within a few milliseconds, through the GUI thread. Not an edit: it is not
  //! undoable and does not mark the document modified, but the model keeps
  //! the value and it is saved with the document. Of several scripts that set
  //! one control, the last one wins. A control that changes the ports of its
  //! process throws: its cables would be lost.
  void set(QJSValue port, QJSValue value);
  W_INVOKABLE(set)
  //! A control's value, or what a value outlet produced when its process last
  //! ran: in this buffer if it ran before the script, else in the one before.
  //! When it produced nothing then, the last value a script read of it, or
  //! undefined: read an outlet in each tick to miss nothing. A name or an
  //! index is an inlet's if there is such an inlet, else an outlet's;
  //! `{outlet: nameOrIndex}` and `{inlet: nameOrIndex}` name one side only.
  QJSValue get(QJSValue port) const;
  W_INVOKABLE(get)

  // Scenarios
  //! `scenario.child(interval).start(options)`; starts the scenario first if
  //! it is a hosted process not running.
  void launch(QJSValue interval, QJSValue options);
  W_INVOKABLE(launch, (QJSValue, QJSValue))
  void launch(QJSValue interval) { launch(interval, QJSValue{}); }
  W_INVOKABLE(launch, (QJSValue))
  //! Triggers a sync of the scenario, by name or id, as its trigger button;
  //! starts the scenario first if it is a hosted process not running.
  void trigger(QJSValue sync);
  W_INVOKABLE(trigger)
  //! A scenario's syncs: [{id, name, trigger}], trigger true for those
  //! waiting for one.
  QJSValue syncs() const;
  W_PROPERTY(QJSValue, syncs READ syncs)
  //! What happened to the scenario's intervals that this script was not given
  //! yet, from the buffer it first reads them in:
  //! [{interval, id, object, kind, into, runs}], kind one of "started",
  //! "looped", "ended", "stopped"; into in ms from the start of the buffer.
  QJSValue events() const;
  W_PROPERTY(QJSValue, events READ events)

private:
  const ExecTreeNode* node() const noexcept;
  const ExecTreeNode* require(const char* what) const;
  const ExecTreeNode* intervalOf(const ExecTreeNode& scenario, const QJSValue& v) const;
  const ExecTreeNode* scenarioOf(const ExecTreeNode& interval) const noexcept;
  const ExecTreeNode* hostOf(const ExecTreeNode& process) const noexcept;
  //! Starts a hosted process that does not play, and the hosts above it that
  //! do not either.
  void startHosted(const ExecTreeNode& process) const noexcept;
  QVariantList collect(int cls) const;
  void startInterval(const ExecTreeNode& itv, const QJSValue& options) const;
  void stopInterval(const ExecTreeNode& itv, const QJSValue& options) const;
  void throwError(const QString& msg) const;

  ExecTreeView& m_view;
  QString m_key;
};

//! What `Self` is in a script that renders: the document's tree is read with
//! the objects of the execution, on its thread, so there any use of it throws
//! and says so.
SCORE_PLUGIN_JS_EXPORT QJSValue unavailableSelf(QJSEngine& engine);

//! Whether @p v holds an object from Self, at any depth: those only work in
//! the execution script that got them.
SCORE_PLUGIN_JS_EXPORT bool holdsExecObject(const QVariant& v);
}
