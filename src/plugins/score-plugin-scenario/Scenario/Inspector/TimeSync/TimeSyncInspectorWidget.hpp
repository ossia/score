#pragma once

#include <Process/TimeValue.hpp>

#include <Inspector/InspectorWidgetBase.hpp>

#include <vector>

namespace Inspector
{
class InspectorSectionWidget;
}
class QToolButton;
namespace Scenario
{
class MetadataWidget;
class TriggerInspectorWidget;
class EventModel;
class TimeSyncModel;
/*!
 * \brief The TimeSyncInspectorWidget class
 *      Inherits from InspectorWidgetInterface. Manages an interface for an
 * TimeSync (Timebox) element.
 */
class TimeSyncInspectorWidget final : public Inspector::InspectorWidgetBase
{
public:
  explicit TimeSyncInspectorWidget(
      const TimeSyncModel& object, const score::DocumentContext& context,
      QWidget* parent);

private:
  void updateDisplayedValues();

  const TimeSyncModel& m_model;

  MetadataWidget* m_metadata{};
  QToolButton* m_autotrigger{};
  QToolButton* m_latch{};
  QToolButton* m_isStart{};
  TriggerInspectorWidget* m_trigwidg{};
};
}
