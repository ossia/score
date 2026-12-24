#pragma once
#include <Inspector/InspectorWidgetBase.hpp>
#include <Inspector/InspectorWidgetFactoryInterface.hpp>

#include <score/plugins/Interface.hpp>
#include <score/selection/SelectionDispatcher.hpp>

#include <Process/Dataflow/Cable.hpp>

class QComboBox;
class QLabel;
namespace Dataflow
{
class CableWidget final : public Inspector::InspectorWidgetBase
{
  void showType(Process::CableType type);

  QComboBox* m_cableType{};
  QLabel* m_hint{};
  score::SelectionDispatcher m_selectionDispatcher;

public:
  CableWidget(
      const Process::Cable& cable, const score::DocumentContext& ctx, QWidget* parent);
};

class CableInspectorFactory final : public Inspector::InspectorWidgetFactory
{
  SCORE_CONCRETE("4b1a99aa-016e-440f-8ba6-24b961cff532")
public:
  CableInspectorFactory();

  QWidget* make(
      const InspectedObjects& sourceElements, const score::DocumentContext& doc,
      QWidget* parent) const override;

  bool matches(const InspectedObjects& objects) const override;
};
}
