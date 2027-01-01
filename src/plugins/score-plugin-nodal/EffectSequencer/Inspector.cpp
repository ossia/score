#include "Inspector.hpp"

#include <Process/Style/Level.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/LastEdit.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QSignalBlocker>
#include <QSpinBox>

#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>

namespace EffectSequencer
{
static QString trLane(const char* text)
{
  return QCoreApplication::translate("EffectSequencer", text);
}

//! Along the bar of the level: a step is as much of it everywhere.
class LevelSpinBox final : public QDoubleSpinBox
{
public:
  LevelSpinBox(Process::Level level, QWidget* parent)
      : QDoubleSpinBox{parent}
      , m_level{level}
  {
    setDecimals(9);
    setRange(0., 1.);
    setSingleStep(0.01);
    setKeyboardTracking(false);
  }
  double level() const { return Process::positionToLevel(m_level, value()); }
  void setLevel(double v)
  {
    const QSignalBlocker b{this};
    setValue(Process::levelToPosition(m_level, v));
  }

private:
  QString textFromValue(double v) const override
  {
    return Process::levelToText(m_level, Process::positionToLevel(m_level, v));
  }
  double valueFromText(const QString& text) const override
  {
    // The text is not as precise as the value it shows
    if(text == textFromValue(value()))
      return value();
    const auto v = Process::levelFromText(m_level, text);
    return v ? Process::levelToPosition(m_level, *v) : value();
  }
  QValidator::State validate(QString& text, int&) const override
  {
    return Process::levelFromText(m_level, text) ? QValidator::Acceptable
                                                 : QValidator::Intermediate;
  }

  Process::Level m_level;
};

InspectorWidget::InspectorWidget(
    const Model& model, const score::DocumentContext& ctx, QWidget* parent)
    : InspectorWidgetDelegate_T{model, parent}
    , m_context{ctx}
{
  m_form = new Inspector::Layout{this};
  m_lane = new QComboBox{this};
  m_lane->setObjectName(QStringLiteral("Lane"));
  m_form->addRow(trLane("Lane"), m_lane);
  connect(m_lane, &QComboBox::currentIndexChanged, this, [this](int i) {
    if(ossia::valid_index(i, process().lanes()))
      process().setShownLane(process().lanes()[i].id);
  });

  const auto level = [this](const QString& name, Process::Level l, const QString& help,
                            float Lane::*member) {
    auto box = new LevelSpinBox{l, this};
    box->setObjectName(name);
    score::setHelp(box, help);
    m_form->addRow(name, box);
    auto last = new score::LastEdit{*box, *this, m_context};
    connect(box, &QDoubleSpinBox::valueChanged, this, [this, box, last, member] {
      last->set(process(), [this, id = process().shownLane(), v = float(box->level()), member] {
        editLane(id, [&](Lane& lane) { lane.*member = v; });
      });
    });
    return box;
  };
  m_mix = level(
      trLane("Mix"), Process::Level::Mix,
      trLane("How much of the effect is heard in all its steps, times the height of "
             "each of them. The rest is the input."),
      &Lane::mix);
  m_pan = level(
      trLane("Pan"), Process::Level::Pan, trLane("Where the lane is heard"), &Lane::pan);
  m_volume = level(
      trLane("Volume"), Process::Level::Volume, trLane("The gain of what the lane makes"),
      &Lane::volume);

  m_plays = new QComboBox{this};
  m_plays->setObjectName(QStringLiteral("Plays"));
  for(const auto& name : playsNames())
    m_plays->addItem(name);
  score::setHelp(
      m_plays, trLane("With the score: the effect always runs, its steps open it.\n"
                      "Always: it is never closed, its steps only go to the ports Step "
                      "start, Step gate... in it.\n"
                      "Only during its steps: it is not computed between them. Plug-ins "
                      "with a latency or a long tail need time to fill again."));
  m_form->addRow(trLane("Plays"), m_plays);
  connect(m_plays, &QComboBox::currentIndexChanged, this, [this](int i) {
    if(i >= 0)
      editLane(process().shownLane(), [i](Lane& l) { l.plays = Plays(i); });
  });

  m_cut = new QComboBox{this};
  m_cut->setObjectName(QStringLiteral("Cut"));
  score::setHelp(m_cut, trLane("What the effect hears and gives while its steps are off"));
  m_form->addRow(trLane("Steps off"), m_cut);
  connect(m_cut, &QComboBox::currentIndexChanged, this, [this](int i) {
    if(i >= 0)
      editLane(process().shownLane(), [&](Lane& l) { l.cut = CutMode(m_cut->itemData(i).toInt()); });
  });

  const auto number = [this](const QString& label, const char* name, int max,
                             const QString& help, int Process::StepLane::*member) {
    auto box = new QSpinBox{this};
    box->setObjectName(QLatin1String(name));
    box->setRange(0, max);
    box->setSpecialValueText(trLane("As the pattern"));
    box->setKeyboardTracking(false);
    score::setHelp(box, help);
    m_form->addRow(label, box);
    auto last = new score::LastEdit{*box, *this, m_context};
    connect(box, &QSpinBox::valueChanged, this, [this, last, member](int v) {
      last->set(process(), [this, id = process().shownLane(), n = process().shownPattern(), member, v] {
        editSteps(id, n, [&](Process::StepLane& l) { l.*member = v; });
      });
    });
    return box;
  };
  m_length = number(
      trLane("Steps"), "Length", Pattern::maxLength,
      trLane("How many steps the lane has before it loops, in the pattern shown"),
      &Process::StepLane::length);
  m_division = number(
      trLane("Rate"), "Rate", Pattern::maxDivision,
      trLane("Steps per whole note of the lane, in the pattern shown"),
      &Process::StepLane::division);
  m_division->setPrefix(QStringLiteral("1/"));

  m_solo = new QCheckBox{this};
  m_solo->setObjectName(QStringLiteral("Solo"));
  score::setHelp(m_solo, trLane("Only the effects in solo are used"));
  m_form->addRow(trLane("Solo"), m_solo);
  connect(m_solo, &QCheckBox::clicked, this, [this](bool b) {
    editLane(process().shownLane(), [b](Lane& l) { l.solo = b; });
  });

  model.shownLaneChanged.connect<&InspectorWidget::showLane>(this);
  con(model, &Model::lanesChanged, this, [this] { showLanes(); });
  con(model, &Model::signalsChanged, this, [this] { showLanes(); });
  con(model, &Model::patternsChanged, this, [this] { showLane(process().shownLane()); });
  con(model, &Model::shownPatternChanged, this,
      [this] { showLane(process().shownLane()); });
  showLanes();
}

InspectorWidget::~InspectorWidget() = default;

template <typename F>
void InspectorWidget::editLane(int32_t id, F f)
{
  auto lanes = process().lanes();
  const auto it = ossia::find_if(lanes, [&](auto& l) { return l.id == id; });
  if(it == lanes.end())
    return;
  f(*it);
  if(lanes != process().lanes())
    CommandDispatcher<>{m_context.commandStack}.submit(
        new EditLanes{process(), std::move(lanes)});
}

template <typename F>
void InspectorWidget::editSteps(int32_t id, int pattern, F f)
{
  auto patterns = process().patterns();
  if(!process().lane(id) || !ossia::valid_index(pattern, patterns))
    return;
  auto& p = patterns[pattern];
  f(p.lane(id));
  normalize(p);
  if(patterns != process().patterns())
    CommandDispatcher<>{m_context.commandStack}.submit(
        new EditPatterns{process(), std::move(patterns)});
}

void InspectorWidget::showLanes()
{
  const auto& lanes = process().lanes();
  {
    const QSignalBlocker b{m_lane};
    m_lane->clear();
    for(const auto& l : lanes)
      m_lane->addItem(process().laneName(l));
  }
  if(!process().lane(process().shownLane()) && !lanes.empty())
    process().setShownLane(lanes.front().id);
  showLane(process().shownLane());
}

void InspectorWidget::showLane(int32_t id)
{
  const auto lane = process().lane(id);
  // Made without a parent, it would be a window until the inspector takes it
  if(!lane || parentWidget())
    setVisible(lane);
  if(!lane)
    return;
  const int index = int(lane - process().lanes().data());
  const auto signals = process().signals(index);
  {
    const QSignalBlocker b{m_lane};
    m_lane->setCurrentIndex(index);
  }
  const auto row = [this](QWidget* w, bool shown) {
    w->setVisible(shown);
    if(auto label = m_form->labelForField(w))
      label->setVisible(shown);
  };
  m_mix->setLevel(lane->mix);
  m_pan->setLevel(lane->pan);
  m_volume->setLevel(lane->volume);
  row(m_mix, hasLevel(signals, Process::Level::Mix));
  row(m_pan, hasLevel(signals, Process::Level::Pan));
  row(m_volume, hasLevel(signals, Process::Level::Volume));
  {
    const QSignalBlocker b{m_cut};
    m_cut->clear();
    for(const auto& [mode, text] :
        {std::pair{CutMode::Both, trLane("Cut its input and its output")},
         std::pair{CutMode::Input, trLane("Cut its input: it rings")},
         std::pair{CutMode::Output, trLane("Cut its output: it keeps hearing")}})
      if(hasCut(signals, mode))
        m_cut->addItem(text, int(mode));
    m_cut->setCurrentIndex(m_cut->findData(int(lane->cut)));
  }
  {
    const QSignalBlocker b{m_plays};
    m_plays->setCurrentIndex(int(lane->plays));
  }
  row(m_cut, hasCut(signals) && lane->plays == Plays::WithScore);
  const auto steps = process().pattern().find(id);
  {
    const QSignalBlocker b{m_length}, c{m_division};
    m_length->setValue(steps ? steps->length : 0);
    m_division->setValue(steps ? steps->division : 0);
  }
  m_solo->setChecked(lane->solo);
}
}
