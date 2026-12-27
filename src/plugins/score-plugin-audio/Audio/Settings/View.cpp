// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include <Audio/Settings/Model.hpp>
#include <Audio/Settings/View.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/widgets/FormWidget.hpp>
#include <score/widgets/SignalUtils.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
namespace Audio::Settings
{
View::View()
{
  m_widg = new score::FormWidget{tr("Audio")};
  auto lay = m_widg->layout();

  // General settings
  SETTINGS_UI_TOGGLE_SETUP("Auto-Stereo", AutoStereo);
  m_LoopImportTempo = new QComboBox{m_widg};
  m_LoopImportTempo->setObjectName(QStringLiteral("LoopImportTempo"));
  m_LoopImportTempo->addItem(tr("Filename BPM"), int(Filename));
  m_LoopImportTempo->addItem(tr("Fit to beat grid"), int(Grid));
  m_LoopImportTempo->addItem(tr("Stored ACID BPM"), int(Stored));
  m_LoopImportTempo->setToolTip(
      tr("For new loops only. Use the BPM in the filename when it fits the recording, "
         "calculate the exact tempo from beats and duration, or prefer the BPM stored "
         "in the WAV file. If unavailable, use the other loop metadata."));
  lay->addRow(tr("Loop import tempo"), m_LoopImportTempo);
  connect(
      m_LoopImportTempo, SignalUtils::QComboBox_currentIndexChanged_int(), this,
      [this](int i) { LoopImportTempoChanged(m_LoopImportTempo->itemData(i).toInt()); });
  SETTINGS_UI_TOGGLE_SETUP("Lock memory", LockMemory);
  m_LockMemory->setToolTip(
      tr("Keeps score's memory resident so that audio never waits for swapped "
         "pages.\nNeeds an unlimited memlock limit."));

  // Driver combo-box
  m_Driver = new QComboBox{m_widg};
  lay->addRow(tr("Driver"), m_Driver);
  auto& list = score::GUIAppContext().interfaces<AudioFactoryList>();
  for(AudioFactory& drv : list)
  {
    if(drv.available())
    {
      m_Driver->addItem(drv.prettyName(), QVariant::fromValue(drv.concreteKey()));
    }
  }

  connect(
      m_Driver, SignalUtils::QComboBox_currentIndexChanged_int(), this, [this](int i) {
        const auto key = m_Driver->itemData(i).value<AudioFactory::ConcreteKey>();
        DriverChanged(key);
      });

  // Driver-specific things
  m_sw = new QWidget;
  m_sw->setLayout(new QHBoxLayout);
  lay->addWidget(m_sw);
}

QWidget* View::getWidget()
{
  return m_widg;
}

void View::setDriver(AudioFactory::ConcreteKey k)
{
  int idx = m_Driver->findData(QVariant::fromValue(k));
  if(idx != m_Driver->currentIndex())
  {
    m_Driver->setCurrentIndex(idx);
  }
}

void View::setDriverWidget(QWidget* w)
{
  delete m_curDriver;
  m_curDriver = w;

  if(w)
    m_sw->layout()->addWidget(m_curDriver);
}

void View::setRate(int val)
{
  if(m_curDriver)
  {
    if(auto cb = m_curDriver->findChild<QComboBox*>("Rate"))
    {
      int idx = cb->findData(QVariant::fromValue(val));
      if(idx != -1 && idx != cb->currentIndex())
        cb->setCurrentIndex(idx);
      else
      {
        idx = cb->findText(QString::number(val));
        if(idx != -1 && idx != cb->currentIndex())
          cb->setCurrentIndex(idx);
      }
    }
    else if(auto label = m_curDriver->findChild<QLabel*>("Rate"))
    {
      label->setText(QString::number(val));
    }
  }
}

void View::setBufferSize(int val)
{
  if(m_curDriver)
  {
    if(auto cb = m_curDriver->findChild<QComboBox*>("BufferSize"))
    {
      int idx = cb->findData(QVariant::fromValue(val));
      if(idx != -1 && idx != cb->currentIndex())
        cb->setCurrentIndex(idx);
      else
      {
        idx = cb->findText(QString::number(val));
        if(idx != -1 && idx != cb->currentIndex())
          cb->setCurrentIndex(idx);
      }
    }
    else if(auto label = m_curDriver->findChild<QLabel*>("BufferSize"))
    {
      label->setText(QString::number(val));
    }
  }
}
SETTINGS_UI_TOGGLE_IMPL(AutoStereo)
SETTINGS_UI_NUM_COMBOBOX_IMPL(LoopImportTempo)
SETTINGS_UI_TOGGLE_IMPL(LockMemory)
}
