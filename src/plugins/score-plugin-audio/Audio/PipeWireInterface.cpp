#include <Audio/PipeWireInterface.hpp>
#include <Audio/Settings/Model.hpp>
#include <Audio/Settings/PortNames.hpp>
#include <Audio/Settings/View.hpp>

#include <score/tools/Bind.hpp>
#include <score/widgets/AddRemoveList.hpp>
#include <score/widgets/SignalUtils.hpp>

#include <ossia/audio/pipewire_protocol.hpp>

#include <QCheckBox>
#include <QCoreApplication>
#include <QFormLayout>
#include <QLabel>
#include <QSpinBox>

#include <algorithm>

#if defined(OSSIA_AUDIO_PIPEWIRE)
#include <libremidi/backends/linux/pipewire/context.hpp>
#include <libremidi/backends/linux/pipewire/loader.hpp>

namespace Audio
{

PipeWireAudioFactory::PipeWireAudioFactory()
{
  m_client = libremidi::pipewire::shared_context();
}

PipeWireAudioFactory::~PipeWireAudioFactory()
{
  m_client.reset();
}

QString PipeWireAudioFactory::prettyName() const
{
  return QObject::tr("PipeWire");
}

bool PipeWireAudioFactory::available() const noexcept
try
{
  return libremidi::pipewire::load().filter_available;
}
catch(...)
{
  return false;
}

void PipeWireAudioFactory::initialize(
    Audio::Settings::Model& set, const score::ApplicationContext& ctx)
{
}

// A port per name saved, and at least as many as the counts saved
std::pair<int, int> PipeWireAudioFactory::engineChannels(const Audio::Settings::Model& set)
{
  return {
      std::max(int(set.getInputNames().size()), set.getDefaultIn()),
      std::max(int(set.getOutputNames().size()), set.getDefaultOut())};
}

std::shared_ptr<ossia::audio_engine> PipeWireAudioFactory::make_engine(
    const Audio::Settings::Model& set, const score::ApplicationContext& ctx)
{
  static_assert(std::is_base_of_v<ossia::audio_engine, ossia::pipewire_audio_protocol>);

  if(!m_client)
    m_client = libremidi::pipewire::shared_context();
  if(m_client && m_client->state() == libremidi::pipewire::connection_state::broken)
  {
    if(!m_client->reconnect())
    {
      m_client.reset();
      m_client = libremidi::pipewire::shared_context();
    }
  }
  if(!m_client || !m_client->ok())
    return {};

  ossia::audio_setup settings;
  settings.name = "ossia score";
  settings.buffer_size = set.getBufferSize();
  settings.rate = set.getRate();
  settings.card_in = "";
  settings.card_out = "";

  for(auto& name : set.getInputNames())
    settings.inputs.push_back(name.toStdString());
  for(auto& name : set.getOutputNames())
    settings.outputs.push_back(name.toStdString());

  const auto [inputs, outputs] = engineChannels(set);
  while(int64_t(settings.inputs.size()) < inputs)
  {
    settings.inputs.push_back(
        Settings::inputPortName(settings.inputs.size()).toStdString());
  }
  while(int64_t(settings.outputs.size()) < outputs)
  {
    settings.outputs.push_back(
        Settings::outputPortName(settings.outputs.size()).toStdString());
  }

  auto eng = std::make_shared<ossia::pipewire_audio_protocol>(this->m_client, settings);

  if(set.getAutoConnect())
  {
    eng->autoconnect();
  }

  return eng;
}

void PipeWireAudioFactory::setupSettingsWidget(
    QWidget* w, QFormLayout* lay, Audio::Settings::Model& m, Audio::Settings::View& v,
    score::SettingsCommandDispatcher& m_disp)
{
  using Model = Audio::Settings::Model;

  auto on_noPipeWire = [&] {
    auto label = new QLabel{QObject::tr("PipeWire does not seem to be running.")};
    lay->addWidget(label);
  };

  if(!available())
  {
    on_noPipeWire();
    return;
  }

  if(!m_client)
    m_client = libremidi::pipewire::shared_context();
  if(m_client && m_client->state() == libremidi::pipewire::connection_state::broken)
  {
    if(!m_client->reconnect())
    {
      m_client.reset();
      m_client = libremidi::pipewire::shared_context();
    }
  }
  if(!m_client || !m_client->ok())
  {
    on_noPipeWire();
    return;
  }

  auto lat = qgetenv("PIPEWIRE_LATENCY");
  if(lat.isEmpty())
    lat = qgetenv("PIPEWIRE_QUANTUM");
  if(!lat.isEmpty())
  {
    if(auto ss = lat.split('/'); ss.size() == 2)
    {
      bool ok{};
      int buffer_size = ss[0].toInt(&ok);
      if(ok)
      {
        int rate = ss[1].toInt(&ok);
        if(ok)
        {
          m.adoptBufferSize(buffer_size);
          m.adoptRate(rate);
        }
      }
    }
  }

  lay->addRow(new QLabel{tr(
      "To configure buffer size and sample rate with pipewire, set the PIPEWIRE_QUANTUM "
      "environment variable before starting ossia:\n\n"
      "    #Set buffer size to 256 and sample rate to 48000\n"
      "    export PIPEWIRE_QUANTUM=256/48000\n")});

  auto autoconnect = new QCheckBox{w};
  {
    lay->addRow(QObject::tr("Auto-connect ports"), autoconnect);
    QObject::connect(autoconnect, &QCheckBox::toggled, w, [=, &m, &m_disp](bool c) {
      m_disp.submitDeferredCommand<Audio::Settings::SetModelAutoConnect>(m, c);
    });
    autoconnect->setChecked(m.getAutoConnect());
  }

  auto in_ports = new score::AddRemoveList{"in ", m.getInputNames(), w};
  auto out_ports = new score::AddRemoveList{"out ", m.getOutputNames(), w};
  {
    QObject::connect(in_ports, &score::AddRemoveList::changed, w, [=, &m, &m_disp]() {
      score::AddRemoveList::sanitize(in_ports, out_ports);
      m_disp.submitDeferredCommand<Audio::Settings::SetModelInputNames>(
          m, in_ports->content());
    });
  }
  {
    QObject::connect(out_ports, &score::AddRemoveList::changed, w, [=, &m, &m_disp]() {
      score::AddRemoveList::sanitize(out_ports, in_ports);
      m_disp.submitDeferredCommand<Audio::Settings::SetModelOutputNames>(
          m, out_ports->content());
    });
  }

  auto in_count = new QSpinBox{w};
  {
    in_count->setRange(0, 1024);
    // Typing 64 over 16 does not go through 6, which would drop port names.
    in_count->setKeyboardTracking(false);
    QObject::connect(
        in_count, SignalUtils::QSpinBox_valueChanged_int(), w, [=, &m, &m_disp](int i) {
          in_ports->setCount(i);
          m_disp.submitDeferredCommand<Audio::Settings::SetModelDefaultIn>(m, i);
        });

    in_count->setValue(m.getDefaultIn());
  }

  auto out_count = new QSpinBox{w};
  {
    out_count->setRange(0, 1024);
    out_count->setKeyboardTracking(false);
    QObject::connect(
        out_count, SignalUtils::QSpinBox_valueChanged_int(), w, [=, &m, &m_disp](int i) {
          out_ports->setCount(i);
          m_disp.submitDeferredCommand<Audio::Settings::SetModelDefaultOut>(m, i);
        });

    out_count->setValue(m.getDefaultOut());
  }

  {
    auto hlay = new QHBoxLayout;
    auto left_form = new QFormLayout;
    left_form->addRow(QObject::tr("Inputs"), in_count);
    left_form->addRow(in_ports);
    auto right_form = new QFormLayout;
    right_form->addRow(QObject::tr("Outputs"), out_count);
    right_form->addRow(out_ports);
    hlay->addLayout(left_form);
    hlay->addLayout(right_form);
    lay->addRow(hlay);
  }

  con(m, &Model::changed, w, [=, &m] {
    {
      auto val = m.getAutoConnect();
      if(val != autoconnect->isChecked())
        autoconnect->setChecked(val);
    }
    {
      auto ports = m.getInputNames();
      if(!in_ports->sameContent(ports))
        in_ports->replaceContent(ports);
    }
    {
      auto ports = m.getOutputNames();
      if(!out_ports->sameContent(ports))
        out_ports->replaceContent(ports);
    }
    {
      auto val = m.getDefaultIn();
      if(val != in_count->value())
        in_count->setValue(val);
    }
    {
      auto val = m.getDefaultOut();
      if(val != out_count->value())
        out_count->setValue(val);
    }
  });
}

QWidget* PipeWireAudioFactory::make_settings(
    Audio::Settings::Model& m, Audio::Settings::View& v,
    score::SettingsCommandDispatcher& m_disp, QWidget* parent)
{
  auto w = new QWidget{parent};
  auto lay = new QFormLayout{w};

  setupSettingsWidget(w, lay, m, v, m_disp);
  return w;
}
}
#endif
