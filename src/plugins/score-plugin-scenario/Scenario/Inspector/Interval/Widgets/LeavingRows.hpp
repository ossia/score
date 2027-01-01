#pragma once
#include <Process/Dataflow/PortType.hpp>

#include <QObject>
#include <QPointer>

#include <array>

class QLabel;
class QWidget;
namespace Inspector
{
class Layout;
}
namespace score
{
struct DocumentContext;
}

namespace Scenario
{
class IntervalModel;

//! What leaves an interval without an outlet of its own: a row for each other type than
//! sound that goes up through it, with the processes that it comes from.
class LeavingRows final : public QObject
{
public:
  LeavingRows(
      const IntervalModel& interval, const score::DocumentContext& ctx,
      Inspector::Layout& lay, QWidget* parent);
  ~LeavingRows() override;

private:
  struct Row
  {
    Process::PortType type{};
    QLabel* from{};
    QWidget* label{};
  };
  void update();

  QPointer<const IntervalModel> m_interval;
  const score::DocumentContext& m_context;
  std::array<Row, 3> m_rows;
  bool m_pending{};
};
}
