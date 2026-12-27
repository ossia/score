#pragma once
#include <score/plugins/Interface.hpp>
#include <score/plugins/InterfaceList.hpp>

#include <QString>

#include <score_plugin_scenario_export.h>

#include <functional>
#include <vector>

class QWidget;
namespace Inspector
{
class InspectorWidgetBase;
class Section;
}
namespace score
{
struct DocumentContext;
}

namespace Scenario
{
class IntervalModel;

//! The inspector of an interval, for what plays this interval to add its fields.
struct IntervalInspectorParts
{
  const score::DocumentContext& context;
  Inspector::InspectorWidgetBase& inspector;
  Inspector::Section& timing;
  //! From top to bottom, between the timing and the output
  std::vector<QWidget*>& sections;
  Inspector::Section& output;
  //! Adds to the timing the speed of the interval, how long it is and its grid
  std::function<void()> addIntervalRows;
};

//! What holds an interval that is not in a scenario and gives it its place, such as
//! a clip: both have one inspector.
class SCORE_PLUGIN_SCENARIO_EXPORT IntervalInspectorExtension
    : public score::InterfaceBase
{
  SCORE_INTERFACE(IntervalInspectorExtension, "0f0b9c5a-6f59-4f43-9d0e-0b1b6d1b7a52")
public:
  ~IntervalInspectorExtension() override;

  [[nodiscard]] virtual bool matches(const IntervalModel& interval) const = 0;
  //! In the title, instead of "Interval"
  [[nodiscard]] virtual QString kind() const = 0;
  virtual void
  setup(const IntervalModel& interval, const IntervalInspectorParts& parts) const = 0;
};

class SCORE_PLUGIN_SCENARIO_EXPORT IntervalInspectorExtensionList final
    : public score::InterfaceList<IntervalInspectorExtension>
{
public:
  ~IntervalInspectorExtensionList() override;
  [[nodiscard]] const IntervalInspectorExtension* find(const IntervalModel& interval) const;
};
}
