#include "EffectModel.hpp"

#include "Widgets.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/LoadedName.hpp>

#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Audio/Settings/Model.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Vst/ApplicationPlugin.hpp>
#include <Vst/Commands.hpp>
#include <Vst/Control.hpp>
#include <Vst/Loader.hpp>
#include <Vst/Node.hpp>
#include <Vst/Window.hpp>

#include <score/tools/DeleteAll.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <ossia/detail/base64.hpp>
#include <ossia/detail/math.hpp>
#include <ossia/detail/pod_vector.hpp>

#include <ossia-qt/invoke.hpp>

#include <QCoreApplication>
#include <QFileInfo>
#include <QGuiApplication>
#include <QInputDialog>
#include <QTimer>

#include <cmath>
#include <wobjectimpl.h>

#include <memory>
W_OBJECT_IMPL(vst::Model)

// If a VST has less than this many parameters they will be shown by default.
#define VST_DEFAULT_PARAM_NUMBER_CUTOFF 10
namespace Process
{
template <>
QString EffectProcessFactory_T<vst::Model>::customConstructionData() const noexcept
{
  auto& app = score::GUIAppContext().applicationPlugin<vst::ApplicationPlugin>();
  QStringList vsts;
  vsts.reserve(app.vst_infos.size());
  QMap<QString, int32_t> ids;
  for(vst::VSTInfo& i : app.vst_infos)
  {
    if(i.isValid)
    {
      auto name = i.prettyName;
      // A plug-in of a shell: the file it is in, which holds several
      if(i.inShell)
        name = QFileInfo(i.path).completeBaseName() + " / " + name;
      if(i.isSynth)
        name = "♪ " + name;
      vsts.push_back(name);
      ids.insert(name, i.uniqueID);
    }
  }
  ossia::sort(vsts);
  bool ok = false;
  auto res = QInputDialog::getItem(
      nullptr, QObject::tr("Select a VST plug-in"), QObject::tr("VST plug-in"), vsts, 0,
      false, &ok);
  if(ok)
    return QString::number(ids[res]);
  return {};
}

template <>
Process::Descriptor
EffectProcessFactory_T<vst::Model>::descriptor(QString d) const noexcept
{
  Process::Descriptor desc;
  auto& app = score::GUIAppContext().applicationPlugin<vst::ApplicationPlugin>();

  auto it = ossia::find_if(
      app.vst_infos, [d](const vst::VSTInfo& vst) { return vst.uniqueID == d.toInt(); });
  desc.documentationLink = QUrl(
      "https://ossia.io/score-docs/processes/"
      "audio-plugins.html#common-formats-vst-vst3-lv2-jsfx");
  // Without a plug-in, nothing of one: an empty id would be read as 0
  if(d.isEmpty())
    return desc;
  if(it != app.vst_infos.end())
  {
    desc.prettyName = it->displayName;
    if(desc.prettyName.isEmpty())
      desc.prettyName = it->prettyName;

    desc.author = it->author;

    if(it->isSynth)
    {
      desc.category = Process::ProcessCategory::Synth;

      // An audio inlet first, as for any plug-in (vst::Model::create)
      auto inlets = std::vector<Process::PortType>{
          Process::PortType::Audio, Process::PortType::Midi};
      for(int i = 0; i < it->controls; i++)
        inlets.push_back(Process::PortType::Message);
      desc.inlets = std::move(inlets);

      desc.outlets = {std::vector<Process::PortType>{Process::PortType::Audio}};
    }
    else
    {
      desc.category = Process::ProcessCategory::AudioEffect;

      auto inlets = std::vector<Process::PortType>{Process::PortType::Audio};
      for(int i = 0; i < it->controls; i++)
        inlets.push_back(Process::PortType::Message);
      desc.inlets = std::move(inlets);

      desc.outlets = {std::vector<Process::PortType>{Process::PortType::Audio}};
    }
  }
  return desc;
}

template <>
Process::Descriptor EffectProcessFactory_T<vst::Model>::descriptor(
    const Process::ProcessModel& d) const noexcept
{
  return descriptor(d.effect());
}
}

namespace vst
{
QString Model::getString(AEffectOpcodes op, int param)
{
  char paramName[512] = {0};
  dispatch(op, param, 0, paramName);
  return QString::fromUtf8(paramName);
}

Model::Model(
    TimeVal t, const QString& path, const Id<Process::ProcessModel>& id, QObject* parent)
    : ProcessModel{t, id, "vst", parent}
    , m_effectId{path.toInt()}
    , m_registration{*this}
{
  init();
  create();
}

Model::~Model()
{
  // close will set the pointer to nullptr
  if(this->externalUI)
    this->externalUI->close();

  if(fx)
    fx->host->model = nullptr;

  fx.reset();
}

Process::ProcessFlags Model::flags() const noexcept
{
  auto flags = Metadata<Process::ProcessFlags_k, Model>::get();
  if(fx && fx->fx)
  {
    if((fx->fx->numParams >= VST_DEFAULT_PARAM_NUMBER_CUTOFF)
       && (fx->fx->flags & VstAEffectFlags::effFlagsHasEditor))
    {
      flags |= Process::CanCreateControls;
    }
  }
  if(m_createControls)
    flags |= Process::CreateControls;
  return flags;
}

void Model::setCreatingControls(bool ok)
{
  if(ok != m_createControls)
  {
    m_createControls = ok;
    creatingControlsChanged(ok);
  }
}

QString Model::prettyName() const noexcept
{
  return metadata().getLabel();
}

bool Model::takesMidi() const noexcept
{
  return m_inlets.size() > 1 && m_inlets[1]->type() == Process::PortType::Midi;
}

bool Model::sendsMidi() const noexcept
{
  return m_outlets.size() > 1 && m_outlets[1]->type() == Process::PortType::Midi;
}

bool Model::hasExternalUI() const noexcept
{
  if(!fx)
    return false;

#if defined(__linux__)
  static const thread_local bool is_wayland = qGuiApp->platformName() == "wayland";
  if(is_wayland)
    return false;
#endif

  return bool(fx->fx->flags & VstAEffectFlags::effFlagsHasEditor);
}

void Model::removeControl(int fxNum)
{
  auto it = controls.find(fxNum);
  if(it == controls.end())
    return;
  auto ctrl = it->second;
  controls.erase(it);
  for(auto it = m_inlets.begin(); it != m_inlets.end(); ++it)
  {
    if(*it == ctrl)
    {
      m_inlets.erase(it);
      break;
    }
  }
  controlRemoved(*ctrl);
  delete ctrl;
}

void Model::removeControl(const Id<Process::Port>& id)
{
  auto it = ossia::find_if(m_inlets, [&](const auto& inl) { return inl->id() == id; });
  if(it == m_inlets.end())
    return;
  auto ctrl = safe_cast<ControlInlet*>(*it);

  controls.erase(ctrl->fxNum);
  m_inlets.erase(it);

  controlRemoved(*ctrl);
  delete ctrl;
}

ControlInlet* Model::getControl(const Id<Process::Port>& p) const
{
  for(auto e : m_inlets)
    if(e->id() == p)
      return static_cast<ControlInlet*>(e);
  return nullptr;
}

QString Model::effect() const noexcept
{
  return QString::number(this->m_effectId);
}

void Model::init()
{
  //  connect(this, &Model::addControl, this, &Model::on_addControl);

  connect(this, &Model::resetExecution, this, [this] {
    if(!fx)
      return;
    for(auto [index, ctl] : this->controls)
    {
      fx->setParameter(index, ctl->value());
    }
  });
}

void Model::setControlName(int fxnum, ControlInlet* ctrl)
{
  auto name = getString(effGetParamName, fxnum);
  auto label = getString(effGetParamLabel, fxnum);
  // auto display = get_string(effGetParamDisplay, i);

  // Get the name
  QString str = name;
  if(!label.isEmpty())
    str += "(" + label + ")";

  ctrl->setName(name);
}

void Model::on_addControl(int i, float v)
{
  // Made again after a crash without the plug-in, the process has no ports: a
  // control would take the place of the audio inlet
  if(m_inlets.empty() || controls.find(i) != controls.end())
    return;

  auto ctrl = new ControlInlet{Id<Process::Port>(getStrongId(inlets()).val()), this};
  ctrl->displayHandledExplicitly = true;
  ctrl->fxNum = i;
  ctrl->setValue(v);

  // Metadata
  if(fx)
    setControlName(i, ctrl);

  on_addControl_impl(ctrl);
}

void Model::on_addControl_impl(ControlInlet* ctrl, std::size_t at)
{
  connect(
      ctrl, &ControlInlet::valueChanged, this,
      [this, i = ctrl->fxNum](const ossia::value& newval) {
    on_controlChangedFromScore(i, ossia::convert<float>(newval));
  });

  {
    /*
    VstParameterProperties props;
    auto res = dispatch(effGetParameterProperties, i, 0, &props);
    if(res == 1)
    {
      // apparently there's exactly 0 plug-ins supporting this
      qDebug() << props.label << props.minInteger << props.maxInteger <<
    props.smallStepFloat << props.stepFloat;
    }
    */
  }
  m_inlets.insert(m_inlets.begin() + std::min<std::size_t>(at, m_inlets.size()), ctrl);
  SCORE_ASSERT(controls.find(ctrl->fxNum) == controls.end());
  controls.insert({ctrl->fxNum, ctrl});
  SCORE_ASSERT(controls.find(ctrl->fxNum) != controls.end());
  controlAdded(ctrl->id());
  // FIXME inletsChanged
}

void Model::on_controlChangedFromScore(int i, float newval)
{
  if(!fx || m_updatingFromPlugin)
    return;
  if(std::abs(newval - fx->getParameter(i)) > 0.0001)
    fx->setParameter(i, newval);
}

void Model::reloadControls()
{
  if(!fx)
    return;

  for(auto ctrl : controls)
  {
    setControlName(ctrl.first, ctrl.second);
    const float v = fx->getParameter(ctrl.first);
    controlReadFromPlugin(ctrl.first, v);
    ctrl.second->setValue(v);
  }
}

void HostState::parameterChanged(int32_t index) noexcept
{
  auto* c = changedParams.load(std::memory_order_acquire);
  if(c && index >= 0 && index < c->count)
  {
    c->flags[index].store(true, std::memory_order_release);
  }
  else
  {
    if(index >= 0)
      otherParam.store(index, std::memory_order_relaxed);
    otherParamChanged.store(true, std::memory_order_release);
  }
  paramsChanged.store(true, std::memory_order_release);
}

bool HostState::trackParameters(int32_t count)
{
  auto* old = changedParams.load(std::memory_order_relaxed);
  if(count <= 0 || (old && old->count >= count))
    return false;

  auto block = std::make_unique<changed_params>();
  block->count = count;
  block->flags = std::make_unique<std::atomic_bool[]>(count);
  if(old)
    for(int32_t i = 0; i < old->count; i++)
      block->flags[i].store(
          old->flags[i].load(std::memory_order_acquire), std::memory_order_relaxed);
  changedParams.store(block.get(), std::memory_order_release);
  changedParamBlocks.push_back(std::move(block));
  return true;
}

void Model::updateControlsChangedByPlugin()
{
  if(!fx || !fx->fx)
    return;
  auto& host = *fx->host;
  if(!host.paramsChanged.exchange(false, std::memory_order_acquire))
    return;

  // A plug-in may have more parameters than when it was opened: a flag raised
  // while they are made may be lost, so each control is read again
  const int32_t count = fx->fx->numParams;
  bool all = host.trackParameters(count);

  // An index the flags did not cover: each control is read again, and the
  // last such index is a parameter changed
  int32_t other = -1;
  if(host.otherParamChanged.exchange(false, std::memory_order_acquire))
  {
    all = true;
    other = host.otherParam.exchange(-1, std::memory_order_relaxed);
  }
  auto* raised = host.changedParams.load(std::memory_order_relaxed);
  for(int32_t i = 0; i < count; i++)
  {
    const bool changed
        = i == other
          || (raised && i < raised->count
              && raised->flags[i].exchange(false, std::memory_order_acquire));
    if(!changed && !all)
      continue;

    const float v = fx->getParameter(i);
    if(auto ctrl_it = controls.find(i); ctrl_it != controls.end())
    {
      controlReadFromPlugin(i, v);
      m_updatingFromPlugin = true;
      ctrl_it->second->setValue(v);
      m_updatingFromPlugin = false;
    }
    else if(changed && (flags() & Process::CreateControls))
    {
      auto& ctx = score::IDocument::documentContext(*this);
      CommandDispatcher<>{ctx.commandStack}.submit<CreateControl>(*this, i, v);
    }
  }
}

void Model::reloadPrograms()
{
  m_programs.clear();
  for(int i = 0; i < fx->fx->numPrograms; i++)
  {
    char effName[128] = {0};
    fx->dispatch(effGetProgramNameIndexed, i, 0, effName);
    // Some name their programs only once a bank is loaded (Dexed): still
    // programs to choose from
    if(effName[0] != '\0')
      m_programs.emplace_back(effName, i);
    // A lone unnamed program is a plug-in's only state, not a preset: JUCE
    // gives one to every plug-in without presets. A named one is kept.
    else if(fx->fx->numPrograms > 1)
      m_programs.emplace_back("Program " + std::to_string(i + 1), i);
  }
}

intptr_t vst_host_callback(
    AEffect* effect, int32_t opcode, int32_t index, intptr_t value, void* ptr, float opt)
{
  intptr_t result = 0;

  // Never the process itself: the plug-in may call from any thread, the
  // process may be destroyed meanwhile on the main thread
  auto* host = effect ? reinterpret_cast<HostState*>(effect->resvd1) : nullptr;
  if(host)
  {
    switch(opcode)
    {
      case audioMasterGetTime: {
        result = reinterpret_cast<intptr_t>(&host->info);
        break;
      }
      case audioMasterSizeWindow: {
        ossia::qt::run_async(
            QCoreApplication::instance(),
            [w = host->weak_from_this(), index, value] {
          if(auto h = w.lock())
            if(h->model && h->model->externalUI)
              static_cast<Window*>(h->model->externalUI)->resize(index, value);
        });
        result = 1;
        break;
      }

      case audioMasterNeedIdle: {
        effect->dispatcher(effect, effEditIdle, 0, 0, nullptr, 0);
        result = 1;
        break;
      }

      case audioMasterIdle: {
        host->needIdle.store(true, std::memory_order_release);
        result = 1;
        break;
      }

      case audioMasterCurrentId:
        result = effect->uniqueID;
        break;

      case audioMasterUpdateDisplay: {
        host->displayChanged.store(true, std::memory_order_release);
        break;
      }

      case audioMasterAutomate: {
        // Sent from the editor, but also from the audio thread. The value is
        // read back from the plug-in later, on the main thread: opt is not
        // always the normalized value, e.g. DPF plug-ins built with a host
        // callback that takes an int32_t in its place leave whatever the
        // float register holds, often the parameter in its own unit.
        host->parameterChanged(index);
        break;
      }

      case audioMasterProcessEvents: {
        // Dated in the block the node is processing: from any other thread,
        // or at any other time, the events have no date and are dropped
        if(host->processThread.load(std::memory_order_relaxed)
           == std::this_thread::get_id())
          if(auto node = host->processingNode)
            node->receiveEvents(static_cast<const VstEvents*>(ptr));
        break;
      }
    }
  }

  switch(opcode)
  {
    case audioMasterProcessEvents:
      result = 1;
      break;
    case audioMasterIOChanged:
      break;
    case audioMasterSizeWindow:
      result = 1;
      break;
    case audioMasterGetInputLatency: {
      static const auto& context = score::AppContext();
      static const auto& settings = context.settings<Audio::Settings::Model>();
      result = settings.getBufferSize() / double(settings.getRate());
      break;
    }
    case audioMasterGetOutputLatency: {
      static const auto& context = score::AppContext();
      static const auto& settings = context.settings<Audio::Settings::Model>();
      result = settings.getBufferSize() / double(settings.getRate());
      break;
    }
    case audioMasterVersion:
      result = kVstVersion;
      break;
    case audioMasterGetSampleRate: {
      static const auto& context = score::AppContext();
      static const auto& settings = context.settings<Audio::Settings::Model>();
      result = settings.getRate();
      break;
    }
    case audioMasterGetBlockSize: {
      static const auto& context = score::AppContext();
      static const auto& settings = context.settings<Audio::Settings::Model>();
      result = settings.getBufferSize();
      break;
    }
    case audioMasterGetCurrentProcessLevel: {
      static const auto& context = score::GUIAppContext();
      static const auto& plug = context.applicationPlugin<vst::ApplicationPlugin>();
      auto this_t = std::this_thread::get_id();
      if(this_t == plug.mainThreadId())
      {
        result = kVstProcessLevelUser;
      }
      else
      {
        result = kVstProcessLevelRealtime;
      }

      break;
    }
    case audioMasterCurrentId:
      // A shell asks, before there is any effect, which of its plug-ins to
      // create
      if(auto id = requestedShellPlugin())
        result = id;
      break;
    case audioMasterGetAutomationState:
      result = kVstAutomationUnsupported;
      break;
    case audioMasterGetLanguage:
      result = kVstLangEnglish;
      break;
    case audioMasterGetVendorVersion:
      result = 1;
      break;
    case audioMasterGetVendorString:
      std::copy_n("ossia", 6, static_cast<char*>(ptr));
      result = 1;
      break;
    case audioMasterGetProductString:
      std::copy_n("score", 6, static_cast<char*>(ptr));
      result = 1;
      break;
    case audioMasterBeginEdit:
      break;
    case audioMasterEndEdit:
      // TODO use this to trigger undo-redo commands.
      break;
    case audioMasterOpenFileSelector:
      break;
    case audioMasterCloseFileSelector:
      break;
    case audioMasterCanDo: {
      static const ossia::flat_set<std::string_view> supported{
          HostCanDos::canDoSendVstEvents,
          HostCanDos::canDoSendVstMidiEvent,
          HostCanDos::canDoSendVstTimeInfo,
          HostCanDos::canDoSendVstMidiEventFlagIsRealtime,
          HostCanDos::canDoSizeWindow,
          HostCanDos::canDoHasCockosViewAsConfig};
      if(supported.find(static_cast<const char*>(ptr)) != supported.end())
        result = 1;
      break;
    }
  }
  return result;
}

void Model::closePlugin()
{
  if(fx)
  {
    fx->host->model = nullptr;
    if(externalUI)
    {
      auto w = reinterpret_cast<Window*>(externalUI);
      delete w;
    }

    fx.reset();
  }
  auto old_inlets = score::clearAndDeleteLater(m_inlets);
  auto old_outlets = score::clearAndDeleteLater(m_outlets);
  metadata().setLabel("Dead VST");
}

//! Creates the plug-in of a scan entry. The module of its file is kept for the
//! next ones; a plug-in of a shell is asked for by its ID.
static AEffect* instantiate(vst::ApplicationPlugin& app, const vst::VSTInfo& info)
{
  auto& module = app.vst_modules[info.uniqueID];
  try
  {
    if(!module)
      module = new vst::Module{info.path.toStdString()};
  }
  catch(const std::exception& e)
  {
    qDebug() << "VST: cannot load" << info.path << e.what();
    return nullptr;
  }

  if(auto p = vst::instantiate(
         module->getMain(), vst_host_callback, info.inShell ? info.uniqueID : 0))
  {
    module->use_count++;
    return p;
  }

  if(module->use_count == 0)
  {
    delete module;
    module = nullptr;
  }
  return nullptr;
}

//! The scan entry of a process: by the ID it was saved with, else by the name
//! of its plug-in
static const vst::VSTInfo*
findInfo(const vst::ApplicationPlugin& app, int32_t id, const QString& name)
{
  auto it = ossia::find_if(app.vst_infos, [&](const vst::VSTInfo& i) {
    return i.isValid && i.uniqueID == id;
  });
  if(it == app.vst_infos.end())
    it = ossia::find_if(app.vst_infos, [&](const vst::VSTInfo& i) {
      return i.isValid && i.prettyName == name;
    });
  return it != app.vst_infos.end() ? &*it : nullptr;
}

AEffect* getPluginInstance(int32_t id)
{
  auto& app = score::GUIAppContext().applicationPlugin<vst::ApplicationPlugin>();
  if(auto info = findInfo(app, id, {}))
    return instantiate(app, *info);
  return nullptr;
}

void releasePluginInstance(int uid)
{
  // Closed from the event loop: when the application quits with a process
  // still open, after the plug-in that keeps the modules is gone
  auto* plug
      = score::GUIAppContext().findApplicationPlugin<vst::ApplicationPlugin>();
  if(!plug)
    return;
  auto& app = *plug;

  auto it = app.vst_modules.find(uid);
  if(it != app.vst_modules.end())
  {
    if(it->second)
    {
      it->second->use_count--;
      if(it->second->use_count == 0)
      {
//        delete it->second;
        it->second = nullptr;
      }
    }
  }
}

void Model::initFx()
{
  auto& ctx = score::GUIAppContext();
  auto& app = ctx.applicationPlugin<vst::ApplicationPlugin>();
  const auto* info = findInfo(app, m_effectId, metadata().getLabel());
  if(!info)
  {
    qDebug() << "plugin was not created";
    return;
  }

  fx = std::make_shared<AEffectWrapper>(instantiate(app, *info));
  if(!fx->fx)
  {
    qDebug() << "plugin was not created";
    fx.reset();
    return;
  }
  fx->moduleId = info->uniqueID;

  // Before the plug-in can call the host with this process
  fx->host->trackParameters(fx->fx->numParams);
  fx->host->model = this;

  auto& media = ctx.settings<Audio::Settings::Model>();
  const int blockSize = media.getBufferSize();
  fx->info.sampleRate = media.getRate();

  // JUCE hosts do it before effOpen
  dispatch(effSetSampleRate, 0, media.getRate(), nullptr, media.getRate());
  dispatch(effSetBlockSize, 0, blockSize, nullptr, blockSize);

  dispatch(effOpen);

  // Others like Reaper do it after - this is also done in node.hpp
  dispatch(effSetSampleRate, 0, media.getRate(), nullptr, media.getRate());
  dispatch(effSetBlockSize, 0, blockSize, nullptr, blockSize);

  metadata().setName(info->prettyName);
  if(!info->displayName.isEmpty())
    metadata().setLabel(info->displayName);

  reloadPrograms();

  // Some plug-ins only play once a program is selected. The one selected is
  // the one the plug-in says it is on, or its first when it names none: a
  // plug-in that opens on another than its first (Permut8, TAL-Reverb-2)
  // stays there.
  if(fx->fx->numPrograms > 0)
  {
    const auto current = dispatch(effGetProgram);
    selectProgram(current >= 0 && current < fx->fx->numPrograms ? int(current) : 0);
  }
}

void Model::selectProgram(int index)
{
  dispatch(effBeginSetProgram);
  dispatch(effSetProgram, 0, index);
  dispatch(effEndSetProgram);
}

void Model::create()
{
  SCORE_ASSERT(!fx);

  initFx();
  if(!fx)
    return;

  int inlet_i = 0;

  m_inlets.push_back(
      new Process::AudioInlet("Audio In", Id<Process::Port>{inlet_i++}, this));
  // An instrument may not say it is one (JuceOPL): what decides is whether
  // it takes MIDI
  const auto canDo = [this](const char* what) {
    return dispatch(effCanDo, 0, 0, const_cast<char*>(what)) > 0;
  };
  if((fx->fx->flags & effFlagsIsSynth) || canDo(HostCanDos::canDoReceiveVstMidiEvent)
     || canDo(HostCanDos::canDoReceiveVstEvents))
  {
    m_inlets.push_back(
        new Process::MidiInlet("MIDI In", Id<Process::Port>{inlet_i++}, this));
  }

  if(fx->fx->numParams < VST_DEFAULT_PARAM_NUMBER_CUTOFF
     || !(fx->fx->flags & VstAEffectFlags::effFlagsHasEditor))
  {
    for(int i = 0; i < fx->fx->numParams; i++)
    {
      on_addControl(i, fx->getParameter(i));
    }
  }

  auto out = new Process::AudioOutlet("Audio Out", Id<Process::Port>{}, this);
  out->setPropagate(true);
  m_outlets.push_back(out);

  if(canDo(HostCanDos::canDoSendVstMidiEvent) || canDo(HostCanDos::canDoSendVstEvents))
    m_outlets.push_back(new Process::MidiOutlet("MIDI Out", Id<Process::Port>{1}, this));
}

void Model::load()
{
  SCORE_ASSERT(!fx);
  initFx();
  if(!fx)
    qDebug() << "not loading (no fx)";

  for(std::size_t i = VST_FIRST_CONTROL_INDEX(takesMidi()); i < m_inlets.size(); i++)
  {
    auto inlet = safe_cast<ControlInlet*>(m_inlets[i]);
    int ctrl = inlet->fxNum;

    connect(
        inlet, &ControlInlet::valueChanged, this,
        [this, ctrl](const ossia::value& newval) {
      on_controlChangedFromScore(ctrl, ossia::convert<float>(newval));
    });
    controls.insert({ctrl, inlet});
  }
}

#define SCORE_DATASTREAM_IDENTIFY_VST_CHUNK int32_t(0xABABABAB)
#define SCORE_DATASTREAM_IDENTIFY_VST_PARAMS int32_t(0x10101010)
// The plug-in could not be loaded: the state it was saved with, kept as is
#define SCORE_DATASTREAM_IDENTIFY_VST_BACKUP int32_t(0x0BAC0BAC)
// Before one of the above: the program the plug-in is on. A state saved
// without it leaves the plug-in on the program it was set up on.
#define SCORE_DATASTREAM_IDENTIFY_VST_PROGRAM int32_t(0x50524F47)

//! The program the plug-in is on, or the one it was saved on when it could
//! not be loaded; -1 for none
static int32_t savedProgram(const vst::Model& eff)
{
  if(!eff.fx)
    return eff.m_backup_program;
  if(eff.fx->fx->numPrograms <= 0)
    return -1;
  const auto p = eff.fx->dispatch(effGetProgram, 0, 0, nullptr, 0.f);
  return p >= 0 && p < eff.fx->fx->numPrograms ? int32_t(p) : -1;
}

//! Puts the plug-in back on the program it was saved on, before its chunk or
//! its parameters are set, as Carla, Tracktion, LMMS and Ardour do: a program
//! selected after them would replace them. Kept as is when it could not be
//! loaded.
static void restoreProgram(vst::Model& eff, int32_t program)
{
  if(!eff.fx)
    eff.m_backup_program = program;
  else if(program >= 0 && program < eff.fx->fx->numPrograms)
    eff.selectProgram(program);
}

static void saveVstChunkToDatastream(DataStreamInput& stream, const vst::Model& eff)
{
  if(const auto program = savedProgram(eff); program >= 0)
    stream << SCORE_DATASTREAM_IDENTIFY_VST_PROGRAM << program;

  if(eff.fx)
  {
    if(eff.fx->fx->flags & effFlagsProgramChunks)
    {
      stream << SCORE_DATASTREAM_IDENTIFY_VST_CHUNK;
      void* ptr{};
      auto res = eff.fx->dispatch(effGetChunk, 0, 0, &ptr, 0.f);
      std::string encoded;
      if(ptr && res > 0)
      {
        encoded.assign((const char*)ptr, res);
      }
      stream << encoded;

      // FIXME the memory should be freed at the next effSuspend / effResume call.
    }
    else
    {
      stream << SCORE_DATASTREAM_IDENTIFY_VST_PARAMS;
      ossia::float_vector arr(eff.fx->fx->numParams);
      for(int i = 0; i < eff.fx->fx->numParams; i++)
        arr[i] = eff.fx->getParameter(i);
      stream << arr;
    }
  }
  else
  {
    // Always write a kind: the loader reads one unconditionally, and without
    // it consumed the delimiter (undo of removing a plug-in that failed to
    // load asserted in checkDelimiter).
    stream << SCORE_DATASTREAM_IDENTIFY_VST_BACKUP << eff.m_backup_chunk
           << eff.m_backup_float_data;
  }
}

static void loadVstChunkFromDatastream(DataStreamOutput& stream, vst::Model& eff)
{
  int32_t kind = 0;
  stream >> kind;

  if(kind == SCORE_DATASTREAM_IDENTIFY_VST_PROGRAM)
  {
    int32_t program = -1;
    stream >> program >> kind;
    restoreProgram(eff, program);
  }

  // First set the values in the VST
  if(kind == SCORE_DATASTREAM_IDENTIFY_VST_CHUNK)
  {
    std::string chunk;
    stream >> chunk;
    if(!chunk.empty())
    {
      if(eff.fx)
      {
        if(eff.fx->fx->flags & effFlagsProgramChunks)
        {
          eff.fx->dispatch(effSetChunk, 0, chunk.size(), chunk.data(), 0.f);
        }
      }
      else
      {
        // Same encoding as the JSON "Data" the backup is written back to
        eff.m_backup_chunk = ossia::base64_encode(
            (const unsigned char*)chunk.data(), chunk.size());
      }
    }
  }
  else if(kind == SCORE_DATASTREAM_IDENTIFY_VST_BACKUP)
  {
    std::string chunk;
    ossia::float_vector params;
    stream >> chunk >> params;
    if(eff.fx)
    {
      if(!chunk.empty() && (eff.fx->fx->flags & effFlagsProgramChunks))
      {
        auto data = ossia::base64_decode(chunk);
        eff.fx->dispatch(effSetChunk, 0, data.size(), data.data(), 0.f);
      }
      for(std::size_t i = 0; i < params.size(); i++)
        eff.fx->setParameter(i, params[i]);
    }
    else
    {
      eff.m_backup_chunk = std::move(chunk);
      eff.m_backup_float_data = std::move(params);
    }
  }
  else if(kind == SCORE_DATASTREAM_IDENTIFY_VST_PARAMS)
  {
    ossia::float_vector params;
    stream >> params;

    if(eff.fx)
    {
      for(std::size_t i = 0; i < params.size(); i++)
      {
        eff.fx->setParameter(i, params[i]);
      }
    }
    else
    {
      eff.m_backup_float_data = std::move(params);
    }
  }

  // Then reload our UI controls at the correct values.
  if(eff.fx && eff.fx->fx)
  {
    for(std::size_t i = VST_FIRST_CONTROL_INDEX(eff.takesMidi()); i < eff.inlets().size();
        i++)
    {
      auto inlet = safe_cast<vst::ControlInlet*>(eff.inlets()[i]);
      inlet->setValue(eff.fx->getParameter(inlet->fxNum));
    }
  }
}

void Model::loadPreset(const Process::Preset& preset)
{
  const rapidjson::Document doc = readJson(preset.data);
  if(!doc.IsObject())
    return;
  auto obj = doc.GetObject();

  if(auto it = obj.FindMember("Chunk"); it != obj.MemberEnd())
  {
    QByteArray data = QByteArray::fromBase64(JsonValue{it->value}.toByteArray());
    QDataStream s{data};
    DataStreamOutput out{s};
    loadVstChunkFromDatastream(out, *this);
  }
  else if(auto it = obj.FindMember("ProgramIndex"); it != obj.MemberEnd())
  {
    auto idx = JsonValue{it->value}.toInt();
    if(this->fx)
      selectProgram(idx);
  }
}

Process::Preset Model::savePreset() const noexcept
{
  Process::Preset p;
  p.name = this->metadata().getName();
  p.key.key = this->concreteKey();
  p.key.effect = this->effect();

  QByteArray data;
  {
    QDataStream s{&data, QIODevice::WriteOnly};
    DataStreamInput in{s};
    saveVstChunkToDatastream(in, *this);
  }

  JSONReader r;
  r.stream.StartObject();
  r.obj["Chunk"] = data.toBase64();
  r.stream.EndObject();
  p.data = r.toByteArray();
  return p;
}

std::vector<Process::Preset> Model::builtinPresets() const noexcept
{
  if(!fx)
    return {};

  std::vector<Process::Preset> presets;
  for(auto& prog : m_programs)
  {
    Process::Preset p;
    p.key.key = this->static_concreteKey();
    p.key.effect = QString::number(m_effectId);
    p.name = QString::fromStdString(prog.first);
    p.data = QStringLiteral(R"({ "ProgramIndex": %1 } )").arg(prog.second).toLatin1();
    presets.push_back(p);
  }

  return presets;
}

AEffectWrapper::~AEffectWrapper()
{
  if(fx)
  {
    // What the plug-in calls the host with lives until it is closed
    ossia::qt::run_async(
        QCoreApplication::instance(), [fx = fx, host = host, uid = moduleId] {
      fx->dispatcher(fx, effClose, 0, 0, nullptr, 0.f);

      releasePluginInstance(uid);
    });
  }
}

Model::vst_context_handler::vst_context_handler(Model& self)
    : self{self}
{
  auto& app = score::GUIAppContext().applicationPlugin<vst::ApplicationPlugin>();
  app.registerRunningVST(&self);
}

Model::vst_context_handler::~vst_context_handler()
{
  auto& app = score::GUIAppContext().applicationPlugin<vst::ApplicationPlugin>();
  app.unregisterRunningVST(&self);
  self.closePlugin();
}

}

template <>
void DataStreamReader::read(const vst::Model& eff)
{
  readPorts(*this, eff.m_inlets, eff.m_outlets);
  m_stream << eff.m_effectId;

  saveVstChunkToDatastream(m_stream, eff);

  insertDelimiter();
}

template <>
void DataStreamWriter::write(vst::Model& eff)
{
  const Process::LoadedName loadedName{eff.metadata()};
  writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), eff.m_inlets,
      eff.m_outlets, &eff);

  m_stream >> eff.m_effectId;

  eff.load();

  loadVstChunkFromDatastream(m_stream, eff);

  checkDelimiter();
}

template <>
void JSONReader::read(const vst::Model& eff)
{
  readPorts(*this, eff.m_inlets, eff.m_outlets);
  obj["EffectId"] = eff.m_effectId;
  if(const auto program = savedProgram(eff); program >= 0)
    obj["Program"] = program;

  if(eff.fx)
  {
    if(eff.fx->fx->flags & effFlagsProgramChunks)
    {
      void* ptr{};
      auto res = eff.fx->dispatch(effGetChunk, 0, 0, &ptr, 0.f);
      if(ptr && res > 0)
      {
        obj["Data"] = ossia::base64_encode((const unsigned char*)ptr, res);
      }
    }
    else
    {
      stream.Key("Params");
      stream.StartArray();
      for(int i = 0; i < eff.fx->fx->numParams; i++)
        stream.Double(eff.fx->getParameter(i));
      stream.EndArray();
    }
  }
  else
  {
    // VST could not be loaded, keep its internal data that was previously saved
    // TODO do the same with the DataStream one
    if(!eff.m_backup_chunk.empty())
    {
      obj["Data"] = eff.m_backup_chunk;
    }
    if(!eff.m_backup_float_data.empty())
    {
      stream.Key("Params");
      stream.StartArray();
      for(float param : eff.m_backup_float_data)
        stream.Double(param);
      stream.EndArray();
    }
  }
}

template <>
void JSONWriter::write(vst::Model& eff)
{
  const Process::LoadedName loadedName{eff.metadata()};
  auto it = base.FindMember("EffectId");
  if(it != base.MemberEnd())
  {
    eff.m_effectId = it->value.GetInt();
  }
  else
  {
    auto str = obj["Effect"].toString();

    auto& app = score::GUIAppContext().applicationPlugin<vst::ApplicationPlugin>();
    auto it
        = ossia::find_if(app.vst_infos, [&](const auto& i) { return i.path == str; });
    if(it != app.vst_infos.end())
    {
      eff.m_effectId = it->uniqueID;
    }
  }

  writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), eff.m_inlets,
      eff.m_outlets, &eff);

  eff.load();

  if(auto program_it = base.FindMember("Program"); program_it != base.MemberEnd())
    restoreProgram(eff, program_it->value.GetInt());

  // Reload controls
  auto data_it = base.FindMember("Data");
  auto params_it = base.FindMember("Params");
  if(eff.fx)
  {
    // Set the parameters in the VST
    if(eff.fx->fx->flags & effFlagsProgramChunks)
    {
      if(data_it != base.MemberEnd())
      {
        auto b64 = ossia::base64_decode(JsonValue{data_it->value}.toStdString());
        eff.fx->dispatch(effSetChunk, 0, b64.size(), b64.data(), 0.f);
      }
    }
    else
    {
      if(params_it != base.MemberEnd())
      {
        const auto& arr = params_it->value.GetArray();
        for(std::size_t i = 0; i < arr.Size(); i++)
        {
          eff.fx->setParameter(i, arr[i].GetDouble());
        }
      }
    }

    // Reload the vst parameters in the score UI controls
    for(std::size_t i = VST_FIRST_CONTROL_INDEX(eff.takesMidi()); i < eff.inlets().size();
        i++)
    {
      auto inlet = safe_cast<vst::ControlInlet*>(eff.inlets()[i]);
      inlet->setValue(eff.fx->getParameter(inlet->fxNum));
    }
  }
  else
  {
    // Couldn't load the VST, keep the vst data so that we can resave it
    // TODO do the same with the DataStream one
    if(data_it != base.MemberEnd())
    {
      eff.m_backup_chunk = JsonValue{data_it->value}.toStdString();
    }

    if(params_it != base.MemberEnd())
    {
      const auto& arr = params_it->value.GetArray();
      eff.m_backup_float_data.resize(arr.Size());
      for(std::size_t i = 0; i < arr.Size(); i++)
      {
        eff.m_backup_float_data[i] = arr[i].GetDouble();
      }
    }
  }
}

template <>
void DataStreamReader::read(const vst::ControlInlet& p)
{
  m_stream << p.fxNum << p.m_value;
}
template <>
void DataStreamWriter::write(vst::ControlInlet& p)
{
  m_stream >> p.fxNum >> p.m_value;
}

template <>
void JSONReader::read(const vst::ControlInlet& p)
{
  obj["FxNum"] = p.fxNum;
  obj["Value"] = p.value();
}
template <>
void JSONWriter::write(vst::ControlInlet& p)
{
  p.fxNum = obj["FxNum"].toInt();
  p.setValue(obj["Value"].toDouble());
}
