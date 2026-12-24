#pragma once
#include <Process/Inspector/ProcessInspectorWidgetDelegate.hpp>
#include <Process/Inspector/ProcessInspectorWidgetDelegateFactory.hpp>

#include <Explorer/Explorer/DeviceExplorerModel.hpp>

#include <Inspector/InspectorLayout.hpp>

#include <Pd/Commands/EditPd.hpp>
#include <Pd/PdProcess.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/widgets/MarginLess.hpp>

#include <QCheckBox>
#include <QLineEdit>
#include <QSpinBox>
#include <QVBoxLayout>
namespace Pd
{

class PdWidget final : public Process::InspectorWidgetDelegate_T<Pd::ProcessModel>
{
  W_OBJECT(PdWidget)
public:
  explicit PdWidget(
      const Pd::ProcessModel& object, const score::DocumentContext& context,
      QWidget* parent);

  void pressed() W_SIGNAL(pressed);
  void contextMenuRequested(QPoint p) W_SIGNAL(contextMenuRequested, p);

private:
  void reinit();
  void on_patchChange(const QString& newText);

  CommandDispatcher<> m_disp;
  const Pd::ProcessModel& m_proc;
  Explorer::DeviceExplorerModel& m_explorer;

  QString m_shown;
  score::MarginLess<QVBoxLayout> m_lay;
  QWidget m_portwidg;

  Inspector::Layout m_sublay;
  // After the widget they are in, which would delete them
  QLineEdit m_ledit;
  QSpinBox m_audioIn, m_audioOut;
  QCheckBox m_midiIn, m_midiOut;
};

class InspectorFactory final
    : public Process::InspectorWidgetDelegateFactory_T<ProcessModel, PdWidget>
{
  SCORE_CONCRETE("ac3f1317-1381-4a19-a10f-2e7ae711bf58")
};
}
