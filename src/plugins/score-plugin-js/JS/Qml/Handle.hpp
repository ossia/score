#pragma once
#include <score/model/path/ObjectPath.hpp>

#include <core/document/Document.hpp>

#include <QObject>
#include <QPointer>
#include <QVariant>

#include <score_plugin_js_export.h>

#include <verdigris>

namespace Process
{
class ProcessModel;
class Port;
}
namespace score
{
class ModelMetadata;
}
namespace JS
{
/**
 * @brief What happens to a document that its undo stack does not tell.
 *
 * Handles, observations and object lists follow the undo stack. Edits applied
 * and taken back without ever being one of its commands (a macro rolled back)
 * are announced here instead.
 */
class SCORE_PLUGIN_JS_EXPORT DocumentEdits final : public QObject
{
  W_OBJECT(DocumentEdits)
public:
  static DocumentEdits& instance();

  //! Numbers the Editor functions that edit a document.
  int64_t begin() noexcept { return m_count++; }
  int64_t count() const noexcept { return m_count; }

  //! An Editor function has edited `doc`. Its command may not be on the undo
  //! stack yet.
  void edited(score::Document* doc) E_SIGNAL(SCORE_PLUGIN_JS_EXPORT, edited, doc)
  //! Edits of `doc` were undone outside of its undo stack: those numbered from
  //! `since`.
  void rolledBack(score::Document* doc, int64_t since)
      E_SIGNAL(SCORE_PLUGIN_JS_EXPORT, rolledBack, doc, since)
  //! C++ called a script, which threw.
  void scriptFailed(QObject* engine)
      E_SIGNAL(SCORE_PLUGIN_JS_EXPORT, scriptFailed, engine)
  //! `doc` is about to go away; its undo stack is still there.
  void closing(score::Document* doc) E_SIGNAL(SCORE_PLUGIN_JS_EXPORT, closing, doc)

private:
  int64_t m_count{};
};

score::ModelMetadata* metadataOf(const QObject* obj) noexcept;

/**
 * @brief A reference to a document object that survives undo and redo.
 *
 * A handle stores where the object is (its ObjectPath in the document, and
 * for a port the name it has in its process) rather than the object itself,
 * and finds it again on every use. An object deleted by an undo and created
 * again by the redo is the same handle; a process whose ports were rebuilt by
 * a preset still answers handle.inlet("Gain").
 *
 * Every Editor function that takes an object takes a handle as well.
 *
 * Properties are read from the document when asked. They notify `changed`
 * after every edit, undo and redo of the document, so QML bindings on them are
 * re-evaluated then; what changes while playing (values, positions) is only
 * told by Editor.observe().
 *
 * Times are in milliseconds. A maximum duration that is infinite is -1.
 */
class SCORE_PLUGIN_JS_EXPORT Handle : public QObject
{
  W_OBJECT(Handle)
public:
  enum class Kind : int8_t
  {
    Object,
    Inlet,
    Outlet
  };

  //! A port is named by `portName` and, among the ports of its process that
  //! share this name, by `portOccurrence` (0 for the first); without a name,
  //! by `portIndex`.
  Handle(
      score::Document& doc, ObjectPath path, Kind kind = Kind::Object,
      QString portName = {}, int portIndex = -1, int portOccurrence = 0);
  ~Handle() override;

  //! A handle to an object of a document, owned by the script that receives it.
  //! Null when the object does not belong to a document.
  static Handle* make(QObject* obj);
  //! A handle to the port of the process at `process`, found by its name.
  static Handle* makePort(
      const Handle& process, Kind kind, QString name, int index, int occurrence = 0);

  //! After every edit, undo and redo of the document.
  void changed() E_SIGNAL(SCORE_PLUGIN_JS_EXPORT, changed)

  //! The object, or null when nothing is at that place any more.
  QObject* resolve() const noexcept;
  //! The port part of path(), and what it reads back to.
  struct PortRef
  {
    Kind kind{Kind::Object};
    QString name;
    int index{-1};
    int occurrence{};
  };
  static QString portSuffix(const PortRef& port);
  //! Takes the port part off `path`, if it has one.
  static PortRef takePortSuffix(QString& path);
  score::Document* document() const noexcept { return m_doc; }
  Kind kind() const noexcept { return m_kind; }

  //! Path as Editor.path() and Editor.findByPath() spell it, the port
  //! included: ".../inlet:Gain", ".../inlet:Gain#1" for the second inlet
  //! called Gain, ".../outlet#2" for an outlet without a name. Characters of
  //! a port name that mean something in a path ("/", "#", "%") are
  //! percent-encoded. Editor.handle() reads it back.
  QString path() const;
  W_PROPERTY(QString, path READ path CONSTANT)

  bool alive() const noexcept;
  W_PROPERTY(bool, alive READ alive NOTIFY changed)

  QObject* object() const noexcept;
  W_PROPERTY(QObject*, object READ object NOTIFY changed)

  //! "Interval", "State", "Event", "Sync", "Scenario", "Process", "Inlet",
  //! "Outlet", "Cable", "Comment", "Track", "Clip" (of a track), "Launcher",
  //! "LauncherClip", or the class name of anything else.
  QString type() const;
  W_PROPERTY(QString, type READ type NOTIFY changed)

  //! The name of the kind of process ("Automation (float)", "Javascript"...).
  QString processType() const;
  W_PROPERTY(QString, processType READ processType NOTIFY changed)

  int id() const;
  W_PROPERTY(int, id READ id NOTIFY changed)

  QString name() const;
  W_PROPERTY(QString, name READ name NOTIFY changed)
  QString label() const;
  W_PROPERTY(QString, label READ label NOTIFY changed)
  QString comment() const;
  W_PROPERTY(QString, comment READ comment NOTIFY changed)

  QVariantMap tags() const;
  W_PROPERTY(QVariantMap, tags READ tags NOTIFY changed)
  QVariant tag(const QString& key) const;
  W_INVOKABLE(tag)

  QObject* parentHandle() const;
  W_PROPERTY(QObject*, parent READ parentHandle NOTIFY changed)

  //! The process a port belongs to; a process gives itself.
  QObject* process() const;
  W_PROPERTY(QObject*, process READ process NOTIFY changed)

  //! The closest interval: an interval gives itself.
  QObject* interval() const;
  W_PROPERTY(QObject*, interval READ interval NOTIFY changed)

  //! Processes hosted by an interval or a state.
  QVariantList processes() const;
  W_PROPERTY(QVariantList, processes READ processes NOTIFY changed)

  //! The model elements directly under this one: processes of an interval,
  //! intervals, states, events and syncs of a scenario, nodes of a nodal.
  QVariantList childHandles() const;
  W_PROPERTY(QVariantList, children READ childHandles NOTIFY changed)

  QVariantList inlets() const;
  W_PROPERTY(QVariantList, inlets READ inlets NOTIFY changed)
  //! A process's outlets, or an interval's audio outlet: what it plays.
  QVariantList outlets() const;
  W_PROPERTY(QVariantList, outlets READ outlets NOTIFY changed)

  //! A port of this process by name (or by index), null if there is none now.
  //! The handle follows the name: it keeps working after the ports are rebuilt.
  //! Of several ports sharing a name this gives the first; inlets / outlets
  //! give each its own handle.
  QObject* inlet(const QString& name) const;
  W_INVOKABLE(inlet, (const QString&))
  QObject* inlet(int index) const;
  W_INVOKABLE(inlet, (int))
  QObject* outlet(const QString& name) const;
  W_INVOKABLE(outlet, (const QString&))
  QObject* outlet(int index) const;
  W_INVOKABLE(outlet, (int))
  //! Inlets first.
  QObject* port(const QString& name) const;
  W_INVOKABLE(port)

  //! The value of a control port, undefined for anything else.
  QVariant value() const;
  W_PROPERTY(QVariant, value READ value NOTIFY changed)

  //! Cables attached to a port.
  QVariantList cables() const;
  W_PROPERTY(QVariantList, cables READ cables NOTIFY changed)

  //! Ends of a cable.
  QObject* source() const;
  W_PROPERTY(QObject*, source READ source NOTIFY changed)
  QObject* sink() const;
  W_PROPERTY(QObject*, sink READ sink NOTIFY changed)

  //! The scenario graph around this object. Null, or empty, when it does
  //! not apply: an interval has start and end states, events and syncs; a
  //! state has the intervals before and after it, its event and its sync; an
  //! event has its states and its sync; a sync has its events.
  QObject* startState() const;
  W_PROPERTY(QObject*, startState READ startState NOTIFY changed)
  QObject* endState() const;
  W_PROPERTY(QObject*, endState READ endState NOTIFY changed)
  QObject* startEvent() const;
  W_PROPERTY(QObject*, startEvent READ startEvent NOTIFY changed)
  QObject* endEvent() const;
  W_PROPERTY(QObject*, endEvent READ endEvent NOTIFY changed)
  QObject* startSync() const;
  W_PROPERTY(QObject*, startSync READ startSync NOTIFY changed)
  QObject* endSync() const;
  W_PROPERTY(QObject*, endSync READ endSync NOTIFY changed)
  QObject* previousInterval() const;
  W_PROPERTY(QObject*, previousInterval READ previousInterval NOTIFY changed)
  QObject* nextInterval() const;
  W_PROPERTY(QObject*, nextInterval READ nextInterval NOTIFY changed)
  QObject* event() const;
  W_PROPERTY(QObject*, event READ event NOTIFY changed)
  QObject* sync() const;
  W_PROPERTY(QObject*, sync READ sync NOTIFY changed)
  QVariantList events() const;
  W_PROPERTY(QVariantList, events READ events NOTIFY changed)
  QVariantList states() const;
  W_PROPERTY(QVariantList, states READ states NOTIFY changed)
  //! The intervals that start from / end on a state, an event or a sync.
  QVariantList nextIntervals() const;
  W_PROPERTY(QVariantList, nextIntervals READ nextIntervals NOTIFY changed)
  QVariantList previousIntervals() const;
  W_PROPERTY(QVariantList, previousIntervals READ previousIntervals NOTIFY changed)

  //! All the intervals and syncs of a scenario.
  QVariantList intervals() const;
  W_PROPERTY(QVariantList, intervals READ intervals NOTIFY changed)
  QVariantList syncs() const;
  W_PROPERTY(QVariantList, syncs READ syncs NOTIFY changed)

  //! A jump: an interval going to a sync that is not after its start.
  bool graphal() const;
  W_PROPERTY(bool, graphal READ graphal NOTIFY changed)
  //! A sync the scenario starts from.
  bool startPoint() const;
  W_PROPERTY(bool, startPoint READ startPoint NOTIFY changed)
  //! A sync that waits for a trigger.
  bool trigger() const;
  W_PROPERTY(bool, trigger READ trigger NOTIFY changed)
  //! A sync that keeps a trigger received before it waits for one.
  bool triggerLatched() const;
  W_PROPERTY(bool, triggerLatched READ triggerLatched NOTIFY changed)

  //! In milliseconds. The date of an interval is that of its start sync;
  //! states and events have the date of their sync.
  double date() const;
  W_PROPERTY(double, date READ date NOTIFY changed)
  double duration() const;
  W_PROPERTY(double, duration READ duration NOTIFY changed)
  double minDuration() const;
  W_PROPERTY(double, minDuration READ minDuration NOTIFY changed)
  double maxDuration() const;
  W_PROPERTY(double, maxDuration READ maxDuration NOTIFY changed)
  //! How long a process's content plays: a sound file at its tempo, a video
  //! file as long as it is, a MIDI clip, an automation's curve. For an
  //! interval, its longest process's. 0 when there is none.
  double contentDuration() const;
  W_PROPERTY(double, contentDuration READ contentDuration NOTIFY changed)

  //! Whether both name the same place of the same document, whether or not
  //! something is there now.
  bool samePlace(const Handle& other) const noexcept;

  //! Whether both refer to the same place. Accepts a handle or an object.
  bool equals(QObject* other) const;
  W_INVOKABLE(equals)

  QString toString() const;
  W_INVOKABLE(toString)

private:
  QObject* resolveObject() const noexcept;
  Process::Port* resolvePort(QObject& owner) const noexcept;
  void watch(QObject* obj) const;
  PortRef portRef() const;
  void onStackChanged();
  void onEdited();
  void onRolledBack(int64_t since);

  QPointer<score::Document> m_doc;
  ObjectPath m_path;
  QString m_portName;
  int m_portIndex{-1};
  int m_portOccurrence{};
  Kind m_kind{};

  //! A port that the user has added can get another name: the one that was
  //! found, and the name that it had last.
  mutable QPointer<Process::Port> m_userPort;
  mutable QString m_lastName;
  mutable int m_lastOccurrence{};

  //! The object at m_path: for a port, what the port belongs to.
  mutable QPointer<QObject> m_cache;

  //! A handle follows its object across the undo and redo of the
  //! command that removed it, and only then: another object made at the same
  //! place later is not it. A command that removes an object and puts it back
  //! at the same place in one step (the undo of a resize reloads the
  //! processes of the box) leaves it the same object. A port handle follows the
  //! object it is a port of, whose ports may be rebuilt meanwhile.
  enum class Life : uint8_t
  {
    Alive,
    Dying, //!< destroyed, what did it not finished or not on the stack yet
    Dead,  //!< revived when m_killer is undone (or redone if it was an undo)
    Gone   //!< m_killer left the history: it will not come back
  };
  mutable Life m_life{Life::Alive};
  //! While dying: what removed it is over and did not put it back, so an
  //! object now at its place is another one.
  bool m_replaced{};
  bool m_killedForward{};
  int m_sizeAtDeath{};
  int64_t m_editAtDeath{};
  const void* m_killer{};
  mutable QMetaObject::Connection m_watch;
};
}

W_REGISTER_ARGTYPE(JS::Handle*)
