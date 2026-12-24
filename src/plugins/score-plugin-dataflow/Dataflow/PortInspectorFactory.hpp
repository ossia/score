#pragma once
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/PortListWidget.hpp>

#include <Dataflow/PortItem.hpp>
#include <Inspector/InspectorHeader.hpp>
#include <Inspector/InspectorLayout.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/widgets/InspectorSection.hpp>

namespace Dataflow
{

//! The rows of one port on their own
class PortTooltip final : public QWidget
{
public:
  PortTooltip(
      const score::DocumentContext& ctx, const Process::Inlet& port, QWidget* parent)
      : QWidget{parent}
  {
    setup(port, ctx);
  }
  PortTooltip(
      const score::DocumentContext& ctx, const Process::Outlet& port, QWidget* parent)
      : QWidget{parent}
  {
    setup(port, ctx);
  }

private:
  void setup(const Process::Port& port, const score::DocumentContext& ctx)
  {
    auto lay = new Inspector::VBoxLayout{this};
    lay->setSpacing(0);
    Inspector::setupColumns(*this);
    auto header = new Inspector::Header{
        qobject_cast<const Process::Inlet*>(&port) ? tr("Input") : tr("Output"), this};
    auto showName = [header, &port] { header->setDetail(Process::displayName(port)); };
    showName();
    connect(&port, &Process::Port::nameChanged, header, showName);
    connect(&port, &Process::Port::exposedChanged, header, showName);
    lay->addWidget(header);
    auto form = new Inspector::Form{this};
    form->setPadding(8);
    lay->addWidget(form);
    lay->addStretch(1);
    Process::PortWidgetSetup::setupInInspector(port, ctx, form->rows(), form);
  }
};

class SCORE_PLUGIN_DATAFLOW_EXPORT InletInspectorFactory final
    : public Inspector::InspectorWidgetFactory
{
  SCORE_CONCRETE("1e7166bb-278a-49ce-b6a9-d662b8cd8dd2")
public:
  InletInspectorFactory()
      : InspectorWidgetFactory{}
  {
  }

  QWidget* make(
      const InspectedObjects& sourceElements, const score::DocumentContext& doc,
      QWidget* parent) const override
  {
    return new PortTooltip{
        doc, safe_cast<const Process::Inlet&>(*sourceElements.first()), parent};
  }

  bool matches(const InspectedObjects& objects) const override
  {
    return qobject_cast<const Process::Inlet*>(objects.first());
  }
};
class SCORE_PLUGIN_DATAFLOW_EXPORT OutletInspectorFactory final
    : public Inspector::InspectorWidgetFactory
{
  SCORE_CONCRETE("2479a7a1-8dbc-49d5-a146-3d29d5106cba")
public:
public:
  OutletInspectorFactory()
      : InspectorWidgetFactory{}
  {
  }

  QWidget* make(
      const InspectedObjects& sourceElements, const score::DocumentContext& doc,
      QWidget* parent) const override
  {
    return new PortTooltip{
        doc, safe_cast<const Process::Outlet&>(*sourceElements.first()), parent};
  }

  bool matches(const InspectedObjects& objects) const override
  {
    return qobject_cast<const Process::Outlet*>(objects.first());
  }
};
}
