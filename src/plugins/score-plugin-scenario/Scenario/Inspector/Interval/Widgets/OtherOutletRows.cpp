#include "OtherOutletRows.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortListWidget.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/IntervalPorts.hpp>

#include <Inspector/InspectorLayout.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/tools/Bind.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>

#include <utility>

namespace Scenario
{
OtherOutletRows::OtherOutletRows(
    const IntervalModel& interval, const score::DocumentContext& ctx,
    Inspector::Layout& lay, QWidget* parent)
    : QObject{parent}
    , m_interval{&interval}
    , m_context{ctx}
    , m_layout{lay}
    , m_parent{parent}
    , m_rows{lay, *parent}
{
  con(ctx.document.commandStack(), &score::CommandStack::stackChanged, this, [this] {
    if(!std::exchange(m_pending, true))
      QMetaObject::invokeMethod(this, [this] { update(); }, Qt::QueuedConnection);
  });
  update();
}

OtherOutletRows::~OtherOutletRows() = default;

void OtherOutletRows::update()
{
  m_pending = false;
  if(!m_interval)
    return;
  std::vector<const Process::Outlet*> now;
  for(const auto& port : m_interval->otherOutlets)
    if(port && showsPorts(*m_interval, port->type()))
      now.push_back(port.get());
  if(now == m_shown)
    return;
  std::vector<int> from;
  for(const auto port : now)
  {
    const auto it = ossia::find(m_shown, port);
    from.push_back(it != m_shown.end() ? int(it - m_shown.begin()) : -1);
  }
  m_shown = std::move(now);
  m_rows.arrange(from, [this](int i) {
    Process::PortWidgetSetup::setupInInspector(
        *m_shown[i], m_context, m_layout, m_parent);
  });
}
}
