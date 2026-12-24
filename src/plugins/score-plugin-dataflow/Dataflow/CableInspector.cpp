#include "CableInspector.hpp"

#include <Process/Dataflow/Port.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <Inspector/InspectorHeader.hpp>
#include <Inspector/ObjectLink.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/model/ModelMetadata.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/InspectorSection.hpp>
#include <score/widgets/SignalUtils.hpp>

#include <QComboBox>
#include <QLabel>

#include <wobjectimpl.h>
namespace Dataflow
{
namespace
{
//! The end of a cable: its process or interval, which it selects, and the port
QWidget* makeEnd(const Process::Port& port, const score::SelectionDispatcher& disp)
{
  for(const QObject* p = port.parent(); p; p = p->parent())
  {
    auto md = p->findChild<const score::ModelMetadata*>({}, Qt::FindDirectChildrenOnly);
    auto obj = qobject_cast<const IdentifiedObjectAbstract*>(p);
    // A port inside another one, such as the gain of an output, is not in the
    // panel of the process
    if(md && obj)
    {
      auto link = new Inspector::ObjectLink{
          *md, port.parent() == p ? *obj : port, disp};
      auto showPort = [link, &port] {
        link->setSuffix(QStringLiteral(": ") + Process::displayName(port));
      };
      showPort();
      QObject::connect(&port, &Process::Port::nameChanged, link, showPort);
      QObject::connect(&port, &Process::Port::exposedChanged, link, showPort);
      return link;
    }
  }
  return new QLabel{Process::displayName(port)};
}

QString cableKind(Process::PortType type)
{
  switch(type)
  {
    case Process::PortType::Audio:
      return QObject::tr("Audio cable");
    case Process::PortType::Midi:
      return QObject::tr("MIDI cable");
    case Process::PortType::Texture:
      return QObject::tr("Texture cable");
    case Process::PortType::Geometry:
      return QObject::tr("Geometry cable");
    case Process::PortType::Message:
    default:
      return QObject::tr("Value cable");
  }
}
}

CableWidget::CableWidget(
    const Process::Cable& cable, const score::DocumentContext& ctx, QWidget* parent)
    : InspectorWidgetBase{cable, ctx, parent, tr("Cable")}
    , m_selectionDispatcher{ctx.selectionStack}
{
  setObjectName(QStringLiteral("CableInspector"));
  auto form = new Inspector::Form;
  auto& rows = form->rows();

  auto source = cable.source().try_find(ctx);
  auto sink = cable.sink().try_find(ctx);
  if(source && sink)
  {
    header().setKind(cableKind(source->type()));
    rows.addRow(tr("From"), makeEnd(*source, m_selectionDispatcher));
    rows.addRow(tr("To"), makeEnd(*sink, m_selectionDispatcher));
  }

  m_cableType = new QComboBox;
  m_cableType->addItems(
      {tr("Immediate Glutton"), tr("Immediate Strict"), tr("Delayed Glutton"),
       tr("Delayed Strict")});
  con(*m_cableType, SignalUtils::QComboBox_currentIndexChanged_int(), this,
      [&](int idx) {
    if(idx == (int)cable.type())
      return;
    CommandDispatcher<> c{ctx.commandStack};
    c.submit<Dataflow::UpdateCable>(cable, (Process::CableType)idx);
  });
  con(cable, &Process::Cable::typeChanged, this, &CableWidget::showType);
  rows.addRow(tr("Type"), m_cableType);

  m_hint = new QLabel;
  m_hint->setWordWrap(true);
  m_hint->setForegroundRole(QPalette::PlaceholderText);
  rows.addRow(m_hint);
  showType(cable.type());

  updateAreaLayout({form});
}

void CableWidget::showType(Process::CableType type)
{
  m_cableType->setCurrentIndex((int)type);
  switch(type)
  {
    case Process::CableType::ImmediateGlutton:
      m_hint->setText(tr("Sent in the same tick. While one end is not running, the "
                         "address of the other is used."));
      break;
    case Process::CableType::ImmediateStrict:
      m_hint->setText(tr("Sent in the same tick, and only while both ends are running."));
      break;
    case Process::CableType::DelayedGlutton:
      m_hint->setText(tr("Kept until the receiving end runs."));
      break;
    case Process::CableType::DelayedStrict:
      m_hint->setText(
          tr("Kept until the receiving end runs, which it does only while there is "
             "something to receive."));
      break;
  }
}

CableInspectorFactory::CableInspectorFactory()
    : InspectorWidgetFactory{}
{
}

QWidget* CableInspectorFactory::make(
    const InspectedObjects& sourceElements, const score::DocumentContext& doc,
    QWidget* parent) const
{
  return new CableWidget{
      safe_cast<const Process::Cable&>(*sourceElements.first()), doc, parent};
}

bool CableInspectorFactory::matches(const InspectedObjects& objects) const
{
  return dynamic_cast<const Process::Cable*>(objects.first());
}
}
