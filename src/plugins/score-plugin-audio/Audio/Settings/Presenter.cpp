// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include <Audio/AudioInterface.hpp>
#include <Audio/Settings/Model.hpp>
#include <Audio/Settings/Presenter.hpp>
#include <Audio/Settings/View.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Command.hpp>
#include <score/command/Dispatchers/ICommandDispatcher.hpp>
#include <score/command/SettingsCommand.hpp>
#include <score/widgets/SetIcons.hpp>

#include <QApplication>
#include <QStyle>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Audio::Settings::Model)
W_OBJECT_IMPL(Audio::Settings::View)
namespace Audio::Settings
{
Presenter::Presenter(Model& m, View& v, QObject* parent)
    : score::GlobalSettingsPresenter{m, v, parent}
{
  v.setDriver(m.getDriver());
  loadDriver(m.getDriver());
  v.setRate(m.getRate());
  v.setBufferSize(m.getBufferSize());
  v.setAutoStereo(m.getAutoStereo());
  v.setLoopImportTempo(
      m.getPreferStoredTempo()     ? View::Stored
      : m.getPreferFilenameTempo() ? View::Filename
                                   : View::Grid);
  v.setLockMemory(m.getLockMemory());

  con(v, &View::DriverChanged, this, [this, &m, &v](auto val) {
    if(val != m.getDriver())
    {
      // Setting the driver initializes it, which changes the model: the
      // previous driver's panel must not react to that with values of its own.
      v.setDriverWidget(nullptr);
      m_disp.discardDeferred<
          SetModelCardIn, SetModelCardOut, SetModelDefaultIn, SetModelDefaultOut,
          SetModelRate, SetModelBufferSize, SetModelInputNames, SetModelOutputNames>();
      m_disp.submit<SetModelDriver>(m, val);
      loadDriver(val);
    }
  });
  con(v, &View::AutoStereoChanged, this, [this, &m](auto val) {
    if(val != m.getAutoStereo())
    {
      m_disp.submitDeferredCommand<SetModelAutoStereo>(m, val);
    }
  });
  con(v, &View::LockMemoryChanged, this, [this, &m](auto val) {
    if(val != m.getLockMemory())
    {
      m_disp.submitDeferredCommand<SetModelLockMemory>(m, val);
    }
  });

  con(v, &View::LoopImportTempoChanged, this, [this, &m](int choice) {
    // Keep both persisted keys. In older profiles with both checked, stored
    // won and filename was the fallback. Preserve that on a round trip.
    const bool stored = choice == View::Stored;
    const bool filename
        = choice == View::Filename
          || (stored && m.getPreferStoredTempo() && m.getPreferFilenameTempo());
    if(stored != m.getPreferStoredTempo())
      m_disp.submitDeferredCommand<SetModelPreferStoredTempo>(m, stored);
    else
      m_disp.discardDeferred<SetModelPreferStoredTempo>();
    if(filename != m.getPreferFilenameTempo())
      m_disp.submitDeferredCommand<SetModelPreferFilenameTempo>(m, filename);
    else
      m_disp.discardDeferred<SetModelPreferFilenameTempo>();
  });
  // Back to the current value: a value queued before must not be applied.
  con(v, &View::BufferSizeChanged, this, [this, &m](auto val) {
    if(val != m.getBufferSize())
      m_disp.submitDeferredCommand<SetModelBufferSize>(m, val);
    else
      m_disp.discardDeferred<SetModelBufferSize>();
  });
  con(v, &View::RateChanged, this, [this, &m](auto val) {
    if(val != m.getRate())
      m_disp.submitDeferredCommand<SetModelRate>(m, val);
    else
      m_disp.discardDeferred<SetModelRate>();
  });

  con(m, &Model::changed, this, [&] {
    v.setDriver(m.getDriver());
    v.setRate(m.getRate());
    v.setBufferSize(m.getBufferSize());
  });
}

void Presenter::on_accept()
{
  m_disp.commit();
  model(this).changed();
}
QString Presenter::settingsName()
{
  return tr("Audio");
}

QIcon Presenter::settingsIcon()
{
  return makeIcons(
      QStringLiteral(":/icons/settings_audio_on.png"),
      QStringLiteral(":/icons/settings_audio_off.png"),
      QStringLiteral(":/icons/settings_audio_off.png"));
}

void Presenter::loadDriver(const UuidKey<AudioFactory>& val)
{
  auto& list = score::GUIAppContext().interfaces<AudioFactoryList>();
  auto factory = list.get(val);
  auto& m = this->model(this);
  auto& v = this->view(this);

  if(factory)
  {
    auto widg = factory->make_settings(m, v, m_disp, nullptr);
    v.setDriverWidget(widg);
  }
  else
  {
    v.setDriverWidget(nullptr);
  }
}
}
