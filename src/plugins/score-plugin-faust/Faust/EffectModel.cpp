#include "EffectModel.hpp"

#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Execution/TelemetryInterface.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/ExternalFiles.hpp>
#include <Process/LoadedName.hpp>
#include <Process/PresetHelpers.hpp>

#include <Library/LibrarySettings.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/DeleteAll.hpp>
#include <score/tools/FilePath.hpp>
#include <score/tools/IdentifierGeneration.hpp>
#include <score/tools/std/String.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/nodes/faust/faust_node.hpp>
#include <ossia/detail/disable_fpe.hpp>

#include <boost/predef.h>

#include <QDialog>
#include <QDialogButtonBox>
#include <QDirIterator>
#include <QFileInfo>
#include <QPlainTextEdit>
#include <QTimer>
#include <QVBoxLayout>

#include <Faust/Commands.hpp>
#include <Faust/Descriptor.hpp>
#include <Faust/Utils.hpp>
#if BOOST_ARCH_X86
#include <xmmintrin.h>
#endif
#include <wobjectimpl.h>

#if __has_include(<sndfile.h>)
// Disabled because it breaks build on ArchLinux due to a bug in LibsndfileReader.h
#if defined(SAMPLERATE)
#undef SAMPLERATE
#endif
#define FAUST_HAS_SNDFILE 1
#include <faust/gui/SoundUI.h>
#endif
W_OBJECT_IMPL(Faust::FaustEffectModel)
std::list<::GUI*> GUI::fGuiList;
namespace Process
{

template <>
QString
EffectProcessFactory_T<Faust::FaustEffectModel>::customConstructionData() const noexcept
{
  return "process = _;";
}

// FIXME
template <>
Process::Descriptor
EffectProcessFactory_T<Faust::FaustEffectModel>::descriptor(QString txt) const noexcept
{
  Process::Descriptor d;
  d.category = Process::ProcessCategory::AudioEffect;

  const auto desc = Faust::initDescriptor(txt);
  if(!desc.prettyName.isEmpty())
    d.prettyName = desc.prettyName;
  else
    d.prettyName = "Faust effect";

  // Only a declared author is one: the copyright holder can be someone else,
  // so it stays a notice next to the license.
  d.author = desc.author;

  QStringList lines;
  if(!desc.description.isEmpty())
    lines.push_back(desc.description);
  if(!desc.version.isEmpty())
    lines.push_back(QStringLiteral("Version: ") + desc.version);
  if(!desc.license.isEmpty())
    lines.push_back(QStringLiteral("License: ") + desc.license);
  if(!desc.copyright.isEmpty())
    lines.push_back(QStringLiteral("Copyright: ") + desc.copyright);
  d.description = lines.join('\n');

  if(!desc.reference.isEmpty())
    d.documentationLink = desc.reference;
  else
    d.documentationLink
        = QUrl(QStringLiteral("https://ossia.io/score-docs/processes/faust.html"));

  return d;
}

template <>
Process::Descriptor EffectProcessFactory_T<Faust::FaustEffectModel>::descriptor(
    const Process::ProcessModel& d) const noexcept
{
  Process::Descriptor desc;
  return descriptor(d.effect());
}
}
namespace Faust
{

static std::vector<std::string> getLibpaths()
{
  auto& lib = score::AppContext().settings<Library::Settings::Model>();

  std::vector<std::string> ret;
  for(auto& path : lib.getIncludePaths())
    ret.push_back(path.toStdString());

  return ret;
}

FaustEffectModel::FaustEffectModel(
    TimeVal t, const QString& faustProgram, const Id<Process::ProcessModel>& id,
    QObject* parent)
    : Process::ProcessModel{t, id, "Faust", parent}
{
  init();
  setScript(faustProgram);
}

FaustEffectModel::~FaustEffectModel() { }

bool FaustEffectModel::validate(const QString& txt) const noexcept
{
  SCORE_TODO;
  return true;
}

Process::ScriptChangeResult FaustEffectModel::setScript(const QString& txt)
{
  if(txt != m_script)
  {
    m_script = txt;
    if(m_script.isEmpty())
      m_script = "process = _;";
    auto res = reload();
    scriptChanged(m_script);
    return res;
  }
  return {};
}

void FaustEffectModel::init() { }

QString FaustEffectModel::prettyName() const noexcept
{
  return m_declareName.isEmpty() ? "Faust" : m_declareName;
}

void FaustEffectModel::mapExternalFiles(Process::ExternalFileMap& map)
{
  Process::ProcessModel::mapExternalFiles(map);

  // The .dsp source itself is inlined in the document. m_path is the folder
  // its `import(...)` statements resolve against: collecting it would mean
  // pulling in a whole Faust library tree, so it is only reported.
  if(!m_path.isEmpty())
    map.map(
        {.path = score::relativizeFilePath(m_path, score::IDocument::documentContext(*this)),
         .kind = score::FileKind::Folder,
         .usage = Process::FileUsage::Input,
         .directory = true,
         .rewritable = false,
         .owner = map.owner});
}

static bool faustIsMidi(llvm_dsp& dsp)
{
  struct _ final : Meta
  {
    bool midi{};
    void declare(const char* key, const char* value) override
    {
      if(key == std::string("options")
         && std::string(value).find("[midi:on]") != std::string::npos)
        midi = true;
    }
  } meta;
  dsp.metadata(&meta);

  if(meta.midi)
    return true;

  struct _2 final : ::UI
  {
    bool gate{false};
    bool freq{false};
    bool gain{false};

    void openTabBox(const char* label) override { }
    void openHorizontalBox(const char* label) override { }
    void openVerticalBox(const char* label) override { }
    void closeBox() override { }

    // -- active widgets

    void addButton(const char* label, FAUSTFLOAT* zone) override
    {
      if(label == std::string("gate"))
        gate = true;
    }
    void addCheckButton(const char* label, FAUSTFLOAT* zone) override { }
    void addVerticalSlider(
        const char* label, FAUSTFLOAT* zone, FAUSTFLOAT init, FAUSTFLOAT min,
        FAUSTFLOAT max, FAUSTFLOAT step) override
    {
      if(label == std::string("freq"))
        freq = true;
      if(label == std::string("gain"))
        gain = true;
    }
    void addHorizontalSlider(
        const char* label, FAUSTFLOAT* zone, FAUSTFLOAT init, FAUSTFLOAT min,
        FAUSTFLOAT max, FAUSTFLOAT step) override
    {
      addVerticalSlider(label, zone, init, min, max, step);
    }
    void addNumEntry(
        const char* label, FAUSTFLOAT* zone, FAUSTFLOAT init, FAUSTFLOAT min,
        FAUSTFLOAT max, FAUSTFLOAT step) override
    {
      if(label == std::string("freq"))
        freq = true;
      if(label == std::string("gain"))
        gain = true;
    }

    // -- passive widgets

    void addHorizontalBargraph(
        const char* label, FAUSTFLOAT* zone, FAUSTFLOAT min, FAUSTFLOAT max) override
    {
    }
    void addVerticalBargraph(
        const char* label, FAUSTFLOAT* zone, FAUSTFLOAT min, FAUSTFLOAT max) override
    {
    }

    // -- soundfiles

    void
    addSoundfile(const char* label, const char* filename, Soundfile** sf_zone) override
    {
    }

  } ui;

  dsp.buildUserInterface(&ui);
  return ui.freq && ui.gain && ui.gate;
}

Process::ScriptChangeResult FaustEffectModel::reload()
{
  Process::ScriptChangeResult res;
  auto& ctx = score::IDocument::documentContext(*this);
  score::delete_later<Process::Inlets>& inlets_to_clear = res.inlets;
  score::delete_later<Process::Outlets>& outlets_to_clear = res.outlets;

  // Needed because Faust crashes without FPE
  struct on_finished
  {
    ~on_finished() { ossia::disable_fpe(); }
  } fpe_guard;

  auto fx_text = m_script.toUtf8();
  if(fx_text.isEmpty())
  {
    return res;
  }

  const QString previousName = m_declareName;
  if(QFile f{fx_text}; f.open(QIODevice::ReadOnly))
  {
    QFileInfo fi{f};
    m_path = fi.absolutePath();
    fx_text = f.readAll();
    m_script = fx_text;
    m_declareName = fi.completeBaseName();
  }
  else
  {
    m_declareName = QStringLiteral("Faust");
  }

  const char* triple =
#if defined(_WIN32)
      "x86_64-pc-windows-msvc"
#elif defined(__EMSCRIPTEN__)
      "wasm32-unknown-unknown-wasm"
#elif defined(__APPLE__)
      // The host's triple: code generated for any other aarch64 OS uses x18,
      // which macOS reserves and clobbers.
      ""
#elif defined(__aarch64__)
      "aarch64-none-linux-gnueabi"
#elif defined(__arm__)
      "arm-none-linux-gnueabihf"
#else
      ""
#endif
      ;

  std::string fx_path = score::locateFilePath(m_path, ctx).toStdString();
  auto str = fx_text.toStdString();

  std::vector<const char*> argv;
  argv.push_back(sizeof(FAUSTFLOAT) == 4 ? "-single" : "-double");
  argv.push_back("-vec");

  if(!fx_path.empty())
  {
    argv.push_back("-I");
    argv.push_back(fx_path.c_str());
  }

  const auto libPaths = getLibpaths();
  for(auto& lib : libPaths)
  {
    argv.push_back("-I");
    argv.push_back(lib.c_str());
  }

  std::string err;
  err.resize(4097);
  llvm_dsp_factory* fac{};

  // https://github.com/grame-cncm/faust/issues/1117
  ossia::reset_default_fpu_state();

  fac = createDSPFactoryFromString(
      "score", str, argv.size(), argv.data(), triple, err, -1);

  if(err[0] != 0)
  {
    errorMessage(0, QString::fromStdString(err));
    qDebug() << "Faust error: " << err;
  }

  if(!fac)
  {
    // TODO mark as invalid, like JS
    return res;
  }

  auto obj = fac->createDSPInstance();
  if(!obj)
    return res;

  res.valid = true;

  if(faustIsMidi(*obj))
  {
    delete obj;
    deleteDSPFactory(fac);
    fac = nullptr;
    {
      auto midi_fac = ossia::nodes::createCustomPolyDSPFactoryFromString(
          "score", str, argv.size(), argv.data(), triple, err, -1);
      auto midi_obj = midi_fac->createPolyDSPInstance(4, true, true);
      {
        auto fac = midi_fac;
        auto obj = midi_obj;

        static std::vector<std::shared_ptr<ossia::nodes::custom_dsp_poly_factory>>
            dsp_poly_factories;
        const bool had_dsp = bool(faust_object);
        const bool had_poly_dsp = bool(faust_poly_object);
        faust_poly_object.reset(obj);
        faust_poly_factory.reset(fac);

        faust_object.reset();
        faust_factory.reset();

        dsp_poly_factories.push_back(faust_poly_factory);
        Process::Inlets toRemove;
        Process::Outlets toRemoveO;
        if(had_poly_dsp)
        {
          // updating an existing DSP
          // Try to reuse controls
          Faust::UpdateUI<decltype(*this), true, true> ui{*this, toRemove, toRemoveO};
          ui.i = 2;
          ui.o = 1;
          faust_poly_object->buildUserInterface(&ui);

          for(std::size_t i = ui.i; i < m_inlets.size(); i++)
          {
            toRemove.push_back(m_inlets[i]);
          }
          m_inlets.resize(ui.i);

          for(std::size_t i = ui.o; i < m_outlets.size(); i++)
          {
            toRemoveO.push_back(m_outlets[i]);
          }
          m_outlets.resize(ui.o);

          score::clearAndDeleteLater(toRemove, inlets_to_clear);
          score::clearAndDeleteLater(toRemoveO, outlets_to_clear);
        }
        else if((!m_inlets.empty() || !m_outlets.empty()) && !had_poly_dsp && !had_dsp)
        {
          // Try to reuse controls
          Faust::UpdateUI<decltype(*this), false, true> ui{*this, toRemove, toRemoveO};
          ui.i = 2;
          ui.o = 1;
          faust_poly_object->buildUserInterface(&ui);
        }
        else
        {
          score::clearAndDeleteLater(m_inlets, inlets_to_clear);
          score::clearAndDeleteLater(m_outlets, outlets_to_clear);

          m_inlets.push_back(
              new Process::AudioInlet{"Audio In", getStrongId(m_inlets), this});
          m_inlets.push_back(
              new Process::MidiInlet{"MIDI In", getStrongId(m_inlets), this});

          auto out = new Process::AudioOutlet{"Audio Out", getStrongId(m_outlets), this};
          out->setPropagate(true);
          m_outlets.push_back(out);

          Faust::UI<decltype(*this), true> ui{*this};
          faust_poly_object->buildUserInterface(&ui);
        }
      }
    }
  }
  else
  {
    static std::vector<std::shared_ptr<llvm_dsp_factory>> dsp_factories;
    const bool had_dsp = bool(faust_object);
    const bool had_poly_dsp = bool(faust_poly_object);
    faust_poly_object.reset();
    faust_poly_factory.reset();

    faust_object.reset(obj);
    faust_factory.reset(fac, deleteDSPFactory);

    dsp_factories.push_back(faust_factory);
    Process::Inlets toRemove;
    Process::Outlets toRemoveO;
    if(had_dsp)
    {
      // Try to reuse controls
      Faust::UpdateUI<decltype(*this), true, false> ui{*this, toRemove, toRemoveO};
      faust_object->buildUserInterface(&ui);

      for(std::size_t i = ui.i; i < m_inlets.size(); i++)
      {
        toRemove.push_back(m_inlets[i]);
      }
      m_inlets.resize(ui.i);

      for(std::size_t i = ui.o; i < m_outlets.size(); i++)
      {
        toRemoveO.push_back(m_outlets[i]);
      }
      m_outlets.resize(ui.o);

      score::clearAndDeleteLater(toRemove, inlets_to_clear);
      score::clearAndDeleteLater(toRemoveO, outlets_to_clear);
    }
    else if((!m_inlets.empty() || !m_outlets.empty()) && !had_dsp && !had_poly_dsp)
    {
      // loading - controls already exist but not linked to the dsp
      Faust::UpdateUI<decltype(*this), false, false> ui{*this, toRemove, toRemoveO};
      faust_object->buildUserInterface(&ui);
    }
    else
    {
      // creating a new dsp
      score::clearAndDeleteLater(m_inlets, inlets_to_clear);
      score::clearAndDeleteLater(m_outlets, outlets_to_clear);

      m_inlets.push_back(
          new Process::AudioInlet{"Audio In", getStrongId(m_inlets), this});
      auto out = new Process::AudioOutlet{"Audio Out", getStrongId(m_outlets), this};
      out->setPropagate(true);
      m_outlets.push_back(out);

      Faust::UI<decltype(*this), false> ui{*this};
      faust_object->buildUserInterface(&ui);
    }
  }

  auto lines = fx_text.split('\n');
  for(int i = 0; i < std::min(5, int(lines.size())); i++)
  {
    if(lines[i].startsWith("declare name"))
    {
      auto s = lines[i].indexOf('"', 12);
      if(s > 0)
      {
        auto e = lines[i].indexOf('"', s + 1);
        if(e > s)
        {
          m_declareName = lines[i].mid(s + 1, e - s - 1);
          prettyNameChanged();
        }
      }
      break;
    }
  }

  Process::nameAfterScript(metadata(), previousName, m_declareName);
  Process::labelAfterScript(metadata(), previousName, m_declareName);

  return res;
}

QString FaustEffectModel::effect() const noexcept
{
  return m_script;
}

void FaustEffectModel::loadPreset(const Process::Preset& preset)
{
  Process::loadScriptProcessPreset<FaustEffectModel::p_script>(*this, preset);
}

Process::Preset FaustEffectModel::savePreset() const noexcept
{
  return Process::saveScriptProcessPreset(*this, this->m_script);
}

}

namespace Faust
{
// The import folder is kept resolved in memory, like the patch of a Pd process:
// the serializers write it relative to wherever the document is being saved,
// which a <PROJECT>: path kept as is would not follow through a "Save as".
static QString resolvedImportFolder(const FaustEffectModel& eff, const QString& stored)
{
  const QString abs
      = score::locateFilePath(stored, score::IDocument::documentContext(eff));
  return QFileInfo{abs}.isDir() ? abs : stored;
}
}

template <>
void DataStreamReader::read(const Faust::FaustEffectModel& eff)
{
  m_stream << eff.m_script
           << score::relativizeFilePath(eff.m_path, score::IDocument::documentContext(eff));
  readPorts(*this, eff.m_inlets, eff.m_outlets);
}

template <>
void DataStreamWriter::write(Faust::FaustEffectModel& eff)
{
  const Process::LoadedName loadedName{eff.metadata()};
  QString path;
  m_stream >> eff.m_script >> path;
  eff.m_path = Faust::resolvedImportFolder(eff, path);
  eff.reload();
  writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), eff.m_inlets,
      eff.m_outlets, &eff);
}

template <>
void JSONReader::read(const Faust::FaustEffectModel& eff)
{
  obj["Text"] = eff.script();
  obj["Path"]
      = score::relativizeFilePath(eff.m_path, score::IDocument::documentContext(eff));
  readPorts(*this, eff.m_inlets, eff.m_outlets);
}

template <>
void JSONWriter::write(Faust::FaustEffectModel& eff)
{
  const Process::LoadedName loadedName{eff.metadata()};
  eff.m_script = obj["Text"].toString();
  if(auto path_it = obj.tryGet("Path"))
    eff.m_path = Faust::resolvedImportFolder(eff, path_it->toString());
  eff.reload();
  writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), eff.m_inlets,
      eff.m_outlets, &eff);
}

namespace Execution
{

FaustEffectComponent::FaustEffectComponent(
    Faust::FaustEffectModel& proc, const Execution::Context& ctx, QObject* parent)
    : ProcessComponent_T{proc, ctx, "FaustComponent", parent}
{
  connect(&proc, &Faust::FaustEffectModel::programChanged, this, [this] {
    ++generation;
    for(auto& c : this->m_controlConnections)
      QObject::disconnect(c);
    m_controlConnections.clear();

    auto& ctx = system();
    Execution::SetupContext& setup = ctx.setup;
    auto old_node = this->node;

    Execution::Transaction commands{ctx};
    if(old_node)
    {
      setup.unregister_node(process(), this->node, commands);
    }

    reload(commands);

    if(this->node)
    {
      setup.register_node(process(), this->node, commands);
      nodeChanged(old_node, this->node, &commands);
    }

    commands.run_all();
  }, Qt::DirectConnection);

  Execution::Transaction commands{ctx};
  reload(commands);
  commands.run_all();
}

void FaustEffectComponent::reload(Execution::Transaction& transaction)
{
  auto& proc = process();
  if(proc.faust_object)
  {
    reloadFx(transaction);
#if FAUST_HAS_SNDFILE
    static SoundUI soundinterface("", system().execState->sampleRate);
    proc.faust_object->buildUserInterface(&soundinterface);
#endif
  }
  else if(proc.faust_poly_object)
  {
    reloadSynth(transaction);
#if FAUST_HAS_SNDFILE
    static SoundUI soundinterface("", system().execState->sampleRate);
    proc.faust_poly_object->buildUserInterface(&soundinterface);
#endif
  }
}

// TODO reuse this code
template <typename Node_T>
void FaustEffectComponent::setupExecutionControls(
    const Node_T& node, int firstControlIndex)
{
  auto& proc = process();
  auto& ctx = system();
  typename Node_T::weak_type weak_node = node;

  for(std::size_t i = firstControlIndex, N = proc.inlets().size(); i < N; i++)
  {
    auto inlet = static_cast<Process::ControlInlet*>(proc.inlets()[i]);

    node->set_control(i - firstControlIndex, ossia::convert<float>(inlet->value()));
    auto inl = this->node->root_inputs()[i];
    auto& vp = *inl->target<ossia::value_port>();
    vp.type = inlet->value().get_type();
    vp.domain = inlet->domain().get();

    auto c = connect(
        inlet, &Process::ControlInlet::valueChanged, this,
        [this, weak_node, inl, gen = this->generation](const ossia::value& v) {
      if(auto node = weak_node.lock())
        system().executionQueue.enqueue([inl, weak_node, val = v, gen]() mutable {
          if(auto n = weak_node.lock())
            if(gen == n->generation)
              inl->target<ossia::value_port>()->write_value(std::move(val), 0);
        });
    });
    m_controlConnections.push_back(c);
  }

}

template <typename Node_T>
void FaustEffectComponent::setupExecutionControlOutlets(
    const Node_T& node, int firstControlIndex)
{
  auto& proc = process();
  auto& ctx = system();
  typename Node_T::weak_type weak_node = node;

  for(std::size_t i = firstControlIndex, N = proc.outlets().size(); i < N; i++)
  {
    auto outlet = static_cast<Process::ControlOutlet*>(proc.outlets()[i]);
    *node->displays[i - firstControlIndex].second
        = ossia::convert<float>(outlet->value());
    auto outl = this->node->root_outputs()[i];
    auto& vp = *outl->target<ossia::value_port>();
    vp.type = outlet->value().get_type();
    vp.domain = outlet->domain().get();

    auto c = connect(
        outlet, &Process::ControlOutlet::valueChanged, this,
        [this, weak_node, outl, gen = this->generation](const ossia::value& v) {
      if(auto node = weak_node.lock())
        system().executionQueue.enqueue([outl, weak_node, val = v, gen]() mutable {
          if(auto n = weak_node.lock())
            if(gen == n->generation)
              outl->target<ossia::value_port>()->write_value(std::move(val), 0);
        });
    });
    m_controlConnections.push_back(c);
  }
}

template <typename Node_T>
void FaustEffectComponent::setupExecutionFeedback(
    const Node_T& node, int firstControlIndex, int firstDisplayIndex)
{
  auto* telemetry = system().telemetry;
  if(!telemetry)
    return;

  // What the DSP runs with, as of its latest tick, at the rate and under the
  // setting of every execution feedback.
  auto c = connect(
      telemetry, &Execution::TelemetryInterface::updated, this,
      [weak_node = typename Node_T::weak_type{node}, firstControlIndex,
       firstDisplayIndex, proc = QPointer{&process()}] {
    // The component goes with the GC queue, after the process.
    auto node = weak_node.lock();
    if(!node || !proc)
      return;
    const auto* values = node->ui.consume();
    if(!values)
      return;

    const std::size_t controls = node->controls.size();
    const std::size_t displays = node->displays.size();
    for(std::size_t i = 0; i < controls; i++)
    {
      const std::size_t port = firstControlIndex + i;
      if(port < proc->inlets().size())
        if(auto inlet = qobject_cast<Process::ControlInlet*>(proc->inlets()[port]))
          inlet->setExecutionValue((*values)[i]);
    }
    for(std::size_t i = 0; i < displays; i++)
    {
      const std::size_t port = firstDisplayIndex + i;
      if(port < proc->outlets().size())
        if(auto outlet = qobject_cast<Process::ControlOutlet*>(proc->outlets()[port]))
          outlet->setExecutionValue((*values)[controls + i]);
    }
  });
  m_controlConnections.push_back(c);
}

void FaustEffectComponent::reloadSynth(Execution::Transaction& transaction)
{
  using faust_type = ossia::nodes::faust_synth;
  auto& proc = process();
  auto& ctx = system();

  proc.faust_poly_object->init(ctx.execState->sampleRate);
  auto node = ossia::make_node<faust_type>(*ctx.execState, proc.faust_poly_object);
  node->generation = this->generation;
  this->node = node;

  if(!m_ossia_process)
    m_ossia_process = std::make_shared<ossia::node_process>(node);
  else
    ctx.setup.replace_node(m_ossia_process, node, transaction);

  setupExecutionControls(node, 2);
  setupExecutionControlOutlets(node, 1);
  setupExecutionFeedback(node, 2, 1);
}

void FaustEffectComponent::reloadFx(Execution::Transaction& transaction)
{
  auto& proc = process();
  auto& ctx = system();
  proc.faust_object->init(ctx.execState->sampleRate);

  auto setup = [&](auto& node) {
    this->node = node;
    if(!m_ossia_process)
      m_ossia_process = std::make_shared<ossia::node_process>(node);
    else
      ctx.setup.replace_node(m_ossia_process, node, transaction);
    setupExecutionControls(node, 1);
    setupExecutionControlOutlets(node, 1);
    setupExecutionFeedback(node, 1, 1);
  };

  if(proc.faust_object->getNumInputs() <= 1 && proc.faust_object->getNumOutputs() == 1)
  {
    using faust_type = ossia::nodes::faust_mono_fx;
    auto node = ossia::make_node<faust_type>(*ctx.execState, proc.faust_object);
    node->generation = this->generation;
    setup(node);
  }
  else
  {
    using faust_type = ossia::nodes::faust_fx;
    auto node = ossia::make_node<faust_type>(*ctx.execState, proc.faust_object);
    node->generation = this->generation;
    setup(node);
  }
}

}
W_OBJECT_IMPL(Execution::FaustEffectComponent)
