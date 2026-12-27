#include "SceneSettingsWidget.hpp"

#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>

#include <Inspector/InspectorLayout.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/LastEdit.hpp>
#include <score/widgets/QuantificationWidget.hpp>

#include <QActionGroup>
#include <QFormLayout>
#include <QMenu>
#include <QSpinBox>

#include <initializer_list>

namespace Scenario
{
namespace
{
using SceneId = std::optional<Id<Process::Scene>>;
struct LaunchTime
{
  std::optional<double> quantization;
  //! Empty: that of the parent
  std::optional<std::chrono::milliseconds> late;
  bool operator==(const LaunchTime&) const noexcept = default;
};

//! Nothing without scenes, or without this one
std::optional<LaunchTime> launchTimeOf(const SceneSource& src, const SceneId& scene)
{
  if(!src)
    return std::nullopt;
  if(!scene)
    return LaunchTime{src.settings->quantization, src.settings->lateTolerance};
  const auto s = src.settings->find(*scene);
  return s ? std::optional{LaunchTime{s->quantization, s->lateTolerance}} : std::nullopt;
}

template <typename F>
void changeLaunchTime(
    const QObject& object, const score::DocumentContext& ctx, const SceneId& scene, F f)
{
  const auto src = closestParentWithScenes(object);
  const auto before = launchTimeOf(src, scene);
  if(!before)
    return;
  auto l = *before;
  f(l);
  if(l == *before)
    return;
  CommandDispatcher<> disp{ctx.commandStack};
  if(scene)
    disp.submit(
        new Command::SetSceneLaunch{*src.interval, *scene, l.quantization, l.late});
  else
    disp.submit(new Command::SetSceneSettings{
        *src.interval, l.quantization, l.late.value_or(std::chrono::milliseconds{0})});
}

std::optional<double> asRate(double q)
{
  return q < 0. ? std::nullopt : std::optional{q};
}
}

SceneSettingsWidget::SceneSettingsWidget(
    const QObject& object, const score::DocumentContext& ctx, QWidget* parent)
    : QWidget{parent}
    , m_object{object}
    , m_ctx{ctx}
{
  addRows(*new Inspector::Layout{this});
}

SceneSettingsWidget::SceneSettingsWidget(
    const QObject& object, const score::DocumentContext& ctx, QWidget* parent,
    Inspector::Layout& form)
    : QWidget{parent}
    , m_object{object}
    , m_ctx{ctx}
    , m_form{&form}
{
  hide();
  addRows(form);
}

void SceneSettingsWidget::addRows(Inspector::Layout& form)
{
  setObjectName(QStringLiteral("SceneSettings"));

  m_quantization = new score::QuantificationWidget{this};
  m_quantization->setObjectName(QStringLiteral("SceneStart"));
  m_quantization->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  m_quantization->setMinimumContentsLength(4);
  m_quantization->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  form.addRow(tr("Start on"), m_quantization);

  m_late = new QSpinBox{this};
  m_late->setObjectName(QStringLiteral("SceneLateTolerance"));
  m_late->setRange(0, 2000);
  m_late->setSuffix(tr(" ms"));
  m_late->setKeyboardTracking(false);
  m_late->setMinimumWidth(40);
  m_late->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  score::setHelp(
      m_late, tr("A launch this late after its time starts at once, already in position, "
                 "instead of waiting for the next one"));
  form.addRow(tr("Late tolerance"), m_late);

  connect(
      m_quantization, &score::QuantificationWidget::quantificationChanged, this,
      [this](double q) {
    if(!m_refreshing && m_scene.has_value() == m_forScene)
      changeLaunchTime(
          m_object, m_ctx, m_scene, [&](LaunchTime& l) { l.quantization = asRate(q); });
  });

  m_lastLate = new score::LastEdit{*m_late, *this, m_ctx};
  connect(m_late, &QSpinBox::valueChanged, this, [this](int v) {
    if(m_refreshing || m_scene.has_value() != m_forScene)
      return;
    m_lastLate->set(m_object, [this, v, scene = m_scene] {
      changeLaunchTime(m_object, m_ctx, scene, [v](LaunchTime& l) {
        l.late.reset();
        if(v >= 0)
          l.late.emplace(v);
      });
    });
  });

  onScenesChanged(m_object, *this, [this] { refresh(); });
  refresh();
}

SceneSettingsWidget::~SceneSettingsWidget() = default;

void SceneSettingsWidget::setScene(std::optional<Id<Process::Scene>> scene)
{
  if(m_scene != scene)
    m_lastLate->submit();
  m_forScene = true;
  m_scene = scene;
  m_late->setMinimum(-1);
  m_late->setSpecialValueText(tr("Parent"));
  refresh();
}

void SceneSettingsWidget::showRows(bool shown)
{
  if(!m_form)
    return setVisible(shown);
  for(QWidget* field : std::initializer_list<QWidget*>{m_quantization, m_late})
  {
    field->setVisible(shown);
    if(auto label = m_form->labelForField(field))
      label->setVisible(shown);
  }
}

void SceneSettingsWidget::refresh()
{
  const auto src = closestParentWithScenes(m_object);
  const auto launch
      = m_scene.has_value() == m_forScene ? launchTimeOf(src, m_scene) : std::nullopt;
  showRows(launch.has_value());
  if(!launch)
    return;

  m_refreshing = true;
  m_quantization->setQuantification(launch->quantization.value_or(-1.));
  m_late->setValue(launch->late ? int(launch->late->count()) : -1);
  m_refreshing = false;
  score::setHelp(
      m_quantization,
      (m_forScene
           ? tr("When this scene starts once it is launched: at once, or at the next "
                "beat, bar... \"Parent\" is what is set for all the scenes of %1.")
           : tr("When a launched scene starts, if it does not have its own setting: at "
                "once, or at the next beat, bar... \"Parent\" is the Quantization of "
                "%1."))
          .arg(src.interval->metadata().getName()));
}

QString sceneQuantizationName(
    const QObject& object, const std::optional<Id<Process::Scene>>& id)
{
  const auto src = closestParentWithScenes(object);
  if(!src)
    return {};
  const auto scene = id ? src.settings->find(*id) : nullptr;
  const double rate = scene ? sceneQuantization(*src.interval, *scene)
                            : sceneQuantization(*src.interval);
  for(const auto& [name, r] : score::QuantificationWidget::choices())
    if(r == rate)
      return name.trimmed();
  return QString::number(rate);
}

void addSceneQuantizationMenu(
    QMenu& menu, const QObject& object, const score::DocumentContext& ctx)
{
  if(closestParentWithScenes(object))
    fillSceneQuantizationMenu(
        *menu.addMenu(QObject::tr("Scenes start on")), object, ctx);
}

void fillSceneQuantizationMenu(
    QMenu& menu, const QObject& object, const score::DocumentContext& ctx,
    const std::optional<Id<Process::Scene>>& scene)
{
  const auto src = closestParentWithScenes(object);
  const auto launch = launchTimeOf(src, scene);
  if(!launch)
    return;
  auto group = new QActionGroup{&menu};
  for(const auto& [name, rate] : score::QuantificationWidget::choices())
  {
    auto act = menu.addAction(score::quantizationIcon(rate), name.trimmed());
    act->setCheckable(true);
    act->setChecked(launch->quantization == asRate(rate));
    group->addAction(act);
    QObject::connect(
        act, &QAction::triggered, src.interval,
        [&object, &ctx, scene, q = asRate(rate)] {
      changeLaunchTime(object, ctx, scene, [&](LaunchTime& l) { l.quantization = q; });
    });
  }
}
}
