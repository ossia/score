// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "DurationSectionWidget.hpp"

#include <Process/TimeValue.hpp>

#include <Scenario/Application/ScenarioEditionSettings.hpp>
#include <Scenario/Commands/Interval/ResizeInterval.hpp>
#include <Scenario/Commands/Interval/SetMaxDuration.hpp>
#include <Scenario/Commands/Interval/SetMinDuration.hpp>
#include <Scenario/Document/DisplayedElements/DisplayedElementsPresenter.hpp>
#include <Scenario/Document/Interval/IntervalDurations.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Inspector/Interval/IntervalInspectorWidget.hpp>
#include <Scenario/Process/ScenarioInterface.hpp>

#include <Inspector/InspectorLayout.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/OngoingCommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/Identifier.hpp>
#include <score/model/path/Path.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/std/Optional.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/MarginLess.hpp>
#include <score/widgets/TimeSpinBox.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>
#include <core/document/DocumentPresenter.hpp>

#include <QCheckBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QLineEdit>
#include <QStackedWidget>
#include <QString>
#include <QWidget>
#include <qnamespace.h>

#include <chrono>
namespace Scenario
{
/* TODO improve this
template<typename Create, typename Update>
class OngoingAbstractCommandDispatcher final : public ICommandDispatcher
{
public:
  OngoingAbstractCommandDispatcher(Create&& create, Update&& update, const
score::CommandStackFacade& stack) : ICommandDispatcher{stack} ,
m_create{create} , m_update{update}
  {
  }

  template<typename... Args>
  void submit(Args&&... args)
  {
    if (!m_cmd)
    {
      stack().disableActions();
      m_cmd.reset(m_create(args...));
      m_cmd->redo(stack().context());
    }
    else
    {
      update(*m_cmd);
      m_update(*m_cmd, std::forward<Args>(args)...);
      m_cmd->redo(stack().context());
    }
  }

  void commit()
  {
    if (m_cmd)
    {
      SendStrategy::Quiet::send(stack(), m_cmd.release());
      stack().enableActions();
    }
  }

  void rollback()
  {
    if (m_cmd)
    {
      m_cmd->undo(stack().context());
      stack().enableActions();
    }
    m_cmd.reset();
  }

private:
  Create m_create;
  Update m_update;
  std::unique_ptr<score::Command> m_cmd;
};
*/
class EditionGrid : public QWidget
{
public:
  EditionGrid(
      const IntervalModel& m, const score::DocumentContext& fac, Inspector::Layout& lay,
      const Scenario::EditionSettings& set, bool held)
      : m_model{m}
      , m_form{lay}
      , m_dur{m.duration}
      , m_editionSettings{set}
      , m_moveFactory{fac.app.interfaces<IntervalResizerList>().find(m)}
      , m_dispatcher{fac.dispatcher}
      , m_simpleDispatcher{fac.commandStack}
  {
    using namespace score;
    auto editableGrid = &lay;

    if(!held)
    {
      m_startSpin = new TimeSpinBox{this};
      m_startSpin->setEnabled(false);
      m_startSpin->setTime(m.date());
      con(m, &IntervalModel::dateChanged, m_startSpin,
          [s = m_startSpin](const TimeVal& t) { s->setTime(t); });
      editableGrid->addRow(tr("Start"), m_startSpin);
    }

    // SPINBOXES
    m_minSpin = new TimeSpinBox{this};
    m_maxSpin = new TimeSpinBox{this};
    m_valueSpin = new TimeSpinBox{this};
    m_valueSpin->setEnabled(bool(m_moveFactory));
    m_maxSpin->setTime(m_dur.maxDuration());
    m_minSpin->setTime(m_dur.minDuration());
    m_valueSpin->setTime(m_dur.defaultDuration());

    // CHECKBOXES
    m_minNonNullBox = new QCheckBox;
    m_maxFiniteBox = new QCheckBox;

    m_minNonNullBox->setChecked(!m_dur.isMinNull());
    m_maxFiniteBox->setChecked(!m_dur.isMaxInfinite());

    connect(
        m_minNonNullBox, &QCheckBox::toggled, this, &EditionGrid::on_minNonNullToggled);

    connect(
        m_maxFiniteBox, &QCheckBox::toggled, this, &EditionGrid::on_maxFiniteToggled);

    // DISPLAY
    auto noValue = [](const QString& text) {
      auto l = new QLineEdit;
      l->setPlaceholderText(text);
      l->setEnabled(false);
      return l;
    };
    m_minNull = noValue(tr("None"));
    m_maxInfinity = noValue(tr("No limit"));

    score::setHelp(
        m_valueSpin, tr("Duration"),
        tr("Duration\nThe duration of the interval, as written in the score."));
    score::setHelp(
        m_minSpin, tr("Minimum"),
        tr("Minimum\nThe trigger at the end of the interval is not evaluated before "
           "this duration."));
    score::setHelp(
        m_maxSpin, tr("Maximum"),
        tr("Maximum\nThe trigger at the end of the interval happens on its own after "
           "this duration."));
    score::setHelp(m_minNonNullBox, tr("Minimum"), tr("Have a minimum duration"));
    score::setHelp(m_maxFiniteBox, tr("Maximum"), tr("Have a maximum duration"));

    m_valueField = new Inspector::CheckedField{m_valueSpin};
    editableGrid->addRow(held ? tr("Full length") : tr("Duration"), m_valueField);
    if(held)
      score::setHelp(
          m_valueSpin, tr("Full length"),
          tr("Full length\nHow long the whole content is, with what the clip does "
             "not play of it."));

    auto minstack = m_minStack = new QStackedWidget;
    minstack->addWidget(m_minNull);
    minstack->addWidget(m_minSpin);
    minstack->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    m_minField = new Inspector::CheckedField{minstack};
    editableGrid->addRow(tr("Minimum"), m_minNonNullBox, m_minField);

    auto maxstack = m_maxStack = new QStackedWidget;
    maxstack->addWidget(m_maxInfinity);
    maxstack->addWidget(m_maxSpin);
    maxstack->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    m_maxField = new Inspector::CheckedField{maxstack};
    editableGrid->addRow(tr("Maximum"), m_maxFiniteBox, m_maxField);

    connect(
        m_valueSpin, &TimeSpinBox::editingFinished, this,
        &EditionGrid::on_durationsChanged);
    connect(
        m_minSpin, &TimeSpinBox::editingFinished, this,
        &EditionGrid::on_durationsChanged);
    connect(
        m_maxSpin, &TimeSpinBox::editingFinished, this,
        &EditionGrid::on_durationsChanged);

    m_min = m_model.duration.minDuration();
    m_max = m_model.duration.maxDuration();

    con(m_dur, &IntervalDurations::minNullChanged, this,
        &EditionGrid::on_modelMinNullChanged);
    con(m_dur, &IntervalDurations::maxInfiniteChanged, this,
        &EditionGrid::on_modelMaxInfiniteChanged);
    on_modelRigidityChanged(m_model.duration.isRigid());

    // We disable changing duration for the full view unless
    // it is the top-level one, because else
    // it may cause unexpected changes in parent scenarios.
    auto mod_del = dynamic_cast<Scenario::ScenarioDocumentModel*>(
        &fac.document.model().modelDelegate());
    if(!held && isInFullView(m_model) && &m_model != &mod_del->baseInterval())
    {
      m_valueSpin->setEnabled(false);
    }
  }

  ~EditionGrid()
  {
    if(m_resizeCommand)
      delete m_resizeCommand;
  }
  void defaultDurationSpinboxChanged(ossia::time_value val)
  {
    if(m_moveFactory)
    {
      if(m_resizeCommand)
      {
        m_moveFactory->update(*m_resizeCommand, m_model, val);
        m_dispatcher.stack().apply(*m_resizeCommand, m_nested);
      }
      else
      {
        m_resizeCommand = m_moveFactory->make(
            m_model, val, m_editionSettings.expandMode(), LockMode::Free);
        if(m_resizeCommand)
          m_dispatcher.stack().apply(*m_resizeCommand, m_nested);
      }
    }
  }

  //! A rigid interval has no Min and Max: their rows go, spacing included
  void on_modelRigidityChanged(bool b)
  {
    m_form.setRowVisible(m_minField, !b);
    m_form.setRowVisible(m_maxField, !b);
    if(!b)
    {
      on_modelMinNullChanged(m_dur.isMinNull());
      on_modelMaxInfiniteChanged(m_dur.isMaxInfinite());
    }
  }

  void on_modelMinNullChanged(bool b)
  {
    m_minField->accept();
    {
      QSignalBlocker block{m_minNonNullBox};
      m_minNonNullBox->setChecked(!b);
    }
    m_minStack->setCurrentIndex(b ? 0 : 1);
  }

  void on_modelMaxInfiniteChanged(bool b)
  {
    m_maxField->accept();
    {
      QSignalBlocker block{m_maxFiniteBox};
      m_maxFiniteBox->setChecked(!b);
    }
    m_maxStack->setCurrentIndex(b ? 0 : 1);
  }

  void on_modelDefaultDurationChanged(const TimeVal& dur)
  {
    m_valueField->accept();
    m_minField->accept();
    m_maxField->accept();
    if(dur == m_valueSpin->time())
      return;

    m_valueSpin->setTime(dur);
  }

  void on_modelMinDurationChanged(const TimeVal& dur)
  {
    m_minField->accept();
    if(dur == m_minSpin->time())
      return;

    m_minSpin->setTime(dur);
    m_min = dur;
  }

  void on_modelMaxDurationChanged(const TimeVal& dur)
  {
    m_maxField->accept();
    if(dur == m_maxSpin->time())
      return;

    m_maxSpin->setTime(dur);
    m_max = dur;
  }

  void on_durationsChanged()
  {
    // Each reads what it was given before a command changes the fields
    const auto value = m_valueSpin->time();
    const auto min = m_minSpin->time();
    const auto max = m_maxSpin->time();
    if(m_dur.defaultDuration() != value)
    {
      defaultDurationSpinboxChanged(value);
      if(m_resizeCommand)
        m_dispatcher.stack().push(m_resizeCommand, std::move(m_nested));
      m_resizeCommand = nullptr;
      check(
          *m_valueField, m_dur.defaultDuration() == value,
          tr("Limited by the objects around it."));
    }
    else if(m_dur.minDuration() != min)
    {
      minDurationSpinboxChanged(min);
      m_dispatcher.commit();
      check(
          *m_minField, m_dur.minDuration() == min,
          tr("Refused: the duration has to be longer."));
    }
    else if(m_dur.maxDuration() != max)
    {
      maxDurationSpinboxChanged(max);
      m_dispatcher.commit();
      check(
          *m_maxField, m_dur.maxDuration() == max,
          tr("Refused: shorter than the duration."));
    }

    // What the interval did not take, such as a minimum above its duration
    m_valueSpin->setTime(m_dur.defaultDuration());
    m_minSpin->setTime(m_dur.minDuration());
    m_maxSpin->setTime(m_dur.maxDuration());
  }

  static void check(Inspector::CheckedField& field, bool accepted, const QString& reason)
  {
    if(accepted)
      field.accept();
    else
      field.refuse(reason);
  }

  void on_minNonNullToggled(bool val)
  {
    m_minStack->setCurrentIndex(val ? 1 : 0);

    m_min = !val ? m_dur.minDuration() : m_min;

    auto cmd = new Scenario::Command::SetMinDuration(m_model, m_min, !val);

    m_simpleDispatcher.submit(cmd);
  }

  void on_maxFiniteToggled(bool val)
  {
    m_maxStack->setCurrentIndex(val ? 1 : 0);

    m_max = !val ? m_dur.maxDuration() : m_dur.defaultDuration() * 1.2;

    auto cmd = new Scenario::Command::SetMaxDuration(m_model, m_max, !val);

    m_simpleDispatcher.submit(cmd);
  }

  void minDurationSpinboxChanged(ossia::time_value val)
  {
    using namespace Scenario::Command;
    if(val < m_model.duration.defaultDuration())
    {
      m_dispatcher.submit<SetMinDuration>(m_model, val, !m_minNonNullBox->isChecked());
    }
  }

  void maxDurationSpinboxChanged(ossia::time_value val)
  {
    using namespace Scenario::Command;
    if(val >= m_model.duration.defaultDuration())
    {
      m_dispatcher.submit<SetMaxDuration>(m_model, val, !m_maxFiniteBox->isChecked());
    }
  }

  const IntervalModel& m_model;
  Inspector::Layout& m_form;
  const IntervalDurations& m_dur;
  const Scenario::EditionSettings& m_editionSettings;
  IntervalResizer* m_moveFactory{};
  score::Command* m_resizeCommand{};
  score::NestedCommands m_nested;

  score::TimeSpinBox* m_startSpin{};
  score::TimeSpinBox* m_valueSpin{};
  Inspector::CheckedField* m_valueField{};

  QCheckBox* m_minNonNullBox{};
  QLineEdit* m_minNull{};
  score::TimeSpinBox* m_minSpin{};

  QCheckBox* m_maxFiniteBox{};
  QLineEdit* m_maxInfinity{};
  score::TimeSpinBox* m_maxSpin{};

  QStackedWidget* m_minStack{};
  Inspector::CheckedField* m_minField{};
  QStackedWidget* m_maxStack{};
  Inspector::CheckedField* m_maxField{};

  TimeVal m_max;
  TimeVal m_min;

  OngoingCommandDispatcher& m_dispatcher;
  CommandDispatcher<> m_simpleDispatcher;
};
/*

class PlayGrid : public QWidget
{
public:
  PlayGrid(const IntervalDurations& dur) : m_dur{dur}
  {
    auto playingGrid = new score::MarginLess<QGridLayout>(this);

    m_minLab = new TextLabel{m_dur.minDuration().toString(), this};
    m_maxLab = new TextLabel{m_dur.maxDuration().toString(), this};
    m_defaultLab = new TextLabel{m_dur.defaultDuration().toString(), this};
    m_currentPosLab = new TextLabel{this};

    on_progress(m_dur.playPercentage());

    playingGrid->addWidget(new TextLabel(tr("Default Duration")), 0, 0, 1, 1);
    playingGrid->addWidget(m_defaultLab, 0, 1, 1, 1);
    playingGrid->addWidget(new TextLabel(tr("Min Duration")), 1, 0, 1, 1);
    playingGrid->addWidget(m_minLab, 1, 1, 1, 1);
    playingGrid->addWidget(new TextLabel(tr("Max Duration")), 2, 0, 1, 1);
    playingGrid->addWidget(m_maxLab, 2, 1, 1, 1);
    playingGrid->addWidget(new TextLabel{tr("Progress")}, 3, 0, 1, 1);
    playingGrid->addWidget(m_currentPosLab, 3, 1, 1, 1);

    con(m_dur, &IntervalDurations::playPercentageChanged, this,
        &PlayGrid::on_progress);
  }

  void on_progress(double p)
  {
    auto coeff = m_dur.isMaxInfinite() ? m_dur.defaultDuration().msec()
                                       : m_dur.maxDuration().msec();
    m_currentPosLab->setText(
        QString::number(p * coeff / 1000) + QString(" s"));
  }

  void on_modelRigidityChanged(bool b)
  {

    m_minLab->setHidden(b);
    m_maxLab->setHidden(b);
  }

  void on_modelDefaultDurationChanged(const TimeVal& dur)
  {
    m_defaultLab->setText(dur.toString());
  }

  void on_modelMinDurationChanged(const TimeVal& dur)
  {
    m_minLab->setText(dur.toString());
  }

  void on_modelMaxDurationChanged(const TimeVal& dur)
  {
    m_maxLab->setText(dur.toString());
  }

private:
  const IntervalDurations& m_dur;

  QLabel* m_maxLab{};
  QLabel* m_minLab{};
  QLabel* m_defaultLab{};
  QLabel* m_currentPosLab{};
};
*/
DurationWidget::DurationWidget(
    const Scenario::EditionSettings& set, Inspector::Layout& lay,
    IntervalInspectorWidget* parent, bool held)
    : QWidget{parent}
    , m_editingWidget{
          new EditionGrid{parent->model(), parent->context(), lay, set, held}}
// , m_playingWidget{new PlayGrid{parent->model().duration}}
{
  using namespace score;
  // The rows are in `lay`; this widget only owns the grid and its connections,
  // and shown in the form it would add an empty row and its spacing.
  setVisible(false);
  auto mainWidg = this;
  auto mainLay = new score::MarginLess<QHBoxLayout>{mainWidg};
  auto& model = parent->model();
  auto& dur = model.duration;

  // CONNECTIONS FROM MODEL
  con(dur, &IntervalDurations::defaultDurationChanged, this,
      [this](const TimeVal& t) { m_editingWidget->on_modelDefaultDurationChanged(t); });
  con(dur, &IntervalDurations::minDurationChanged, this, [this](auto v) {
    // m_playingWidget->on_modelMinDurationChanged(v);
    m_editingWidget->on_modelMinDurationChanged(v);
  });
  con(dur, &IntervalDurations::maxDurationChanged, this, [this](auto v) {
    // m_playingWidget->on_modelMaxDurationChanged(v);
    m_editingWidget->on_modelMaxDurationChanged(v);
  });
  con(dur, &IntervalDurations::rigidityChanged, this, [this](auto v) {
    // m_playingWidget->on_modelRigidityChanged(v);
    m_editingWidget->on_modelRigidityChanged(v);
  });
  /*
    con(set, &EditionSettings::toolChanged, this, [=](Scenario::Tool t) {
      mainLay->setCurrentWidget(
          t == Tool::Playing ? (QWidget*)m_playingWidget
                             : (QWidget*)m_editingWidget);
    });
  */
  // mainLay->addWidget(m_playingWidget);
  mainLay->addWidget(m_editingWidget);
  /*
    mainLay->setCurrentWidget(
        set.tool() == Tool::Playing ? (QWidget*)m_playingWidget
                                    : (QWidget*)m_editingWidget);
  */
}
}
