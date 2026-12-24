// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com

#include "AutomationInspectorWidget.hpp"

#include <State/Address.hpp>

#include <Automation/AutomationModel.hpp>
#include <Automation/Commands/SetAutomationMax.hpp>
#include <Inspector/InspectorLayout.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/path/Path.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/SpinBoxes.hpp>

#include <ossia/network/dataspace/dataspace_visitors.hpp>

#include <QCheckBox>
#include <QWidget>

#include <list>
#include <vector>

namespace Automation
{
static QString tweenHelp()
{
  return QObject::tr(
      "Tween\nChecked, the automation starts from the current value of the parameter. "
      "Otherwise it starts from the first point of the curve.");
}

InspectorWidget::InspectorWidget(
    const ProcessModel& automationModel, const score::DocumentContext& doc,
    QWidget* parent)
    : InspectorWidgetDelegate_T{automationModel, parent}
    , m_dispatcher{doc.commandStack}
{
  using namespace Device;
  using namespace Process;
  setObjectName("AutomationInspectorWidget");
  setParent(parent);

  setWindowTitle(tr("Range"));

  auto vlay = new Inspector::Layout{this};

  // Min / max
  m_minsb = new score::SpinBox<float>{this};
  m_maxsb = new score::SpinBox<float>{this};
  m_minsb->setValue(process().min());
  m_maxsb->setValue(process().max());

  vlay->addRow(tr("Minimum"), m_minsb);
  vlay->addRow(tr("Maximum"), m_maxsb);

  // Tween
  m_tween = new QCheckBox;
  m_tween->setObjectName(QStringLiteral("Tween"));
  score::setHelp(m_tween, tr("Tween"), tweenHelp());
  vlay->addRow(tr("Tween"), m_tween, nullptr);
  m_tween->setChecked(process().tween());
  con(process(), &ProcessModel::tweenChanged, m_tween, &QCheckBox::setChecked);
  connect(m_tween, &QCheckBox::toggled, this, &InspectorWidget::on_tweenChanged);

  con(process(), &ProcessModel::minChanged, m_minsb, &QDoubleSpinBox::setValue);
  con(process(), &ProcessModel::maxChanged, m_maxsb, &QDoubleSpinBox::setValue);

  connect(
      m_minsb, &QAbstractSpinBox::editingFinished, this,
      &InspectorWidget::on_minValueChanged);
  connect(
      m_maxsb, &QAbstractSpinBox::editingFinished, this,
      &InspectorWidget::on_maxValueChanged);
}

void InspectorWidget::on_minValueChanged()
{
  auto newVal = m_minsb->value();
  if(newVal != process().min())
  {
    auto cmd = new SetMin{process(), newVal};

    m_dispatcher.submit(cmd);
  }
}

void InspectorWidget::on_maxValueChanged()
{
  auto newVal = m_maxsb->value();
  if(newVal != process().max())
  {
    auto cmd = new SetMax{process(), newVal};

    m_dispatcher.submit(cmd);
  }
}
void InspectorWidget::on_tweenChanged()
{
  bool newVal = m_tween->checkState();
  if(newVal != process().tween())
  {
    auto cmd = new SetTween{process(), newVal};

    m_dispatcher.submit(cmd);
  }
}
}

namespace Gradient
{
InspectorWidget::InspectorWidget(
    const ProcessModel& proc, const score::DocumentContext& doc, QWidget* parent)
    : InspectorWidgetDelegate_T{proc, parent}
    , m_dispatcher{doc.commandStack}
{

  setObjectName("GradientInspectorWidget");
  setParent(parent);

  auto vlay = new Inspector::Layout{this};

  // Tween
  m_tween = new QCheckBox;
  m_tween->setObjectName(QStringLiteral("Tween"));
  score::setHelp(m_tween, tr("Tween"), Automation::tweenHelp());
  vlay->addRow(tr("Tween"), m_tween, nullptr);
  m_tween->setChecked(process().tween());
  con(process(), &ProcessModel::tweenChanged, m_tween, &QCheckBox::setChecked);
  connect(m_tween, &QCheckBox::toggled, this, &InspectorWidget::on_tweenChanged);
}

void InspectorWidget::on_tweenChanged()
{
  bool newVal = m_tween->checkState();
  if(newVal != process().tween())
  {
    auto cmd = new Gradient::SetGradientTween(process(), newVal);

    m_dispatcher.submit(cmd);
  }
}
}
