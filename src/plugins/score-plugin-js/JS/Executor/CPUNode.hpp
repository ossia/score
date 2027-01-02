#pragma once

#include <JS/Executor/JSAPIWrapper.hpp>
#include <JS/JSProcessMetadata.hpp>
#include <JS/Qml/Metatypes.hpp>
#include <JS/Qml/ExecutionEditor.hpp>
#include <JS/Qml/QmlObjects.hpp>
#include <JS/Qml/ValueTypes.Qt6.hpp>

#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/dataflow/graph_edge.hpp>
#include <ossia/dataflow/graph_edge_helpers.hpp>
#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/node_process.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/detail/logger.hpp>
#include <ossia/detail/ssize.hpp>
#include <ossia/editor/scenario/time_interval.hpp>
#include <ossia/editor/state/message.hpp>
#include <ossia/editor/state/state.hpp>

#include <ossia-qt/invoke.hpp>
#include <ossia-qt/js_utilities.hpp>
#include <ossia-qt/time.hpp>
#include <ossia-qt/token_request.hpp>
#include <JS/Qml/VariantToJs.hpp>

#include <score/tools/ProjectFiles.hpp>
namespace ossia::qt
{
class qml_engine_functions;
}

namespace LocalTree
{
struct ScriptableSnapshot;
}
namespace JS
{
class SCORE_PLUGIN_JS_TEST_EXPORT js_node final : public ossia::graph_node
{
public:
  js_node(
      ossia::execution_state& st,
      std::shared_ptr<const LocalTree::ScriptableSnapshot> names);
  ~js_node();

  [[nodiscard]] std::string label() const noexcept override { return "javascript"; }

  void run(const ossia::token_request& t, ossia::exec_state_facade) noexcept override;
  void clear() noexcept override;
  void setupComponent();
  void setScript(const QString& rootPath, const QString& val);
  //! Nothing runs, and nothing is answered, until the next setScript
  void removeScript();

  ossia::execution_state& m_st;

  std::shared_ptr<QQmlEngine> m_engine{};
  QQmlContext* m_context{};
  std::vector<Inlet*> m_jsInlets;
  std::vector<std::pair<ControlInlet*, ossia::inlet_ptr>> m_ctrlInlets;
  std::vector<std::pair<Impulse*, ossia::inlet_ptr>> m_impulseInlets;
  std::vector<std::pair<ValueInlet*, ossia::inlet_ptr>> m_valInlets;
  std::vector<std::pair<ValueOutlet*, ossia::outlet_ptr>> m_valOutlets;
  std::vector<std::pair<AudioInlet*, ossia::inlet_ptr>> m_audInlets;
  std::vector<std::pair<AudioOutlet*, ossia::outlet_ptr>> m_audOutlets;
  std::vector<std::pair<MidiInlet*, ossia::inlet_ptr>> m_midInlets;
  std::vector<std::pair<MidiOutlet*, ossia::outlet_ptr>> m_midOutlets;
  libremidi::midi1_to_midi2 m_sysexToUmp;
  JS::Script* m_object{};
  ossia::qt::qml_engine_functions* m_execFuncs{};
  //! Replaced from the GUI thread through the execution queue
  std::shared_ptr<const LocalTree::ScriptableSnapshot> m_names;
  //! Device caches address lookups
  bool m_namesChanged{};
  //! Score.Controls, Triggers and Conditions of this process
  QJSValue m_namespaces;
  std::optional<QJSValueList> m_tickCall;
  QPointer<QObject> m_uiContext;
  QPointer<JS::ProcessModel> m_modelContext;
  std::function<void(QVariant)> m_messageToUi;
  std::size_t m_gcIndex{};

  JS::JSState m_modelState;
  //! What Editor.locateFilePath resolves against in this script.
  score::PathRoots m_pathRoots;
  ExecutionEditor::Forward m_forwardEdit;

  bool triggerStart{};
  bool triggerStop{};
  bool triggerPause{};
  bool triggerResume{};
  //! Where in this cycle's requested tokens the start and stop happened: the
  //! start before token `startBefore`, the stop after token `stopAfter` (-1:
  //! before any). A relaunch inside a buffer stops after the old run's token
  //! and starts before the new one's.
  int startBefore{};
  int stopAfter{-1};

  void setControl(std::size_t index, const QVariant& val)
  {
    if(index >= m_jsInlets.size())
      return;
    if(auto v = qobject_cast<ValueInlet*>(m_jsInlets[index]))
      v->setValue(val);
    else if(auto v = qobject_cast<ControlInlet*>(m_jsInlets[index]))
      v->setValue(val);
  }
  void impulse(std::size_t index)
  {
    if(index >= m_jsInlets.size())
      return;
    if(auto v = qobject_cast<Impulse*>(m_jsInlets[index]))
      v->impulse();
  }

  void uiMessage(const QVariant& v);

  //! @p origin is a JS::ProcessModel::StateOrigin
  void stateElementChanged(const QString& k, const ossia::value& v, int origin);
};

struct js_process final : public ossia::node_process
{
  using node_process::node_process;
  js_node& js() const { return static_cast<js_node&>(*node); }
  void start() override
  {
    js().triggerStart = true;
    js().startBefore = int(js().requested_tokens.size());
  }
  void stop() override
  {
    js().triggerStop = true;
    js().stopAfter = int(js().requested_tokens.size()) - 1;
  }
  void pause() override { js().triggerPause = true; }
  void resume() override { js().triggerResume = true; }
  void transport_impl(ossia::time_value date) override
  {
    QMetaObject::invokeMethod(
        js().m_object, "transport", Qt::DirectConnection,
        Q_ARG(QVariant, double(date.impl)));
  }
  void offset_impl(ossia::time_value date) override
  {
    QMetaObject::invokeMethod(
        js().m_object, "offset", Qt::DirectConnection,
        Q_ARG(QVariant, double(date.impl)));
  }
};

}
