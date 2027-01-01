#pragma once
#include <Process/Dataflow/CableData.hpp>
#include <Process/Scene/Scene.hpp>
#include <Process/TimeValue.hpp>

#include <score/document/DocumentContext.hpp>

#include <ossia/detail/hash_map.hpp>

#include <ossia-qt/js_utilities.hpp>

#include <QJSValue>
#include <QList>
#include <QObject>
#include <QStringList>
#include <QVariant>

#include <score_plugin_js_export.h>

#include <chrono>
#include <initializer_list>
#include <memory>
#include <optional>
#include <utility>
#include <vector>
#include <verdigris>
namespace score
{
struct DocumentContext;
class Document;
class Command;
}
namespace Process
{
class ControlInlet;
class ProcessModel;
class ProcessModelFactory;
}
namespace Scenario
{
class IntervalModel;
}
namespace Scenario
{
class ProcessModel;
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

  struct MacroEntry;
  //! One Editor function editing a document. What it did is a step of the
  //! document once it returns, or part of the macro that is open there.
  class MacroCall
  {
  public:
    explicit MacroCall(std::shared_ptr<MacroEntry>);
    ~MacroCall();
    MacroCall(const MacroCall&) = delete;
    MacroCall& operator=(const MacroCall&) = delete;

    //! Undoes what this function applied.
    void rollback();

  private:
    std::shared_ptr<MacroEntry> m_entry;
    int m_size{};
    int64_t m_since{};
  };
  struct MacroClear
  {
    std::unique_ptr<Macro>& macro;
    MacroCall call;
  };

  MacroClear macro(const score::DocumentContext& doc);
  QObject* createBoxAt(
      const score::DocumentContext& doc, const Scenario::ProcessModel& scenar,
      TimeVal start, TimeVal duration, double y);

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
  //! null / false / no-op result throw a script error instead: those of 3.9.1
  //! and before. The later ones always throw.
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
  //! "Scenario", "")` gives a script its own Scenario. In an effect sequencer
  //! or a note rack, it makes a lane or a pad with the process in it.
  QObject* createProcess(QObject* parent, QString name, QString data);
  W_SLOT(createProcess)

  //! Number of processes hosted by an interval or a state.
  int processes(QObject* obj);
  W_SLOT(processes)

  //! The index-th process of an interval or a state, in the order they were
  //! added: index 0 is the oldest one.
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
  //! flicks; a text that cannot be read is 2 s, with a warning, or an error in
  //! strict mode. `y`: 0 (top) to 1. The box's time sync is a start point with a
  //! trigger, as one made from a double-click in the scenario: it starts when
  //! triggered.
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

  //! createBox, and with `options` {startPoint, trigger, latch}: with startPoint
  //! alone, the box starts with the scenario instead of when it is triggered;
  //! latch latches its trigger.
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
  //! Live, for a performance: applied at once, not an undo step, and not
  //! reverted by withMacro() or cancelMacro(). Stop sets it back to 1
  //! (not that of an interval with a time signature).
  void setIntervalSpeed(QObject* object, double);
  W_SLOT(setIntervalSpeed)
  //! What starting and stopping the interval waits for, in grid points per
  //! bar: 1 the next bar line, 4 the next quarter note, 0.25 every fourth bar
  //! line, 0 nothing; -1 its parent's. Prefer setQuantization, which also takes
  //! text.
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

  //! Whether what an outlet sends also goes to its parent interval, and up
  //! from there: audio, MIDI, textures and geometries. An outlet
  //! writes to its address only when nothing is cabled to it.
  void setPropagate(QObject* obj, bool propagate);
  W_SLOT(setPropagate)

  //! Puts the cables of an inlet in this order, from bottom to top: images are
  //! drawn over those of the cables before, MIDI messages and values of the
  //! same date come in this order. Cables that are not given stay below.
  void orderCables(QObject* inlet, QList<QObject*> bottomToTop);
  W_SLOT(orderCables)

  //! What can set an inlet: its cables, its address, its scenes. Of those that
  //! are on, the most recent value wins. Off, they are kept but bring nothing.
  void setCableEnabled(QObject* cable, bool enabled);
  W_SLOT(setCableEnabled)
  bool cableEnabled(QObject* cable);
  W_SLOT(cableEnabled)
  void setAddressEnabled(QObject* inlet, bool enabled);
  W_SLOT(setAddressEnabled)
  //! Whether the inlet has an address and reads it
  bool addressEnabled(QObject* inlet);
  W_SLOT(addressEnabled)
  void setScenesEnabled(QObject* inlet, bool enabled);
  W_SLOT(setScenesEnabled)
  //! Whether the inlet has values for the scenes and follows them
  bool scenesEnabled(QObject* inlet);
  W_SLOT(scenesEnabled)

  //! Gives a port to a process that takes some from the user (Nodal; a
  //! scenario, for what its intervals propagate; a clip launcher, for the first
  //! lane that lacks it, those whose clips play this type before the others).
  //! type: "audio", "midi", "value", "texture" or "geometry". Returns the port,
  //! or null. setName() renames such a port, remove() removes it and its cables,
  //! inside and outside.
  QObject* addPort(QObject* process, bool input, QString type, QString name);
  W_SLOT(addPort)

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
  //! its properties changes the document without an undo step: use setName and
  //! setComment to edit. `tags` is read-only: use setTag and setTags.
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

  // The same words are used for all that can be edited:
  //
  // - What is an object (a track, a clip, a launcher, an interval) is given
  //   itself: settings() reads what it has, set() changes the settings which are
  //   given, in one step, and remove(), setName(), launch(), stop() take it.
  // - A scene, a lane and a pad are given by what has them, and an index or a
  //   name: scenes(), addScene(), setScene(), removeScene(), moveScene(), and
  //   the same with Lane and Pad. The first gives the settings of all of them,
  //   that the second and the third take. A text for the second is a name.

  //! Of a clip: {start, length, contentStart, fadeIn, fadeOut} in milliseconds,
  //! volume (linear, up to 1: 0 dB), end ("stop", "loop", "hold"), layer, muted.
  //! loopStart and loopLength, in milliseconds of the content, are what plays
  //! again when the end is "loop"; what is before plays once. A loopLength of
  //! null is what loops when nothing was chosen.
  //! Of one that was cut inside of a fade, fadeInBefore, fadeInAfter,
  //! fadeOutBefore and fadeOutAfter are what is not in it anymore; setting
  //! fadeIn or fadeOut alone resets them.
  //!
  //! Of a clip of a launcher, instead of a start, a layer and muted: lane, scene,
  //! mode ("trigger", "toggle", "gate", "retrigger"), quantization (or quantize;
  //! null for the one of the scenes, or "end": when the clip that plays ends),
  //! lateTolerance in milliseconds (null for the one of the scenes), legato,
  //! trigger, release and follow: {action, loops, chance, clip}, the action being
  //! "none", "stop", "next", "previous", "first", "last", "random" or "clip".
  //!
  //! The trigger and the release are expressions, as for setExpression(), empty
  //! or null for none. The clip is pressed when the trigger becomes true. A gate
  //! ends when the release becomes true or, without one, when the trigger is
  //! false again. For a key of a MIDI device, "{ %keys:/1/on/36% impulse }" and
  //! "{ %keys:/1/off/36% impulse }".
  //!
  //! Of a track: armed, whether takes are recorded in it.
  //!
  //! Of a launcher: firstNote, the MIDI note, from 0 to 127, which launches the
  //! first scene when it comes in the "Notes" inlet, the next notes launch the
  //! next scenes; followsScenes: without it, the scenes launched elsewhere do not touch
  //! its clips; recording: what is launched is written in tracks once the
  //! recording or the score stops. They go next to the launcher: only one that is
  //! directly in an interval records. This one is not an undo step.
  //!
  //! Of a note rack: gate, "hold" or "toggle", of the pads that have none of
  //! their own.
  //!
  //! Of an interval that has scenes: sceneQuantization and sceneLateTolerance,
  //! for the scenes which do not have theirs. Without a quantization, null, they
  //! have the one of the interval.
  QVariantMap settings(QObject* obj);
  W_SLOT(settings)
  //! Changes the settings which are given, in one step.
  void set(QObject* obj, QJSValue settings);
  W_SLOT(set)

  //! Tracks, clip launchers and their clips. Dates and durations are numbers of
  //! milliseconds or text with a unit ("2s"), counted from the start of the
  //! track.
  //!
  //! What a clip plays is an interval, content(clip): processes, cables and
  //! states are put in it with the functions for intervals.
  QObject* createTrack(QObject* interval);
  W_SLOT(createTrack)
  //! A lane plays one clip at a time, and the rows are the scenes of the interval.
  QObject* createLauncher(QObject* interval);
  W_SLOT(createLauncher)
  //! Of a track or a launcher
  QVariantList clips(QObject* process);
  W_SLOT(clips)
  //! The clip in a cell of a launcher, or null
  QObject* clip(QObject* launcher, QJSValue lane, QJSValue scene);
  W_SLOT(clip)
  QObject* createClip(QObject* track, QJSValue start, QJSValue duration);
  W_SLOT(createClip, (QObject*, QJSValue, QJSValue))
  //! In a launcher, in place of the one that is there
  QObject*
  createClip(QObject* launcher, QJSValue lane, QJSValue scene, QJSValue duration);
  W_SLOT(createClip, (QObject*, QJSValue, QJSValue, QJSValue))
  //! As dropping the file there: the clips it makes.
  QVariantList addFile(QObject* track, QJSValue start, QString path);
  W_SLOT(addFile, (QObject*, QJSValue, QString))
  //! In a launcher, one below the other
  QVariantList addFile(QObject* launcher, QJSValue lane, QJSValue scene, QString path);
  W_SLOT(addFile, (QObject*, QJSValue, QJSValue, QString))
  QObject* content(QObject* clip);
  W_SLOT(content)

  //! Gives the clip, a new one when it changes track.
  QObject* moveClip(QObject* clip, QObject* track, QJSValue start);
  W_SLOT(moveClip)
  //! Gives the part after the date, null if the date is not in the clip.
  QObject* splitClip(QObject* clip, QJSValue date);
  W_SLOT(splitClip)
  QVariantList duplicateClips(QVariantList clips);
  W_SLOT(duplicateClips)
  //! Of a single track.
  void trimBelowClips(QVariantList clips);
  W_SLOT(trimBelowClips)
  void crossfadeClips(QVariantList clips);
  W_SLOT(crossfadeClips)

  //! For each lane of a launcher {playing, waiting, position, length, wait,
  //! stopping}: clips or null, and milliseconds.
  QVariantList status(QObject* launcher);
  W_SLOT(status)

  void setCurvePoints(QObject* process, QVector<QVariantList> points);
  W_SLOT(setCurvePoints)

  void setSteps(QObject* process, QVector<double> points);
  W_SLOT(setSteps)

  //! What a state or a Messages process sends: a list of {address, value};
  //! for a process, by date, with also `date` in milliseconds from its start
  //! and `event`, true when playback starting later skips it. The value of an
  //! impulse is null.
  QVariantList messages(QObject* object);
  W_SLOT(messages)

  //! Replaces what a state or a Messages process sends
  void setMessages(QObject* object, QVariantList msgs);
  W_SLOT(setMessages)

  //! Adds messages {address, value, date} to a Messages process: one replaces
  //! what its address has at its date. `event` says how an address that the
  //! process does not have yet is sent.
  void addMessages(QObject* process, QVariantList msgs);
  W_SLOT(addMessages)

  //! Removes from a Messages process what it sends to each {address, date}
  void removeMessages(QObject* process, QVariantList msgs);
  W_SLOT(removeMessages)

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
  //! Groups the edits made until endMacro() in one undo step of the document
  //! it is called on. It can span several events: opened on press, ended on
  //! release. Calls nest while the script handles one event: the step is made
  //! by the last endMacro() and has the name given first. Between two events
  //! only one level stays open, however many startMacro() opened: the next
  //! endMacro() makes the step. It never reverts anything: an edit made elsewhere
  //! meanwhile splits the step in two, an undo, a redo or a script that fails
  //! ends it there. endMacro() without a macro does nothing.
  void startMacro();
  W_SLOT(startMacro, ())
  //! A macro whose undo step is called `name`.
  void startMacro(QString name);
  W_SLOT(startMacro, (QString))

  //! Runs `fn`; what it does is one undo step. When `fn` throws, all it did is
  //! reverted and the error is thrown again, in strict mode or not. In a macro
  //! that is open already, what `fn` does is part of it, and only that is
  //! reverted. undo() and redo() are refused while `fn` runs.
  //!
  //! Only edits that undo() reverts are: not what acts on the execution or the
  //! interface (setIntervalSpeed, pushExecutionValue, play, trigger, select,
  //! disconnectDevice...), nor what is written directly (setDocumentName, the
  //! properties of metadata() and of the objects themselves).
  void withMacro(QJSValue fn);
  W_SLOT(withMacro, (QJSValue))
  //! withMacro, with an undo step called `name`.
  void withMacro(QString name, QJSValue fn);
  W_SLOT(withMacro, (QString, QJSValue))

  //! Closes the macro startMacro() opened and reverts what it did since it was
  //! opened, or since an edit made elsewhere split it.
  void cancelMacro();
  W_SLOT(cancelMacro)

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

  //! Launches an interval of a scenario or a clip of a launcher, through the
  //! execution, never the undo stack. A clip is pressed, its only option is
  //! `quantize`, and the score starts if it does not play.
  //!
  //! For an interval, `options`: `quantize` ("now", "bar", "2 bars", "1/4", or a
  //! rate in grid points per bar, 4 for quarters; default: the interval's
  //! own), `at` (a date of its scenario), `from` (how far into it),
  //! `fadeIn` (how long it fades in), all three in milliseconds or as text
  //! with a unit, `legatoFrom` (an interval whose position, modulo this one's
  //! duration, is where it starts), `after` (another interval of the same
  //! scenario: it starts when that one reaches its end, not if it is stopped
  //! before; without `quantize`, `at` or `legatoFrom`). While the document is stopped, it starts
  //! the document first: the launches asked until it has started are carried
  //! out together, in the order they were asked. A stop of the interval or of
  //! the document before that drops them.
  void launch(QObject* interval, QJSValue options);
  W_SLOT(launch, (QObject*, QJSValue))
  void launch(QObject* interval) { launch(interval, QJSValue{}); }
  W_SLOT(launch, (QObject*))

  //! Stops an interval, a clip of a launcher or, for a launcher, all its lanes.
  //! For a clip, the only option is `quantize`.
  //!
  //! For an interval, `options`: `quantize` and `at` as launch's, `fadeOut`
  //! (milliseconds or text with a unit), and `mode`: "stop" (default, nothing
  //! follows), "finish" (it ends there and what follows plays), "loopEnd" (at
  //! the end of its current loop).
  void stop(QObject* interval, QJSValue options);
  W_SLOT(stop, (QObject*, QJSValue))

  //! Releases a clip of a launcher which plays as long as it is held.
  void release(QObject* clip);
  W_SLOT(release)

  //! Forgets the launches and stops of an interval not carried out yet.
  void cancel(QObject* interval);
  W_SLOT(cancel)

  ////////////
  // Scenes //
  ////////////
  // `interval` is one that has scenes, or any interval inside it. `scene` is a
  // name or an index. Two scenes never have the same name: "Verse" becomes "Verse 2".

  //! Launches a scene of a playing interval, never through the undo stack. While the
  //! score plays: an interval that is over starts again with it, one that is still to
  //! come starts with it when it does.
  //! `options`: `quantize`, as launch's. Default: what the
  //! scenes of the interval say. `moveTo`: "first", "previous", "next" or "nearest", the
  //! interval also goes to that marker of the scene, from where it plays.
  void launchScene(QObject* interval, QJSValue scene, QJSValue options);
  W_SLOT(launchScene, (QObject*, QJSValue, QJSValue))
  void launchScene(QObject* interval, QJSValue scene)
  {
    launchScene(interval, scene, QJSValue{});
  }
  W_SLOT(launchScene, (QObject*, QJSValue))
  //! The one after the scene that plays, or that is about to.
  void nextScene(QObject* interval, QJSValue options);
  W_SLOT(nextScene, (QObject*, QJSValue))
  void nextScene(QObject* interval) { nextScene(interval, QJSValue{}); }
  W_SLOT(nextScene, (QObject*))
  void previousScene(QObject* interval, QJSValue options);
  W_SLOT(previousScene, (QObject*, QJSValue))
  void previousScene(QObject* interval) { previousScene(interval, QJSValue{}); }
  W_SLOT(previousScene, (QObject*))
  //! Calls `callback(scene, previous)` with their names, undefined for none.
  //! Returns a function that stops it, as observe. Follows the display: a
  //! scene shorter than a frame can be missed.
  QJSValue onSceneChanged(QJSValue interval, QJSValue callback);
  W_SLOT(onSceneChanged)
  //! undefined for none
  QVariant currentScene(QObject* interval);
  W_SLOT(currentScene)
  QVariant pendingScene(QObject* interval);
  W_SLOT(pendingScene)
  //! While they are held the markers start nothing: as the sign at the start of the
  //! scenes of an interval, also when it does not play. What is launched plays as
  //! ever.
  void holdScenes(QObject* interval, bool hold);
  W_SLOT(holdScenes)
  bool scenesHeld(QObject* interval);
  W_SLOT(scenesHeld)
  //! Holds no more, and goes back to the scene of the last marker.
  void backToTimeline(QObject* interval);
  W_SLOT(backToTimeline)

  //! In order: {id, name, color, comment, messages, trigger, triggerActive,
  //! quantization, lateTolerance}. The last two are null for a scene which does as its
  //! interval, else a rate and milliseconds.
  QVariantList scenes(QObject* interval);
  W_SLOT(scenes)
  //! Which scenes an interval plays, and so what is inside: "parent", those of the closest
  //! interval around it that does not say "parent"; "own", its own; "none".
  QString sceneLevel(QObject* interval);
  W_SLOT(sceneLevel)
  //! Undoable. With "own", the interval gets back the scenes it had, else a copy of those it
  //! played.
  void setSceneLevel(QObject* interval, QString level);
  W_SLOT(setSceneLevel)
  //! Adds a scene to those that an interval plays, or to itself if there are none around.
  //! Returns the index of the new one. Undoable, as what follows.
  int addScene(QObject* interval, QJSValue scene, double index);
  W_SLOT(addScene, (QObject*, QJSValue, double))
  int addScene(QObject* interval, QJSValue scene)
  {
    return addScene(interval, std::move(scene), -1);
  }
  W_SLOT(addScene, (QObject*, QJSValue))
  //! Changes the settings which are given, in one step:
  //!
  //! - color: one of those of the skin, by its name: "Base1" to "Base5",
  //!   "Emphasis1" to "Emphasis5", "Warn1" to "Warn3", "Tender1" to "Tender3",
  //!   "Smooth1" to "Smooth3", "Gray"... The error for another name lists them all.
  //! - messages: what is sent each time the scene starts, a list of {address,
  //!   value}, where null is an impulse; [] removes them.
  //! - trigger: launches the scene when it becomes true, as that of a clip: e.g.
  //!   "{ %device:/address% > 0.5 }". null or "" for none.
  //! - triggerActive: false turns the trigger off, it keeps its expression
  //!   meanwhile. A new trigger is on.
  //! - quantization (or quantize): what the launches of this scene wait for.
  //! - lateTolerance: a launch this late, a time as elsewhere, starts at once
  //!   instead of waiting for the next bar, beat... Both are null for what is set
  //!   for all the scenes.
  //!
  //! When one of them cannot be read, nothing changes.
  void setScene(QObject* interval, QJSValue scene, QJSValue settings);
  W_SLOT(setScene)
  void removeScene(QObject* interval, QJSValue scene);
  W_SLOT(removeScene)
  //! The scene starts by itself each time the interval that has it plays there, as
  //! the markers under its ruler say. There is one marker at a date.
  void addSceneMarker(QObject* interval, QJSValue scene, QJSValue time);
  W_SLOT(addSceneMarker)
  void removeSceneMarker(QObject* interval, QJSValue time);
  W_SLOT(removeSceneMarker)
  //! In order: {time, scene}, in milliseconds and by name
  QVariantList sceneMarkers(QObject* interval);
  W_SLOT(sceneMarkers)
  void moveScene(QObject* interval, QJSValue scene, QJSValue index);
  W_SLOT(moveScene)

  //! Makes an inlet take a value in each scene: `values` is {scene: value} or
  //! an array in the order of the scenes. Without it they are matched by name,
  //! else in order. `otherwise` is for the scenes without a value, which keep
  //! the last one by default. The inlet keeps its address, which still sets it:
  //! setAddressEnabled(inlet, false) leaves it to the scenes.
  void followScene(QObject* inlet, QJSValue values, QJSValue otherwise);
  W_SLOT(followScene, (QObject*, QJSValue, QJSValue))
  void followScene(QObject* inlet, QJSValue values)
  {
    followScene(inlet, values, QJSValue{});
  }
  W_SLOT(followScene, (QObject*, QJSValue))
  void followScene(QObject* inlet) { followScene(inlet, QJSValue{}, QJSValue{}); }
  W_SLOT(followScene, (QObject*))
  void unfollowScene(QObject* inlet);
  W_SLOT(unfollowScene)
  //! {scene: value}, undefined if the inlet does not follow the scenes.
  QVariant sceneValues(QObject* inlet);
  W_SLOT(sceneValues)

  ///////////
  // Lanes //
  ///////////
  // Of a clip launcher or an effect sequencer. `lane` is an index, or the name
  // that the lane shows.

  //! Of a launcher: [{name, color, volume, ignoresScenes, inlets, outlets}]. A lane has an
  //! outlet for each type of what its clips play, the audio first. They are made
  //! with the clips; for what is added to a clip later, see addPort().
  //!
  //! Of an effect sequencer, from the top: [{name, bypassed, solo, cut, plays, mix, pan,
  //! volume, hears, gives}]. The cut is "both", "input" or "output". It plays with the
  //! "score", "always", or only during its "steps". The last two are the types of ports
  //! that go through the effect: ["MIDI"], ["Audio"].
  //!
  //! The volumes are linear, up to 1, which is 0 dB.
  QVariantList lanes(QObject* process);
  W_SLOT(lanes)
  //! Adds a lane, at the end or at `index`. Returns its index. In an effect
  //! sequencer, the settings also take `process`, a name or an uuid as in
  //! createProcess(), and its `data`: the effect of the lane. Without it, the
  //! lane lets everything through.
  int addLane(QObject* process, QJSValue lane, double index);
  W_SLOT(addLane, (QObject*, QJSValue, double))
  int addLane(QObject* process, QJSValue lane)
  {
    return addLane(process, std::move(lane), -1);
  }
  W_SLOT(addLane, (QObject*, QJSValue))
  int addLane(QObject* process) { return addLane(process, {}, -1); }
  W_SLOT(addLane, (QObject*))
  //! Changes the settings which are given, in one step. The colors are those of
  //! setScene(). In an effect sequencer, with the name "", the lane has the one of
  //! its first effect again.
  void setLane(QObject* process, QJSValue lane, QJSValue settings);
  W_SLOT(setLane)
  //! With its clips
  void removeLane(QObject* process, QJSValue lane);
  W_SLOT(removeLane)
  void moveLane(QObject* process, QJSValue lane, QJSValue index);
  W_SLOT(moveLane)
  //! The process that holds the effects of a lane, for createProcess, process...
  QObject* laneContent(QObject* sequencer, QJSValue lane);
  W_SLOT(laneContent)
  //! The steps of a lane in a pattern, the current one if none is given: 0 is
  //! off, 1 on, 2 goes on with the step before.
  QVariantList laneSteps(QObject* sequencer, QJSValue lane, int pattern);
  W_SLOT(laneSteps, (QObject*, QJSValue, int))
  QVariantList laneSteps(QObject* sequencer, QJSValue lane)
  {
    return laneSteps(sequencer, std::move(lane), -1);
  }
  W_SLOT(laneSteps, (QObject*, QJSValue))
  //! `steps` as laneSteps gives them, or booleans; those that are not given are
  //! off. A pattern shorter than `steps` gets as long.
  void setLaneSteps(QObject* sequencer, QJSValue lane, QVariantList steps, int pattern);
  W_SLOT(setLaneSteps, (QObject*, QJSValue, QVariantList, int))
  void setLaneSteps(QObject* sequencer, QJSValue lane, QVariantList steps)
  {
    setLaneSteps(sequencer, std::move(lane), std::move(steps), -1);
  }
  W_SLOT(setLaneSteps, (QObject*, QJSValue, QVariantList))

  //////////
  // Pads //
  //////////
  // Of a note rack. `pad` is an index, or the name that the pad shows.

  //! [{name, note, upTo, sends, color, volume, pan, muted, solo, gate, cuts,
  //! cutsItself, runsFreely}]:
  //! the note it answers to and the one its processes receive, from 0 to 127, null
  //! for the same one; upTo, the last of the notes that it answers to, null for that
  //! one only: its processes receive notes as far apart as the keys;
  //! gate, "hold" or "toggle", until when it plays, null for that of the rack; the
  //! indices of the pads that a hit of this one cuts; runsFreely, whether its
  //! images follow the time of the score instead of starting at each hit.
  QVariantList pads(QObject* rack);
  W_SLOT(pads)
  //! Adds a pad, at the end or at `index`. Returns its index. The settings also
  //! take `process` and `data`, as for addLane(). Without a note, it is on the
  //! first free one.
  int addPad(QObject* rack, QJSValue pad, double index);
  W_SLOT(addPad, (QObject*, QJSValue, double))
  int addPad(QObject* rack, QJSValue pad) { return addPad(rack, std::move(pad), -1); }
  W_SLOT(addPad, (QObject*, QJSValue))
  int addPad(QObject* rack) { return addPad(rack, {}, -1); }
  W_SLOT(addPad, (QObject*))
  //! Changes the settings which are given, in one step. With the name "", the pad
  //! has the one of its first process again.
  void setPad(QObject* rack, QJSValue pad, QJSValue settings);
  W_SLOT(setPad)
  void removePad(QObject* rack, QJSValue pad);
  W_SLOT(removePad)
  void movePad(QObject* rack, QJSValue pad, QJSValue index);
  W_SLOT(movePad)
  //! The process that holds those of a pad, or null for an empty one.
  QObject* padContent(QObject* rack, QJSValue pad);
  W_SLOT(padContent)

  //! "parallel", "exclusive" or "groups" (each interval stops the running
  //! ones of its exclusive group). Undoable.
  void setExecutionMode(QObject* scenario, QString mode);
  W_SLOT(setExecutionMode)
  QString executionMode(QObject* scenario);
  W_SLOT(executionMode)

  //! From 0 to 999, -1 for none. Undoable.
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
   * "scene" (the scene an interval plays; the callback gets the previous one
   * too),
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

  //! A failure of a function that 3.9.1 had: throws `message` as a script
  //! error in strict mode when called from a script, otherwise logs it.
  void fail(const QString& message) const;
  //! A failure of a later function: throws when called from a script,
  //! otherwise logs.
  void raise(const QString& message) const;
  //! A color of the skin by its name. Raises, with the names, for another.
  std::optional<score::ColorRef>
  colorArgument(const QString& name, const char* function) const;
  //! raise(), for what this build was made without: "clip launchers".
  void unavailable(const char* function, const char* what) const;
  //! False, after raising what is wrong, unless the options of a call are an
  //! object holding only `keys`, or are not given.
  bool checkOptions(
      const QJSValue& options, const char* function,
      std::initializer_list<const char*> keys) const;
  //! The entry `quantize`, or `quantization`, of `options`; false, after raising
  //! it, when it is there and cannot be read.
  bool quantizeOption(
      const QJSValue& options, const char* function, std::optional<double>& rate) const;

  //! Whether the calling thread may use the editor at all.
  static bool onGuiThread() noexcept;
  //! Whether the scripts of `engine` may: those of the execution may not, even
  //! when it runs on the GUI thread.
  static bool usableIn(const QJSEngine& engine) noexcept;

  //! The Editor singleton of an engine: the editor itself on the GUI thread,
  //! a restricted object elsewhere (see EditContext.thread.cpp).
  static QJSValue makeSingleton(QJSEngine& engine);

private:
  //! The context object of the innermost QML context of the running script
  //! function, or null when it does not run in a QML context.
  QObject* callingContextObject() const;
  //! The ScriptUI the running script function belongs to, or null.
  QObject* callingScriptUI() const;

  //! The interval whose scenes `obj` plays. Raises if there is none.
  Scenario::IntervalModel* sceneOwner(QObject* obj, const char* function) const;
  const Process::Scene* sceneArgument(
      const Scenario::IntervalModel& itv, const QJSValue& scene,
      const char* function) const;
  //! What the settings of a scene, or of all of them, say of its launches: null
  //! for nothing. Raises and returns false for what cannot be read.
  bool launchOptions(
      const QJSValue& settings, const char* quantization, const char* lateTolerance,
      const char* function, std::optional<double>& rate,
      std::optional<std::chrono::milliseconds>& late) const;
  //! False when one of the settings cannot be read: nothing has changed then.
  bool editScene(
      Scenario::IntervalModel& itv, Id<Process::Scene> scene,
      const QJSValue& settings, const char* function);
  void launchAndMove(
      QObject* interval, const QJSValue& scene, const QJSValue& options);
  void requestScene(
      QObject* obj, Process::SceneRequest request, const QJSValue& options,
      const char* function);

  template <typename T>
  T* expect(QObject* obj, const char* function, const char* what) const;
  //! expect(), for the functions that raise().
  template <typename T>
  T* require(QObject* obj, const char* function, const char* what) const;
  void setTagsImpl(QObject* obj, QVariantMap tags, const char* function);

  void submit(Macro& m, score::Command* c);
  bool removeClip(QObject* obj);
  bool removePort(QObject* obj);
  bool renamePort(QObject* obj, const QString& name);

  //! Those for clips and launchers are false when `obj` is something else.
  enum class ClipRequest
  {
    Launch,
    Release,
    Stop
  };
  bool requestClip(
      QObject* obj, ClipRequest kind, const QJSValue& options, const char* function);
  bool readClipSettings(QObject* obj, QVariantMap& res);
  bool changeClipSettings(QObject* obj, const QJSValue& settings);
  bool readRackSettings(QObject* obj, QVariantMap& res);
  bool changeRackSettings(QObject* obj, const QJSValue& settings);
  void editClip(QObject* clip, const QJSValue& settings);
  static bool isLauncher(const QObject* obj);
  QVariantList launcherLanes(QObject* launcher);
  int addLauncherLane(QObject* launcher, const QJSValue& lane, double index);
  bool setLauncherLane(
      QObject* launcher, const QJSValue& lane, const QJSValue& settings,
      const char* function);
  void removeLauncherLane(QObject* launcher, const QJSValue& lane);
  void moveLauncherLane(
      QObject* launcher, const QJSValue& lane, const QJSValue& index);

  QVariantList sequencerLanes(QObject* sequencer);
  int addSequencerLane(QObject* sequencer, const QJSValue& lane, double index);
  bool setSequencerLane(
      QObject* sequencer, const QJSValue& lane, const QJSValue& settings,
      const char* function);
  void removeSequencerLane(QObject* sequencer, const QJSValue& lane);
  void moveSequencerLane(
      QObject* sequencer, const QJSValue& lane, const QJSValue& index);
  bool editPad(
      QObject* rack, const QJSValue& pad, const QJSValue& settings,
      const char* function);

  //! A time given by a script: a number is milliseconds, a string a duration
  //! with its unit ("500ms", "2s", "1:30"). Anything else raises an error
  //! naming `function` and the argument `name`, and gives nothing.
  std::optional<TimeVal>
  timeArgument(const QJSValue& v, const char* function, const char* name) const;
  //! What timeArgument takes, or a negative number of milliseconds.
  std::optional<TimeVal>
  dateArgument(const QJSValue& v, const char* function, const char* name) const;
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

  //! The place of what is added to `count` others, the end for -1; none, after
  //! raising it, for another number that is no place.
  std::optional<int>
  newPlace(double index, std::size_t count, const char* function) const;

  //! ctx(), for what does not edit: works while arguments are read.
  const score::DocumentContext* readCtx();
  //! Makes plain data of the arguments of a call. Reading them can run code of the
  //! script: to be done before anything is looked for in the score. False, after
  //! raising it, if that code tried to edit the score. An object that it deleted is
  //! null. `names` become a number, a text...; `settings` keep their entries.
  bool readArguments(
      const char* function, std::initializer_list<QObject**> objects,
      std::initializer_list<QJSValue*> names,
      std::initializer_list<QJSValue*> settings = {});

  std::shared_ptr<MacroEntry> findMacro(const score::Document& doc) const;
  std::shared_ptr<MacroEntry> macroEntry(score::Document& doc);
  //! The macro open on the current document, else the last one opened.
  std::shared_ptr<MacroEntry> openedMacro();
  void openMacro(MacroEntry& entry, QString name, const score::DocumentContext& doc);
  void closeForgottenLevels(std::weak_ptr<MacroEntry> entry);
  //! Ends the macro open on `doc`; raises an error if withMacro() is running.
  bool closeMacro(const score::DocumentContext& doc, const char* function);
  //! What is applied and not on the undo stack yet goes there; raises an error
  //! if it can still be rolled back.
  bool readyToSave(const score::DocumentContext& doc, const char* function);
  void onScriptFailed();
  bool scriptRunning() const;
  //! Whether edits of `doc` are part of a step that is not on the stack yet.
  bool inMacro(const score::DocumentContext& doc) const;
  void editInMacro(
      const score::DocumentContext& doc, Process::ControlInlet& port,
      ossia::value value);

  struct Modes
  {
    bool strict{};
    bool handles{};
  };
  //! Those of the ScriptUI the running script belongs to, else this editor's.
  Modes& modes();
  const Modes& modes() const;

  std::vector<std::shared_ptr<MacroEntry>> m_macros;
  QJSValue m_namespaces;
  //! Calls a function and gives [error] if it threw, null otherwise
  QJSValue m_catch;
  score::Document* m_documentOverride{};
  int m_macroOrder{};
  //! How many calls have their arguments read, and whether that edited
  int m_reading{};
  bool m_editRefused{};
  bool m_reverting{};
  bool m_watchingErrors{};
  Modes m_modes;
  ossia::hash_map<const QObject*, Modes> m_uiModes;

  void setControlValue(QObject* obj, ossia::value value);
};

//! A process by its name or its uuid, as scripts give them. Null if there is none.
Process::ProcessModelFactory*
findProcess(const score::DocumentContext& ctx, const QString& name);
//! An effect sequencer or a note rack: what is in them plays from a lane or a pad.
bool holdsLanesOrPads(const QObject* obj);
//! In a new lane or a new pad at the end. Null if there is no room, or no
//! such process.
Process::ProcessModel* createInLaneOrPad(
    Scenario::Command::Macro& m, const QObject& host,
    const Process::ProcessModelFactory& factory, const QString& data,
    const score::DocumentContext& ctx);
//! [{address, value}], as Editor.messages
QVariantList messagesToJs(const State::MessageList& messages);
//! What does not parse is left out
State::MessageList messagesFromJs(const QVariantList& messages);
//! The place of the first entry that messagesFromJs leaves out, or -1
int firstNotMessage(const QVariantList& messages);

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

template <typename T>
T* EditJsContext::require(QObject* obj, const char* function, const char* what) const
{
  if(auto t = qobject_cast<T*>(obj))
    return t;
  raise(QStringLiteral("Editor.%1: expected %2, got %3")
            .arg(QLatin1String(function), QLatin1String(what), describeObject(obj)));
  return nullptr;
}
}

W_REGISTER_ARGTYPE(QVector<QVariantList>)
W_REGISTER_ARGTYPE(QList<QObject*>)
W_REGISTER_ARGTYPE(JS::GlobalDeviceEnumerator*)
