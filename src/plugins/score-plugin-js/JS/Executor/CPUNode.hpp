#pragma once

#include <JS/Executor/ExecTree.hpp>
#include <JS/Executor/JSAPIWrapper.hpp>
#include <JS/JSProcessMetadata.hpp>
#include <JS/Qml/Metatypes.hpp>
#include <JS/Qml/ExecutionEditor.hpp>
#include <JS/Qml/QmlObjects.hpp>
#include <JS/Qml/ValueTypes.Qt6.hpp>

#include <Scenario/Execution/ProcessHostExecution.hpp>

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
  //! `Self`: this process in the document tree, and the tree waiting for
  //! the engine when it arrives first.
  ExecTreeView* m_tree{};
  std::shared_ptr<const ExecTree> m_pendingTree;
  QString m_selfKey;
  std::weak_ptr<Execution::EditionCommandQueue> m_edition;
  std::weak_ptr<Execution::GCCommandQueue> m_gc;
  //! What the process of this script hosts: the script says whether they
  //! start with it.
  std::weak_ptr<ossia::child_processes> m_children;
  //! Returns the tree replaced, to release on the GUI thread.
  std::shared_ptr<const ExecTree> setTree(std::shared_ptr<const ExecTree> t);
  //! The node of a process of a document: its script reads the document
  //! through Self, and does not run before the tree is there. A process made
  //! while the document plays is started by its interval before the tree that
  //! lists it is built.
  bool m_awaitsTree{};
  bool waitsForTree() const noexcept
  {
    return m_awaitsTree && !m_pendingTree && !(m_tree && m_tree->hasTree());
  }
  //! The jumps the process was told of while its script waited for the tree,
  //! given to the script in order before its start.
  struct HeldDate
  {
    const char* callback{};
    ossia::time_value date{};
  };
  std::vector<HeldDate> m_heldDates;
  void holdDate(const char* callback, ossia::time_value date);
  void callDate(const char* callback, ossia::time_value date);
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
  //! Where the last token ended: a process stopped before its node got a
  //! token in the cycle is given an empty one there, to run its stop.
  ossia::time_value lastDate{};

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

struct js_process final : public ossia::hosting_node_process
{
  using hosting_node_process::hosting_node_process;
  //! The node of a script that executes; none while the script renders.
  js_node* js() const noexcept { return dynamic_cast<js_node*>(node.get()); }
  void start() override
  {
    m_started = true;
    if(auto n = js())
    {
      n->triggerStart = true;
      n->startBefore = int(n->requested_tokens.size());
    }
    hosting_node_process::start();
  }
  void stop() override
  {
    // A script that did not start has nothing to stop: its stop handler runs
    // once, for a start.
    const bool started = std::exchange(m_started, false);
    if(auto n = js(); n && started && n->triggerStart && n->waitsForTree())
    {
      // The script never saw this run start: it does not see it stop either.
      n->triggerStart = false;
      n->m_heldDates.clear();
    }
    else if(n && started)
    {
      n->triggerStop = true;
      n->stopAfter = int(n->requested_tokens.size()) - 1;
      if(n->requested_tokens.empty())
      {
        ossia::token_request tk;
        tk.prev_date = n->lastDate;
        tk.date = n->lastDate;
        n->request(tk);
      }
    }
    hosting_node_process::stop();
  }
  void pause() override
  {
    if(auto n = js())
      n->triggerPause = true;
    hosting_node_process::pause();
  }
  void resume() override
  {
    if(auto n = js())
      n->triggerResume = true;
    hosting_node_process::resume();
  }
  //! Calls the script's `name(date)` if it has one.
  void callDate(const char* name, ossia::time_value date)
  {
    auto n = js();
    if(!n)
      return;
    if(n->waitsForTree())
      n->holdDate(name, date);
    else
      n->callDate(name, date);
  }
  void transport_impl(ossia::time_value date) override
  {
    callDate("transport", date);
    hosting_node_process::transport_impl(date);
  }
  //! The script is told where its loop wraps to, as for any other jump.
  void loop_impl(ossia::time_value date) override
  {
    callDate("transport", date);
    hosting_node_process::loop_impl(date);
  }

private:
  bool m_started{};
  void offset_impl(ossia::time_value date) override
  {
    callDate("offset", date);
    hosting_node_process::offset_impl(date);
  }
};

}
