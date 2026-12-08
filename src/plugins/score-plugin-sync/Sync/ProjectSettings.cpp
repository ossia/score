#include "ProjectSettings.hpp"

#include <Sync/BuiltinEndpoints.hpp>

#include <score/command/Command.hpp>
#include <score/command/Dispatchers/ICommandDispatcher.hpp>
#include <score/command/SettingsCommand.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/SetIcons.hpp>
#include <score/widgets/FormWidget.hpp>

#include <QComboBox>
#include <QFormLayout>
#include <QLineEdit>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Sync::ProjectSettings::Model)
W_OBJECT_IMPL(Sync::ProjectSettings::View)

namespace Sync::ProjectSettings
{
Model::Model(const score::DocumentContext& ctx, QObject* parent)
    : score::ProjectSettingsModel{ctx, "SyncSettings", parent}
{
}

Model::~Model() { }

ossia::sync::frame_rate Model::rate() const noexcept
{
  return timecodeRate(m_FrameRate);
}

double Model::startOffset() const noexcept
{
  if(auto t = ossia::sync::parse_smpte(m_StartTimecode.toStdString(), rate()))
    return ossia::sync::to_seconds(*t);
  return 0.;
}

SCORE_PROJECTSETTINGS_PARAMETER_CPP(QString, Model, FrameRate)
SCORE_PROJECTSETTINGS_PARAMETER_CPP(QString, Model, StartTimecode)

View::View()
{
  m_widg = new score::FormWidget{tr("Sync")};
  auto lay = m_widg->layout();

  m_rate = new QComboBox;
  const auto rates = timecodeRateOption();
  for(int i = 0; i < rates.values.size(); i++)
    m_rate->addItem(rates.labels[i], rates.values[i]);
  lay->addRow(tr("Frame rate"), m_rate);
  connect(m_rate, &QComboBox::currentIndexChanged, this, [this] {
    FrameRateChanged(m_rate->currentData().toString());
  });

  m_start = new QLineEdit;
  m_start->setInputMask(QStringLiteral("99:99:99:99"));
  lay->addRow(tr("Start timecode"), m_start);
  connect(m_start, &QLineEdit::editingFinished, this, [this] {
    const auto text = m_start->text();
    if(ossia::sync::parse_smpte(
           text.toStdString(), timecodeRate(m_rate->currentData().toString())))
      StartTimecodeChanged(text);
  });
}

void View::setFrameRate(QString v)
{
  if(int i = m_rate->findData(v); i >= 0 && i != m_rate->currentIndex())
    m_rate->setCurrentIndex(i);
}

void View::setStartTimecode(QString v)
{
  if(m_start->text() != v)
    m_start->setText(v);
}

QWidget* View::getWidget()
{
  return m_widg;
}

Presenter::Presenter(Model& m, View& v, QObject* parent)
    : score::ProjectSettingsPresenter{m, v, parent}
{
  SETTINGS_PRESENTER(FrameRate);
  SETTINGS_PRESENTER(StartTimecode);
}

QString Presenter::settingsName()
{
  return tr("Sync");
}

QIcon Presenter::settingsIcon()
{
  return makeIcons(
      QStringLiteral(":/icons/settings_device_explorer_on.png"),
      QStringLiteral(":/icons/settings_device_explorer_off.png"),
      QStringLiteral(":/icons/settings_device_explorer_off.png"));
}
}

template <>
void DataStreamReader::read(const Sync::ProjectSettings::Model& model)
{
  m_stream << model.m_FrameRate << model.m_StartTimecode;
}

template <>
void DataStreamWriter::write(Sync::ProjectSettings::Model& model)
{
  m_stream >> model.m_FrameRate >> model.m_StartTimecode;
}

template <>
void JSONReader::read(const Sync::ProjectSettings::Model& model)
{
  obj["FrameRate"] = model.m_FrameRate;
  obj["StartTimecode"] = model.m_StartTimecode;
}

template <>
void JSONWriter::write(Sync::ProjectSettings::Model& model)
{
  if(auto v = obj.tryGet("FrameRate"))
    model.m_FrameRate = v->toString();
  if(auto v = obj.tryGet("StartTimecode"))
    model.m_StartTimecode = v->toString();
}
