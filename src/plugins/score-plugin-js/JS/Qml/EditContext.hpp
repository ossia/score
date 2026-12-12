#pragma once
#include <Process/Dataflow/CableData.hpp>
#include <Process/TimeValue.hpp>

#include <score/document/DocumentContext.hpp>

#include <ossia-qt/js_utilities.hpp>

#include <QHash>
#include <QJSValue>
#include <QList>
#include <QObject>
#include <QStringList>
#include <QVariant>

#include <score_plugin_js_export.h>

#include <memory>
#include <optional>
#include <utility>
#include <verdigris>
namespace score
{
struct DocumentContext;
class Document;
class Command;
}
namespace Scenario::Command
{
class Macro;
}
namespace JS
{
class GlobalDeviceEnumerator;
class DeviceListener;
class SCORE_PLUGIN_JS_EXPORT EditJsContext : public QObject
{
  W_OBJECT(EditJsContext)
  using Macro = Scenario::Command::Macro;

  //! The macro startMacro() or withMacro() opened, or the one of the call
  //! being made.
  std::unique_ptr<Macro> m_macro;
  //! The macro of a call made on another document than m_macro's.
  std::unique_ptr<Macro> m_otherMacro;
  struct MacroClear
  {
    using Macro = Scenario::Command::Macro;
    std::unique_ptr<Macro>& macro;
    bool clearOnDelete{};
    ~MacroClear();
  };

  MacroClear macro(const score::DocumentContext& doc);

public:
  EditJsContext();
  ~EditJsContext();

  ///////////////
  /// Global ////
  ///////////////
  const score::DocumentContext* ctx();
  W_INVOKABLE(ctx);

  //! The published objects of the current document, by name
  QJSValue controls() const noexcept;
  W_PROPERTY(QJSValue, Controls READ controls)
  QJSValue triggers() const noexcept;
  W_PROPERTY(QJSValue, Triggers READ triggers)
  QJSValue conditions() const noexcept;
  W_PROPERTY(QJSValue, Conditions READ conditions)
  //! Set from ScriptableNames::makeNamespaces, on this object's engine
  void setNamespaces(QJSValue ns);

  //! When true, the functions that report a failure with a warning and a
  //! null / false / no-op result throw a script error instead. Handles,
  //! observation, tags and macros always throw.
  //!
  //! `strict` and `handles` belong to the ScriptUI that sets them: each
  //! process UI has its own, whatever the others chose. The console and
  //! --script scripts have theirs.
  bool strict() const { return modes().strict; }
  void setStrict(bool s) { modes().strict = s; }
  W_PROPERTY(bool, strict READ strict WRITE setStrict)

  //! When true, the functions that create or find document objects give
  //! handles (see Handle) instead of the objects themselves.
  bool handles() const { return modes().handles; }
  void setHandles(bool h) { modes().handles = h; }
  W_PROPERTY(bool, handles READ handles WRITE setHandles)

  ///////////////
  /// Devices ///
  ///////////////
  QObject* device(QString name);
  W_SLOT(device)

  //! An existing device's settings as a JS object - {Name, Protocol} plus the
  //! protocol's own keys, as the document saves them. createDevice() accepts
  //! the same object, taking the name and protocol from its own arguments.
  QVariant deviceSettings(QString name);
  W_SLOT(deviceSettings)

  QString deviceToJson(QString addr);
  W_SLOT(deviceToJson)

  QString deviceToOSCQuery(QString addr);
  W_SLOT(deviceToOSCQuery)

  void createDevice(QString name, QString uuid, QJSValue obj);
  W_SLOT(createDevice, (QString, QString, QJSValue))

  void createDevice(QString name, QString uuid, QVariant obj);
  W_SLOT(createDevice, (QString, QString, QVariant))

  void createOSCDevice(QString name, QString host, int in, int out);
  W_SLOT(createOSCDevice)

  void connectOSCQueryDevice(QString name, QString host);
  W_SLOT(connectOSCQueryDevice)

  void removeDevice(QString name);
  W_SLOT(removeDevice)

  //! As the device explorer's Disconnect / Reconnect (the device stays in the
  //! tree), but also allowed while playing.
  void disconnectDevice(QString name);
  W_SLOT(disconnectDevice)
  void reconnectDevice(QString name);
  W_SLOT(reconnectDevice)

  void createQMLWebSocketDevice(QString name, QString text);
  W_SLOT(createQMLWebSocketDevice)

  void createQMLSerialDevice(QString name, QString port, QString text);
  W_SLOT(createQMLSerialDevice)

  GlobalDeviceEnumerator* enumerateDevices();
  W_SLOT(enumerateDevices, ())

  GlobalDeviceEnumerator* enumerateDevices(const QString& protocol);
  W_SLOT(enumerateDevices, (const QString&))

  GlobalDeviceEnumerator* enumerateDevices(const QStringList& protocols);
  W_SLOT(enumerateDevices, (const QStringList&))

  DeviceListener* listenDevice(const QString& name);
  W_SLOT(listenDevice, (const QString&))

  void iterateDevice(const QString& name, const QJSValue& op);
  W_SLOT(iterateDevice, (const QString&, const QJSValue&))

  void setDeviceLearn(const QString& name, bool learn);
  W_SLOT(setDeviceLearn, (const QString&, bool))
  /////////////////
  /// Processes ///
  /////////////////
  void createAddress(QString addr, QString type);
  W_SLOT(createAddress)

  //! The unit of an existing address, spelled as the address panel shows it:
  //! "color.rgba", "position.cart2D", "" to clear. The unit is what picks the
  //! colour swatch and the XY pad over plain number fields.
  void setUnit(QString addr, QString unit);
  W_SLOT(setUnit)

  //! Creates a process in an interval, a state, or a process hosting
  //! processes (Nodal, a Javascript process): `createProcess(root.process,
  //! "Scenario", "")` gives a script its own Scenario.
  QObject* createProcess(QObject* parent, QString name, QString data);
  W_SLOT(createProcess)

  //! Number of processes hosted by an interval or a state.
  int processes(QObject* obj);
  W_SLOT(processes)

  //! The index-th process of an interval or a state. Index 0 is the most
  //! recently added one; the order is stable but is not timeline order.
  QObject* process(QObject* obj, int index);
  W_SLOT(process)

  //! The process an object belongs to: the process itself if given one, else
  //! the closest process ancestor. Ports, layers and cable endpoints all
  //! resolve through this.
  QObject* parentProcess(QObject* obj);
  W_SLOT(parentProcess)

  //! The interval an object belongs to, or null. A process gives the interval
  //! hosting it; an interval gives itself.
  QObject* parentInterval(QObject* obj);
  W_SLOT(parentInterval)

  void loadPreset(QObject* process, QString json);
  W_SLOT(loadPreset)
  QString savePreset(QObject* process);
  W_SLOT(savePreset)
  //! The process's own presets (a plug-in's programs, a script's bank), as
  //! JSON that loadPreset takes
  QStringList builtinPresets(QObject* process);
  W_SLOT(builtinPresets)

  void setName(QObject* sel, QString new_name);
  W_SLOT(setName)

  //! Layered left-to-right layout of an interval's nodes, as one undoable
  //! command; `processes` empty means all of them.
  void autoLayout(QObject* interval, QVariantList processes);
  W_SLOT(autoLayout, (QObject*, QVariantList))
  void autoLayout(QObject* interval);
  W_SLOT(autoLayout, (QObject*))

  //! Draw a process's node folded (title and ports only) or unfolded.
  void setFolded(QObject* process, bool folded);
  W_SLOT(setFolded)

  //! Set an object's comment, as an undoable command.
  void setComment(QObject* sel, QString comment);
  W_SLOT(setComment)

  // Times. Everywhere in the editor a time given as a number is in
  // milliseconds, and a time given as text is a duration with its unit
  // ("500ms", "2s", "1.5min", "1h") or a clock time ("M:SS", "H:MM:SS.zzz");
  // text holding a bare number is milliseconds too. What the editor gives
  // back (handle.date, handle.duration, observations) is in milliseconds.
  //
  // Three older functions differ and are kept as they are: createBox and
  // createIntervalAfter read a bare number, passed as a number or as text,
  // as flicks (705600000 per second), and setIntervalDuration and its
  // siblings take flicks. Give them text with a unit, or use setDuration.

  //! `startTime` and `duration`: text with a unit ("2s"); a bare number is
  //! flicks. `y`: 0 (top) to 1.
  QObject* createBox(QObject* obj, QString startTime, QString duration, double y);
  W_SLOT(createBox, (QObject*, QString, QString, double))

  QObject*
  createBox(QObject* obj, double startTimeFlicks, double durationFlicks, double y);
  W_SLOT(createBox, (QObject*, double, double, double))

  QObject* createState(QObject* ev, double y);
  W_SLOT(createState)

  //! `duration`: text with a unit ("2s"); a bare number is flicks.
  QObject* createIntervalAfter(QObject* obj, QString duration, double y);
  W_SLOT(createIntervalAfter)

  QObject* createIntervalBetween(QObject* startState, QObject* endState);
  W_SLOT(createIntervalBetween)

  //! createBox, and with `options` {startPoint, trigger, latch}: the start sync
  //! of the box starts with the scenario (startPoint alone), waits for a trigger
  //! (trigger, with or without startPoint), latches it.
  QObject* createBox(
      QObject* obj, QString startTime, QString duration, double y, QJSValue options);
  W_SLOT(createBox, (QObject*, QString, QString, double, QJSValue))

  //! Moves a sync (or the sync of a state or an event) to `ms`, growing or
  //! shrinking the intervals around it. Returns the sync.
  QObject* moveSync(QObject* sync, double ms);
  W_SLOT(moveSync, (QObject*, double))
  //! With the date as text: "2s", "1:30".
  QObject* moveSync(QObject* sync, QString date);
  W_SLOT(moveSync, (QObject*, QString))
  //! Puts the events of `moving` on `into`, which stays. Returns `into`.
  QObject* mergeSyncs(QObject* moving, QObject* into);
  W_SLOT(mergeSyncs)
  //! Moves `events` (event handles of the sync) to a new sync at the same
  //! date. Returns the new sync.
  QObject* splitSync(QObject* sync, QVariantList events);
  W_SLOT(splitSync)
  //! Gives a state its own event and sync, at the same date, so that what
  //! hangs from it can move or fire alone. Returns the sync.
  QObject* detachState(QObject* state);
  W_SLOT(detachState)
  //! A height (0 to 1) in `scenario` where a box from `startMs` lasting
  //! `durationMs` (numbers, in milliseconds) overlaps no other, scanning down from `from` (default
  //! 0.05); 1 when none is free.
  double freeY(QObject* scenario, double startMs, double durationMs, double from);
  W_SLOT(freeY, (QObject*, double, double, double))
  double freeY(QObject* scenario, double startMs, double durationMs)
  {
    return freeY(scenario, startMs, durationMs, 0.05);
  }
  W_SLOT(freeY, (QObject*, double, double))
  //! Links an interval without processes to other states: it is replaced by
  //! one between `startState` and `endState`, with its name and tags, which
  //! is returned. A link that does not go forward in time is a jump.
  QObject* relink(QObject* interval, QObject* startState, QObject* endState);
  W_SLOT(relink)
  //! The nominal duration of an interval, in milliseconds.
  void setDuration(QObject* interval, double ms);
  W_SLOT(setDuration, (QObject*, double))
  void setDuration(QObject* interval, QString duration);
  W_SLOT(setDuration, (QObject*, QString))
  //! The minimum duration of an interval, in milliseconds; 0 for none.
  void setMinDuration(QObject* interval, double ms);
  W_SLOT(setMinDuration, (QObject*, double))
  void setMinDuration(QObject* interval, QString duration);
  W_SLOT(setMinDuration, (QObject*, QString))
  //! The maximum duration of an interval, in milliseconds; -1 for none.
  void setMaxDuration(QObject* interval, double ms);
  W_SLOT(setMaxDuration, (QObject*, double))
  void setMaxDuration(QObject* interval, QString duration);
  W_SLOT(setMaxDuration, (QObject*, QString))
  //! Keep a trigger received before the sync waits for one (see Handle.triggerLatched).
  void setTriggerLatch(QObject* sync, bool latch);
  W_SLOT(setTriggerLatch)

  // Triggers and conditions.
  // A trigger lives on a time sync; intervals (their end), states and events
  // resolve to theirs. A condition lives on an event; states resolve to theirs.
  void enableTrigger(QObject* obj);
  W_SLOT(enableTrigger)
  void disableTrigger(QObject* obj);
  W_SLOT(disableTrigger)
  void enableCondition(QObject* obj);
  W_SLOT(enableCondition)
  void disableCondition(QObject* obj);
  W_SLOT(disableCondition)
  //! The expression of what `obj` resolves to: the trigger for a time sync or an
  //! interval (its end), the condition for an event or a state. Addresses are
  //! written between % signs, e.g. "{ %osc:/x% > 0.5 }".
  void setExpression(QObject* obj, QString expression);
  W_SLOT(setExpression)
  QString expression(QObject* obj);
  W_SLOT(expression)

  //! Publishes `obj` under score:/controls, score:/triggers or score:/conditions
  void setScriptable(QObject* obj, bool scriptable);
  W_SLOT(setScriptable)
  QString scriptableAddress(QObject* obj);
  W_SLOT(scriptableAddress)
  //! Triggers a sync (or the sync of an interval, state or event), as its
  //! trigger button does. Returns what should become of it: "fired" (the sync
  //! was waiting), "latched" (it will fire when reached, see the "pending"
  //! observation) or "dropped" (not waiting and not latched, or not playing).
  //! This is read from what the editor shows of the sync when the trigger is
  //! sent, which the execution leads by a few milliseconds: a sync that
  //! starts or stops waiting at that very moment can turn out otherwise.
  //! Observe "triggered" to know that it fired.
  QString trigger(QObject* obj);
  W_SLOT(trigger)

  //! In flicks; setDuration, setMinDuration and setMaxDuration take
  //! milliseconds and text.
  void setIntervalDuration(QObject* object, TimeVal flicks);
  W_SLOT(setIntervalDuration)
  void setIntervalMinDuration(QObject* object, TimeVal flicks);
  W_SLOT(setIntervalMinDuration)
  void setIntervalMaxDuration(QObject* object, TimeVal flicks);
  W_SLOT(setIntervalMaxDuration)
  void setIntervalMaxInfinite(QObject* object, bool);
  W_SLOT(setIntervalMaxInfinite)
  void setIntervalSpeed(QObject* object, double);
  W_SLOT(setIntervalSpeed)
  //! What starting and stopping the interval waits for, in bars: 1 the next
  //! bar line, 0.25 the next quarter note, 0 nothing; -1 its parent's
  void setIntervalQuantization(QObject* object, double bars);
  W_SLOT(setIntervalQuantization)

  void setAutoTrigger(QObject* timeSync, bool);
  W_SLOT(setAutoTrigger)

  void setProcessLoop(QObject* process, bool);
  W_SLOT(setProcessLoop)

  //! A port of a process by name, inlets first. Prefer inlet() / outlet() when
  //! a process has an input and an output sharing a name.
  QObject* port(QObject* obj, QString name);
  W_SLOT(port)

  QObject* inlet(QObject* obj, int index);
  W_SLOT(inlet, (QObject*, int))

  //! An inlet of a process by name, or null.
  QObject* inlet(QObject* obj, QString name);
  W_SLOT(inlet, (QObject*, QString))

  int inlets(QObject* obj);
  W_SLOT(inlets)

  QObject* outlet(QObject* obj, int index);
  W_SLOT(outlet, (QObject*, int))

  //! An outlet of a process by name, or null.
  QObject* outlet(QObject* obj, QString name);
  W_SLOT(outlet, (QObject*, QString))

  int outlets(QObject* obj);
  W_SLOT(outlets)

  QObject* createCable(QObject* outlet, QObject* inlet);
  W_SLOT(createCable, (QObject*, QObject*))
  QObject* createCable(QObject* outlet, QObject* inlet, Process::CableType type);
  W_SLOT(createCable, (QObject*, QObject*, Process::CableType))

  //! The index-th cable attached to a port. Works for inlets and outlets alike.
  QObject* cable(QObject* port, int index);
  W_SLOT(cable, (QObject*, int))

  //! Number of cables attached to a port. Works for inlets and outlets alike.
  int cables(QObject* port);
  W_SLOT(cables)

  //! The outlet a cable starts from, or null if it no longer resolves.
  QObject* source(QObject* cable);
  W_SLOT(source)

  //! The inlet a cable ends at, or null if it no longer resolves.
  QObject* sink(QObject* cable);
  W_SLOT(sink)

  //! The cable joining an outlet to an inlet, or null if there is none.
  QObject* cable(QObject* outlet, QObject* inlet);
  W_SLOT(cable, (QObject*, QObject*))

  void setAddress(QObject* obj, QString addr);
  W_SLOT(setAddress)

  //! Whether an audio outlet is cabled to its parent interval. An outlet
  //! writes to its address only when nothing is cabled to it.
  void setPropagate(QObject* obj, bool propagate);
  W_SLOT(setPropagate)

  void setValue(QObject* obj, double value);
  W_SLOT(setValue, (QObject*, double))

  void setValue(QObject* obj, QVector2D value);
  W_SLOT(setValue, (QObject*, QVector2D))

  void setValue(QObject* obj, QVector3D value);
  W_SLOT(setValue, (QObject*, QVector3D))

  void setValue(QObject* obj, QVector4D value);
  W_SLOT(setValue, (QObject*, QVector4D))

  void setValue(QObject* obj, QString value);
  W_SLOT(setValue, (QObject*, QString))

  void setValue(QObject* obj, bool value);
  W_SLOT(setValue, (QObject*, bool))

  void setValue(QObject* obj, int value);
  W_SLOT(setValue, (QObject*, int))

  void setValue(QObject* obj, QList<QString> value);
  W_SLOT(setValue, (QObject*, QList<QString>))

  void setValue(QObject* obj, QList<qreal> value);
  W_SLOT(setValue, (QObject*, QList<qreal>))

  void setValue(QObject* obj, QList<QVariant> value);
  W_SLOT(setValue, (QObject*, QList<QVariant>))

  /**
   * An edit still in progress, such as a slider being dragged: every call of
   * one gesture updates the same command, and commitEdit() puts it on the
   * undo stack as one step - what score's own control widgets do between
   * press and release. Editing another control first commits the previous
   * edit, so a gesture whose end was lost does not leak into the next one.
   */
  void editValue(QObject* obj, QVariant value);
  W_SLOT(editValue)

  //! Put the edit in progress on the undo stack; nothing if there is none.
  void commitEdit();
  W_SLOT(commitEdit)

  bool pushExecutionValue(QObject* port, QVariant value);
  W_SLOT(pushExecutionValue, (QObject*, QVariant))
  //! A bang: for impulse inlets.
  bool pushExecutionValue(QObject* port);
  W_SLOT(pushExecutionValue, (QObject*))

  QString portName(QObject* port);
  W_SLOT(portName)
  QString valueType(QObject* obj);
  W_SLOT(valueType)

  double min(QObject* obj);
  W_SLOT(min)

  double max(QObject* obj);
  W_SLOT(max)

  QVector<QVariant> enumValues(QObject* obj);
  W_SLOT(enumValues)

  //! The name, label, comment, colour and tags of an object, to read. Writing
  //! its properties changes the document without an undo step: use setName,
  //! setComment, setTag and setTags to edit.
  QObject* metadata(QObject* obj) const noexcept;
  W_SLOT(metadata)

  //! The document's own metadata, which is not a child of anything the other
  //! accessors reach. Its fileName, author, creation and lastEdition are
  //! properties, so they read and write from QML directly.
  QObject* documentMetadata() const noexcept;
  W_SLOT(documentMetadata)

  //! What the title bar shows: the file's base name, or "Untitled..." before
  //! it has been saved anywhere.
  QString documentName() const noexcept;
  W_SLOT(documentName)

  //! Renames the document. Not a save: it sets the name the next save uses.
  void setDocumentName(QString name);
  W_SLOT(setDocumentName)

  QObject* startState(QObject* obj);
  W_SLOT(startState)

  QObject* startEvent(QObject* obj);
  W_SLOT(startEvent)

  QObject* startSync(QObject* obj);
  W_SLOT(startSync)

  QObject* endState(QObject* obj);
  W_SLOT(endState)

  QObject* endEvent(QObject* obj);
  W_SLOT(endEvent)

  QObject* endSync(QObject* obj);
  W_SLOT(endSync)

  void remove(QObject* obj);
  W_SLOT(remove)

  void setCurvePoints(QObject* process, QVector<QVariantList> points);
  W_SLOT(setCurvePoints)

  void setSteps(QObject* process, QVector<double> points);
  W_SLOT(setSteps)

  QVariantList messages(QObject* state);
  W_SLOT(messages)

  void setMessages(QObject* state, QVariantList msgs);
  W_SLOT(setMessages)

  void replaceAddress(QObjectList objects, QString before, QString after);
  W_SLOT(replaceAddress)

  //! Create automations for every parameter matching `addr` in `interval`.
  //! Returns the created processes: an address may expand to several curves.
  QVariantList automate(QObject* interval, QString addr);
  W_SLOT(automate, (QObject*, QString))

  //! Create an automation in `interval` driving `port`, and cable it up.
  //! Returns the created process, whose default curve is a 0 -> 1 ramp.
  QObject* automate(QObject* interval, QObject* port);
  W_SLOT(automate, (QObject*, QObject*))

  /////////////////
  /// Undo-redo ///
  /////////////////
  //! Opens a macro: the edits made until endMacro() are one undo step of the
  //! document it was opened on. Edits of another document made meanwhile are
  //! steps of that document. undo(), redo() and commitEdit() are refused
  //! while it is open. A macro has to be ended by the script that opened it
  //! before that script returns to the event loop: one that is still open then
  //! (a handler that threw before endMacro()) is rolled back with a warning.
  //! startMacro() on an open macro rolls back what it had applied.
  void startMacro();
  W_SLOT(startMacro, ())
  //! A macro whose undo step is called `name`.
  void startMacro(QString name);
  W_SLOT(startMacro, (QString))
  //! `options`: {keep: true} keeps the macro open across events until
  //! endMacro(), for a gesture: opened on press, ended on release.
  void startMacro(QString name, QJSValue options);
  W_SLOT(startMacro, (QString, QJSValue))

  //! Run `fn` in a macro, committed as one undo step when `fn` returns. When
  //! `fn` throws, everything it applied is rolled back and the error is
  //! thrown again to the caller, in strict mode or not. A nested call joins
  //! the enclosing macro and lets the error through to it.
  void withMacro(QJSValue fn);
  W_SLOT(withMacro, (QJSValue))
  //! withMacro, with an undo step called `name`.
  void withMacro(QString name, QJSValue fn);
  W_SLOT(withMacro, (QString, QJSValue))

  void endMacro();
  W_SLOT(endMacro)

  //! Register the handler `fn` that pushCommand("name", ...) replays against.
  //! Registering a name twice replaces it.
  void registerCommandHandler(QString name, QJSValue fn);
  W_SLOT(registerCommandHandler)

  //! Push an undoable edit the engine knows nothing about - state that lives
  //! in the script or outside the process. The payloads are JSON-serialisable
  //! values handed back to the handler on redo and on undo; the command stores
  //! them rather than closures, so it survives the crash-recovery backup.
  //! Pushing applies the edit: the redo payload is replayed immediately, and
  //! inside an open macro it undoes together with the engine edits around it.
  void pushCommand(QString name, QJSValue undoPayload, QJSValue redoPayload);
  W_SLOT(pushCommand)

  void undo();
  W_SLOT(undo)

  void redo();
  W_SLOT(redo)

  //! Undo-stack introspection. Mirroring the stack script-side desynchronises
  //! as soon as a macro commits nothing, or a document is loaded behind it.
  bool canUndo();
  W_SLOT(canUndo)

  bool canRedo();
  W_SLOT(canRedo)

  //! Number of commands that can still be undone (the stack's current index).
  int undoIndex();
  W_SLOT(undoIndex)

  //! Total number of commands on the stack.
  int undoCount();
  W_SLOT(undoCount)

  //! Description of the command the next undo()/redo() would apply, or "".
  QString undoText();
  W_SLOT(undoText)

  QString redoText();
  W_SLOT(redoText)

  void load(QString path);
  W_SLOT(load)

  void save();
  W_SLOT(save)

  void saveAs(QString path);
  W_SLOT(saveAs)

  //! As File > Project files > Consolidate: copies every file the document
  //! uses next to it, rewrites the references and saves. Returns one
  //! {path, newPath, source, action, note} entry per reference.
  QVariantList consolidate(bool collectLibraryFiles);
  W_SLOT(consolidate)

  //! As File > Project files > Archive: consolidates, saves, then writes the
  //! project into `zipPath`. Returns an empty string, or the error.
  QString archive(QString zipPath, bool collectLibraryFiles);
  W_SLOT(archive)

  ////////////////
  /// Document ///
  ////////////////
  QObject* find(QString p);
  W_SLOT(find)

  QObject* findByLabel(QString p);
  W_SLOT(findByLabel)

  //! The states, ports, events and syncs holding an address anchored to obj
  //! (handles when `handles` is set, as for targets, selectedObjects and
  //! automate).
  QObjectList references(QObject* obj);
  W_SLOT(references)
  //! The objects the addresses of a state, port, event or sync are anchored to
  QObjectList targets(QObject* obj);
  W_SLOT(targets)
  //! Points the addresses `from` held by the object at `to`
  void rebind(QObject* obj, QString from, QString to);
  W_SLOT(rebind)
  QString path(QObject* obj);
  W_SLOT(path)
  QObject* findByPath(QString path);
  W_SLOT(findByPath)

  QObject* document();
  W_SLOT(document)

  QObject* rootInterval();
  W_SLOT(rootInterval)

  QObject* documentPlugin(QString key);
  W_SLOT(documentPlugin)

  /////////////////
  /// Execution ///
  /////////////////
  void play();
  W_SLOT(play, ())

  void play(QObject* obj);
  W_SLOT(play, (QObject*))

  //! As "Play from here" on the time ruler: from the date in milliseconds,
  //! or there while already playing.
  void playFromHere(double ms);
  W_SLOT(playFromHere, (double))
  void playFromHere(QString date);
  W_SLOT(playFromHere, (QString))

  //! Play from here at `ms` into `interval`, as from a view of it: while the
  //! score plays, that interval alone goes there.
  void playIntervalFromHere(QObject* interval, double ms);
  W_SLOT(playIntervalFromHere, (QObject*, double))
  void playIntervalFromHere(QObject* interval, QString date);
  W_SLOT(playIntervalFromHere, (QObject*, QString))

  void pause();
  W_SLOT(pause, ())

  void resume();
  W_SLOT(resume, ())

  //! Requests the stop. The promise it returns resolves once execution has
  //! actually stopped, as whenStopped().
  QJSValue stop();
  W_SLOT(stop, ())

  //! As the stop button of an interval: the rest of the score keeps playing.
  //! This is the transport's stop of one interval, whatever it is in: it
  //! ends at once and what follows it does not play. stop(interval, options)
  //! below asks the scenario of the interval instead, and is the one that
  //! quantizes, fades and lets what follows play.
  void stop(QObject* obj);
  W_SLOT(stop, (QObject*))

  //! Launches an interval of a scenario, through the execution, never the
  //! undo stack. `options`: `quantize` ("now", "bar", "2 bars", "1/4", or a
  //! rate in grid points per bar, 4 for quarters; default: the interval's
  //! own), `at` (a date of its scenario), `from` (how far into it),
  //! `fadeIn` (how long it fades in), all three in milliseconds or as text
  //! with a unit, `legatoFrom` (an interval whose position, modulo this one's
  //! duration, is where it starts). While the document is stopped, it starts
  //! the document first: the launches asked until it has started are carried
  //! out together, in the order they were asked.
  void launch(QObject* interval, QJSValue options);
  W_SLOT(launch, (QObject*, QJSValue))
  void launch(QObject* interval) { launch(interval, QJSValue{}); }
  W_SLOT(launch, (QObject*))

  //! Stops an interval: `options` `quantize` and `at` as launch's, `fadeOut`
  //! (milliseconds or text with a unit), and `mode`: "stop" (default, nothing
  //! follows), "finish" (it ends there and what follows plays), "loopEnd" (at
  //! the end of its current loop).
  void stop(QObject* interval, QJSValue options);
  W_SLOT(stop, (QObject*, QJSValue))

  //! Forgets the launches and stops of an interval not carried out yet.
  void cancel(QObject* interval);
  W_SLOT(cancel)

  //! "parallel", "exclusive" or "groups" (each interval stops the running
  //! ones of its exclusive group). Undoable.
  void setExecutionMode(QObject* scenario, QString mode);
  W_SLOT(setExecutionMode)
  QString executionMode(QObject* scenario);
  W_SLOT(executionMode)

  //! -1 for none. Undoable.
  void setExclusiveGroup(QObject* interval, int group);
  W_SLOT(setExclusiveGroup)

  //! The launch quantization of an interval, as launch's `quantize`; null for
  //! none of its own. Undoable.
  void setQuantization(QObject* interval, QJSValue rate);
  W_SLOT(setQuantization)

  //! Makes a process loop every `ms`. Undoable.
  void setLoopDuration(QObject* process, double ms);
  W_SLOT(setLoopDuration, (QObject*, double))
  void setLoopDuration(QObject* process, QString duration);
  W_SLOT(setLoopDuration, (QObject*, QString))

  //! A constant tempo for an interval, through its Tempo process (created if
  //! needed). Undoable.
  void setTempo(QObject* interval, double bpm);
  W_SLOT(setTempo)

  void reinitialize();
  W_SLOT(reinitialize)

  void scrub(double z);
  W_SLOT(scrub)

  QObject* transport();
  W_INVOKABLE(transport)

  ////////////////
  /// File API ///
  QString readFile(QString path);
  W_SLOT(readFile)

  QString relativizeFilePath(QString path);
  W_SLOT(relativizeFilePath)

  QString locateFilePath(QString path);
  W_SLOT(locateFilePath)

  ////////////////
  /// Score UI ///
  ////////////////
  QObject* selectedObject();
  W_SLOT(selectedObject)

  QVariantList selectedObjects();
  W_SLOT(selectedObjects)

  void select(QObject* obj);
  W_SLOT(select, (QObject*))

  void select(QVariantList objs);
  W_SLOT(select, (QVariantList))

  void zoom(double zx, double zy);
  W_SLOT(zoom, (double, double));

  void scroll(double zx, double zy);
  W_SLOT(scroll, (double, double));

  /// Custom UI ///
  QVariant prompt(QVariant v);
  W_SLOT(prompt)

  bool hasProcessUI(QObject* process);
  W_SLOT(hasProcessUI)

  void showProcessUI(QObject* process, bool show);
  W_SLOT(showProcessUI)

  bool hasProcessScriptEditor(QObject* process);
  W_SLOT(hasProcessScriptEditor)

  void showProcessScriptEditor(QObject* process, bool show);
  W_SLOT(showProcessScriptEditor)

  //! "Window", "Side panel", "Central" or "" for the user's default
  void setProcessScriptEditorPlacement(QObject* process, QString placement);
  W_SLOT(setProcessScriptEditorPlacement)
  void setProcessUIPlacement(QObject* process, QString placement);
  W_SLOT(setProcessUIPlacement)

  /////////////////////
  /// Introspection ///
  /////////////////////
  QVariantMap availableProcesses() const noexcept;
  W_SLOT(availableProcesses)
  QVariant availableProcessesAndPresets() const noexcept;
  W_SLOT(availableProcessesAndPresets)
  QVariantList libraryEntries(QString filter) const noexcept;
  W_SLOT(libraryEntries)
  QVariant availableProtocols() const noexcept;
  W_SLOT(availableProtocols)

  QByteArray serializeAsJson() noexcept;
  W_SLOT(serializeAsJson)

  ///////////////
  /// Handles ///
  ///////////////
  //! A handle to an object, which keeps referring to the same place of the
  //! document across undo and redo. Takes an object, a handle, or a path as
  //! Editor.path() and handle.path spell it. Null if nothing is there.
  QObject* handle(QJSValue obj);
  W_SLOT(handle)

  //! Handles of the objects whose tag `key` equals `value`, or that have the
  //! tag at all when `value` is undefined.
  QVariantList findByTag(QString key, QJSValue value);
  W_SLOT(findByTag, (QString, QJSValue))
  QVariantList findByTag(QString key);
  W_SLOT(findByTag, (QString))

  /**
   * Calls `callback(current)` when `what` changes on `target`, at most once per
   * event-loop turn and only with a value different from the previous one.
   * Returns a function that stops the observation. It also stops when the
   * script that created it goes away.
   *
   * On a handle or an object: "value" (control ports), "name", "label",
   * "comment", "tags", "processes", "children", "ports" (a process rebuilt
   * its ports: {inlets, outlets}), "cables", "executing", "position" (how far
   * an interval has played) and "duration" (intervals, milliseconds), "date" (intervals and syncs,
   * milliseconds), "waiting" (a sync waits for its trigger), "pending" (a
   * latched sync keeps a trigger it has not fired yet), "runs" (how many
   * times an interval started since the document started playing),
   * "triggered" (how
   * many times a sync fired since the observation started), "alive". With a
   * null target, or the two-argument form, on the document: "undoIndex",
   * "devices", "playing".
   */
  QJSValue observe(QJSValue target, QString what, QJSValue callback);
  //! `options`: {initial: true} also calls back once with the current state.
  QJSValue observe(QJSValue target, QString what, QJSValue callback, QJSValue options);
  W_SLOT(observe, (QJSValue, QString, QJSValue, QJSValue))
  W_SLOT(observe, (QJSValue, QString, QJSValue))
  QJSValue observe(QString what, QJSValue callback);
  W_SLOT(observe, (QString, QJSValue))

  ////////////
  /// Tags ///
  ////////////
  //! Undoable. A value of undefined removes the tag.
  void setTag(QObject* obj, QString key, QJSValue value);
  W_SLOT(setTag)
  //! Replaces every tag of the object. Undoable.
  void setTags(QObject* obj, QJSValue tags);
  W_SLOT(setTags)
  void removeTag(QObject* obj, QString key);
  W_SLOT(removeTag)
  QVariantMap tags(QObject* obj);
  W_SLOT(tags)
  QVariant tag(QObject* obj, QString key);
  W_SLOT(tag)

  /////////////////
  /// Execution ///
  /////////////////
  bool isPlaying();
  W_SLOT(isPlaying)

  //! A promise resolved once nothing executes any more: right away when the
  //! score is stopped already. Removing a device needs this after stop().
  QJSValue whenStopped();
  W_SLOT(whenStopped)

  //! The document the calling script works on: the one holding the process
  //! of a ScriptUI, else the current document.
  score::Document* currentDocument() const;

  //! Makes the editor work on `doc` while it lives, whoever calls.
  struct DocumentOverride
  {
    DocumentOverride(EditJsContext& ctx, score::Document* doc) noexcept
        : m_ctx{ctx}
        , m_previous{std::exchange(ctx.m_documentOverride, doc)}
    {
    }
    ~DocumentOverride() { m_ctx.m_documentOverride = m_previous; }
    DocumentOverride(const DocumentOverride&) = delete;
    DocumentOverride& operator=(const DocumentOverride&) = delete;

  private:
    EditJsContext& m_ctx;
    score::Document* m_previous{};
  };

  //! The object a handle refers to, or `obj` itself when it is not a handle.
  //! A handle that no longer resolves, and an object of another document
  //! than the one the calling script works on, throw a script error and give
  //! null: an edit goes on the undo stack of the script's document.
  QObject* unwrap(QObject* obj) const;
  //! `obj`, or a handle to it when `handles` is set.
  QObject* ret(QObject* obj) const;

  //! A failure of a function that predates strict mode: throws `message` as
  //! a script error in strict mode when called from a script, otherwise logs
  //! it.
  void fail(const QString& message) const;
  //! A failure of a function scripts can only use knowingly (handles,
  //! observation, tags): throws when called from a script, otherwise logs.
  void raise(const QString& message) const;

  //! Whether the calling thread may use the editor at all.
  static bool onGuiThread() noexcept;

  //! The Editor singleton of an engine: the editor itself on the GUI thread,
  //! a restricted object elsewhere (see EditContext.thread.cpp).
  static QJSValue makeSingleton(QJSEngine& engine);

private:
  //! The context object of the innermost QML context of the running script
  //! function, or null when it does not run in a QML context.
  QObject* callingContextObject() const;
  //! The ScriptUI the running script function belongs to, or null.
  QObject* callingScriptUI() const;

  template <typename T>
  T* expect(QObject* obj, const char* function, const char* what) const;
  void setTagsImpl(QObject* obj, QVariantMap tags, const char* function);

  void submit(Macro& m, score::Command* c);

  //! A time given by a script: a number is milliseconds, a string a duration
  //! with its unit ("500ms", "2s", "1:30"). Anything else raises an error
  //! naming `function` and the argument `name`, and gives nothing.
  std::optional<TimeVal>
  timeArgument(const QJSValue& v, const char* function, const char* name) const;
  //! timeArgument for the entry `key` of `options`; false when it is there
  //! and cannot be read.
  bool timeOption(
      const QJSValue& options, const char* function, const char* key,
      std::optional<TimeVal>& time) const;

  //! The document of `obj` when it is the one shown, which is the one the
  //! execution plays; raises an error and gives null otherwise.
  score::Document* shownDocumentOf(const QObject& obj, const char* function) const;
  //! Whether the document of the calling script is the one the transport acts
  //! on; fails otherwise.
  bool onShownDocument(const char* function) const;

  void openMacro(QString name, const score::DocumentContext& doc);
  //! Undoes what the macro applied and tells those who follow the document.
  void rollbackMacro();
  void closeForgottenMacro(int serial);
  //! Whether edits of `doc` now go to a macro someone else will commit.
  bool inMacro(const score::DocumentContext& doc) const noexcept;

  score::Document* m_macroDocument{};
  int m_macroSerial{};
  //! Opened by startMacro() or withMacro(), as opposed to the macro of a call.
  bool m_macroOpen{};
  bool m_macroKept{};

  struct Modes
  {
    bool strict{};
    bool handles{};
  };
  //! Those of the ScriptUI the running script belongs to, else this editor's.
  Modes& modes();
  const Modes& modes() const;

  QJSValue m_namespaces;
  score::Document* m_documentOverride{};
  Modes m_modes;
  QHash<QObject*, Modes> m_uiModes;

  void setControlValue(QObject* obj, ossia::value value);
};

//! "IntervalModel \"Intro\"", "port \"Gain\"", "null": for error messages.
SCORE_PLUGIN_JS_EXPORT QString describeObject(const QObject* obj);

template <typename T>
T* EditJsContext::expect(QObject* obj, const char* function, const char* what) const
{
  if(auto t = qobject_cast<T*>(obj))
    return t;
  fail(QStringLiteral("Editor.%1: expected %2, got %3")
           .arg(QLatin1String(function), QLatin1String(what), describeObject(obj)));
  return nullptr;
}
}

W_REGISTER_ARGTYPE(QVector<QVariantList>)
W_REGISTER_ARGTYPE(QList<QObject*>)
W_REGISTER_ARGTYPE(JS::GlobalDeviceEnumerator*)
