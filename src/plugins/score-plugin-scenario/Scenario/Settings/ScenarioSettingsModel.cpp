// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "ScenarioSettingsModel.hpp"

#include <Scenario/Settings/SkinEditorWidget.hpp>

#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>
#include <Process/UIPlacement.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/model/Skin.hpp>
#include <score/plugins/InterfaceList.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/File.hpp>

#include <core/application/ApplicationSettings.hpp>
#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>
#include <core/view/HeaderBar.hpp>

#include <QDebug>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
namespace Scenario
{
namespace Settings
{
namespace Parameters
{
SETTINGS_PARAMETER_IMPL(Skin){QStringLiteral("Skin/Skin"), "Default"};
SETTINGS_PARAMETER_IMPL(GraphicZoom){QStringLiteral("Skin/Zoom"), 1};
SETTINGS_PARAMETER_IMPL(DefaultEditor){QStringLiteral("Skin/DefaultEditor"), ""};
SETTINGS_PARAMETER_IMPL(ScriptEditorPlacement){
    QString::fromUtf8(Process::UIPlacementSettings::scriptEditorKey),
    Process::UIPlacementSettings::toString(
        Process::UIPlacementSettings::defaultScriptEditorPlacement)};
SETTINGS_PARAMETER_IMPL(ProcessUIPlacement){
    QString::fromUtf8(Process::UIPlacementSettings::processUIKey),
    Process::UIPlacementSettings::toString(
        Process::UIPlacementSettings::defaultProcessUIPlacement)};
SETTINGS_PARAMETER_IMPL(ScriptEditorPreview){
    QString::fromUtf8(Process::UIPlacementSettings::scriptEditorPreviewKey),
    Process::UIPlacementSettings::toString(
        Process::UIPlacementSettings::defaultScriptEditorPreview)};
SETTINGS_PARAMETER_IMPL(SlotHeight){QStringLiteral("Skin/slotHeight"), 200};
// Eight bars of 4/4 at the default 120 BPM
SETTINGS_PARAMETER_IMPL(DefaultDuration){
    QStringLiteral("Skin/defaultDuration"), TimeVal::fromMsecs(16000)};
SETTINGS_PARAMETER_IMPL(SnapshotOnCreate){
    QStringLiteral("Scenario/SnapshotOnCreate"), false};
SETTINGS_PARAMETER_IMPL(AutoSequence){QStringLiteral("Scenario/AutoSequence"), false};
SETTINGS_PARAMETER_IMPL(TimeBar)
{
  QStringLiteral("Scenario/TimeBar"),
#if defined(__EMSCRIPTEN__)
      false
#else
      true
#endif
};
SETTINGS_PARAMETER_IMPL(MeasureBars){QStringLiteral("Scenario/MeasureBars"), true};
SETTINGS_PARAMETER_IMPL(MagneticMeasures){
    QStringLiteral("Scenario/MagneticMeasures"), true};
SETTINGS_PARAMETER_IMPL(Magnetism){QStringLiteral("Scenario/Magnetism"), true};
SETTINGS_PARAMETER_IMPL(UpdateRate){QStringLiteral("Scenario/UpdateRate"), 16};
SETTINGS_PARAMETER_IMPL(ExecutionRefreshRate){
    QStringLiteral("Scenario/ExecutionRefreshRate"), 60};
SETTINGS_PARAMETER_IMPL(ExecutionUpdate){
    QStringLiteral("Scenario/ExecutionUpdate"), true};
SETTINGS_PARAMETER_IMPL(SystemTitleBar){
    QString::fromUtf8(score::systemTitleBarKey), false};

static auto list()
{
  return std::tie(
      Skin, GraphicZoom, DefaultEditor, ScriptEditorPlacement, ProcessUIPlacement, ScriptEditorPreview,
      SlotHeight, DefaultDuration, SnapshotOnCreate, AutoSequence, TimeBar,
      MeasureBars, MagneticMeasures, Magnetism, UpdateRate, ExecutionRefreshRate,
      ExecutionUpdate, SystemTitleBar);
}
}

Model::Model(
    const UuidKey<score::SettingsDelegateFactory>& k, QSettings& set,
    const score::ApplicationContext& ctx)
    : score::SettingsDelegateModel{k, nullptr}
{
  score::setupDefaultSettings(set, Parameters::list(), *this);

  // A stored 15 s is a legacy default, not a user choice.
  if(m_DefaultDuration < TimeVal::fromMsecs(1000)
     || m_DefaultDuration == TimeVal::fromMsecs(15000))
    setDefaultDuration(TimeVal::fromMsecs(16000));
  if(m_DefaultDuration > TimeVal::fromMsecs(10000000))
    setDefaultDuration(TimeVal::fromMsecs(100000));
  // setDefaultDuration(TimeVal::fromMsecs(100000));
  if(m_UpdateRate >= 60)
  {
    m_UpdateRate = 16;
  }

  // Picking a placement from a process's menu changes the default
  Process::UIPlacementSettings::addChangeListener(this, [this] {
    QSettings s;
    setScriptEditorPlacement(
        s.value(Process::UIPlacementSettings::scriptEditorKey).toString());
    setProcessUIPlacement(
        s.value(Process::UIPlacementSettings::processUIKey).toString());
    setScriptEditorPreview(
        s.value(Process::UIPlacementSettings::scriptEditorPreviewKey).toString());
  });

  bind(*this, Model::p_UpdateRate{}, this, [&ctx](int r) {
    auto& set = const_cast<score::ApplicationSettings&>(ctx.applicationSettings);
    set.uiEventRate = r;
    for(auto& doc : ctx.documents.documents())
    {
      doc->updateTimers();
    }
  });
}

QString Model::getSkin() const
{
  return m_Skin;
}

static QJsonObject readSkinFile(const QString& skin)
{
  QFile f(skin);
  if(skin.isEmpty() || skin == "Default" || !f.exists())
    f.setFileName(":/skin/DefaultSkin.json");

  if(!f.open(QFile::ReadOnly))
  {
    qDebug() << "could not open" << f.fileName();
    return {};
  }

  QJsonParseError err;
  const auto doc = QJsonDocument::fromJson(score::mapAsByteArray(f), &err);
  if(err.error)
  {
    qDebug() << "could not load skin : " << err.errorString() << err.offset;
    return {};
  }
  return doc.object();
}

void Model::initSkin(const QString& skin)
{
  m_Skin = skin;

  if(!score::AppContext().applicationSettings.gui)
    return;

  const auto state = SkinEditorWidget::savedState();
  if(state.isEmpty())
  {
    // Settings from before the resolved state was kept: apply the file the
    // way they meant it, then record what that gives.
    score::Skin::instance().load(readSkinFile(skin), SkinEditorWidget::selectedParts());
    SkinEditorWidget::saveState();
  }
  else
  {
    // The settings hold what is in force; the file is where it came from and
    // supplies anything they do not name.
    score::Skin::instance().load(score::Skin::merged(readSkinFile(skin), state));
  }

  SkinChanged(skin);
}

void Model::setSkin(const QString& skin)
{
  if(m_Skin == skin)
    return;

  m_Skin = skin;

  if(score::AppContext().applicationSettings.gui)
  {
    // Only the halves the user asked for: switching skin to try a palette
    // should not have to bring its fonts along, or the other way round. What
    // that leaves is the state, whichever skin each half came from.
    score::Skin::instance().load(readSkinFile(skin), SkinEditorWidget::selectedParts());
    SkinEditorWidget::saveState();

    SkinChanged(skin);
  }

  QSettings s;
  s.setValue(Parameters::Skin.key, m_Skin);
}

TimeVal Model::getDefaultDuration() const
{
  return m_DefaultDuration;
}

void Model::initDefaultDuration(TimeVal val)
{
  val = std::max(val, TimeVal::fromMsecs(100));

  if(val == m_DefaultDuration)
    return;

  m_DefaultDuration = val;

  DefaultDurationChanged(val);
}
void Model::setDefaultDuration(TimeVal val)
{
  initDefaultDuration(val);

  QSettings s;
  s.setValue(Parameters::DefaultDuration.key, QVariant::fromValue(m_DefaultDuration));
}

SCORE_SETTINGS_PARAMETER_CPP(qreal, Model, SlotHeight)
SCORE_SETTINGS_PARAMETER_CPP(bool, Model, SnapshotOnCreate)
SCORE_SETTINGS_PARAMETER_CPP(double, Model, GraphicZoom)
SCORE_SETTINGS_PARAMETER_CPP(QString, Model, DefaultEditor)
SCORE_SETTINGS_PARAMETER_CPP(QString, Model, ScriptEditorPlacement)
SCORE_SETTINGS_PARAMETER_CPP(QString, Model, ProcessUIPlacement)
SCORE_SETTINGS_PARAMETER_CPP(QString, Model, ScriptEditorPreview)
SCORE_SETTINGS_PARAMETER_CPP(bool, Model, AutoSequence)
SCORE_SETTINGS_PARAMETER_CPP(bool, Model, TimeBar)
SCORE_SETTINGS_PARAMETER_CPP(bool, Model, MeasureBars)
SCORE_SETTINGS_PARAMETER_CPP(bool, Model, MagneticMeasures)
SCORE_SETTINGS_PARAMETER_CPP(bool, Model, Magnetism)
SCORE_SETTINGS_PARAMETER_CPP(int, Model, UpdateRate)
SCORE_SETTINGS_PARAMETER_CPP(int, Model, ExecutionRefreshRate)
SCORE_SETTINGS_PARAMETER_CPP(bool, Model, ExecutionUpdate)
SCORE_SETTINGS_PARAMETER_CPP(bool, Model, SystemTitleBar)
}

double getNewLayerHeight(
    const score::ApplicationContext& ctx, const Process::ProcessModel& proc) noexcept
{
  double h = -1.;
  if(const auto& fact
     = ctx.interfaces<Process::LayerFactoryList>().get(proc.concreteKey()))
  {
    if(auto opt_h = fact->recommendedHeight())
    {
      h = *opt_h;
    }
  }

  if(h == -1.)
  {
    h = ctx.settings<Scenario::Settings::Model>().getSlotHeight();
  }
  return h;
}

}
