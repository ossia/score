#pragma once
#include <score/widgets/FormRows.hpp>

#include <QObject>
#include <QPointer>

#include <vector>

class QWidget;
namespace Inspector
{
class Layout;
}
namespace Process
{
class Outlet;
}
namespace score
{
struct DocumentContext;
}

namespace Scenario
{
class IntervalModel;

//! Under that of the sound, the outlets of an interval which are shown
class OtherOutletRows final : public QObject
{
public:
  OtherOutletRows(
      const IntervalModel& interval, const score::DocumentContext& ctx,
      Inspector::Layout& lay, QWidget* parent);
  ~OtherOutletRows() override;

private:
  void update();

  QPointer<const IntervalModel> m_interval;
  const score::DocumentContext& m_context;
  Inspector::Layout& m_layout;
  QWidget* m_parent{};
  Inspector::FormRows m_rows;
  std::vector<const Process::Outlet*> m_shown;
  bool m_pending{};
};
}
