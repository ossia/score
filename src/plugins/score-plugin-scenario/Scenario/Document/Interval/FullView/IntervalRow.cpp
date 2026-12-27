#include "IntervalRow.hpp"

namespace Scenario
{
IntervalRow::IntervalRow(QGraphicsItem* parent)
    : QGraphicsItem{parent}
{
}
IntervalRow::~IntervalRow() = default;
void IntervalRow::setSlots(std::vector<SlotArea>) { }
IntervalRowFactory::~IntervalRowFactory() = default;
IntervalRowFactoryList::~IntervalRowFactoryList() = default;

IntervalRow*
IntervalRowFactoryList::make(const IntervalModel& interval, QGraphicsItem* parent) const
{
  for(const auto& factory : *this)
    if(const auto row = factory.make(interval, parent))
      return row;
  return nullptr;
}
}
