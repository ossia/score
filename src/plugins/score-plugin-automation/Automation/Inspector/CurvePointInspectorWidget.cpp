// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "CurvePointInspectorWidget.hpp"

#include <Process/TimeValue.hpp>

#include <Curve/Commands/MovePoint.hpp>
#include <Curve/Commands/UpdateCurve.hpp>
#include <Curve/CurveModel.hpp>
#include <Curve/Palette/CurvePaletteBaseStates.hpp>
#include <Curve/Palette/CurvePoint.hpp>
#include <Curve/Point/CurvePointModel.hpp>

#include <Automation/AutomationModel.hpp>
#include <Inspector/InspectorLayout.hpp>
#include <Inspector/InspectorWidgetBase.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/OngoingCommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/tools/Bind.hpp>
#include <score/model/ModelMetadata.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/InspectorSection.hpp>
#include <score/widgets/SignalUtils.hpp>
#include <score/widgets/TimeSpinBox.hpp>

#include <QLineEdit>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include <cmath>
#include <list>

namespace
{
bool shows(const QDoubleSpinBox& box, double value)
{
  return std::abs(box.value() - value) <= 0.5 * std::pow(10., -box.decimals());
}

//! Leaves the text alone while the value it stands for is being typed
void showValue(QDoubleSpinBox& box, double value)
{
  if(shows(box, value))
    return;
  const QSignalBlocker block{box};
  box.setValue(value);
}
}

namespace Curve
{
PointInspectorWidget::PointInspectorWidget(
    const Curve::PointModel& model, const score::DocumentContext& doc, QWidget* parent)
    : InspectorWidgetBase{model, doc, parent, tr("Curve point")}
    , m_model{&model}
{
  setObjectName("CurvePointInspectorWidget");
  setParent(parent);

  auto cm = safe_cast<Curve::Model*>(model.parent());
  auto process_base = qobject_cast<Process::ProcessModel*>(cm->parent());
  m_duration = process_base->duration();

  auto form = new Inspector::Form;
  m_layout = &form->rows();
  updateAreaLayout({form});

  // Which curve, and which of its points
  {
    auto curve = new QLineEdit;
    curve->setEnabled(false);
    auto show = [this, cm, process_base, curve] {
      if(!m_model)
        return;
      int index = 1;
      for(const Curve::PointModel* pt : cm->points())
        if(pt->pos().x() < m_model->pos().x())
          index++;
      curve->setText(tr("%1, %2 of %3")
                         .arg(process_base->metadata().getName())
                         .arg(index)
                         .arg(cm->points().size()));
    };
    show();
    con(process_base->metadata(), &score::ModelMetadata::NameChanged, curve, show);
    con(*cm, &Curve::Model::changed, curve, show);
    m_layout->addRow(tr("Curve"), curve);
  }

  // x box
  m_XBox = new score::TimeSpinBox;
  m_XBox->setObjectName(QStringLiteral("PointTime"));
  m_XBox->setAccessibleName(tr("Time"));
  m_XBox->setMaximumTime(m_duration);
  m_XBox->setEnabled(false);
  score::setHelp(
      m_XBox, tr("Time"), tr("Time\nWhen the point is reached, from the start of the "
                            "process."));
  m_timeField = new Inspector::CheckedField{m_XBox};
  PointInspectorWidget::updateDisplayedValues();

  con(model, &Curve::PointModel::posChanged, this, [this] {
    m_timeField->accept();
    updateDisplayedValues();
  });
  con(*process_base, &Process::ProcessModel::durationChanged, this,
      [this](const TimeVal& t) {
    m_duration = t;
    m_XBox->setMaximumTime(t);
    updateDisplayedValues();
  });

  m_layout->addRow(tr("Time"), m_timeField);
}

void PointInspectorWidget::updateDisplayedValues()
{
  if(!m_model)
    return;
  const TimeVal t{int64_t(std::llround(m_model->pos().x() * double(m_duration.impl)))};
  if(t != m_XBox->time())
    m_XBox->setTime(t);
}
}
namespace Automation
{
PointInspectorWidget::PointInspectorWidget(
    const Curve::PointModel& model, const score::DocumentContext& doc, QWidget* parent)
    : Curve::PointInspectorWidget{model, doc, parent}
    , m_moveState{new Curve::StateBase{}}
    , m_moveX{*qobject_cast<Curve::Model*>(model.parent()), nullptr, doc.commandStack}
    , m_dispatcher{doc.dispatcher}
    , m_automation{
          *safe_cast<Automation::ProcessModel*>(model.parent()->parent())}
{
  ((QObject*)m_moveState)->setParent(this);
  m_moveX.setCurveState(m_moveState);
  connect(
      m_XBox, &score::TimeSpinBox::editingFinished, this,
      &PointInspectorWidget::on_editXFinished);

  // y  box
  m_XBox->setEnabled(true);
  m_YBox = new QDoubleSpinBox{};
  m_YBox->setDecimals(4); // NOTE : settings ?
  showRange();
  con(m_automation, &Automation::ProcessModel::minChanged, this,
      &PointInspectorWidget::showRange);
  con(m_automation, &Automation::ProcessModel::maxChanged, this,
      &PointInspectorWidget::showRange);

  connect(
      m_YBox, SignalUtils::QDoubleSpinBox_valueChanged_double(), this,
      &PointInspectorWidget::on_pointYChanged);

  connect(
      m_YBox, &QSpinBox::editingFinished, this, &PointInspectorWidget::on_editYFinished);

  m_layout->addRow(tr("Value"), m_YBox);

  // y en %
  /*    auto widgP = new QWidget;
        auto hlayP = new QHBoxLayout{widgP};
        auto spinP = new QDoubleSpinBox{};
        spinP->setRange(automModel.min(), automModel.max());
        spinP->setSingleStep(m_yFactor/100);
        spinP->setValue(m_model.pos().y());

        hlayP->addWidget(new QLabel{"value %"});
        hlayP->addWidget(spinP);

        vec.push_back(widgP);
    */
}

// Not when the point moves: a new range stops the arrow held down
void PointInspectorWidget::showRange()
{
  m_Ymin = m_automation.min();
  m_yFactor = m_automation.max() - m_Ymin;
  {
    const QSignalBlocker block{m_YBox};
    m_YBox->setRange(m_automation.min(), m_automation.max());
    m_YBox->setSingleStep(m_yFactor / 100);
  }
  // With an empty range, a value says nothing about the height of the point
  m_YBox->setEnabled(m_yFactor != 0.);
  updateDisplayedValues();
}

void PointInspectorWidget::updateDisplayedValues()
{
  Curve::PointInspectorWidget::updateDisplayedValues();
  if(!m_model)
    return;
  showValue(*m_YBox, m_model->pos().y() * m_yFactor + m_Ymin);
}

void PointInspectorWidget::movePointTo(double x)
{
  if(!m_model)
    return;
  Curve::Point pos{x, m_model->pos().y()};
  m_dispatcher.submit<Curve::MovePoint>(
      *safe_cast<Curve::Model*>(m_model->parent()), m_model->id(), pos);
}

void PointInspectorWidget::on_editXFinished()
{
  if(!m_model)
    return;

  auto& model = *m_model;
  if(m_duration.impl <= 0)
    return;
  const double new_x = double(m_XBox->time().impl) / double(m_duration.impl);
  Curve::Point pos{new_x, m_model->pos().y()};
  // The command leaves the point where it is
  if(std::abs(pos.x() - model.pos().x()) < Curve::MovePoint::minimumMove)
  {
    m_timeField->accept();
    updateDisplayedValues();
    return;
  }

  auto simpleMove = [this, new_x] {
    movePointTo(new_x);
    m_dispatcher.commit();
  };

  // Try to handle all the simple cases:
  auto& curve = *qobject_cast<Curve::Model*>(model.parent());
  if(!model.previous())
  {
    if(!model.following())
    {
      return simpleMove();
    }
    else
    {
      // Moving in the first segment
      auto& next_seg = curve.segments().at(*model.following());
      if(new_x < next_seg.end().x())
      {
        return simpleMove();
      }
    }
  }

  if(!model.following())
  {
    SCORE_ASSERT(model.previous()); // We know that from the previous if

    auto& prev_seg = curve.segments().at(*model.previous());
    if(new_x > prev_seg.start().x())
    {
      return simpleMove();
    }
  }

  if(model.previous() && model.following())
  {
    auto& prev_seg = curve.segments().at(*model.previous());
    auto& next_seg = curve.segments().at(*model.following());
    if(new_x > prev_seg.start().x() && new_x < next_seg.end().x())
    {
      return simpleMove();
    }
  }
  // Past another point: the point stays where it is
  updateDisplayedValues();
  m_timeField->refuse(tr("Refused: past another point."));
  return;

  m_model = nullptr;

  m_moveState->clickedPointId.previous = model.previous();
  m_moveState->clickedPointId.following = model.following();

  m_moveState->currentPoint = pos;

  if(!m_startedEditing)
  {
    m_startedEditing = true;
  }

  m_moveX.press();
  m_moveX.move();
  m_moveX.release();
  m_startedEditing = false;

  QTimer::singleShot(1, [&ctx = this->context(), &curve, pos] {
    // Find the point that is at the specified position and select it
    for(const Curve::PointModel* pt : curve.points())
    {
      if(pt->pos() == pos)
      {
        score::SelectionDispatcher disp{ctx.selectionStack};
        disp.select(*pt);
        return;
      }
    }
  });
}

void PointInspectorWidget::on_pointYChanged(double d)
{
  if(!m_model || m_yFactor == 0.)
    return;
  // Return tells of the value even when it is the same
  if(shows(*m_YBox, m_model->pos().y() * m_yFactor + m_Ymin))
    return;
  Curve::Point pos{m_model->pos().x(), (m_YBox->value() - m_Ymin) / m_yFactor};
  m_dispatcher.submit<Curve::MovePoint>(
      *safe_cast<Curve::Model*>(m_model->parent()), m_model->id(), pos);
}

void PointInspectorWidget::on_editYFinished()
{
  m_dispatcher.commit();
}
}
