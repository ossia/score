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
  SETTINGS_UI_TOGGLE_SETUP("Prefer stored ACID tempo", PreferStoredTempo);
  m_PreferStoredTempo->setObjectName(QStringLiteral("PreferStoredTempo"));
  m_PreferStoredTempo->setToolTip(
      tr("When importing loops, prefer the BPM stored in the ACID metadata.\n"
         "By default, score calculates tempo from the beat count and loop duration."));
  SETTINGS_UI_TOGGLE_SETUP("Prefer filename for half/double tempo", PreferFilenameTempo);
  m_PreferFilenameTempo->setObjectName(QStringLiteral("PreferFilenameTempo"));
  m_PreferFilenameTempo->setToolTip(
      tr("For new loops, use the filename tempo when it fits the entire recording\n"
         "at exactly half or twice the embedded beat count. A preferred stored\n"
         "ACID tempo still takes precedence."));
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
SETTINGS_UI_TOGGLE_IMPL(PreferStoredTempo)
SETTINGS_UI_TOGGLE_IMPL(PreferFilenameTempo)
SETTINGS_UI_TOGGLE_IMPL(LockMemory)
}
