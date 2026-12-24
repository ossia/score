// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com

#include "MappingInspectorWidget.hpp"

#include <Inspector/InspectorLayout.hpp>
#include <Mapping/Commands/MinMaxCommands.hpp>
#include <Mapping/MappingModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/path/Path.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/SpinBoxes.hpp>

#include <QAbstractSpinBox>
#include <QWidget>

#include <list>
#include <vector>

namespace Mapping
{
InspectorWidget::InspectorWidget(
    const ProcessModel& mappingModel, const score::DocumentContext& doc, QWidget* parent)
    : InspectorWidgetDelegate_T{mappingModel, parent}
    , m_dispatcher{doc.commandStack}
{
  using namespace Device;
  using namespace Process;
  setObjectName("MappingInspectorWidget");
  setParent(parent);

  setWindowTitle(tr("Range"));

  auto lay = new Inspector::Layout{this};
  {
    m_sourceMin = new score::SpinBox<float>;
    m_sourceMax = new score::SpinBox<float>;
    m_sourceMin->setValue(process().sourceMin());
    m_sourceMax->setValue(process().sourceMax());
    lay->addRow(tr("Source min"), m_sourceMin);
    lay->addRow(tr("Source max"), m_sourceMax);

    con(process(), &ProcessModel::sourceMinChanged, m_sourceMin,
        &QDoubleSpinBox::setValue);
    con(process(), &ProcessModel::sourceMaxChanged, m_sourceMax,
        &QDoubleSpinBox::setValue);

    connect(
        m_sourceMin, &QAbstractSpinBox::editingFinished, this,
        &InspectorWidget::on_sourceMinValueChanged);
    connect(
        m_sourceMax, &QAbstractSpinBox::editingFinished, this,
        &InspectorWidget::on_sourceMaxValueChanged);
  }

  {
    m_targetMin = new score::SpinBox<float>;
    m_targetMax = new score::SpinBox<float>;
    m_targetMin->setValue(process().targetMin());
    m_targetMax->setValue(process().targetMax());
    lay->addRow(tr("Target min"), m_targetMin);
    lay->addRow(tr("Target max"), m_targetMax);

    con(process(), &ProcessModel::targetMinChanged, m_targetMin,
        &QDoubleSpinBox::setValue);
    con(process(), &ProcessModel::targetMaxChanged, m_targetMax,
        &QDoubleSpinBox::setValue);

    connect(
        m_targetMin, &QAbstractSpinBox::editingFinished, this,
        &InspectorWidget::on_targetMinValueChanged);
    connect(
        m_targetMax, &QAbstractSpinBox::editingFinished, this,
        &InspectorWidget::on_targetMaxValueChanged);
  }
}

void InspectorWidget::on_sourceMinValueChanged()
{
  if(score::showsOtherThan(*m_sourceMin, process().sourceMin()))
  {
    auto cmd = new SetMappingSourceMin{process(), m_sourceMin->value()};

    m_dispatcher.submit(cmd);
  }
}

void InspectorWidget::on_sourceMaxValueChanged()
{
  if(score::showsOtherThan(*m_sourceMax, process().sourceMax()))
  {
    auto cmd = new SetMappingSourceMax{process(), m_sourceMax->value()};

    m_dispatcher.submit(cmd);
  }
}

void InspectorWidget::on_targetMinValueChanged()
{
  if(score::showsOtherThan(*m_targetMin, process().targetMin()))
  {
    auto cmd = new SetMappingTargetMin{process(), m_targetMin->value()};

    m_dispatcher.submit(cmd);
  }
}

void InspectorWidget::on_targetMaxValueChanged()
{
  if(score::showsOtherThan(*m_targetMax, process().targetMax()))
  {
    auto cmd = new SetMappingTargetMax{process(), m_targetMax->value()};

    m_dispatcher.submit(cmd);
  }
}
}
