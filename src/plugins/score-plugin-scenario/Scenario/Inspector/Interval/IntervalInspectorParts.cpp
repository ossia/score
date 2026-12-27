#include "IntervalInspectorParts.hpp"

namespace Scenario
{
IntervalInspectorExtension::~IntervalInspectorExtension() = default;
IntervalInspectorExtensionList::~IntervalInspectorExtensionList() = default;

const IntervalInspectorExtension*
IntervalInspectorExtensionList::find(const IntervalModel& interval) const
{
  for(const auto& ext : *this)
    if(ext.matches(interval))
      return &ext;
  return nullptr;
}
}
