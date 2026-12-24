#pragma once
#include <Inspector/InspectorWidgetBase.hpp>

#include <ossia/detail/hash_map.hpp>

#include <QPointer>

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
class SummaryInspectorWidget final : public Inspector::InspectorWidgetBase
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

  void update(const QList<const IdentifiedObjectAbstract*>&);

private:
  //! `selected`: how many objects, without the event and the sync of a state
  void show(
      std::vector<const IntervalModel*> intervals,
      std::vector<const TimeSyncModel*> syncs, std::vector<const EventModel*> events,
      std::size_t selected);

  //! What was refused no longer matters
  void modelChanged();

  //! Reads the shared properties again, once per turn of the event loop
  void schedule();
  void refresh();

  //! The command of each interval, all of them undone together
  template <typename F>
  void edit(F&& makeCommand);

  //! Those that have a duration of their own: not the direct transitions
  std::vector<QPointer<const IntervalModel>> m_intervals;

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
  bool m_pending{};
};
}
