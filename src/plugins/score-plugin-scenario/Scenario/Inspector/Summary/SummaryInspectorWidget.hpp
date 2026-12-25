#pragma once
#include <Inspector/InspectorWidgetBase.hpp>

#include <Process/TimeValue.hpp>

#include <ossia/detail/hash_map.hpp>

#include <nano_observer.hpp>

#include <QPointer>
#include <QTimer>

#include <array>
#include <functional>
#include <utility>
#include <vector>
#include <verdigris>

namespace score
{
class QuantificationWidget;
}
class QCheckBox;
class QLabel;
namespace Inspector
{
class CheckedField;
class Section;
}
namespace Process
{
class ProcessModel;
}
namespace Scenario
{
class ColorButton;
class SharedTime;
class IntervalModel;
class TimeSyncModel;
class EventModel;

/**
 * @brief Several objects: what the intervals among them share, which can be
 * edited for all at once, and the list of the objects.
 */
class SummaryInspectorWidget final
    : public Inspector::InspectorWidgetBase
    , public Nano::Observer
{
  W_OBJECT(SummaryInspectorWidget)
public:
  SummaryInspectorWidget(
      const IdentifiedObjectAbstract* obj,
      const ossia::hash_set<const IntervalModel*>& intervals,
      const ossia::hash_set<const TimeSyncModel*>& timesyncs,
      const ossia::hash_set<const EventModel*>& events,
      std::size_t selected, const score::DocumentContext& context,
      QWidget* parent = nullptr);
  ~SummaryInspectorWidget() override;

  //! Shown once the selection stays the same for a moment: a rubber band changes
  //! it at each move of the mouse
  void update(const QList<const IdentifiedObjectAbstract*>&);

private:
  enum class Part
  {
    Timing,
    Intervals,
    Syncs,
    Events
  };
  Inspector::Section* section(const QString& title, Part part);

  //! `selected`: how many objects, without the event and the sync of a state
  void show(
      std::vector<const IntervalModel*> intervals,
      std::vector<const TimeSyncModel*> syncs, std::vector<const EventModel*> events,
      std::size_t selected);

  void showSelection();

  //! What was refused no longer matters
  void modelChanged();

  //! Reads the shared properties again, once per turn of the event loop
  void schedule();
  void refresh();

  //! The command of each interval, all of them undone together
  //! `effective`: whether anything has changed from the durations before
  using Before = std::vector<std::pair<const IntervalModel*, TimeVal>>;
  template <typename F>
  void edit(F&& makeCommand, bool (*effective)(const Before&) = nullptr);

  void on_processes(const Process::ProcessModel&);

  //! Those that have a duration of their own: not the direct transitions
  std::vector<QPointer<const IntervalModel>> m_intervals;

  std::vector<QPointer<const IntervalModel>> m_listed;
  //! The latest selection, which may not be shown yet
  std::vector<QPointer<const IdentifiedObjectAbstract>> m_selection;
  QTimer m_selectionTimer;
  //! Write again what the list says of each interval
  std::vector<std::function<void()>> m_rows;

  ColorButton* m_color{};
  QLabel* m_colorText{};
  SharedTime* m_duration{};
  SharedTime* m_min{};
  SharedTime* m_max{};
  Inspector::CheckedField* m_durationField{};
  Inspector::CheckedField* m_minField{};
  Inspector::CheckedField* m_maxField{};
  QCheckBox* m_hasMin{};
  QCheckBox* m_hasMax{};
  score::QuantificationWidget* m_quantization{};
  std::array<bool, 4> m_folded{};
  bool m_pending{};
};
}
