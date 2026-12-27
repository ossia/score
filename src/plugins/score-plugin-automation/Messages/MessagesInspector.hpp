#pragma once
#include <Process/Inspector/ProcessInspectorWidgetDelegate.hpp>
#include <Process/Inspector/ProcessInspectorWidgetDelegateFactory.hpp>

#include <QPointer>
#include <QTimer>

#include <Messages/MessagesModel.hpp>

class QFormLayout;
class QLabel;
class QTreeWidget;
class QTreeWidgetItem;

namespace Process
{
class AddressAccessorEditWidget;
}

namespace score
{
class TimeSpinBox;
}
namespace Explorer
{
class AddressValueWidget;
}

namespace Messages
{
class LaneTargets;
//! The addresses of the process, with what they do and whether they are muted,
//! and the selected messages
class InspectorWidget final : public Process::InspectorWidgetDelegate_T<ProcessModel>
{
public:
  InspectorWidget(
      const ProcessModel& model, const score::DocumentContext& doc, QWidget* parent);
  ~InspectorWidget() override;

private:
  void refresh();
  void refreshCount();
  void refreshProblems();
  void on_itemChanged(QTreeWidgetItem* item, int column);
  void removeSelected();
  std::vector<int32_t> selectedLanes() const;
  void submit(Change c);

  void makeSelection(QLayout& lay);
  void refreshSelection();
  void commitValue();
  void commitDate();
  void resizeEvent(QResizeEvent*) override;

  const score::DocumentContext& m_context;
  //! The timers and the fields that lose the focus come after its end
  QPointer<const ProcessModel> m_alive;
  LaneTargets* m_targets{};
  QTreeWidget* m_lanes{};
  QLabel* m_count{};
  Process::AddressAccessorEditWidget* m_add{};
  QWidget* m_selection{};
  QFormLayout* m_selectionLayout{};
  QLabel* m_selected{};
  score::TimeSpinBox* m_date{};
  Explorer::AddressValueWidget* m_value{};
  State::AddressAccessor m_valueAddress;
  ossia::val_type m_valueType{ossia::val_type::NONE};
  //! A value typed or dragged is one undo step
  QTimer m_valueEdited;
  //! The places of the messages whose value is edited
  std::vector<int64_t> m_edited;
  //! Edited, then others were selected
  std::optional<Change> m_pending;
  QTimer m_selectionChanged;
  bool m_refreshing{};
};

class InspectorFactory final
    : public Process::InspectorWidgetDelegateFactory_T<ProcessModel, InspectorWidget>
{
  SCORE_CONCRETE("0f0dd7f2-7a0f-4a6e-9c0c-3a4bb2ab5b0e")
};
}
