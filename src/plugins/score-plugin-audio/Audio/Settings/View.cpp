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
  m_AutoStereo->setToolTip(
      tr("When a Sound process loads a mono file, it plays it on two channels\n"
         "(its Upmix channels is set to 2). Sound processes already in a\n"
         "document keep their channels."));
  SETTINGS_UI_TOGGLE_SETUP("Propagate new processes", PropagateNewProcesses);
  m_PropagateNewProcesses->setToolTip(
      tr("Turns Propagate on for the audio outlets of the processes you create:\n"
         "their sound goes to their parent interval, and from there to the main\n"
         "output. Turn it off to route each new process yourself, with an\n"
         "address or a cable on its outlet. Processes already in a document,\n"
         "pasted or duplicated keep their own Propagate state."));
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
SETTINGS_UI_TOGGLE_IMPL(PropagateNewProcesses)
SETTINGS_UI_TOGGLE_IMPL(LockMemory)
}
