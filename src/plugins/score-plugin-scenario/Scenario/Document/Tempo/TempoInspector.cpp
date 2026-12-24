#include <Curve/Commands/MovePoint.hpp>
#include <Curve/Point/CurvePointModel.hpp>

#include <Scenario/Document/Tempo/TempoInspector.hpp>

#include <Inspector/InspectorLayout.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/widgets/SignalUtils.hpp>
#include <score/widgets/SpinBoxes.hpp>

#include <QDoubleSpinBox>
#include <QSignalBlocker>

#include <cmath>

namespace Scenario
{

TempoPointInspectorFactory::TempoPointInspectorFactory()
    : InspectorWidgetFactory{}
{
}

QWidget* TempoPointInspectorFactory::make(
    const InspectedObjects& sourceElements, const score::DocumentContext& doc,
    QWidget* parent) const
{
  return new TempoPointInspectorWidget{
      safe_cast<const Curve::PointModel&>(*sourceElements.first()), doc, parent};
}

bool TempoPointInspectorFactory::matches(const InspectedObjects& objects) const
{
  auto pt = qobject_cast<const Curve::PointModel*>(objects.first());
  if(pt)
    return qobject_cast<const Scenario::TempoProcess*>(pt->parent()->parent());
  else
    return false;
}

TempoPointInspectorWidget::TempoPointInspectorWidget(
    const Curve::PointModel& model, const score::DocumentContext& doc, QWidget* parent)
    : Curve::PointInspectorWidget{model, doc, parent}
    , m_dispatcher{doc.dispatcher}
{
  auto automModel_base = safe_cast<Scenario::TempoProcess*>(model.parent()->parent());

  auto& automModel = *automModel_base;
  m_Ymin = automModel.min;
  m_yFactor = automModel.max - m_Ymin;
  m_YBox = new QDoubleSpinBox{};
  m_YBox->setDecimals(4); // NOTE : settings ?
  m_YBox->setRange(automModel.min, automModel.max);
  m_YBox->setSingleStep(m_yFactor / 100);
  m_YBox->setValue(model.pos().y() * m_yFactor + m_Ymin);

  connect(
      m_YBox, SignalUtils::QDoubleSpinBox_valueChanged_double(), this,
      &TempoPointInspectorWidget::on_pointChanged);

  connect(
      m_YBox, SignalUtils::QDoubleSpinBox_valueChanged_double(), this,
      &TempoPointInspectorWidget::on_editFinished);

  m_layout->addRow(tr("Value"), m_YBox);
}

void TempoPointInspectorWidget::updateDisplayedValues()
{
  Curve::PointInspectorWidget::updateDisplayedValues();
  if(!m_model)
    return;
  // Leaves the text alone while the value it stands for is being typed
  const double value = m_model->pos().y() * m_yFactor + m_Ymin;
  if(std::abs(m_YBox->value() - value) <= 0.5 * std::pow(10., -m_YBox->decimals()))
    return;
  const QSignalBlocker block{m_YBox};
  m_YBox->setValue(value);
}

void TempoPointInspectorWidget::on_pointChanged(double d)
{
  if(!m_model)
    return;
  auto& model = *m_model;
  if(!score::showsOtherThan(*m_YBox, model.pos().y() * m_yFactor + m_Ymin))
    return;
  Curve::Point pos{model.pos().x(), (m_YBox->value() - m_Ymin) / m_yFactor};
  m_dispatcher.submit<Curve::MovePoint>(
      *safe_cast<Curve::Model*>(model.parent()), model.id(), pos);
}

void TempoPointInspectorWidget::on_editFinished()
{
  m_dispatcher.commit();
}
}
