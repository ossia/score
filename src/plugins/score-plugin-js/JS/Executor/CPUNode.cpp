#include "CPUNode.hpp"

#include <JS/Qml/ScriptableNames.hpp>

#include <JS/ConsolePanel.hpp>
#include <JS/ThreadLocalQmlEngine.hpp>
#include <JS/Executor/ExecTree.hpp>
#include <JS/Executor/ExecutionHelpers.hpp>
#include <JS/Qml/ExecutionEditor.hpp>
#include <JS/Qml/Utils.hpp>
#include <JS/JSProcessModel.hpp>

#include <score/serialization/AnySerialization.hpp>
#include <score/serialization/MapSerialization.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/detail/thread.hpp>

#include <ossia-qt/qml_engine_functions.hpp>

#include <QCoreApplication>

#include <cstring>
#include <QDir>
#include <QEventLoop>
#include <QQmlContext>
#include <QQmlEngine>

#include <libremidi/detail/conversion.hpp>
#include <JS/Qml/VariantToJs.hpp>

namespace JS
{

js_node::js_node(
    ossia::execution_state& st,
    std::shared_ptr<const LocalTree::ScriptableSnapshot> names)
    : m_st{st}
    , m_names{std::move(names)}
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  m_not_threadable = true;
}

js_node::~js_node()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  SCORE_ASSERT(!m_engine);
  SCORE_ASSERT(!m_context);
}

void js_node::clear() noexcept
{
  OSSIA_ENSURE_CURRENT_THREAD(ossia::thread_type::Audio);
  m_tickCall.reset();

  // The tree holds the nodes of every script: its last reference must go on
  // the GUI thread, never with the context here.
  auto release = [this](std::shared_ptr<const ExecTree> t) {
    if(!t)
      return;
    if(auto q = m_gc.lock())
      q->enqueue(Execution::gc(std::move(t)));
  };
  if(m_tree)
    release(m_tree->update(nullptr));
  release(std::exchange(m_pendingTree, nullptr));
  m_tree = nullptr;

  // The script and its ports are children of the context.
  m_object = nullptr;
  m_jsInlets.clear();
  m_ctrlInlets.clear();
  m_impulseInlets.clear();
  m_valInlets.clear();
  m_audInlets.clear();
  m_midInlets.clear();
  m_valOutlets.clear();
  m_audOutlets.clear();
  m_midOutlets.clear();
  m_namespaces = QJSValue{};

  delete m_context;
  m_context = nullptr;
  m_execFuncs = nullptr;
  m_engine.reset();
}

void js_node::uiMessage(const QVariant& v)
{
  if(!m_object)
    return;

  const auto& on_ui = this->m_object->uiEvent();
  if(!on_ui.isCallable())
    return;

  ExecutionEditor::Scope roots{&m_pathRoots, &m_forwardEdit};
  on_ui.call({JS::variantToJs(*m_engine, v)});
}

void js_node::stateElementChanged(const QString& k, const ossia::value& v, int origin)
{
  if(!m_object)
    return;

  const auto& on_stateUpdated = this->m_object->stateUpdated();
  if(!on_stateUpdated.isCallable())
    return;

  ExecutionEditor::Scope roots{&m_pathRoots, &m_forwardEdit};
  QJSValue value;
  if(v.valid())
    if(auto res = v.apply(ossia::qt::ossia_to_qvariant{}); res.isValid())
      value = JS::variantToJs(*m_engine, res);
  on_stateUpdated.call(
      {k, value,
       ProcessModel::stateOriginName(origin, ProcessModel::ExecutionOrigin)});
}

void js_node::setupComponent()
{
  OSSIA_ENSURE_CURRENT_THREAD(ossia::thread_type::Audio);
  SCORE_ASSERT(m_object);
  SCORE_ASSERT(m_context);
  m_object->setParent(m_context);
  connectStateCommit(m_object, m_modelContext);

  QObject::connect(m_object, &JS::Script::uiSend,
                   m_uiContext, [this] (const QJSValue& v) {
    if(!m_uiContext)
      return;
    auto vv = v.toVariant();
    if(holdsExecObject(vv))
    {
      m_engine->throwError(QStringLiteral(
          "uiSend: objects from Self only work in the execution script; send their "
          "name or their values instead"));
      return;
    }
    QMetaObject::invokeMethod(qApp, [ctx=m_uiContext, func = m_messageToUi, vv = std::move(vv)] {
      if(!ctx)
        return;

      func(std::move(vv));
    }, Qt::QueuedConnection);
  }, Qt::DirectConnection);

  if(const auto& on_load = m_object->loadState(); on_load.isCallable())
  {
    QVariantMap vm;
    for(auto& [k, v]: this->m_modelState) {
      if(auto res = v.apply(ossia::qt::ossia_to_qvariant{}); res.isValid())
        vm[k] = std::move(res);
    }
    on_load.call({JS::variantToJs(*m_engine, vm)});
  }

  int input_i = 0;
  int output_i = 0;

  for(auto n : m_object->children())
  {
    if(auto imp_in = qobject_cast<Impulse*>(n))
    {
      m_jsInlets.push_back(imp_in);
      auto& inl = m_inlets[input_i++];
      // A bang is not a state: an address mapped here delivers what it
      // received, not its current value on every tick.
      if(auto port = inl->target<ossia::value_port>())
        port->is_event = true;
      m_impulseInlets.push_back({imp_in, inl});
    }
    else if(auto ctrl_in = qobject_cast<ControlInlet*>(n))
    {
      m_jsInlets.push_back(ctrl_in);
      m_ctrlInlets.push_back({ctrl_in, m_inlets[input_i++]});
    }
    else if(auto val_in = qobject_cast<ValueInlet*>(n))
    {
      m_jsInlets.push_back(val_in);
      m_valInlets.push_back({val_in, m_inlets[input_i++]});
    }
    else if(auto aud_in = qobject_cast<AudioInlet*>(n))
    {
      m_jsInlets.push_back(aud_in);
      m_audInlets.push_back({aud_in, m_inlets[input_i++]});
    }
    else if(auto mid_in = qobject_cast<MidiInlet*>(n))
    {
      m_jsInlets.push_back(mid_in);
      m_midInlets.push_back({mid_in, m_inlets[input_i++]});
    }
    else if(auto val_out = qobject_cast<ValueOutlet*>(n))
    {
      m_valOutlets.push_back({val_out, m_outlets[output_i++]});
    }
    else if(auto aud_out = qobject_cast<AudioOutlet*>(n))
    {
      m_audOutlets.push_back({aud_out, m_outlets[output_i++]});
    }
    else if(auto mid_out = qobject_cast<MidiOutlet*>(n))
    {
      m_midOutlets.push_back({mid_out, m_outlets[output_i++]});
    }
  }
}

static const QString& currentNamespacesKey()
{
  static const QString key = QString::fromLatin1(ScriptableNames::current);
  return key;
}

void js_node::removeScript()
{
  OSSIA_ENSURE_CURRENT_THREAD(ossia::thread_type::Audio);
  m_jsInlets.clear();
  m_ctrlInlets.clear();
  m_impulseInlets.clear();
  m_valInlets.clear();
  m_audInlets.clear();
  m_midInlets.clear();
  m_valOutlets.clear();
  m_audOutlets.clear();
  m_midOutlets.clear();

  delete m_object;
  m_object = nullptr;
}

std::shared_ptr<const ExecTree> js_node::setTree(std::shared_ptr<const ExecTree> t)
{
  OSSIA_ENSURE_CURRENT_THREAD(ossia::thread_type::Audio);
  if(m_tree)
    return m_tree->update(std::move(t));
  std::swap(m_pendingTree, t);
  return t;
}

void js_node::holdDate(const char* callback, ossia::time_value date)
{
  // Of the jumps of one kind, the script only needs the last one.
  for(auto& held : m_heldDates)
  {
    if(std::strcmp(held.callback, callback) == 0)
    {
      held.date = date;
      return;
    }
  }
  m_heldDates.push_back({callback, date});
}

void js_node::callDate(const char* callback, ossia::time_value date)
{
  if(!m_object)
    return;
  const QByteArray sig = QByteArray{callback} + "(QVariant)";
  if(m_object->metaObject()->indexOfMethod(sig.constData()) < 0)
    return;
  QMetaObject::invokeMethod(
      m_object, callback, Qt::DirectConnection, Q_ARG(QVariant, double(date.impl)));
}

void js_node::setScript(const QString& rootPath, const QString& val)
{
  OSSIA_ENSURE_CURRENT_THREAD(ossia::thread_type::Audio);
  ExecutionEditor::Scope roots{&m_pathRoots, &m_forwardEdit};
  if(!m_engine)
  {
    m_engine = JS::acquireThreadLocalEngine([] (QQmlEngine& newEngine) {
      ExecutionEditor::markExecutionEngine(newEngine);
      const auto& paths = score::AppContext().settings<Library::Settings::Model>().getIncludePaths();
      for(auto& path : paths) {
        newEngine.addImportPath(path);
      }

      // setContextProperty does not take ownership: parent it to the engine,
      // which is recreated whenever the last node on this thread lets it go.
      auto utils = new JsUtils;
      utils->setParent(&newEngine);
      newEngine.rootContext()->setContextProperty("Util", utils);
    });
  }
  if(!m_context)
  {
    m_context = new QQmlContext{m_engine.get()};
    m_execFuncs = new ossia::qt::qml_engine_functions{
        m_st.exec_devices(), [this]<typename... Args>(Args&&... args) {
      m_st.insert(std::forward<Args>(args)...);
    }, *m_engine, m_context};

    m_context->setContextProperty("Device", m_execFuncs);
    setupExecFuncs(this, m_uiContext, m_execFuncs);

    auto device = m_engine->newQObject(m_execFuncs);
    auto names = m_engine->newQObject(new ScriptableNames{&m_names, m_context});
    m_namespaces = ScriptableNames::makeNamespaces(*m_engine, device, names);
    m_context->setContextProperty("Score", QVariant::fromValue(m_namespaces));

    m_tree = new ExecTreeView{*m_engine, m_selfKey, m_edition, m_context};
    m_context->setContextProperty("Self", m_tree->self());
    if(m_pendingTree)
      m_pendingTree = m_tree->update(std::move(m_pendingTree));
  }
  // The engine is shared by the processes of this thread
  m_engine->globalObject().setProperty(currentNamespacesKey(), m_namespaces);

  removeScript();
  if((m_object = createJSObject(rootPath, val, m_engine.get(), m_context)))
    setupComponent();
  // Without a script that says otherwise, what is hosted plays with its host.
  if(auto children = m_children.lock())
    children->set_auto_start(!m_object || m_object->autoStartChildren());
}

void js_node::run(
    const ossia::token_request& tk, ossia::exec_state_facade estate) noexcept
{
  // Not thread_kind as QQmlEngine does not support threading at all
  // due to internal misuse of thread_locals
  OSSIA_ENSURE_CURRENT_THREAD(ossia::thread_type::Audio);
  if(!m_engine || !m_object)
    return;
  lastDate = tk.date;
  if(waitsForTree())
    return;

  // A Script without tick still gets its inputs (onImpulse, onValueChanged)
  // and its start / stop callbacks.
  auto& tick = m_object->tick();
  m_engine->globalObject().setProperty(currentNamespacesKey(), m_namespaces);
  ExecutionEditor::Scope roots{&m_pathRoots, &m_forwardEdit};

  if(std::exchange(m_namesChanged, false) && m_execFuncs)
    m_execFuncs->setDevices(m_st.exec_devices());
  // if (t.date == ossia::Zero)
  //   return;

  QEventLoop e;
  const auto& tokens = requested_tokens;
  const int token_index
      = (!tokens.empty() && &tk >= tokens.data() && &tk < tokens.data() + tokens.size())
            ? int(&tk - tokens.data())
            : 0;
  const auto call_stop = [this] {
    triggerStop = false;
    stopAfter = -1;
    if(m_object->stop().isCallable())
      m_object->stop().call();
  };
  // The start and the stop are placed among the tokens of the cycle they
  // were asked in. Asked in a cycle this node did not run in, they are due
  // before anything else.
  if(const int n = int(tokens.size()); n > 0)
  {
    if(triggerStart && startBefore >= n)
      startBefore = 0;
    if(triggerStop && stopAfter >= n)
      stopAfter = -1;
  }
  if(m_tree)
    m_tree->beginTick();
  if(!m_heldDates.empty())
  {
    for(const auto& held : m_heldDates)
      callDate(held.callback, held.date);
    m_heldDates.clear();
  }
  // The empty token a process stopped with is only there for its stop.
  const bool onlyStop = triggerStop && stopAfter < token_index && tk.date == tk.prev_date;
  if(triggerStop && stopAfter < token_index)
    call_stop();
  if(triggerStart && startBefore <= token_index)
  {
    triggerStart = false;
    startBefore = 0;
    if(m_object->start().isCallable())
      m_object->start().call();
  }
  if(token_index + 1 >= std::ssize(tokens))
    startBefore = 0;
  if(std::exchange(triggerPause, false))
  {
    if(m_object->pause().isCallable())
      m_object->pause().call();
  }
  if(std::exchange(triggerResume, false))
  {
    if(m_object->resume().isCallable())
      m_object->resume().call();
  }

  // Copy audio
  for(std::size_t inl_i = 0; inl_i < m_audInlets.size(); inl_i++)
  {
    auto& inlet = *m_audInlets[inl_i].first;
    auto& dat = m_audInlets[inl_i].second->target<ossia::audio_port>()->get();

    const int dat_size = std::ssize(dat);
    QVector<QVector<double>> audio = std::move(inlet.audio());
    audio.resize(dat_size);
    for(int i = 0; i < dat_size; i++)
    {
      const int dat_i_size = dat[i].size();
      audio[i].resize(dat_i_size);
      for(int j = 0; j < dat_i_size; j++)
        audio[i][j] = dat[i][j];
    }
    m_audInlets[inl_i].first->setAudio(std::move(audio));
  }

  // Copy values
  for(std::size_t i = 0; i < m_valInlets.size(); i++)
  {
    auto& vp = *m_valInlets[i].second->target<ossia::value_port>();
    auto& dat = vp.get_data();

    m_valInlets[i].first->clear();
    if(dat.empty())
    {
      if(vp.is_event)
      {
        m_valInlets[i].first->setValue(QVariant{});
      }
      else
      {
        // Use control or same method as before
      }
    }
    else
    {
      for(auto& val : dat)
      {
        // TODO why not js_value_outbound_visitor ? it makes more sense.
        auto qvar = val.value.apply(ossia::qt::ossia_to_qvariant{});
        m_valInlets[i].first->setValue(qvar);
        m_valInlets[i].first->addValue(
            QVariant::fromValue(InValueMessage{(double)val.timestamp, std::move(qvar)}));
      }
    }
  }

  // Impulses are handed separately
  for(std::size_t i = 0; i < m_impulseInlets.size(); i++)
  {
    auto& vp = *m_impulseInlets[i].second->target<ossia::value_port>();
    auto& dat = vp.get_data();

    for(int k = 0; k < dat.size(); k++)
    {
      m_impulseInlets[i].first->impulse();
    }
  }

  // Copy controls
  for(std::size_t i = 0; i < m_ctrlInlets.size(); i++)
  {
    auto& vp = *m_ctrlInlets[i].second->target<ossia::value_port>();
    auto& dat = vp.get_data();

    if(!dat.empty())
    {
      auto var = dat.back().value.apply(ossia::qt::ossia_to_qvariant{});
      m_ctrlInlets[i].first->setValue(std::move(var));
    }
  }

  // Copy midi
  for(std::size_t i = 0; i < m_midInlets.size(); i++)
  {
    auto& dat = m_midInlets[i].second->target<ossia::midi_port>()->messages;
    m_midInlets[i].first->setMidi(dat);
  }

  if(tick.isCallable() && !onlyStop)
  {
    if(!m_tickCall || m_tickCall->empty())
      m_tickCall = QJSValueList{{}, {}};

    (*m_tickCall)[0] = m_engine->toScriptValue(TokenRequestValueType{tk});
    (*m_tickCall)[1] = m_engine->toScriptValue(ExecutionStateValueType{estate});

    auto res = tick.call(*m_tickCall);
    if(res.isError())
    {
      qDebug() << "JS Error at " << res.property("lineNumber").toInt() << ": "
               << res.toString();
    }
  }

  const auto [tick_start, d] = estate.timings(tk);
  for(std::size_t i = 0; i < m_valOutlets.size(); i++)
  {
    auto& ossia_port = *m_valOutlets[i].second->target<ossia::value_port>();
    auto& js_port = *m_valOutlets[i].first;

    const QJSValue& v = js_port.value();
    if(!v.isNull() && !v.isError() && !v.isUndefined())
    {
      ossia_port.write_value(ossia::qt::value_from_js(v), tick_start);
    }
    for(auto& v : js_port.values)
    {
      ossia_port.write_value(ossia::qt::value_from_js(std::move(v.value)), v.timestamp);
    }
    js_port.clear();
  }

  for(std::size_t i = 0; i < m_midOutlets.size(); i++)
  {
    auto& dat = *m_midOutlets[i].second->target<ossia::midi_port>();
    for(const auto& mess : m_midOutlets[i].first->midi())
    {
      libremidi::message m;
      m.bytes.resize(mess.size());
      for(int j = 0; j < mess.size(); j++)
      {
        m.bytes[j] = mess[j];
      }
      if(!m.bytes.empty() && m.bytes[0] == 0xF0)
      {
        // A system-exclusive message is the sequence of SysEx7 packets it is
        // made of.
        m_sysexToUmp.convert_packets(
            m.bytes.data(), m.bytes.size(), m.timestamp,
            [&dat](const libremidi::ump& packet) { dat.messages.push_back(packet); });
        continue;
      }
      dat.messages.push_back(libremidi::ump_from_midi1(std::move(m)));
    }
    m_midOutlets[i].first->clear();
  }

  for(std::size_t out = 0; out < m_audOutlets.size(); out++)
  {
    auto& src = m_audOutlets[out].first->audio();
    auto& snk = m_audOutlets[out].second->target<ossia::audio_port>()->get();
    snk.resize(src.size());
    for(int chan = 0; chan < src.size(); chan++)
    {
      snk[chan].resize(src[chan].size() + tick_start);

      for(int j = 0; j < src[chan].size(); j++)
        snk[chan][j + tick_start] = src[chan][j];
    }


    m_audOutlets[out].first->clear();
  }

  if(triggerStop && stopAfter <= token_index)
    call_stop();
  e.processEvents();
  if(m_gcIndex++ % 64 == 0)
    m_engine->collectGarbage();
}
}
