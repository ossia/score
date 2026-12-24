#pragma once
#include <Process/Inspector/ProcessInspectorWidgetDelegate.hpp>

#include <Mapping/MappingModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
class QWidget;

namespace score
{
struct DocumentContext;
}
namespace State
{
struct AddressAccessor;
}
namespace Device
{
struct FullAddressAccessorSettings;
}
namespace Process
{
class AddressAccessorEditWidget;
}
namespace Explorer
{
class DeviceExplorerModel;
}
class QDoubleSpinBox;

namespace Mapping
{
class ProcessModel;
class InspectorWidget : public Process::InspectorWidgetDelegate_T<ProcessModel>
{
public:
  explicit InspectorWidget(
      const ProcessModel& object, const score::DocumentContext& context,
      QWidget* parent);

private:
  void on_sourceMinValueChanged();
  void on_sourceMaxValueChanged();

  void on_targetMinValueChanged();
  void on_targetMaxValueChanged();

  QDoubleSpinBox *m_sourceMin{}, *m_sourceMax{};

  QDoubleSpinBox *m_targetMin{}, *m_targetMax{};

  CommandDispatcher<> m_dispatcher;
};
}
