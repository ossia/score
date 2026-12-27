#include "PortItem.hpp"

#include <State/MessageListSerialization.hpp>

#include <Device/Node/NodeListMimeSerialization.hpp>

#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/PortAddressComboBox.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/Drop/FileDrop.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/StepGrid/StepGrid.hpp>

#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Curve/Commands/UpdateCurve.hpp>
#include <Curve/Segment/Power/PowerSegment.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddLayerInNewSlot.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>

#include <Automation/Commands/SetAutomationMax.hpp>
#include <Dataflow/Commands/CreateModulation.hpp>
#include <Dataflow/Commands/EditConnection.hpp>

#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>

#include <ossia/network/common/destination_qualifiers.hpp>
#include <ossia/math/safe_math.hpp>
#include <ossia/network/domain/domain.hpp>

#include <QApplication>
#include <QClipboard>
#include <QGraphicsSceneDragDropEvent>
#include <LocalTree/ScriptableProcessComponent.hpp>

#include <QMenu>
#include <QMimeData>
#include <QPointer>

#include <algorithm>
#include <cmath>

namespace Dataflow
{
[[maybe_unused]] static const bool dropped_away_cables_registered = [] {
  setDroppedAwayCablesHandler(&removeCablesInOneStep);
  return true;
}();

void onCreateCable(
    const score::DocumentContext& ctx, Dataflow::PortItem* p1, Dataflow::PortItem* p2)
{
  if(auto moved = Dataflow::portDragMovedCables(); !moved.empty())
  {
    // Which end moves was decided when the cable was grabbed; a drop on a port
    // of the other direction would silently move the opposite end instead.
    const bool is_outlet = qobject_cast<const Process::Outlet*>(&p2->port());
    if(is_outlet == Dataflow::portDragWantsOutlet())
      Dataflow::moveCableEndpoints(ctx, moved, p2->port());
  }
  else
    Dataflow::onCreateCable(ctx, p1->port(), p2->port());
}

AutomatablePortItem::~AutomatablePortItem() { }

void AutomatablePortItem::setupMenu(QMenu& menu, const score::DocumentContext& ctx)
{
  if(!this->m_inlet)
    return;
  if(this->port().type() != Process::PortType::Message)
    return;
  {
    auto act = menu.addAction(QObject::tr("Create automation"));
    QObject::connect(act, &QAction::triggered, this, [this, &ctx] {
      on_createAutomation(ctx);
    }, Qt::QueuedConnection);
  }

  if(auto ctrl = qobject_cast<const Process::ControlInlet*>(&this->port()))
  {
    auto act = menu.addAction(QObject::tr("Scriptable"));
    act->setCheckable(true);
    act->setChecked(ctrl->scriptable() || LocalTree::publishedWithProcess(*ctrl));
    act->setEnabled(!LocalTree::publishedWithProcess(*ctrl));
    QObject::connect(act, &QAction::toggled, &port(), [ctrl, &ctx](bool b) {
      if(b != ctrl->scriptable())
        CommandDispatcher<>{ctx.commandStack}.submit<Process::SetPortScriptable>(
            *ctrl, b);
    }, Qt::QueuedConnection);
  }

  QString addr = LocalTree::scriptableAddress(this->port()).toString();
  if(addr.isEmpty())
  {
    if(auto proc = qobject_cast<Process::ProcessModel*>(this->port().parent()))
    {
      if(addr = Process::processLocalTreeAddress(*proc); !addr.isEmpty())
      {
        addr += "/";
        addr += this->port().exposed();
        addr += "/value";
      }
    }
  }
  if(!addr.isEmpty())
  {
    auto act = menu.addAction(QObject::tr("Copy address"));
    QObject::connect(act, &QAction::triggered, &port(), [addr] {
      auto& cb = *qApp->clipboard();
      cb.setText(addr);
    }, Qt::QueuedConnection);
  }
}

bool setupAutomationOf(
    const Process::ControlInlet& ctrl, const Automation::ProcessModel& autom,
    const std::function<void(score::Command*)>& submit)
{
  const auto dom = ctrl.domain();
  auto min = dom.get().convert_min<float>();
  auto max = dom.get().convert_max<float>();
  const auto val = ossia::convert<float>(ctrl.value());
  if(!ossia::safe_isfinite(min) || !ossia::safe_isfinite(max)
     || !ossia::safe_isfinite(val))
    return false;

  // The selector can grow the list. A new curve spans only the current patterns;
  // the width check below keeps a single pattern editable.
  if(const auto patterns = ctrl.patterns(); !patterns.empty())
    max = static_cast<float>(patterns.size() - 1);

  // An empty or reversed range is given a width, relative to its magnitude:
  // min + 1 is min for large floats. Up, or down where up overflows.
  if(!(max > min))
  {
    const float step = std::max(1.f, std::abs(min) * 0x1p-10f);
    max = min + step;
    if(!ossia::safe_isfinite(max))
    {
      max = min;
      min = min - step;
    }
  }
  // The curve divides by its width
  if(!(max > min))
    return false;

  auto segt = Curve::flatCurveSegment(val, min, max);

  State::Unit unit = ctrl.address().qualifiers.get().unit;
  submit(new Automation::SetUnit{autom, unit});
  submit(new Automation::SetMin{autom, min});
  submit(new Automation::SetMax{autom, max});
  submit(new Curve::UpdateCurve{autom.curve(), {std::move(segt)}});
  return true;
}

void AutomatablePortItem::on_createAutomation(const score::DocumentContext& ctx)
{
  const QObject* obj = &m_port;
  while(obj)
  {
    auto parent = obj->parent();
    if(auto cst = qobject_cast<Scenario::IntervalModel*>(parent))
    {
      RedoMacroCommandDispatcher<Dataflow::CreateModulation> macro{ctx.commandStack};
      on_createAutomation(
          *cst, [&](auto cmd) { macro.submit(cmd); }, ctx);
      macro.commit();
      return;
    }
    else
    {
      obj = parent;
    }
  }
}

bool AutomatablePortItem::on_createAutomation(
    const Scenario::IntervalModel& cst, std::function<void(score::Command*)> macro,
    const score::DocumentContext& ctx)
{
  if(m_port.type() != Process::PortType::Message)
    return false;
  auto ctrl = qobject_cast<const Process::ControlInlet*>(&m_port);
  if(!ctrl)
    return false;

  // Important note: AddLayerInNewSlot will recompute all the ports
  // in the UI, deleting / recreating them, including that one. So
  // we have to make sur that by this point we aren't using this portitem's data anymore
  auto& inlet = m_port;

  auto make_cmd = new Scenario::Command::AddOnlyProcessToInterval{
      cst, Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), QString{}, {}};
  macro(make_cmd);

  auto lay_cmd = new Scenario::Command::AddLayerInNewSlot{cst, make_cmd->processId()};
  macro(lay_cmd);

  auto& autom
      = safe_cast<Automation::ProcessModel&>(cst.processes.at(make_cmd->processId()));
  if(!setupAutomationOf(*ctrl, autom, macro))
    return false;

  auto& plug = ctx.model<Scenario::ScenarioDocumentModel>();

  macro(new Dataflow::CreateCable{
      plug, getStrongId(plug.cables), Process::CableType::ImmediateGlutton,
      *autom.outlet, inlet});
  return true;
}

void AutomatablePortItem::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  if(this->contains(event->pos()))
  {
    switch(event->button())
    {
      case Qt::RightButton:
        contextMenuRequested(event->scenePos(), event->screenPos());
        break;
      case Qt::LeftButton:
        if(qApp->keyboardModifiers() & Qt::CTRL)
        {
          auto sel = this->m_context.selectionStack.currentSelection();
          if(sel.size() == 1)
          {
            if(auto item = qobject_cast<Process::Port*>(sel.at(0).data()))
            {
              if(item != &this->m_port)
              {
                onCreateCable(this->m_context, *item, this->m_port);
              }
            }
          }
        }
      default:
        break;
    }
  }
  event->accept();
}
void AutomatablePortItem::dropEvent(QGraphicsSceneDragDropEvent* event)
{
  prepareGeometryChange();
  m_diam = 8.;
  update();
  auto& mime = *event->mimeData();

  auto& ctx = score::IDocument::documentContext(m_port);
  if(auto* file = qobject_cast<const Process::FileChooserBase*>(&m_port);
     file && Process::isPlainFileDrag(mime))
  {
    clickedPort = nullptr;
    const QString path = Process::singleDroppedFile(mime);
    if(path.isEmpty() || !Process::fileInletAccepts(*file, path))
    {
      event->ignore();
      return;
    }
    // The command may change the ports of the process, this one among them:
    // not while its item is handling the drop
    QMetaObject::invokeMethod(
        this, [file = QPointer{file}, path, &ctx] {
      if(!file)
        return;
      if(auto* cmd = Process::setFileInletCommand(*file, path, ctx))
        CommandDispatcher<>{ctx.commandStack}.submit(cmd);
    }, Qt::QueuedConnection);
    event->accept();
    return;
  }

  if(mime.hasFormat(score::mime::port()))
  {
    if(clickedPort && this != clickedPort)
    {
      onCreateCable(ctx, clickedPort, this);
    }
  }
  clickedPort = nullptr;

  CommandDispatcher<> disp{ctx.commandStack};
  const auto accepts = [&](const State::Address& addr) {
    return m_port.type() != Process::PortType::Audio
           || Process::acceptsAudioAddress(
               ctx.plugin<Explorer::DeviceDocumentPlugin>().list(), addr,
               qobject_cast<const Process::Inlet*>(&m_port));
  };

  if(mime.hasFormat(score::mime::nodelist()))
  {
    Mime<Device::FreeNodeList>::Deserializer des{mime};
    auto res = Device::addressOfDroppedNodes(des.deserialize(), m_port.address());
    if(!res || !accepts(res->address.address))
      return;

    if(res->settings)
      disp.submit(new Process::ChangePortSettings{
          m_port, {std::move(res->address), std::move(*res->settings)}});
    else
      disp.submit(new Process::ChangePortAddress{m_port, std::move(res->address)});
  }
  else if(mime.hasFormat(score::mime::messagelist()))
  {
    Mime<State::MessageList>::Deserializer des{mime};
    State::MessageList ml = des.deserialize();
    if(ml.empty())
      return;
    auto& newAddr = ml[0].address;

    if(newAddr == m_port.address())
      return;

    if(newAddr.address.device.isEmpty())
      return;

    if(!accepts(newAddr.address))
      return;

    disp.submit(new Process::ChangePortAddress{m_port, std::move(newAddr)});
  }
  event->accept();
}

PortItem* AutomatablePortFactory::makePortItem(
    Process::Inlet& port, const Process::Context& ctx, QGraphicsItem* parent,
    QObject* context)
{
  return new Dataflow::AutomatablePortItem{port, ctx, parent};
}

PortItem* AutomatablePortFactory::makePortItem(
    Process::Outlet& port, const Process::Context& ctx, QGraphicsItem* parent,
    QObject* context)
{
  return new Dataflow::AutomatablePortItem{port, ctx, parent};
}

}
