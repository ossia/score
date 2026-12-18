#pragma once

#include <Process/Process.hpp>

#include <JS/Qml/EditContext.hpp>

#include <score/plugins/documentdelegate/plugin/DocumentPlugin.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <RemoteControl/RemoteControlProvider.hpp>

namespace Engine
{
class ApplicationPlugin;
}
namespace RemoteControl::Controller
{
// In JS:
// connect to DocumentPlugin actions and map them to the JS actions.

// Multi-controllers : we want to map multiple fader pages
// DocumentPlugin combines all the inputs from all the controllers.

// Lock device & process to controller
class RemoteControlImpl;
class RemoteControlProvider;
class DocumentPlugin : public score::DocumentPlugin
{
public:
  using ControllerHandle = Process::RemoteControlInterface::ControllerHandle;
  DocumentPlugin(const score::DocumentContext& doc, QObject* parent);
  ~DocumentPlugin();

  std::shared_ptr<Process::RemoteControlInterface> acquireRemoteControlInterface();
  void releaseRemoteControlInterface(std::shared_ptr<Process::RemoteControlInterface>);

  std::vector<ControllerHandle> registerControllerGroup(
      RemoteControlImpl&, Process::RemoteControlInterface::ControllerHint hint,
      int count);

  void prevBank(RemoteControlImpl&);
  void nextBank(RemoteControlImpl&);
  void prevChannel(RemoteControlImpl&);
  void nextChannel(RemoteControlImpl&);
  Process::ControlInlet* control(RemoteControlImpl&, ControllerHandle index) const;
  void offsetControl(RemoteControlImpl&, ControllerHandle index, double val);

  JS::EditJsContext editContext;

private:
  void connectToEngine();
  void disconnectFromEngine();
  void reloadProcess();

  void on_execTime();
  void on_selectionChanged(const Selection& old, const Selection& current);

  void deselectProcess();
  void selectProcess(Process::ProcessModel& cur);

  void on_controlChanged(Process::ControlInlet* inl, int idx, const ossia::value& v);

  int bankSize() const noexcept;
  void setOffset(int offset);
  void updateDisplay();

  Engine::ApplicationPlugin* m_engine{};
  Process::ProcessModel* m_currentProcess{};
  std::vector<QPointer<Process::ControlInlet>> m_currentControls;
  int m_offset{};
  struct Controller
  {
    std::shared_ptr<Process::RemoteControlInterface> controller;
    ControllerHandle nextHandle{1};
    struct ControlMap
    {
      ControllerHandle handle;
      QPointer<Process::ControlInlet> inlet;
    };

    std::vector<ControlMap> maps;
  };

  std::vector<Controller> m_controllers;

  std::vector<QMetaObject::Connection> m_currentConnections;
};

}
