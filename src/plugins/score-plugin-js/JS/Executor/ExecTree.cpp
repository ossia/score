#include "ExecTree.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/ExecutionContext.hpp>

#include <Scenario/Execution/ProcessHostExecution.hpp>

#include <ossia/dataflow/port.hpp>
#include <ossia/dataflow/value_port.hpp>
#include <ossia/detail/flicks.hpp>
#include <ossia/detail/thread.hpp>
#include <ossia/editor/scenario/scenario.hpp>
#include <ossia/editor/scenario/time_interval.hpp>
#include <ossia/editor/scenario/time_sync.hpp>
#include <ossia/math/safe_math.hpp>

#include <JS/Qml/ParseDuration.hpp>
#include <JS/Qml/ParseQuantization.hpp>
#include <JS/Qml/VariantToJs.hpp>

#include <QJSEngine>
#include <QJSValueIterator>

#include <wobjectimpl.h>

#include <cmath>
#include <optional>

W_OBJECT_IMPL(JS::ExecObject)

namespace JS
{
namespace
{
double toMs(ossia::time_value t) noexcept
{
  return t.infinite() ? -1. : double(t.impl) / ossia::flicks_per_millisecond<double>;
}

//! How many ticks a scenario keeps its events: long enough for the tree that
//! lists an interval made while playing to reach the scripts.
constexpr uint64_t eventRetention = 64;

QString eventKind(ossia::scenario_execution_event::kind_t k)
{
  switch(k)
  {
    case ossia::scenario_execution_event::started:
      return QStringLiteral("started");
    case ossia::scenario_execution_event::looped:
      return QStringLiteral("looped");
    case ossia::scenario_execution_event::ended:
      return QStringLiteral("ended");
    case ossia::scenario_execution_event::stopped:
      return QStringLiteral("stopped");
  }
  return {};
}

bool has(const QJSValue& options, const char* key)
{
  if(!options.isObject())
    return false;
  const auto v = options.property(QLatin1String(key));
  return !v.isUndefined() && !v.isNull();
}

//! A name, an id, or one of the objects a script got from the tree.
bool matches(const ExecTreeNode& n, const QJSValue& v)
{
  if(v.isNumber())
    return n.id == v.toInt();
  if(auto obj = qobject_cast<ExecObject*>(v.toQObject()))
    return obj->path() == n.key;
  return n.name == v.toString();
}

const ExecTreePort* findPort(const std::vector<ExecTreePort>& ports, const QJSValue& v)
{
  if(v.isNumber())
  {
    const int i = v.toInt();
    return i >= 0 && i < int(ports.size()) ? &ports[i] : nullptr;
  }
  const auto name = v.toString();
  for(auto& p : ports)
    if(p.name == name)
      return &p;
  return nullptr;
}

//! A port named by a script: an index or a name, which is an inlet if there is
//! such an inlet and an outlet otherwise; or `{inlet: ...}` / `{outlet: ...}`,
//! as the entries of `inlets` and `outlets` are, for one side only.
struct PortRef
{
  const ExecTreePort* port{};
  bool outlet{};
};
PortRef findPort(const ExecTreeNode& n, const QJSValue& v)
{
  if(v.isObject() && !v.isQObject())
  {
    if(has(v, "outlet"))
      return {findPort(n.outlets, v.property(QStringLiteral("outlet"))), true};
    if(has(v, "inlet"))
      return {findPort(n.inlets, v.property(QStringLiteral("inlet"))), false};
    return {};
  }
  if(auto p = findPort(n.inlets, v))
    return {p, false};
  return {findPort(n.outlets, v), true};
}

QString portName(const QJSValue& v)
{
  if(v.isObject() && !v.isQObject())
    for(auto side : {"outlet", "inlet"})
      if(has(v, side))
        return v.property(QLatin1String(side)).toString();
  return v.toString();
}
}

ExecTreeView::ExecTreeView(
    QJSEngine& engine, QString selfKey,
    std::weak_ptr<Execution::EditionCommandQueue> edition, QObject* parent)
    : QObject{parent}
    , m_engine{engine}
    , m_selfKey{std::move(selfKey)}
    , m_edition{std::move(edition)}
    // Made where the script is loaded, on the thread it runs on: Self works
    // in loadState and in what runs before the first tick too.
    , m_executionThread{std::this_thread::get_id()}
{
}

ExecTreeView::~ExecTreeView() = default;

std::shared_ptr<const ExecTree>
ExecTreeView::update(std::shared_ptr<const ExecTree> tree)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
  std::swap(m_tree, tree);
  // From the moment a script can read them: what starts with a scenario is
  // among its events.
  if(m_tree && !std::exchange(m_tree->recording, true))
    for(int index : m_tree->scenarios)
      if(auto& sc = m_tree->nodes[index].scenario; sc && !sc->records_events())
        sc->set_record_events(true, eventRetention);
  return tree;
}

void ExecTreeView::beginTick()
{
  m_executionThread = std::this_thread::get_id();
  for(auto& [key, m] : m_marks)
    m.from = m.to;
}

ExecObject* ExecTreeView::self()
{
  return object(m_selfKey);
}

ExecObject* ExecTreeView::object(const QString& key)
{
  if(auto it = m_objects.find(key); it != m_objects.end())
    return it->second;
  auto obj = new ExecObject{*this, key};
  QJSEngine::setObjectOwnership(obj, QJSEngine::CppOwnership);
  m_objects.emplace(key, obj);
  return obj;
}

QJSValue ExecTreeView::events(const ExecTreeNode& n)
{
  auto res = m_engine.newArray();
  if(!n.scenario)
    return res;
  auto& sc = *n.scenario;
  if(!sc.records_events())
    sc.set_record_events(true, eventRetention);
  const auto& evs = sc.execution_events();

  auto it = m_marks.find(n.key);
  if(it != m_marks.end() && it->second.scenario != &sc)
  {
    m_marks.erase(it);
    it = m_marks.end();
  }
  if(it == m_marks.end())
  {
    // Read for the first time: what happened in this tick only.
    EventMark m;
    m.scenario = &sc;
    for(auto& ev : evs)
      if(ev.tick < sc.event_tick())
        m.from = std::max(m.from, ev.seq);
    m.to = m.from;
    it = m_marks.emplace(n.key, m).first;
  }

  auto& mark = it->second;
  quint32 i = 0;
  for(const auto& ev : evs)
  {
    if(ev.seq <= mark.from)
      continue;
    const ExecTreeNode* itv{};
    for(int c : n.children)
      if(auto child = node(c); child && child->interval.get() == ev.interval)
        itv = child;
    // An interval of the scenario that the tree does not list was just made:
    // its events and those after them are given once the tree that lists it
    // is there. One that left the scenario has nothing to give.
    if(!itv && ev.interval && sc.owns(*ev.interval))
      break;
    mark.to = std::max(mark.to, ev.seq);
    if(!itv)
      continue;
    auto o = m_engine.newObject();
    o.setProperty(QStringLiteral("interval"), itv->name);
    o.setProperty(QStringLiteral("id"), itv->id);
    o.setProperty(QStringLiteral("object"), m_engine.newQObject(object(itv->key)));
    o.setProperty(QStringLiteral("kind"), eventKind(ev.kind));
    o.setProperty(QStringLiteral("into"), toMs(ev.into));
    o.setProperty(QStringLiteral("runs"), double(ev.runs));
    res.setProperty(i++, o);
  }
  return res;
}

ExecObject::ExecObject(ExecTreeView& view, QString key)
    : QObject{&view}
    , m_view{view}
    , m_key{std::move(key)}
{
}

ExecObject::~ExecObject() = default;

const ExecTreeNode* ExecObject::node() const noexcept
{
  // Handed to a UI or the console, it would read the execution from another
  // thread: there it reads as nothing.
  if(!m_view.onExecutionThread())
    return nullptr;
  return m_view.find(m_key);
}

void ExecObject::throwError(const QString& msg) const
{
  // The execution's engine only takes exceptions from its own thread.
  if(m_view.onExecutionThread())
    m_view.engine().throwError(msg);
  else
    qWarning().noquote() << msg;
}

const ExecTreeNode* ExecObject::require(const char* what) const
{
  if(!m_view.onExecutionThread())
  {
    throwError(QStringLiteral("%1: objects from Self only act in the execution script")
                   .arg(QLatin1String(what)));
    return nullptr;
  }
  auto n = node();
  if(!n)
  {
    if(!m_view.hasTree())
      throwError(QStringLiteral("%1: the document reaches Self at the first tick; "
                                "act from tick, start or later")
                     .arg(QLatin1String(what)));
    else
      throwError(
          QStringLiteral("%1: %2 no longer exists").arg(QLatin1String(what), m_key));
  }
  return n;
}

bool ExecObject::exists() const noexcept
{
  auto n = node();
  if(!n)
    return false;
  // An interval removed by an edit is out of its scenario before the tree
  // that no longer lists it arrives.
  if(n->cls == ExecTreeNode::Interval && n->interval)
    if(auto sc = scenarioOf(*n); sc && sc->scenario)
      return sc->scenario->owns(*n->interval);
  return true;
}

QString ExecObject::kind() const noexcept
{
  auto n = node();
  return n ? n->kind : QString{};
}

QString ExecObject::name() const noexcept
{
  auto n = node();
  return n ? n->name : QString{};
}

int ExecObject::id() const noexcept
{
  auto n = node();
  return n ? n->id : -1;
}

QJSValue ExecObject::tags() const
{
  auto n = node();
  return n ? variantToJs(m_view.engine(), QVariant{n->tags}) : QJSValue{};
}

QString ExecObject::path() const noexcept
{
  return m_key;
}

QObject* ExecObject::parentObject() const
{
  auto n = node();
  if(!n)
    return nullptr;
  auto p = m_view.node(n->parent);
  return p ? m_view.object(p->key) : nullptr;
}

QVariantList ExecObject::collect(int cls) const
{
  QVariantList res;
  auto n = node();
  if(!n)
    return res;
  for(int c : n->children)
    if(auto child = m_view.node(c); child && (cls < 0 || child->cls == cls))
      res.push_back(QVariant::fromValue((QObject*)m_view.object(child->key)));
  return res;
}

QVariantList ExecObject::childObjects() const
{
  return collect(-1);
}

QVariantList ExecObject::processes() const
{
  return collect(ExecTreeNode::Process);
}

QVariantList ExecObject::intervals() const
{
  return collect(ExecTreeNode::Interval);
}

QObject* ExecObject::child(QJSValue v) const
{
  auto n = node();
  if(!n)
    return nullptr;
  // The first match: names can repeat, and ids are only unique among objects
  // of one class (a scenario's intervals and states share them, intervals
  // come first).
  for(int c : n->children)
    if(auto child = m_view.node(c); child && matches(*child, v))
      return m_view.object(child->key);
  return nullptr;
}

const ExecTreeNode* ExecObject::scenarioOf(const ExecTreeNode& itv) const noexcept
{
  auto p = m_view.node(itv.parent);
  return p && p->scenario ? p : nullptr;
}

const ExecTreeNode* ExecObject::hostOf(const ExecTreeNode& proc) const noexcept
{
  auto p = m_view.node(proc.parent);
  return p && p->hosted ? p : nullptr;
}

void ExecObject::startHosted(const ExecTreeNode& proc) const noexcept
{
  auto host = hostOf(proc);
  if(!host || !proc.process)
    return;
  // From the outermost host inwards: a host that does not play ticks nothing.
  startHosted(*host);
  host->hosted->start_child(*proc.process);
}

const ExecTreeNode*
ExecObject::intervalOf(const ExecTreeNode& sc, const QJSValue& v) const
{
  for(int c : sc.children)
    if(auto child = m_view.node(c);
       child && child->cls == ExecTreeNode::Interval && matches(*child, v))
      return child;
  return nullptr;
}

bool ExecObject::running() const noexcept
{
  auto n = node();
  if(!n)
    return false;
  switch(n->cls)
  {
    case ExecTreeNode::Interval:
      return n->interval && n->interval->running();
    case ExecTreeNode::State:
      return false;
    case ExecTreeNode::Process:
      if(auto h = hostOf(*n); h && n->process)
        return h->hosted->child_running(*n->process);
      if(auto p = m_view.node(n->parent))
        return p->interval && p->interval->running();
      return false;
  }
  return false;
}

double ExecObject::position() const noexcept
{
  auto n = node();
  if(!n)
    return 0.;
  if(n->interval)
    return toMs(n->interval->get_date());
  if(n->cls == ExecTreeNode::Process)
  {
    if(auto h = hostOf(*n); h && n->process)
      return toMs(h->hosted->child_date(*n->process));
    if(auto p = m_view.node(n->parent); p && p->interval)
      return toMs(p->interval->get_date());
  }
  return 0.;
}

QJSValue ExecObject::duration() const
{
  auto n = node();
  if(!n || !n->interval)
    return {};
  return toMs(n->interval->get_nominal_duration());
}

double ExecObject::contentDuration() const noexcept
{
  auto n = node();
  return n ? n->contentDuration : 0.;
}

double ExecObject::speed() const noexcept
{
  auto n = node();
  return n && n->interval ? n->interval->get_internal_speed() : 1.;
}

double ExecObject::quantization() const noexcept
{
  auto n = node();
  return n ? n->quantization : 0.;
}

double ExecObject::runs() const noexcept
{
  auto n = node();
  return n && n->interval ? double(n->interval->runs()) : 0.;
}

bool ExecObject::startPending() const noexcept
{
  auto n = node();
  if(!n)
    return false;
  if(n->cls == ExecTreeNode::Process && n->process)
  {
    auto h = hostOf(*n);
    return h && h->hosted->child_start_pending(*n->process);
  }
  if(!n->interval)
    return false;
  auto sc = scenarioOf(*n);
  return sc && sc->scenario->start_pending(*n->interval);
}

bool ExecObject::stopPending() const noexcept
{
  auto n = node();
  if(!n || !n->interval)
    return false;
  auto sc = scenarioOf(*n);
  return sc && sc->scenario->stop_pending(*n->interval);
}

static QJSValue
portList(QJSEngine& engine, const std::vector<ExecTreePort>& ports, const char* side)
{
  auto res = engine.newArray();
  quint32 i = 0;
  for(auto& p : ports)
  {
    auto o = engine.newObject();
    o.setProperty(QStringLiteral("name"), p.name);
    o.setProperty(QStringLiteral("type"), p.type);
    o.setProperty(QStringLiteral("control"), p.control);
    // Which port it is, whatever its name: the entry itself names it in get
    // and set.
    o.setProperty(QLatin1String(side), i);
    res.setProperty(i++, o);
  }
  return res;
}

QJSValue ExecObject::inlets() const
{
  if(!m_view.onExecutionThread())
    return {};
  auto n = node();
  return n ? portList(m_view.engine(), n->inlets, "inlet") : m_view.engine().newArray();
}

QJSValue ExecObject::outlets() const
{
  if(!m_view.onExecutionThread())
    return {};
  auto n = node();
  return n ? portList(m_view.engine(), n->outlets, "outlet") : m_view.engine().newArray();
}

namespace
{
//! What is wrong with the options of a call, or nothing: they are an object
//! holding only `keys`.
QString checkOptions(const QJSValue& options, std::initializer_list<const char*> keys)
{
  if(options.isUndefined() || options.isNull())
    return {};
  QStringList names;
  for(auto k : keys)
    names.push_back(QLatin1String(k));
  if(!options.isObject() || options.isQObject() || options.isArray()
     || options.isCallable())
    return QStringLiteral("the options are an object with %1")
        .arg(names.join(QStringLiteral(", ")));
  QJSValueIterator it{options};
  while(it.next())
    if(!names.contains(it.name()))
      return QStringLiteral("unknown option %1; the options are %2")
          .arg(it.name(), names.join(QStringLiteral(", ")));
  return {};
}

//! A time: a number of ms, or a duration with its unit ("2s", "500ms",
//! "1:30"). Nothing for what is not one, is negative or is not finite.
std::optional<ossia::time_value> timeOption(const QJSValue& v)
{
  if(v.isNumber())
  {
    const double flicks = v.toNumber() * ossia::flicks_per_millisecond<double>;
    // llround is undefined past the int64 range.
    if(!ossia::safe_isfinite(flicks) || flicks < 0. || flicks >= 0x1p62)
      return std::nullopt;
    return ossia::time_value{int64_t(std::llround(flicks))};
  }
  if(v.isString())
  {
    // A bare number in a string would be flicks for the parser and ms for the
    // reader: neither.
    const auto text = v.toString();
    bool number{};
    text.toDouble(&number);
    if(number)
      return std::nullopt;
    if(auto t = JS::parseDuration(text); t && t->impl < (int64_t(1) << 62))
      return ossia::time_value{t->impl};
  }
  return std::nullopt;
}

QString timeError(const char* what, const char* key)
{
  return QStringLiteral(
             "%1: %2 is a time in ms, 0 or more, or a duration such as \"2s\"")
      .arg(QLatin1String(what), QLatin1String(key));
}

//! A quantization rate, or nothing for what parseQuantization would turn
//! into something else than what was written.
std::optional<double> quantizeOption(const QJSValue& v)
{
  if(v.isNumber() || v.isString())
  {
    bool number = v.isNumber();
    const double d = number ? v.toNumber() : v.toString().toDouble(&number);
    if(number && (!ossia::safe_isfinite(d) || d < 0.))
      return std::nullopt;
  }
  if(const double q = parseQuantization(v, -2.); q > -1.)
    return q;
  return std::nullopt;
}

QString quantizeError(const char* what)
{
  return QStringLiteral(
             "%1: quantize is \"now\", \"bar\", \"N bars\", \"1/4\" or a number, 0 or more")
      .arg(QLatin1String(what));
}
}

void ExecObject::startInterval(const ExecTreeNode& itv, const QJSValue& options) const
{
  auto sc = scenarioOf(itv);
  if(itv.root)
    return throwError(QStringLiteral(
        "start: the root interval starts with the document; use Score.play()"));
  if(!sc || !itv.interval)
    return throwError(
        QStringLiteral("start: %1 is not in a scenario, it runs with its parent")
            .arg(itv.name));
  // Removed by an edit the tree does not show yet.
  if(!sc->scenario || !sc->scenario->owns(*itv.interval))
    return throwError(QStringLiteral("start: %1 no longer exists").arg(itv.name));

  // Everything is read before anything starts: a launch that throws leaves
  // the scenario as it was.
  if(auto e
     = checkOptions(options, {"quantize", "at", "after", "fadeIn", "from", "legatoFrom"});
     !e.isEmpty())
    return throwError(QStringLiteral("start: ") + e);
  const bool hasAfter = has(options, "after"), hasAt = has(options, "at"),
             hasQuantize = has(options, "quantize"),
             hasLegato = has(options, "legatoFrom"), hasFrom = has(options, "from");
  if(hasAfter && (hasAt || hasQuantize || hasLegato))
    return throwError(QStringLiteral(
        "start: after says when the interval starts and where from; it does not go "
        "with at, quantize or legatoFrom"));
  if(hasAt && hasQuantize)
    return throwError(
        QStringLiteral("start: at and quantize both say when the interval starts; give one"));
  if(hasFrom && hasLegato)
    return throwError(QStringLiteral(
        "start: from and legatoFrom both say where the interval starts from; give one"));

  ossia::time_value from{}, at{}, fade{};
  if(hasFrom)
  {
    if(auto t = timeOption(options.property(QStringLiteral("from"))))
      from = *t;
    else
      return throwError(timeError("start", "from"));
  }
  if(hasAt)
  {
    if(auto t = timeOption(options.property(QStringLiteral("at"))))
      at = *t;
    else
      return throwError(timeError("start", "at"));
  }
  if(has(options, "fadeIn"))
  {
    if(auto t = timeOption(options.property(QStringLiteral("fadeIn"))))
      fade = *t;
    else
      return throwError(timeError("start", "fadeIn"));
  }
  double q = itv.quantization;
  if(hasQuantize)
  {
    if(auto rate = quantizeOption(options.property(QStringLiteral("quantize"))))
      q = *rate;
    else
      return throwError(quantizeError("start"));
  }
  // Resolved by the scenario where the launch happens, not here.
  const auto other = [&](const char* key, const char* role) -> ossia::time_interval* {
    const auto v = options.property(QLatin1String(key));
    if(auto n = intervalOf(*sc, v); n && n->interval)
      return n->interval.get();
    throwError(QStringLiteral("start: no interval %1 to start %2 in %3")
                   .arg(v.toString(), QLatin1String(role), sc->name));
    return nullptr;
  };
  ossia::time_interval* legato{};
  if(hasLegato && !(legato = other("legatoFrom", "legato from")))
    return;
  ossia::time_interval* after{};
  if(hasAfter && !(after = other("after", "after")))
    return;

  // A hosted scenario that does not run yet starts first.
  startHosted(*sc);

  auto& o = *itv.interval;
  if(after)
    sc->scenario->request_start_interval_after(o, *after, from);
  else if(hasAt)
    sc->scenario->request_start_interval_at(o, at, from, legato);
  else
    sc->scenario->request_start_interval(o, q, from, legato);
  if(fade.impl > 0)
    sc->scenario->set_request_fade(o, fade);
}

void ExecObject::stopInterval(const ExecTreeNode& itv, const QJSValue& options) const
{
  auto sc = scenarioOf(itv);
  if(itv.root)
    return throwError(QStringLiteral(
        "stop: the root interval stops with the document; use Score.stop()"));
  if(!sc || !itv.interval)
    return throwError(
        QStringLiteral("stop: %1 is not in a scenario, it runs with its parent")
            .arg(itv.name));
  if(!sc->scenario || !sc->scenario->owns(*itv.interval))
    return throwError(QStringLiteral("stop: %1 no longer exists").arg(itv.name));

  if(auto e = checkOptions(options, {"quantize", "at", "fadeOut", "mode"}); !e.isEmpty())
    return throwError(QStringLiteral("stop: ") + e);
  const bool hasAt = has(options, "at"), hasQuantize = has(options, "quantize");
  if(hasAt && hasQuantize)
    return throwError(
        QStringLiteral("stop: at and quantize both say when the interval stops; give one"));

  auto mode = ossia::interval_stop_mode::stop;
  if(has(options, "mode"))
  {
    const auto m = options.property(QStringLiteral("mode")).toString();
    if(m == QLatin1String("finish"))
      mode = ossia::interval_stop_mode::finish;
    else if(m == QLatin1String("loopEnd"))
      mode = ossia::interval_stop_mode::loop_end;
    else if(m != QLatin1String("stop"))
      return throwError(
          QStringLiteral("stop: mode is one of \"stop\", \"finish\", \"loopEnd\""));
  }
  ossia::time_value at{}, fade{};
  if(hasAt)
  {
    if(auto t = timeOption(options.property(QStringLiteral("at"))))
      at = *t;
    else
      return throwError(timeError("stop", "at"));
  }
  if(has(options, "fadeOut"))
  {
    if(auto t = timeOption(options.property(QStringLiteral("fadeOut"))))
      fade = *t;
    else
      return throwError(timeError("stop", "fadeOut"));
  }
  double q = itv.quantization;
  if(hasQuantize)
  {
    if(auto rate = quantizeOption(options.property(QStringLiteral("quantize"))))
      q = *rate;
    else
      return throwError(quantizeError("stop"));
  }

  if(hasAt)
    sc->scenario->request_stop_interval_at(*itv.interval, at, mode);
  else
    sc->scenario->request_stop_interval(*itv.interval, q, mode);
  if(fade.impl > 0)
    sc->scenario->set_request_fade(*itv.interval, fade);
}

void ExecObject::start(QJSValue options)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
  auto n = require("start");
  if(!n)
    return;
  switch(n->cls)
  {
    case ExecTreeNode::Interval:
      return startInterval(*n, options);
    case ExecTreeNode::Process:
      if(auto h = hostOf(*n))
      {
        if(!n->process)
          return throwError(QStringLiteral("start: %1 does not execute").arg(n->name));
        if(!options.isUndefined() && !options.isNull())
          return throwError(QStringLiteral(
              "start: a hosted process starts at the next buffer; options are for "
              "intervals"));
        if(!h->hosted->start_child(*n->process))
          return throwError(QStringLiteral("start: %1 no longer exists").arg(n->name));
        return;
      }
      return throwError(QStringLiteral(
                            "start: %1 runs with the interval or state it is in; "
                            "start that instead")
                            .arg(n->name));
    case ExecTreeNode::State:
      return throwError(QStringLiteral("start: a state cannot be started"));
  }
}

void ExecObject::stop(QJSValue a, QJSValue b)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
  auto n = require("stop");
  if(!n)
    return;
  // scenario.stop(interval, options)
  if(n->scenario && (a.isString() || a.isNumber() || a.isQObject()))
  {
    if(auto itv = intervalOf(*n, a))
      return stopInterval(*itv, b);
    return throwError(QStringLiteral("stop: no interval %1 in %2").arg(a.toString(), n->name));
  }
  switch(n->cls)
  {
    case ExecTreeNode::Interval:
      return stopInterval(*n, a);
    case ExecTreeNode::Process:
      if(auto h = hostOf(*n))
      {
        if(!n->process)
          return throwError(QStringLiteral("stop: %1 does not execute").arg(n->name));
        if(!a.isUndefined() && !a.isNull())
          return throwError(QStringLiteral(
              "stop: a hosted process stops at the next buffer; options are for "
              "intervals, as in %1.stop(interval, options)")
                                .arg(n->name));
        if(!h->hosted->stop_child(*n->process))
          return throwError(QStringLiteral("stop: %1 no longer exists").arg(n->name));
        return;
      }
      return throwError(QStringLiteral(
                            "stop: %1 runs with the interval or state it is in; "
                            "stop that instead")
                            .arg(n->name));
    case ExecTreeNode::State:
      return throwError(QStringLiteral("stop: a state cannot be stopped"));
  }
}

void ExecObject::cancel(QJSValue v)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
  auto n = require("cancel");
  if(!n)
    return;
  const ExecTreeNode* itv = n->cls == ExecTreeNode::Interval ? n : nullptr;
  if(n->scenario && !v.isUndefined())
    itv = intervalOf(*n, v);
  if(!itv || !itv->interval)
    return throwError(QStringLiteral("cancel: no interval %1").arg(v.toString()));
  if(auto sc = scenarioOf(*itv))
    sc->scenario->cancel_interval_requests(*itv->interval);
}

void ExecObject::setSpeed(double speed)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
  auto n = require("setSpeed");
  if(!n)
    return;
  if(!n->interval)
    return throwError(QStringLiteral("setSpeed: only intervals have a speed"));
  if(!ossia::safe_isfinite(speed) || speed < 0.)
    return throwError(QStringLiteral("setSpeed: the speed is a number, 0 or more"));
  n->interval->set_speed(speed);
}

void ExecObject::set(QJSValue port, QJSValue value)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
  auto n = require("set");
  if(!n)
    return;
  const auto ref = findPort(*n, port);
  auto p = ref.port;
  if(!p || ref.outlet)
    return throwError(QStringLiteral("set: %1 has no inlet %2").arg(n->name, portName(port)));
  if(!p->control)
    return throwError(QStringLiteral("set: %1 is not a control; cable a value to it instead")
                          .arg(p->name));
  if(p->changesPorts)
    return throwError(
        QStringLiteral("set: %1 changes the ports of %2, which would lose their cables; "
                       "change it in the document instead")
            .arg(p->name, n->name));
  auto v = ossia::qt::value_from_js(*p->value, value);
  *p->value = v;
  if(auto q = m_view.edition().lock())
  {
    ++*p->pendingSets;
    q->enqueue([port = p->model, v = std::move(v), pending = p->pendingSets,
                exec = m_view.execution()] {
      if(auto ctl = qobject_cast<Process::ControlInlet*>(port.data()))
        ctl->setValue(v);
      // After the echo the change above queued, if it made one.
      if(auto e = exec.lock())
        e->enqueue([pending] { --*pending; });
    });
  }
}

QJSValue ExecObject::get(QJSValue port) const
{
  auto n = node();
  if(!n)
    return {};
  auto toJs = [this](const ossia::value& v) {
    return variantToJs(m_view.engine(), v.apply(ossia::qt::ossia_to_qvariant{}));
  };
  const auto ref = findPort(*n, port);
  if(!ref.port)
    return {};
  if(auto p = ref.port; !ref.outlet)
    return p->value ? toJs(*p->value) : QJSValue{};
  if(auto p = ref.port)
  {
    // A control's value comes through the model; a plain outlet is read
    // where its node wrote it.
    if(p->outlet && p->value && !p->control && n->node)
    {
      if(m_view.parallel())
      {
        throwError(QStringLiteral(
            "get: %1 of %2 is written on another thread with the parallel "
            "executor; connect it to an inlet of the script instead")
                       .arg(p->name, n->name));
        return {};
      }
      if(ossia::contains(n->node->root_outputs(), p->outlet))
        if(auto vp = p->outlet->target<ossia::value_port>(); vp && !vp->get_data().empty())
          *p->value = vp->get_data().back().value;
    }
    return p->value ? toJs(*p->value) : QJSValue{};
  }
  return {};
}

void ExecObject::launch(QJSValue interval, QJSValue options)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
  auto n = require("launch");
  if(!n)
    return;
  if(!n->scenario)
    return throwError(QStringLiteral("launch: %1 is not a scenario").arg(n->name));
  if(auto itv = intervalOf(*n, interval))
    return startInterval(*itv, options);
  throwError(QStringLiteral("launch: no interval %1 in %2").arg(interval.toString(), n->name));
}

void ExecObject::trigger(QJSValue sync)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
  auto n = require("trigger");
  if(!n)
    return;
  for(auto& s : n->syncs)
  {
    if(sync.isNumber() ? s.id == sync.toInt() : s.name == sync.toString())
    {
      // A hosted scenario that does not run yet starts first.
      startHosted(*n);
      if(s.sync)
        s.sync->start_trigger_request();
      return;
    }
  }
  throwError(QStringLiteral("trigger: no sync %1 in %2").arg(sync.toString(), n->name));
}

QJSValue ExecObject::events() const
{
  if(!m_view.onExecutionThread())
    return {};
  auto n = node();
  if(!n || !n->scenario)
    return m_view.engine().newArray();
  return m_view.events(*n);
}

QJSValue ExecObject::syncs() const
{
  if(!m_view.onExecutionThread())
    return {};
  auto& engine = m_view.engine();
  auto res = engine.newArray();
  auto n = node();
  if(!n)
    return res;
  quint32 i = 0;
  for(auto& s : n->syncs)
  {
    auto o = engine.newObject();
    o.setProperty(QStringLiteral("id"), s.id);
    o.setProperty(QStringLiteral("name"), s.name);
    o.setProperty(QStringLiteral("trigger"), s.trigger);
    res.setProperty(i++, o);
  }
  return res;
}

QJSValue unavailableSelf(QJSEngine& engine)
{
  return engine.evaluate(QStringLiteral(R"_((function() {
  const refuse = function() {
    throw new Error("Self is not available in scripts with texture ports");
  };
  return new Proxy({}, {
    get: refuse, set: refuse, has: refuse, ownKeys: refuse, deleteProperty: refuse,
    defineProperty: refuse, getOwnPropertyDescriptor: refuse
  });
})())_"));
}

bool holdsExecObject(const QVariant& v)
{
  if(auto obj = v.value<QObject*>())
    return qobject_cast<ExecObject*>(obj);
  if(v.metaType() == QMetaType::fromType<QVariantList>())
  {
    for(const auto& e : v.toList())
      if(holdsExecObject(e))
        return true;
  }
  else if(v.metaType() == QMetaType::fromType<QVariantMap>())
  {
    const auto m = v.toMap();
    for(const auto& e : m)
      if(holdsExecObject(e))
        return true;
  }
  return false;
}
}
