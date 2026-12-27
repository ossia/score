#include <Process/Dataflow/Port.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>

#include <core/document/DocumentView.hpp>

#include <QCoreApplication>
#include <QMainWindow>
#include <QWheelEvent>

#include <RemoteControl/Controller/DocumentPlugin.hpp>
#include <RemoteControl/Controller/RemoteControlProvider.hpp>
namespace RemoteControl::Controller
{

RemoteControlImpl::RemoteControlImpl(DocumentPlugin& self)
    : doc{self}
{
}

std::vector<Process::RemoteControlInterface::ControllerHandle>
RemoteControlImpl::registerControllerGroup(ControllerHint hint, int count)
{
  return doc.registerControllerGroup(*this, hint, count);
}

void RemoteControlImpl::refreshFeedback()
{
  doc.refreshFeedback(*this);
}

void RemoteControlImpl::sendKey(
    ControllerAction act, Qt::Key k, Qt::KeyboardModifiers mods)
{
  auto t = act == ControllerAction::Press ? QKeyEvent::Type::KeyPress
                                          : QKeyEvent::Type::KeyRelease;
  QKeyEvent e{t, k, {}};
  QCoreApplication::sendEvent(doc.context().app.mainWindow, &e);
}

void RemoteControlImpl::left(ControllerAction act)
{
  sendKey(act, Qt::Key_Left);
}

void RemoteControlImpl::right(ControllerAction act)
{
  sendKey(act, Qt::Key_Right);
}

void RemoteControlImpl::up(ControllerAction act)
{
  sendKey(act, Qt::Key_Up);
}

void RemoteControlImpl::down(ControllerAction act)
{
  sendKey(act, Qt::Key_Down);
}

void RemoteControlImpl::save(ControllerAction act)
{
  sendKey(act, Qt::Key_S, Qt::ControlModifier);
}

void RemoteControlImpl::ok(ControllerAction act) { }

void RemoteControlImpl::cancel(ControllerAction act) { }

void RemoteControlImpl::enter(ControllerAction act)
{
  sendKey(act, Qt::Key_Enter);
}

void RemoteControlImpl::undo(ControllerAction act)
{
  if(act != ControllerAction::Release)
    this->doc.editContext.undo();
}

void RemoteControlImpl::redo(ControllerAction act)
{
  if(act != ControllerAction::Release)
    this->doc.editContext.redo();
}

void RemoteControlImpl::play(ControllerAction act)
{
  if(act != ControllerAction::Release)
    this->doc.editContext.play();
}

void RemoteControlImpl::pause(ControllerAction act)
{
  if(act != ControllerAction::Release)
    this->doc.editContext.pause();
}

void RemoteControlImpl::resume(ControllerAction act)
{
  if(act != ControllerAction::Release)
    this->doc.editContext.resume();
}

void RemoteControlImpl::stop(ControllerAction act)
{
  if(act != ControllerAction::Release)
    this->doc.editContext.stop();
}

void RemoteControlImpl::record(ControllerAction act) { }

void RemoteControlImpl::solo(ControllerAction act) { }

void RemoteControlImpl::mute(ControllerAction act) { }

void RemoteControlImpl::select(ControllerAction act) { }

void RemoteControlImpl::zoom(double zx, double zy)
{
  auto main_view = qobject_cast<Scenario::ScenarioDocumentView*>(
      &this->doc.context().document.view()->viewDelegate());
  if(!main_view)
    return;

  main_view->zoom(zx, zy);
}

void RemoteControlImpl::scroll(double sx, double sy)
{
  auto main_view = qobject_cast<Scenario::ScenarioDocumentView*>(
      &this->doc.context().document.view()->viewDelegate());
  if(!main_view)
    return;

  main_view->scroll(sx, sy);
}

void RemoteControlImpl::scrub(double z)
{
  this->doc.editContext.scrub(z);
}

void RemoteControlImpl::prevBank(ControllerAction act)
{
  if(act == ControllerAction::Press)
    doc.prevBank(*this);
}

void RemoteControlImpl::nextBank(ControllerAction act)
{
  if(act == ControllerAction::Press)
    doc.nextBank(*this);
}

void RemoteControlImpl::prevChannel(ControllerAction act)
{
  if(act == ControllerAction::Press)
    doc.prevChannel(*this);
}

void RemoteControlImpl::nextChannel(ControllerAction act)
{
  if(act == ControllerAction::Press)
    doc.nextChannel(*this);
}

void RemoteControlImpl::setControl(ControllerHandle index, const ossia::value& val)
{
  auto* inlet = doc.control(*this, index);
  if(!inlet)
    return;

  // An encoder push shares the rotation's handle. Never change a numeric
  // inlet's type on a push, or replace a bang with a button's release value.
  if(inlet->value().get_type() == ossia::val_type::IMPULSE)
  {
    const auto* pressed = val.target<bool>();
    if(val.get_type() == ossia::val_type::IMPULSE || (pressed && *pressed))
      inlet->setValue(ossia::impulse{});
  }
  else if(val.get_type() != ossia::val_type::IMPULSE)
    inlet->setValue(val);
}

void RemoteControlImpl::offsetControl(ControllerHandle index, double val)
{
  doc.offsetControl(*this, index, val);
}

std::shared_ptr<Process::RemoteControlInterface>
RemoteControlProvider::make(const score::DocumentContext& ctx)
{
  auto* doc = ctx.findPlugin<DocumentPlugin>();
  if(!doc)
    return {};
  return doc->acquireRemoteControlInterface();
}

void RemoteControlProvider::release(
    const score::DocumentContext& ctx,
    std::shared_ptr<Process::RemoteControlInterface> impl)
{
  auto* doc = ctx.findPlugin<DocumentPlugin>();
  if(!doc)
    return;
  doc->releaseRemoteControlInterface(impl);
}
}
