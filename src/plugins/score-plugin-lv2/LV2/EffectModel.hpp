#pragma once
#include <Process/Execution/ProcessComponent.hpp>
#include <Process/GenericProcessFactory.hpp>
#include <Process/Process.hpp>

#include <Control/DefaultEffectItem.hpp>
#include <Effect/EffectFactory.hpp>
#include <LV2/Context.hpp>
#include <LV2/UiChannel.hpp>
#include <Process/Preset.hpp>

#include <ossia/dataflow/node_process.hpp>

#include <QTimer>

#include <lilv/lilvmm.hpp>

#include <score_plugin_lv2_export.h>

#include <atomic>
#include <optional>

#include <verdigris>

namespace LV2
{
class Model;
// Call after a rescan: LilvPlugin* values may dangle if lilv rebuilt its index
SCORE_PLUGIN_LV2_EXPORT void clearPluginCache();

// Resolve a plug-in URI, bundle path or (legacy) display name against the
// loaded world, loading its bundle on demand. Main thread only.
// (get_lv2_plugin_name is declared in LV2/Context.hpp.)
SCORE_PLUGIN_LV2_TEST_EXPORT std::optional<Lilv::Plugin>
find_lv2_plugin(Lilv::World& world, QString path);
}
PROCESS_METADATA(
    , LV2::Model, "fd5243ba-70b5-4164-b44a-ecb0dcdc0494", "LV2", "LV2",
    Process::ProcessCategory::AudioEffect, "Plugins", "LV2 plug-in", "ossia score", {}, {}, {},
    QUrl("https://ossia.io/score-docs/processes/audio-plugins.html#common-formats-vst-vst3-lv2-jsfx"),
    Process::ProcessFlags::ExternalEffect)
DESCRIPTION_METADATA(, LV2::Model, "LV2")
namespace LV2
{
class SCORE_PLUGIN_LV2_EXPORT Model : public Process::ProcessModel
{
  W_OBJECT(Model)
  SCORE_SERIALIZE_FRIENDS
public:
  PROCESS_METADATA_IMPL(Model)
  Model(
      TimeVal t, const QString& name, const Id<Process::ProcessModel>&, QObject* parent);

  ~Model() override;
  template <typename Impl>
  Model(Impl& vis, QObject* parent)
      : ProcessModel{vis, parent}
  {
    vis.writeTo(*this);
  }

  QString effect() const noexcept override { return m_effectPath; }

  void setEffect(const QString& s) { m_effectPath = s; }

  QString prettyName() const noexcept override;

  bool hasExternalUI() const noexcept;

  void loadPreset(const Process::Preset& preset) override;
  //! Its ports are those its description lists: a state sets their values
  bool presetChangesPorts(const Process::Preset&) const noexcept override
  {
    return false;
  }
  Process::Preset savePreset() const noexcept override;
  std::vector<Process::Preset> builtinPresets() const noexcept override;

  const LilvPlugin* plugin{};
  //! Neither found nor, when its description is, instantiated: its binary can
  //! be gone, or one it needs
  bool missing() const noexcept { return !plugin || !effectContext.instance; }
  //! The state it was saved with, while the plug-in cannot be loaded: it is
  //! written back as is, as are the ports, which are then those of the document
  QByteArray savedState;
  mutable LV2::EffectContext effectContext;
  LV2::HostContext* hostContext{};

  std::size_t m_controlInStart{};
  std::size_t m_controlOutStart{};
  mutable moodycamel::ReaderWriterQueue<Message> ui_events;     // from ui to score
  //! What the plug-in and its UI say to each other through the audio thread.
  //! Its listening flag tells whether a UI reads what the plug-in says for
  //! it: without one, the audio thread does not queue it.
  std::shared_ptr<UiChannel> uiChannel;

  //! [main thread] Passes on to the plug-in what its UI said that waits for
  //! room, until nothing waits
  void flushUiMessages() const;

  ossia::hash_map<uint32_t, std::pair<Process::ControlInlet*, bool>> control_map;
  //! A port value handed to lilv while it saves a state, which copies it
  mutable float portValueForState{};
  ossia::hash_map<uint32_t, Process::ControlOutlet*> control_out_map;
  //! lv2:sampleRate ports: their controls hold a fraction of the sample rate
  ossia::hash_set<uint32_t> sample_rate_ports;
  //! pprops:trigger ports: their controls have no value to show or to save
  ossia::hash_set<uint32_t> trigger_ports;

  //! The control of a parameter the plug-in declares patch:writable
  struct PatchControl
  {
    Process::ControlInlet* inlet{};
    //! What the plug-in has, as far as is known: from the state it was given,
    //! what it said, or what it has run with. A path is an absolute one.
    std::optional<ossia::value> in_plugin;
    std::string uri;
    patch_type type{};
    //! It had a value once: what the control has is meant for it since, the
    //! default included
    bool known{};
  };
  //! In the order of LV2Data::patch_parameters
  std::vector<PatchControl> patch_controls;

  //! The outlets of the parameters the plug-in only tells, in the order of
  //! LV2Data::patch_reports
  struct PatchReport
  {
    Process::ControlOutlet* outlet{};
    patch_type type{};
  };
  std::vector<PatchReport> patch_reports;

  //! The value of a parameter as the plug-in gets it: the file a path names,
  //! which in score may be relative to the document or the library
  std::optional<ossia::value> patchToPlugin(const PatchControl& c) const;

  //! The controls follow the parameters that a state given to the plug-in sets
  void readPatchState(const LilvState* state);
  //! What the plug-in said while it runs is shown by the controls. It is an edit
  //! of the document only while the UI of the plug-in is open, as what that UI
  //! does to the control ports.
  void readPatchFeedback();
  bool readingPatchFeedback() const noexcept { return m_readingFeedback; }
  //! Whether the value of the control is one to give to the plug-in. One left
  //! as it was made says nothing of a parameter nothing is known of.
  bool isPatchValueSet(const PatchControl& c) const;
  //! A preset was loaded in the instance: what it has is in patch_controls
  void patchStateLoaded() E_SIGNAL(SCORE_PLUGIN_LV2_EXPORT, patchStateLoaded)

  //! The controls have what the last state restored in the instance holds
  void stateRestored(uint32_t restores)
      E_SIGNAL(SCORE_PLUGIN_LV2_EXPORT, stateRestored, restores)

  //! A control value as the plug-in, its UI and its state have it
  float toPlugin(uint32_t port_index, float v) const noexcept;
  float fromPlugin(uint32_t port_index, float v) const noexcept;

  //! The ports of the document instead of those of the description, if any
  void keepSavedPorts(Process::Inlets&& ins, Process::Outlets&& outs);

private:
  void reload();
  void makePatchControls(const LV2Data& data);
  void makePatchReports(const LV2Data& data);
  void setPatchValue(PatchControl& c, const ossia::value& absolute);
  bool m_readingFeedback{};
  //! The plug-in has a state to restore, besides its ports
  bool m_restorable{};
  QString m_effectPath;
  void readPlugin();

  ossia::float_vector fInControls, fOutControls;
};

class LV2EffectComponent final
    : public Execution::ProcessComponent_T<LV2::Model, ossia::node_process>
{
  W_OBJECT(LV2EffectComponent)
  COMPONENT_METADATA("57f50003-a179-424a-80b1-b9394d73a84a")

public:
  static constexpr bool is_unique = true;

  LV2EffectComponent(LV2::Model& proc, const Execution::Context& ctx, QObject* parent);

  void lazy_init() override;
  void stop() override;

private:
  // per_channel voice-pool grower (main thread). Audio thread pushes high-water mark.
  QTimer* m_grow_timer{};
  int m_pool_sample_rate{};
  std::size_t m_pool_pushed{};
  std::size_t m_pool_max_requested{};

  void growVoicePoolTick();

  //! The inlet of a patch:writable parameter, before the node runs
  template <typename Node>
  void setupPatchInlet(Node& node, std::size_t k, ossia::inlet_ptr inl);
  void syncPatches();
};
}

namespace Process
{
template <>
QString EffectProcessFactory_T<LV2::Model>::customConstructionData() const noexcept;
}

namespace LV2
{
using ProcessFactory = Process::EffectProcessFactory_T<Model>;
using ExecutorFactory = Execution::ProcessComponentFactory_T<LV2EffectComponent>;
}
