#include "SceneLevelWidget.hpp"

#include "SceneList.hpp"
#include "ScenesWidget.hpp"

#include <Process/Scene/Scene.hpp>
#include <Process/Style/Pixmaps.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/EditIntervals.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>

#include <Inspector/ObjectLink.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/MarginLess.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QActionGroup>
#include <QComboBox>
#include <QHBoxLayout>
#include <QMenu>
#include <QSignalBlocker>
#include <QToolButton>
#include <QVBoxLayout>

#include <array>
#include <utility>

namespace Scenario
{
namespace
{
std::array<std::pair<SceneLevel, QString>, 3> levels()
{
  return {
      {{SceneLevel::Parent, QObject::tr("Parent")},
       {SceneLevel::Own, QObject::tr("Own")},
       {SceneLevel::None, QObject::tr("None")}}};
}
}

void setSceneLevel(
    const std::vector<QPointer<const IntervalModel>>& intervals, SceneLevel level,
    const score::DocumentContext& ctx)
{
  Command::Macro m{new Command::EditIntervals, ctx};
  bool any = false;
  for(const auto& itv : intervals)
  {
    if(!itv || itv->graphal() || itv->sceneLevel() == level || !itv->parent()
       || !closestParentInterval(itv->parent()))
      continue;
    m.submit(new Command::SetSceneLevel{*itv, level});
    any = true;
  }
  if(any)
    m.commit();
}

void fillSceneLevels(QComboBox& box)
{
  for(const auto& [level, text] : levels())
    box.addItem(text, int(level));
  score::setHelp(
      &box, QObject::tr("Scenes"),
      QObject::tr("Scenes\nParent: those of the interval around, for this one and what is "
                  "inside. Own: its own, for it and what is inside. None: what is inside "
                  "follows no scene."));
}

void addSceneLevels(
    QMenu& menu, std::vector<QPointer<const IntervalModel>> intervals,
    const score::DocumentContext& ctx)
{
  auto group = new QActionGroup{&menu};
  for(const auto& [level, text] : levels())
  {
    auto act = menu.addAction(text);
    group->addAction(act);
    act->setCheckable(true);
    act->setChecked(ossia::all_of(intervals, [level = level](const auto& itv) {
      return itv && itv->sceneLevel() == level;
    }));
    QObject::connect(act, &QAction::triggered, &menu, [intervals, level = level, &ctx] {
      setSceneLevel(intervals, level, ctx);
    });
  }
}

SceneLevelWidget::SceneLevelWidget(
    const IntervalModel& interval, const score::DocumentContext& ctx, QWidget* parent)
    : QWidget{parent}
    , m_interval{interval}
    , m_ctx{ctx}
    , m_layout{new score::MarginLess<QVBoxLayout>{this}}
{
  setObjectName(QStringLiteral("SceneLevels"));
  m_layout->setSpacing(3);
  // Without an interval around it, there is nothing to choose
  if(interval.parent() && closestParentInterval(interval.parent()))
  {
    m_level = new QComboBox{this};
    m_level->setObjectName(QStringLiteral("SceneLevel"));
    fillSceneLevels(*m_level);
    m_level->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_level->setMinimumContentsLength(8);
    m_layout->addWidget(m_level);
    connect(m_level, &QComboBox::activated, this, [this](int i) {
      setSceneLevel({&m_interval}, SceneLevel(m_level->itemData(i).toInt()), m_ctx);
    });
  }
  onScenesChanged(interval, *this, [this] { refresh(); });
  refresh();
}

SceneLevelWidget::~SceneLevelWidget() = default;

void SceneLevelWidget::refresh()
{
  const auto src = closestParentWithScenes(m_interval);
  const auto source = src.interval == &m_interval ? nullptr : src.interval;
  if(m_level)
  {
    const auto parent = closestParentWithScenes(*m_interval.parent()).interval;
    m_level->setItemText(
        0, parent ? tr("Parent (%1)").arg(parent->metadata().getName()) : tr("Parent"));
    const QSignalBlocker block{m_level};
    m_level->setCurrentIndex(m_level->findData(int(m_interval.sceneLevel())));
  }
  if(m_shown && source == m_source)
    return;
  m_source = source;
  if(m_shown)
  {
    m_shown->hide();
    m_shown->deleteLater();
  }
  m_shown = makeShown(source);
  m_layout->addWidget(m_shown);
}

QWidget* SceneLevelWidget::makeShown(const IntervalModel* source)
{
  if(!source)
    return new ScenesWidget{m_interval, m_ctx, this};

  auto w = new QWidget{this};
  w->setObjectName(QStringLiteral("ParentScenes"));
  auto lay = new score::MarginLess<QVBoxLayout>{w};
  lay->setSpacing(3);
  auto row = new score::MarginLess<QHBoxLayout>;
  auto add = new QToolButton{w};
  add->setObjectName(QStringLiteral("AddScene"));
  add->setAutoRaise(true);
  add->setText(tr("+ Scene"));
  score::setHelp(add, tr("Add a scene to the interval that has these"));
  Process::showAsAdd(*add);
  connect(add, &QToolButton::clicked, source, [source, &ctx = m_ctx] {
    CommandDispatcher<>{ctx.commandStack}.submit(
        Command::AddScene::inTime(*source, {}).release());
  });
  row->addWidget(add);
  row->addWidget(
      new Inspector::ObjectLink{
          source->metadata(), *source, score::SelectionDispatcher{m_ctx.selectionStack}},
      1);
  lay->addLayout(row);

  auto list = new SceneList{*source, w};
  list->setObjectName(QStringLiteral("SceneList"));
  list->setEnabled(false);
  list->refresh();
  con(*source, &IntervalModel::scenesChanged, list, [list] { list->refresh(); });
  lay->addWidget(list);
  return w;
}
}
