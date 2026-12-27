#pragma once
#include <LV2/Context.hpp>
#include <LV2/PatchMessage.hpp>
#include <LV2/UiChannel.hpp>
#include <LV2/lv2_atom_helpers.hpp>

#include <ossia/dataflow/fx_node.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/fmt.hpp>
#include <ossia/detail/lockfree_queue.hpp>
#include <ossia/detail/pod_vector.hpp>
#include <ossia/detail/small_vector.hpp>
#include <ossia/detail/triple_buffer.hpp>

#include <QCoreApplication>

#include <libremidi/detail/conversion.hpp>
#include <lilv/lilv.h>

#include <algorithm>
#include <limits>
#include <memory>
#include <optional>
#include <type_traits>
#include <vector>

namespace LV2
{

// One LilvInstance + per-voice scratch / atom buffers. Pinned (TimePort holds pointers).
struct voice
{
  SharedInstance instance_holder;
  LilvInstance* instance{}; // cached: instance_holder->instance

  ossia::float_vector fInControls;
  ossia::float_vector fOutControls;
  ossia::float_vector fOtherControls;
  std::vector<ossia::float_vector> fCVs;
  std::vector<ossia::float_vector> fCVOuts;

  std::vector<ossia::float_vector> audio_in_scratch;
  std::vector<ossia::float_vector> audio_out_scratch;

  std::vector<AtomBuffer> midi_atom_ins;
  std::vector<AtomBuffer> midi_atom_outs;
  //! A system-exclusive message reaches the plug-in as one MIDI event, F0 to
  //! F7, once the last of its SysEx7 packets is in.
  std::vector<libremidi::midi2_to_midi1_assembler<>> midi_2to1;
  //! What the plug-in emits reaches the graph message for message: no
  //! controller is merged with another or held back on the way.
  std::vector<libremidi::midi1_to_midi2> midi_1to2;

  std::vector<AtomBuffer> atom_ins;
  std::vector<AtomBuffer> atom_outs;
  //! The atom ports with no direction: an empty sequence, every run.
  std::vector<AtomBuffer> atom_others;

  struct TimePort
  {
    int port;
    AtomBuffer* buffer{};
  };
  //! The inputs carrying time:Position that also carry MIDI or messages of
  //! the UI: the position is written first in their sequence
  std::vector<TimePort> atom_timePosition_shared;
  std::vector<AtomBuffer> atom_timePosition_owned_buffers;
  std::vector<TimePort> atom_timePosition_owned;

  //! By patch:writable parameter, the version the instance has been given, and
  //! the one written for the coming run, 0 for none: it is given once that
  //! run takes place.
  std::vector<uint32_t> patch_given, patch_written;
  //! The version of which the instance may have another value, though it counts
  //! as given: voice 0 set it itself, or this instance set its own. It is sent
  //! when the parameter is set again, even to the same value.
  std::vector<uint32_t> patch_unsure;
  //! The tick in which it was found to need the value again, see send_to_unsure
  std::vector<uint32_t> patch_again;
  //! What the instance last said it has itself, as patch_message::hash(), 0 when
  //! it was given a value since. Not for the first one, whose word is the value.
  std::vector<uint64_t> patch_told;

  //! The worker interface of the instance, when it has a worker
  const LV2_Worker_Interface* worker{};
  //! The instance ran in this cycle: end_run is called
  bool ran{};
  //! There was no room for all the notes off in this cycle
  bool notes_off_left{};

  //! The ports of the plug-in, all of them: what is parked when the instance
  //! outlives this voice
  uint32_t port_count{};

  voice() = default;
  voice(const voice&) = delete;
  voice& operator=(const voice&) = delete;
  voice(voice&&) = delete;
  voice& operator=(voice&&) = delete;

  //! Voice 0's instance survives via the Model's shared ref and is activated
  //! again on the next play. A newer voice that took the instance already
  //! runs it: it stays active, its ports where that voice put them.
  ~voice() noexcept
  {
    if(!instance_holder || !instance || instance_holder->connected_to != this)
      return;
    if(instance_holder->activated)
    {
      std::lock_guard l{instance_holder->instantiation_lock};
      lilv_instance_deactivate(instance);
      instance_holder->activated = false;
    }
    park_ports();
  }

  //! The Model's instance lives on to the next play, connected to the
  //! buffers of this voice, which go now. A plug-in may write to its outputs
  //! whenever a port is connected (Rubber Band updates its latency): until
  //! the next play connects its own, they are connected to a buffer that
  //! never goes. That buffer is shared by every parked instance and never
  //! run with: the voice that takes the instance connects each of its ports.
  //! Not when a newer voice already took the instance.
  void park_ports() noexcept
  {
    if(!instance_holder || !instance || instance_holder.use_count() < 2
       || instance_holder->connected_to != this)
      return;
    alignas(64) static float parking[2 * 4096 + 64]{};
    for(uint32_t p = 0; p < port_count; p++)
      lilv_instance_connect_port(instance, p, parking);
    instance_holder->connected_to = nullptr;
  }
};

enum class voice_routing : std::uint8_t
{
  single,
  // N voices, channel c -> voice c (mono plug-in on multichannel bus)
  per_channel
};

struct voice_strategy
{
  voice_routing routing{voice_routing::single};
  std::size_t voice_count{1};
};

// 1-in/1-out plug-ins get N replicated voices for multichannel host buses
inline voice_strategy
choose_voice_strategy(const LV2Data& data, std::size_t replicate_count = 8) noexcept
{
  const auto ains = data.audio_in_ports.size();
  const auto aouts = data.audio_out_ports.size();
  if(ains == 1 && aouts == 1 && replicate_count > 1)
    return {voice_routing::per_channel, replicate_count};
  return {voice_routing::single, 1};
}

template <typename OnExecStart, typename OnExecFinished>
struct lv2_node final : public ossia::graph_node
{
  LV2Data data;
  std::vector<std::unique_ptr<voice>> voices;
  voice_routing routing{voice_routing::single};

  ossia::float_vector fParamMin, fParamMax, fParamInit;
  //! What a control value is multiplied by for the plug-in, by control index:
  //! the sample rate for a lv2:sampleRate port, 1 otherwise.
  ossia::float_vector fInScale, fOutScale;
  //! pprops:trigger, by control index: on for the run its value comes in only
  std::vector<uint8_t> fInTrigger;
  std::unique_ptr<uint8_t[]> timePositionBuffer{};
  //! The same position with a speed of 0: the transport is stopped.
  std::unique_ptr<uint8_t[]> stoppedPositionBuffer{};
  //! A plug-in only told "speed 1" again after a stop would not know that it
  //! stopped: the first run of a play says "stopped" first (the instance
  //! lives on from the previous play).
  bool m_sendStopped{true};
  //! Counts the stops of the process: the empty tick each requests tells the
  //! plug-in, runs it once, and nothing else. The ticks before it play.
  int mustStop{};
  bool m_stopping{};
  //! The position buffers hold a position: a run happened.
  bool m_timeForged{};
  //! What the positions are written with
  LV2_Atom_Forge m_forge{};

  // Matches LV2_BUF_SIZE__maxBlockLength advertised in Context.cpp
  std::size_t max_block_size{4096};

  // Audio-thread high-water mark; monotonic; main-thread grower reads via in_exec
  std::atomic<std::size_t> requested_voices{0};

  OnExecStart on_start;
  OnExecFinished on_finished;

  //! What the UI of the plug-in and the plug-in say to each other, when it
  //! has one. Set on the main thread before the node runs.
  std::shared_ptr<UiChannel> ui;

  //! What the UI sent to an atom input, MIDI or not, for the voices of the
  //! next run: the events of a sequence, in storage the size of the
  //! sequence the input has. The MIDI inputs first, then the others.
  struct ui_input
  {
    int port{};
    uint32_t room{};
    uint32_t used{};
    std::unique_ptr<uint8_t[]> events;
  };
  std::vector<ui_input> m_uiInputs;
  //! What the patch:writable parameters are set to, and which of m_uiInputs
  //! is the port they go to
  struct patch
  {
    patch_message message;
    //! The sample of the tick it is set at
    int64_t frame{};
    //! It changed in this tick: `frame` is for every instance
    bool changed{};
    //! The version the main thread knows
    uint32_t told{};
    UiChannel::patch_origin origin{UiChannel::given_to_plugin};
  };
  std::vector<patch> m_patches;
  //! By frame
  std::vector<uint32_t> m_patchOrder;
  std::size_t m_patchInput{};
  //! What the plug-in told the parameters it only tells are, for the last
  //! outlets of the node, in their order
  struct report
  {
    patch_message message;
    //! The version the main thread knows
    uint32_t told{};
  };
  std::vector<report> m_reports;
  //! Voice 0 is asked for those it has not told yet, in some rounds with a pause
  //! between them: the next one to look at, the same once it has run, the runs
  //! until the next round
  static constexpr int report_rounds = 4, report_pause = 16;
  std::size_t m_reportNext{}, m_reportWritten{};
  int m_reportRound{}, m_reportPause{};
  //! What it has room for in one run to answer
  uint32_t m_reportRoom{};
  uint32_t m_patchTick{};
  //! The plug-in has run with what is in the inlets up to this frame of the
  //! buffer: all of it stays there for the next ticks of the same buffer
  static constexpr int64_t no_frame = std::numeric_limits<int64_t>::min();
  int64_t m_inletsUntil{no_frame};
  //! Those the state of the other instances was made from had, by parameter
  std::vector<std::optional<ossia::value>> m_stateValues;
  //! Voice 0 is not the instance of the Model, see renew_primary_instance
  bool m_renewed{};

  //! all_notes_off() was called: the next run turns off the notes of every
  //! channel, on the first MIDI input.
  bool m_notesOff{};
  //! In this tick, voice 0 can run its instance
  bool m_primaryFree{true};
  //! InstanceHandle::restores of that instance, when its controls came
  uint32_t m_restores{};

  //! The control outputs of the latest tick, for the interface. Every slot is
  //! sized at construction, so that publishing never allocates.
  ossia::triple_buffer<ossia::float_vector> ui_controls;

  // Avoids RT-unfriendly realloc in append_voice for common channel counts
  static constexpr std::size_t kVoicePoolReserve = 256;

  lv2_node(
      const LV2Data& dat, int sampleRate, voice_strategy strat, OnExecStart os,
      OnExecFinished of)
      : data{dat}
      , routing{strat.routing}
      , on_start{os}
      , on_finished{of}
  {
    this->set_not_fp_safe();

    if(strat.voice_count < 1)
      strat.voice_count = 1;

    const auto audio_in_size = data.audio_in_ports.size();
    const auto audio_out_size = data.audio_out_ports.size();
    const auto cv_size = data.cv_ports.size();
    const auto midi_in_size = data.midi_in_ports.size();
    const auto midi_out_size = data.midi_out_ports.size();
    const auto atom_in_size = data.atom_in_ports.size();
    const auto atom_out_size = data.atom_out_ports.size();
    const auto control_in_size = data.control_in_ports.size();
    const auto control_out_size = data.control_out_ports.size();

    for(std::size_t i = 0; i < 3; i++)
    {
      ui_controls.write_buffer().resize(control_out_size);
      ui_controls.publish();
      ui_controls.consume();
    }

    if(audio_in_size > 0)
      m_inlets.push_back(new ossia::audio_inlet);
    if(audio_out_size > 0)
      m_outlets.push_back(new ossia::audio_outlet);
    for(std::size_t i = 0; i < cv_size; i++)
      m_inlets.push_back(new ossia::audio_inlet);
    for(std::size_t i = 0; i < midi_in_size; i++)
      m_inlets.push_back(new ossia::midi_inlet);
    for(std::size_t i = 0; i < midi_out_size; i++)
      m_outlets.push_back(new ossia::midi_outlet);
    for(std::size_t i = 0; i < atom_in_size; i++)
      m_inlets.push_back(new ossia::value_inlet);
    for(std::size_t i = 0; i < atom_out_size; i++)
      m_outlets.push_back(new ossia::value_outlet);
    for(std::size_t i = 0; i < control_in_size; i++)
      m_inlets.push_back(new ossia::value_inlet);
    for(std::size_t i = 0; i < data.patch_parameters.size(); i++)
      m_inlets.push_back(new ossia::value_inlet);
    for(std::size_t i = 0; i < control_out_size; i++)
      m_outlets.push_back(new ossia::value_outlet);
    for(std::size_t i = 0; i < data.cv_out_ports.size(); i++)
      m_outlets.push_back(new ossia::audio_outlet);
    for(std::size_t i = 0; i < data.patch_reports.size(); i++)
      m_outlets.push_back(new ossia::value_outlet);

    data.portRanges(fParamMin, fParamMax, fParamInit);
    fInScale.resize(control_in_size);
    for(std::size_t i = 0; i < control_in_size; i++)
      fInScale[i] = data.isSampleRatePort(data.control_in_ports[i]) ? sampleRate : 1.f;
    fInTrigger.resize(control_in_size);
    for(std::size_t i = 0; i < control_in_size; i++)
      fInTrigger[i]
          = data.hasProperty(data.control_in_ports[i], data.host.trigger_property);
    fOutScale.resize(control_out_size);
    for(std::size_t i = 0; i < control_out_size; i++)
      fOutScale[i] = data.isSampleRatePort(data.control_out_ports[i]) ? sampleRate : 1.f;

    if(!data.effect.instance_holder)
      throw std::runtime_error("Error while creating a LV2 plug-in");

    voices.reserve(
        routing == voice_routing::per_channel ? kVoicePoolReserve : strat.voice_count);

    // A plug-in without activate() has no way to start over (x42's MIDI
    // generator keeps playing from where it stopped): a play starts on a
    // fresh instance, with the state of the previous one. Not while its UI is
    // open, which talks to the current instance.
    if(auto* desc = lilv_instance_get_descriptor(data.effect.instance);
       desc && !desc->activate && !data.effect.ui_instance)
      renew_primary_instance(sampleRate);

    // Voice 0 reuses the Model's primary instance across play->stop->play
    voices.push_back(build_voice(data.effect.instance_holder));

    // Snapshot so extras inherit loaded samples/models; ports seeded separately below
    LilvState* primary_state = (strat.voice_count > 1) ? snapshot_state_raw() : nullptr;
    if(primary_state)
      read_state_values(primary_state);

    // lv2_node is constructed on the main thread; LV2EffectComponent grows past this
    for(std::size_t i = 1; i < strat.voice_count; ++i)
    {
      auto handle = instantiate_handle(sampleRate);
      if(!handle)
        break;
      if(primary_state)
        lilv_state_restore(
            primary_state, handle->instance, nullptr, nullptr,
            LV2_STATE_IS_PORTABLE, nullptr);
      voices.push_back(build_voice(std::move(handle)));
    }

    if(primary_state)
      lilv_state_free(primary_state);

    if(!data.time_Position_ports.empty())
    {
      timePositionBuffer = std::make_unique<uint8_t[]>(256);
      stoppedPositionBuffer = std::make_unique<uint8_t[]>(256);
      if(data.host.global)
        lv2_atom_forge_init(&m_forge, &data.host.global->map);
    }

    m_uiInputs.reserve(midi_in_size + atom_in_size);
    for(int port : data.midi_in_ports)
      add_ui_input(port);
    for(int port : data.atom_in_ports)
      add_ui_input(port);

    m_patchInput = std::distance(
        m_uiInputs.begin(), ossia::find_if(m_uiInputs, [this](const auto& in) {
      return in.port == data.patch_port;
    }));
    if(!data.patch_parameters.empty())
    {
      m_patches.reserve(data.patch_parameters.size());
      m_patchOrder.reserve(data.patch_parameters.size());
      const auto room = UiChannel::patch_room(data);
      for(auto& p : data.patch_parameters)
      {
        m_patchOrder.push_back(m_patches.size());
        m_patches.push_back({.message{data.host, p, room}});
      }
    }

    if(!voices.empty())
      m_restores = voices[0]->instance_holder->restores;

    if(!data.patch_reports.empty())
    {
      m_reports.reserve(data.patch_reports.size());
      const auto room = UiChannel::report_room(data);
      m_reportRoom = UiChannel::answer_room(data);
      for(const auto& p : data.patch_reports)
        m_reports.push_back({.message{data.host, p, room}});
    }

    requested_voices.store(voices.size(), std::memory_order_relaxed);
  }

  //! [audio thread] The controls and parameters have what the state holds
  void state_restored(uint32_t restores) noexcept { m_restores = restores; }

  // [main thread]
  void read_state_values(const LilvState* state)
  {
    m_stateValues.clear();
    m_stateValues.resize(data.patch_parameters.size());
    readStateParameters(
        state, data.host, data.patch_parameters,
        [this](std::size_t i, ossia::value v) { m_stateValues[i] = std::move(v); });
  }

  //! [main thread] Before the node runs: the value of parameter `k`, and
  //! whether the instance of the Model has it. The others have what the state
  //! they were made with holds.
  void init_patch(std::size_t k, const ossia::value& v, bool model_has_it)
  {
    auto& p = m_patches[k];
    if(p.message.set(v) != patch_change::changed)
      return;
    const auto version = p.message.version();
    const bool in_state = k < m_stateValues.size() && m_stateValues[k] == v;
    for(std::size_t c = 0; c < voices.size(); c++)
      if((c == 0 && !m_renewed) ? model_has_it : in_state)
        voices[c]->patch_given[k] = version;
    if(model_has_it)
      p.told = version;
  }

  //! [audio thread] The state of voice 0, the instance of the Model, was
  //! replaced: the value parameter `k` is to have, and whether that instance
  //! has it now. The others were left as they are.
  void sync_patch(std::size_t k, const ossia::value& v, bool has_it) noexcept
  {
    auto& p = m_patches[k];
    if(p.message.set(v) == patch_change::same)
      send_to_unsure(k);
    p.origin = UiChannel::given_to_plugin;
    p.told = 0;
    if(!voices.empty())
      voices[0]->patch_given[k] = has_it ? p.message.version() : 0;
  }

  // [main thread]
  void add_ui_input(int port)
  {
    const auto room = UiChannel::sequence_room(data.atomBufferSize(port));
    m_uiInputs.push_back({port, room, 0, std::make_unique<uint8_t[]>(room)});
  }

  ~lv2_node() noexcept override
  {
    // May run on audio thread; voice cleanup is main-thread-only per LV2 spec
    if(voices.empty() && !ui)
      return;
    QMetaObject::invokeMethod(
        QCoreApplication::instance(),
        [pending = std::move(voices), ui = std::move(ui)]() mutable {
      pending.clear();
      ui.reset();
    });
  }

  // [main thread]
  std::unique_ptr<voice> build_voice(SharedInstance handle)
  {
    auto v = std::make_unique<voice>();
    v->instance_holder = std::move(handle);
    v->instance = v->instance_holder->instance;
    v->port_count = data.effect.plugin.get_num_ports();
    allocate_voice_buffers(*v);
    connect_voice_ports(*v);
    v->instance_holder->connected_to = v.get();
    activate_voice(*v);
    return v;
  }

  // [main thread]
  SharedInstance instantiate_handle(int sampleRate)
  {
    if(data.host.global)
      return data.host.global->instantiate(data.effect.plugin.me, sampleRate);
    auto* inst
        = lilv_plugin_instantiate(data.effect.plugin.me, sampleRate, data.host.features);
    if(!inst)
      return {};
    return std::make_shared<InstanceHandle>(inst);
  }

  // [main thread] Replaces the Model's instance by a new one in the same state.
  void renew_primary_instance(int sampleRate)
  {
    auto handle = instantiate_handle(sampleRate);
    if(!handle)
      return;
    if(data.host.global)
    {
      if(LilvState* state = lilv_state_new_from_instance(
             data.effect.plugin.me, data.effect.instance, &data.host.global->map,
             nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
             LV2_STATE_IS_PORTABLE, nullptr))
      {
        lilv_state_restore(
            state, handle->instance, nullptr, nullptr, LV2_STATE_IS_PORTABLE, nullptr);
        read_state_values(state);
        lilv_state_free(state);
      }
    }
    data.effect.instance = handle->instance;
    data.effect.instance_holder = std::move(handle);
    m_renewed = true;
  }

  // [main thread] null on failure; grower retries next tick
  std::unique_ptr<voice>
  make_voice_for_pool(int sampleRate, LilvState* state)
  {
    auto handle = instantiate_handle(sampleRate);
    if(!handle)
      return nullptr;

    if(state)
      lilv_state_restore(
          state, handle->instance, nullptr, nullptr, LV2_STATE_IS_PORTABLE,
          nullptr);

    return build_voice(std::move(handle));
  }

  // [main thread] Caller frees with lilv_state_free
  LilvState* snapshot_state_raw() const noexcept
  {
    if(voices.empty() || !voices[0]->instance || !data.host.global)
      return nullptr;
    return lilv_state_new_from_instance(
        data.effect.plugin.me, voices[0]->instance, &data.host.global->map,
        nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
        LV2_STATE_IS_PORTABLE, nullptr);
  }

  // [audio thread] from main-thread grower via in_exec
  void append_voice(std::unique_ptr<voice> v) noexcept
  {
    voices.push_back(std::move(v));
  }

  // [audio thread] Monotonic high-water mark
  void request_voice_count(std::size_t n) noexcept
  {
    auto prev = requested_voices.load(std::memory_order_relaxed);
    while(n > prev
          && !requested_voices.compare_exchange_weak(
              prev, n, std::memory_order_release, std::memory_order_relaxed))
      ;
  }

  void allocate_voice_buffers(voice& v)
  {
    const auto control_in_size = data.control_in_ports.size();
    const auto control_out_size = data.control_out_ports.size();
    const auto cv_size = data.cv_ports.size();
    const auto other_size = data.control_other_ports.size();
    const auto midi_in_size = data.midi_in_ports.size();
    const auto midi_out_size = data.midi_out_ports.size();
    const auto atom_in_size = data.atom_in_ports.size();
    const auto atom_out_size = data.atom_out_ports.size();
    const auto audio_in_size = data.audio_in_ports.size();
    const auto audio_out_size = data.audio_out_ports.size();

    v.fInControls.resize(control_in_size);
    v.fOutControls.resize(control_out_size);
    v.fOtherControls.resize(other_size);

    v.patch_given.resize(data.patch_parameters.size());
    v.patch_written.resize(data.patch_parameters.size());
    v.patch_unsure.resize(data.patch_parameters.size());
    v.patch_again.resize(data.patch_parameters.size());
    v.patch_told.resize(data.patch_parameters.size());

    v.fCVs.resize(cv_size);
    for(auto& cv : v.fCVs)
      cv.resize(max_block_size);
    v.fCVOuts.resize(data.cv_out_ports.size());
    for(auto& cv : v.fCVOuts)
      cv.resize(max_block_size);

    v.audio_in_scratch.resize(audio_in_size);
    for(auto& a : v.audio_in_scratch)
      a.resize(max_block_size);

    v.audio_out_scratch.resize(audio_out_size);
    for(auto& a : v.audio_out_scratch)
      a.resize(max_block_size);

    v.midi_atom_ins.reserve(midi_in_size);
    v.midi_2to1.resize(midi_in_size);
    for(std::size_t i = 0; i < midi_in_size; i++)
      v.midi_atom_ins.emplace_back(
          data.atomBufferSize(data.midi_in_ports[i]), data.host.atom_chunk_id,
          data.host.atom_sequence_id, true);

    v.midi_atom_outs.reserve(midi_out_size);
    v.midi_1to2.resize(midi_out_size);
    for(std::size_t i = 0; i < midi_out_size; i++)
      v.midi_atom_outs.emplace_back(
          data.atomBufferSize(data.midi_out_ports[i]), data.host.atom_chunk_id,
          data.host.atom_sequence_id, false);

    v.atom_ins.reserve(atom_in_size);
    for(std::size_t i = 0; i < atom_in_size; i++)
      v.atom_ins.emplace_back(
          data.atomBufferSize(data.atom_in_ports[i]), data.host.atom_chunk_id,
          data.host.atom_sequence_id, true);

    v.atom_outs.reserve(atom_out_size);
    for(std::size_t i = 0; i < atom_out_size; i++)
      v.atom_outs.emplace_back(
          data.atomBufferSize(data.atom_out_ports[i]), data.host.atom_chunk_id,
          data.host.atom_sequence_id, false);

    v.atom_others.reserve(data.atom_other_ports.size());
    for(int port : data.atom_other_ports)
      v.atom_others.emplace_back(
          data.atomBufferSize(port), data.host.atom_chunk_id,
          data.host.atom_sequence_id, true);

    // time:Position shares the sequence of the MIDI or atom input it comes
    // on (B.Choppr's also carries what its UI sends)
    v.atom_timePosition_owned_buffers.reserve(data.time_Position_ports.size());
    for(int port_index : data.time_Position_ports)
    {
      bool shared = false;
      for(std::size_t k = 0; k < data.midi_in_ports.size() && !shared; ++k)
      {
        if(data.midi_in_ports[k] == port_index)
        {
          v.atom_timePosition_shared.push_back({port_index, &v.midi_atom_ins[k]});
          shared = true;
        }
      }
      for(std::size_t k = 0; k < data.atom_in_ports.size() && !shared; ++k)
      {
        if(data.atom_in_ports[k] == port_index)
        {
          v.atom_timePosition_shared.push_back({port_index, &v.atom_ins[k]});
          shared = true;
        }
      }
      if(!shared)
      {
        v.atom_timePosition_owned_buffers.emplace_back(
            256, data.host.atom_chunk_id, data.host.atom_sequence_id, true);
        v.atom_timePosition_owned.push_back(
            {port_index, &v.atom_timePosition_owned_buffers.back()});
      }
    }

    if(v.instance_holder->worker.requests)
      v.worker = v.instance_holder->worker.iface;

    for(std::size_t i = 0; i < control_in_size; i++)
      v.fInControls[i] = fParamInit[data.control_in_ports[i]] * fInScale[i];

    (void)control_out_size;
    (void)audio_in_size;
    (void)audio_out_size;
  }

  //! Every port of the plug-in, to this voice's buffers: none is left on the
  //! buffer it was parked on. The audio ports are connected again before each
  //! run, to the same scratch buffers.
  void connect_voice_ports(voice& v) noexcept
  {
    auto* inst = v.instance;
    for(std::size_t i = 0; i < data.audio_in_ports.size(); i++)
      lilv_instance_connect_port(inst, data.audio_in_ports[i], v.audio_in_scratch[i].data());
    for(std::size_t i = 0; i < data.audio_out_ports.size(); i++)
      lilv_instance_connect_port(
          inst, data.audio_out_ports[i], v.audio_out_scratch[i].data());
    for(std::size_t i = 0; i < data.control_in_ports.size(); i++)
      lilv_instance_connect_port(inst, data.control_in_ports[i], &v.fInControls[i]);
    for(std::size_t i = 0; i < data.control_out_ports.size(); i++)
      lilv_instance_connect_port(inst, data.control_out_ports[i], &v.fOutControls[i]);
    for(std::size_t i = 0; i < data.cv_ports.size(); i++)
      lilv_instance_connect_port(inst, data.cv_ports[i], v.fCVs[i].data());
    for(std::size_t i = 0; i < data.cv_out_ports.size(); i++)
      lilv_instance_connect_port(inst, data.cv_out_ports[i], v.fCVOuts[i].data());
    for(std::size_t i = 0; i < data.control_other_ports.size(); i++)
      lilv_instance_connect_port(
          inst, data.control_other_ports[i], &v.fOtherControls[i]);
    for(std::size_t i = 0; i < v.midi_atom_ins.size(); i++)
      lilv_instance_connect_port(
          inst, data.midi_in_ports[i], &v.midi_atom_ins[i].buf->atoms);
    for(std::size_t i = 0; i < v.midi_atom_outs.size(); i++)
      lilv_instance_connect_port(
          inst, data.midi_out_ports[i], &v.midi_atom_outs[i].buf->atoms);
    for(std::size_t i = 0; i < v.atom_ins.size(); i++)
      lilv_instance_connect_port(
          inst, data.atom_in_ports[i], &v.atom_ins[i].buf->atoms);
    for(std::size_t i = 0; i < v.atom_outs.size(); i++)
      lilv_instance_connect_port(
          inst, data.atom_out_ports[i], &v.atom_outs[i].buf->atoms);
    for(auto& [port, buf] : v.atom_timePosition_owned)
      lilv_instance_connect_port(inst, port, &buf->buf->atoms);
    for(std::size_t i = 0; i < v.atom_others.size(); i++)
      lilv_instance_connect_port(
          inst, data.atom_other_ports[i], &v.atom_others[i].buf->atoms);
  }

  void activate_voice(voice& v) noexcept
  {
    if(v.instance_holder && v.instance && !v.instance_holder->activated)
    {
      std::lock_guard l{v.instance_holder->instantiation_lock};
      lilv_instance_activate(v.instance);
      v.instance_holder->activated = true;
    }
  }

  //! [audio thread] What the UI sent, for this run: as much as the inputs
  //! have room for, in order; the rest stays in the ring for the next runs.
  void receive_ui_messages() noexcept
  {
    if(!ui)
      return;
    while(ui->to_plugin.try_read(
        [this](const message_ring::header& h) -> std::optional<uint8_t*> {
      auto it = std::find_if(m_uiInputs.begin(), m_uiInputs.end(), [&](const auto& in) {
        return uint32_t(in.port) == h.index;
      });
      if(it == m_uiInputs.end() || h.size < sizeof(LV2_Atom))
        return nullptr;
      const uint32_t size = UiChannel::event_size(h.size);
      if(size > it->room)
        return nullptr;
      if(it->used + size > it->room)
        return std::nullopt;
      uint8_t* ev = it->events.get() + it->used;
      std::memset(ev, 0, sizeof(int64_t));
      it->used += size;
      return ev + sizeof(int64_t);
    }))
    {
    }
  }

  //! What the UI sent to UI input `k`, at the start of the run
  void write_ui_messages(Iterator& it, std::size_t k) noexcept
  {
    const auto& in = m_uiInputs[k];
    for(uint32_t at = 0; at < in.used;)
    {
      const auto* atom
          = reinterpret_cast<const LV2_Atom*>(in.events.get() + at + sizeof(int64_t));
      it.write(0, 0, atom->type, atom->size, (const uint8_t*)LV2_ATOM_BODY_CONST(atom));
      at += UiChannel::event_size(sizeof(LV2_Atom) + atom->size);
    }
  }

  void begin_execution() noexcept override { m_inletsUntil = no_frame; }

  //! Where the values of this tick end. The last one of the buffer has the rest,
  //! and so does one of no frame, which may be alone: nothing runs then, the
  //! parameters keep what they are given for the next.
  int64_t inlets_end() const noexcept
  {
    const int64_t end = m_span.start + m_span.samples;
    return m_span.samples == 0 || end >= m_span.size
               ? std::numeric_limits<int64_t>::max()
               : end;
  }

  //! A value of an inlet is for this tick. The first one of the buffer has
  //! those from before it, as what is changed by hand comes at 0.
  bool in_tick(const ossia::timed_value& v) const noexcept
  {
    return v.timestamp >= m_inletsUntil && v.timestamp < inlets_end();
  }

  //! What came in the inlets of the patch:writable parameters: the last value
  //! of the tick, at its sample.
  void read_patch_inlets() noexcept
  {
    const std::size_t first = m_inlets.size() - m_patches.size();
    if(++m_patchTick == 0)
      m_patchTick = 1;
    for(std::size_t k = 0; k < m_patches.size(); k++)
    {
      auto& p = m_patches[k];
      p.frame = 0;
      p.changed = false;
      const auto& in
          = m_inlets[first + k]->template cast<ossia::value_port>().get_data();
      const auto it = std::find_if(
          in.rbegin(), in.rend(), [this](const auto& v) { return in_tick(v); });
      if(it == in.rend())
        continue;
      switch(p.message.set(it->value))
      {
        case patch_change::changed:
          p.origin = UiChannel::given_to_plugin;
          p.frame = tick_frame(it->timestamp);
          p.changed = true;
          break;
        case patch_change::same:
          send_to_unsure(k);
          p.frame = tick_frame(it->timestamp);
          break;
        case patch_change::none:
          break;
      }
    }
    if(m_patches.size() > 1)
      ossia::sort(m_patchOrder, [this](uint32_t a, uint32_t b) {
        return std::pair{m_patches[a].frame, a} < std::pair{m_patches[b].frame, b};
      });
  }

  //! Port timestamps are relative to the buffer, the plug-in's to the tick:
  //! as the VST3 host does, what falls outside it goes to its nearest end.
  int64_t tick_frame(int64_t timestamp) const noexcept
  {
    return std::clamp<int64_t>(
        timestamp - m_span.start, 0, m_span.samples > 0 ? m_span.samples - 1 : 0);
  }

  //! The values this instance was to have before this tick, for want of a
  //! channel or of room: at its start, before all others
  void write_late_patches(voice& v, Iterator& it, std::size_t k) noexcept
  {
    if(k != m_patchInput)
      return;
    for(std::size_t i = 0; i < m_patches.size(); i++)
      if(is_late(v, i))
        write_patch(v, it, i, 0);
  }

  bool is_late(const voice& v, std::size_t i) const noexcept
  {
    return !m_patches[i].changed && v.patch_again[i] != m_patchTick;
  }

  void write_patch(voice& v, Iterator& it, std::size_t i, int64_t frame) noexcept
  {
    const auto& msg = m_patches[i].message;
    if(msg.version() == v.patch_given[i]
       || !it.write(frame, 0, data.host.atom_object_id, msg.size(), msg.data()))
      return;
    v.patch_written[i] = msg.version();
    // What it says from now on is about this one
    v.patch_unsure[i] = 0;
    v.patch_told[i] = 0;
  }

  //! The parameters this instance does not have the value of, when `k` is the
  //! input they go to: from the `next`th in time order, those up to sample
  //! `until`. One that finds no room waits for the next run.
  void write_patches(
      voice& v, Iterator& it, std::size_t k, std::size_t& next,
      int64_t until = std::numeric_limits<int64_t>::max()) noexcept
  {
    if(k != m_patchInput)
      return;
    for(; next < m_patches.size(); next++)
    {
      const auto i = m_patchOrder[next];
      if(m_patches[i].frame > until)
        return;
      if(!is_late(v, i))
        write_patch(v, it, i, m_patches[i].frame);
    }
  }

  //! Asks voice 0 for what it only tells, when `k` is the input that takes
  //! messages: many plug-ins say it only when it changes. After everything
  //! else of the run, and no more than its answers have room for: a text, which
  //! may take all of it, is asked for alone. The next runs ask for the rest.
  void ask_reports(const voice& v, Iterator& it, std::size_t k) noexcept
  {
    if(k != m_patchInput || &v != voices[0].get() || m_reportRound == report_rounds
       || m_reportPause > 0)
      return;
    struct
    {
      LV2_Atom_Object_Body object;
      LV2_Atom_Property_Body property;
      LV2_URID key, pad;
    } get{
        {0, data.host.patch_Get_id},
        {data.host.patch_property_id, 0, {sizeof(LV2_URID), data.host.atom_URID_id}},
        0,
        0};
    static_assert(sizeof(get) == 32);
    const int64_t frame = m_span.samples > 0 ? m_span.samples - 1 : 0;
    constexpr uint32_t number = UiChannel::event_size(
        sizeof(LV2_Atom) + UiChannel::patch_set_header + sizeof(int64_t));
    uint32_t used = 0;
    for(auto i = m_reportNext; i < m_reports.size(); i++)
    {
      if(const auto& msg = m_reports[i].message; msg.version() == 0)
      {
        const uint32_t answer = msg.is_text() ? m_reportRoom : number;
        if(used > 0 && used + answer > m_reportRoom)
          return;
        get.key = msg.key();
        if(!it.write(
               frame, 0, data.host.atom_object_id, sizeof(get),
               reinterpret_cast<const uint8_t*>(&get)))
          return;
        used += answer;
      }
      m_reportWritten = i + 1;
    }
  }

  //! Voice 0 has run with what ask_reports() wrote
  void reports_asked() noexcept
  {
    if(m_reportPause > 0)
    {
      m_reportPause--;
      return;
    }
    m_reportNext = m_reportWritten;
    if(m_reportNext < m_reports.size() || m_reportRound == report_rounds)
      return;
    m_reportNext = m_reportWritten = 0;
    m_reportRound++;
    m_reportPause = report_pause;
  }

  //! Parameter `k` is set to the value it has already: the instances that may
  //! have another one are given it.
  void send_to_unsure(std::size_t k) noexcept
  {
    const auto version = m_patches[k].message.version();
    for(auto& v : voices)
      if(std::exchange(v->patch_unsure[k], 0) == version && v->patch_given[k] == version)
      {
        v->patch_given[k] = 0;
        v->patch_again[k] = m_patchTick;
      }
  }

  //! After a run: what was written has been given
  void patches_given(voice& v) noexcept
  {
    if(v.ran && &v == voices[0].get())
      reports_asked();
    for(std::size_t i = 0; i < m_patches.size(); i++)
    {
      const auto written = std::exchange(v.patch_written[i], 0);
      if(v.ran && written != 0 && written == m_patches[i].message.version())
        v.patch_given[i] = written;
    }
  }

  //! The values voice 0 has that the main thread was not told. When it does not
  //! read for a while and the queue is full, the last ones are told later.
  void tell_patches() noexcept
  {
    if(!ui || voices.empty())
      return;
    for(std::size_t i = 0; i < m_patches.size(); i++)
    {
      auto& p = m_patches[i];
      const auto& msg = p.message;
      if(p.told != msg.version() && voices[0]->patch_given[i] == msg.version()
         && ui->from_patch.try_write(i, p.origin, msg.value(), msg.value_size()))
        p.told = msg.version();
    }
    for(std::size_t i = 0; i < m_reports.size(); i++)
    {
      auto& r = m_reports[i];
      const auto& msg = r.message;
      if(r.told != msg.version()
         && ui->from_patch.try_write(
             m_patches.size() + i, UiChannel::told_by_plugin, msg.value(),
             msg.value_size()))
        r.told = msg.version();
    }
  }

  //! What voice 0 says of the parameters it only tells goes to their outlets,
  //! at the sample it says it. A text allocates, as in every value port: only
  //! when it changes, and when something is connected.
  void read_reports(int64_t offset) noexcept
  {
    if(m_reports.empty() || voices.empty())
      return;
    const auto read = [&](const LV2_Atom_Event& ev) {
      const auto set = patch_set::read(data.host, ev.body);
      if(!set)
        return;
      const auto it = ossia::find_if(
          m_reports, [&](const auto& r) { return r.message.key() == set->key; });
      if(it == m_reports.end())
        return;
      const auto i = it - m_reports.begin();
      const auto change = it->message.set(data.host, *set->value);
      if(change == patch_change::none
         || (change == patch_change::same && it->message.is_text()))
        return;
      auto& out = *m_outlets[m_outlets.size() - m_reports.size() + i];
      if(it->message.is_text() && out.targets.empty() && !out.address)
        return;
      const auto type = data.patch_reports[i].type;
      const auto* body = reinterpret_cast<const uint8_t*>(set->value + 1);
      if(auto v = patchValue(type, body, set->value->size))
        out.template cast<ossia::value_port>().write_value(
            std::move(*v), offset + ev.time.frames);
    };
    const auto& v0 = *voices[0];
    for(const auto& port : v0.midi_atom_outs)
      port.buf->for_each_output_event(read);
    for(const auto& port : v0.atom_outs)
      port.buf->for_each_output_event(read);
  }

  //! What voice 0 says it has set its parameters to. An echo of what it was
  //! given is no news. The other instances that run were given the same
  //! messages, and most likely did the same: they are not sent it back. Those
  //! of the channels that are not there yet are, when they first run.
  void read_patch_outputs() noexcept
  {
    if(m_patches.empty())
      return;
    for_each_ui_event([this](uint32_t, const LV2_Atom& atom) {
      const auto set = patch_set::read(data.host, atom);
      if(!set)
        return;
      for(std::size_t i = 0; i < m_patches.size(); i++)
      {
        auto& p = m_patches[i];
        if(p.message.key() != set->key)
          continue;
        // Still waiting for room in the port: this is the value from before
        const auto version = p.message.version();
        if(const auto& v0 = *voices[0]; version != 0 && v0.patch_given[i] != version
                                        && v0.patch_written[i] != version)
          continue;
        if(p.message.set(data.host, *set->value) != patch_change::changed)
          continue;
        p.origin = UiChannel::told_by_plugin;
        const auto hash = p.message.hash();
        for(auto& v : voices)
        {
          if(!v->ran)
            continue;
          v->patch_given[i] = p.message.version();
          v->patch_unsure[i] = v->patch_told[i] == hash ? 0 : p.message.version();
        }
        voices[0]->patch_unsure[i] = 0;
      }
    });

    // What the others say they have
    for(std::size_t c = 1; c < voices.size(); c++)
    {
      auto& v = *voices[c];
      if(!v.ran)
        continue;
      for_each_output_atom(v, [this, &v](uint32_t, const LV2_Atom& atom) {
        const auto set = patch_set::read(data.host, atom);
        if(!set)
          return;
        for(std::size_t i = 0; i < m_patches.size(); i++)
        {
          const auto& msg = m_patches[i].message;
          if(msg.key() != set->key)
            continue;
          const auto hash = msg.hash(data.host, *set->value);
          v.patch_told[i] = hash;
          v.patch_unsure[i] = hash != 0 && hash == msg.hash() ? 0 : msg.version();
        }
      });
    }
  }

  void clear_ui_messages() noexcept
  {
    for(auto& in : m_uiInputs)
      in.used = 0;
    m_notesOff = false;
  }

  //! CC#120 (All Sound Off) and CC#123 (All Notes Off) on every channel, when
  //! all_notes_off() asked for them, on the first MIDI input, or on all of an
  //! instance that did not get some messages
  void write_notes_off(voice& v, Iterator& it, std::size_t input) noexcept
  {
    if(!(m_notesOff && input == 0) && !v.instance_holder->missed_notes_off)
      return;
    for(uint8_t ch = 0; ch < 16; ++ch)
    {
      for(uint8_t cc : {uint8_t(120), uint8_t(123)})
      {
        const uint8_t d[3]{uint8_t(0xB0 | ch), cc, 0};
        if(!it.write(0, 0, data.host.midi_event_id, 3, d))
          v.notes_off_left = true;
      }
    }
  }

  //! [audio thread] What voice 0 wrote on its atom outputs, for the UI that
  //! listens
  void send_ui_messages() noexcept
  {
    if(!ui || !ui->listening.load(std::memory_order_acquire))
      return;
    for_each_ui_event(
        [this](uint32_t port, const LV2_Atom& atom) { ui->send_to_ui(port, atom); });
  }

  //! What voice 0 wrote on its atom outputs, MIDI or not, for the UI:
  //! f(port index, atom) for each event.
  template <typename F>
  void for_each_ui_event(F&& f) const
  {
    if(!voices.empty())
      for_each_output_atom(*voices[0], f);
  }

  template <typename F>
  void for_each_output_atom(const voice& v, F&& f) const
  {
    for(std::size_t k = 0; k < v.midi_atom_outs.size(); ++k)
      v.midi_atom_outs[k].buf->for_each_output_event(
          [&](const LV2_Atom_Event& ev) { f(uint32_t(data.midi_out_ports[k]), ev.body); });
    for(std::size_t k = 0; k < v.atom_outs.size(); ++k)
      v.atom_outs[k].buf->for_each_output_event(
          [&](const LV2_Atom_Event& ev) { f(uint32_t(data.atom_out_ports[k]), ev.body); });
  }

  void all_notes_off() noexcept override
  {
    if(!data.midi_in_ports.empty())
      m_notesOff = true;
  }

  [[nodiscard]] std::string label() const noexcept override
  {
    return fmt::format("lv2 ({})", data.effect.plugin.get_name().as_string());
  }

  void updateTime(const ossia::token_request& tk, ossia::exec_state_facade st)
  {
    forgeTime(timePositionBuffer.get(), tk, st, tk.speed);
    forgeTime(stoppedPositionBuffer.get(), tk, st, 0.f);
    m_timeForged = true;
  }

  void forgeTime(
      uint8_t* buffer, const ossia::token_request& tk, ossia::exec_state_facade st,
      float speed)
  {
    LV2::HostContext& host = data.host;
    auto& forge = m_forge;
    lv2_atom_forge_set_buffer(&forge, buffer, 256);
    LV2_Atom_Forge_Frame frame;
    lv2_atom_forge_object(&forge, &frame, 0, host.time_Position_id);

    // The playhead at the first sample of this run
    lv2_atom_forge_key(&forge, host.time_frame_id);
    lv2_atom_forge_long(&forge, this->m_transport_frames);

    lv2_atom_forge_key(&forge, host.time_framesPerSecond_id);
    lv2_atom_forge_long(&forge, st.sampleRate());

    lv2_atom_forge_key(&forge, host.time_speed_id);
    lv2_atom_forge_float(&forge, speed);

    lv2_atom_forge_key(&forge, host.time_bar_id);
    lv2_atom_forge_long(&forge, tk.musical_start_last_bar / 4.);

    lv2_atom_forge_key(&forge, host.time_beat_id);
    lv2_atom_forge_double(&forge, tk.musical_start_position);

    auto barBeat = float(tk.musical_start_position - tk.musical_start_last_bar);
    lv2_atom_forge_key(&forge, host.time_barBeat_id);
    lv2_atom_forge_float(&forge, barBeat);

    lv2_atom_forge_key(&forge, host.time_beatUnit_id);
    lv2_atom_forge_int(&forge, 4);

    lv2_atom_forge_key(&forge, host.time_beatsPerBar_id);
    lv2_atom_forge_float(
        &forge, 4 * double(tk.signature.upper) / double(tk.signature.lower));

    lv2_atom_forge_key(&forge, host.time_beatsPerMinute_id);
    lv2_atom_forge_float(&forge, tk.tempo);

    lv2_atom_forge_pop(&forge, &frame);
  }

  // Vec slices by voice (clamped); scalars broadcast. Mirrors faust_mono_fx::set_control.
  static std::optional<float>
  voice_control_value(const ossia::value& val, std::size_t voice_idx) noexcept
  {
    return ossia::apply_nonnull(
        [voice_idx](const auto& v) -> std::optional<float> {
      using T = std::decay_t<decltype(v)>;
      if constexpr(std::is_same_v<T, std::vector<ossia::value>>)
      {
        if(v.empty())
          return std::nullopt;
        const auto& elem = (voice_idx < v.size()) ? v[voice_idx] : v.back();
        return ossia::convert<float>(elem);
      }
      else if constexpr(std::is_same_v<T, ossia::vec2f>)
        return v[std::min<std::size_t>(voice_idx, 1)];
      else if constexpr(std::is_same_v<T, ossia::vec3f>)
        return v[std::min<std::size_t>(voice_idx, 2)];
      else if constexpr(std::is_same_v<T, ossia::vec4f>)
        return v[std::min<std::size_t>(voice_idx, 3)];
      else if constexpr(
          std::is_same_v<T, float> || std::is_same_v<T, int>
          || std::is_same_v<T, bool>)
        return float(v);
      else
        return std::nullopt;
    },
        val.v);
  }

  //! A pprops:trigger port is at its default, but for the run it is triggered
  //! in: by a bang, or by any value other than the default, which is what the
  //! UI of a plug-in writes to it before it writes the default back.
  template <typename Values>
  float trigger_value(std::size_t i, const Values& in) const noexcept
  {
    const int port = data.control_in_ports[i];
    const float off = fParamInit[port];
    const float on = fParamMax[port] != off ? fParamMax[port] : fParamMin[port];
    for(auto& v : in)
    {
      if(!in_tick(v))
        continue;
      if(v.value.template target<ossia::impulse>())
        return on * fInScale[i];
      if(const auto val = voice_control_value(v.value, 0); val && *val != off)
        return *val * fInScale[i];
    }
    return off * fInScale[i];
  }

  void preProcessVoice(voice& v, std::size_t voice_idx)
  {
    const std::size_t audio_in_size = data.audio_in_ports.size();
    const std::size_t cv_size = data.cv_ports.size();

    int first_midi_idx = (audio_in_size > 0 ? 1 : 0) + cv_size;
    for(std::size_t i = 0; i < v.midi_atom_ins.size(); i++)
    {
      auto& ossia_port
          = this->m_inlets[i + first_midi_idx]->template cast<ossia::midi_port>();
      auto& lv2_port = v.midi_atom_ins[i];
      Iterator it{lv2_port.buf};

      // The position first: the sequence is in time order, and the events of
      // this block are at this position.
      if(ossia::any_of(v.atom_timePosition_shared, [&](const auto& t) {
           return t.buffer == &lv2_port;
         }))
        writeTime(v, it);

      write_notes_off(v, it, i);
      write_ui_messages(it, i);

      write_late_patches(v, it, i);
      std::size_t next_patch = 0;
      auto& conv = v.midi_2to1[i];
      for(const libremidi::ump& msg : ossia_port.messages)
      {
        const int64_t frame = tick_frame(msg.timestamp);
        write_patches(v, it, i, next_patch, frame);
        conv.convert(
            msg.data, msg.size(), frame,
            [&](const unsigned char* midi1, std::size_t bytes, int64_t) {
          if(bytes > 0)
            it.write(frame, 0, data.host.midi_event_id, bytes, midi1);
          return stdx::error{};
        });
      }
      write_patches(v, it, i, next_patch);
      ask_reports(v, it, i);
    }

    writeAtomIns(v);
    for(auto& [_, buf] : v.atom_timePosition_owned)
    {
      Iterator it{buf->buf};
      writeTime(v, it);
    }

    read_controls(v, voice_idx);
  }

  void read_controls(voice& v, std::size_t voice_idx) noexcept
  {
    const auto control_start = (data.audio_in_ports.size() > 0 ? 1 : 0)
                               + data.midi_in_ports.size() + data.atom_in_ports.size()
                               + data.cv_ports.size();
    for(std::size_t i = 0; i < data.control_in_ports.size(); i++)
    {
      auto& in = m_inlets[control_start + i]
                     ->template cast<ossia::value_port>()
                     .get_data();
      if(fInTrigger[i])
      {
        // The last tick before a stop was the run of its triggers
        v.fInControls[i] = mustStop ? fParamInit[data.control_in_ports[i]] * fInScale[i]
                                    : trigger_value(i, in);
        continue;
      }
      if(in.empty())
        continue;
      if(auto new_val = voice_control_value(in.back().value, voice_idx))
        v.fInControls[i] = *new_val * fInScale[i];
    }
  }

  //! Where the samples of this tick sit in the port buffers. Those span the
  //! whole audio buffer, which a tick may cover only part of: a process that
  //! starts mid-buffer, a loop point.
  struct buffer_span
  {
    int64_t start{};
    int64_t samples{};
    int64_t size{};
  } m_span;

  template <typename Channel>
  static void readChannel(const Channel& ch, float* dst, const buffer_span& s) noexcept
  {
    const int64_t n = std::clamp<int64_t>(int64_t(ch.size()) - s.start, 0, s.samples);
    for(int64_t j = 0; j < n; j++)
      dst[j] = float(ch[s.start + j]);
    std::fill(dst + n, dst + s.samples, 0.f);
  }

  template <typename Channel>
  static void writeChannel(Channel& ch, const float* src, const buffer_span& s)
  {
    if(int64_t(ch.size()) < s.size)
      ch.resize(s.size);
    std::copy_n(src, s.samples, ch.begin() + s.start);
  }

  //! The CV inputs of voice `voice_idx`: its channel of each CV inlet, or the
  //! first one.
  void feedCVInputs(voice& v, std::size_t voice_idx) noexcept
  {
    const std::size_t first_cv = data.audio_in_ports.size() > 0 ? 1 : 0;
    for(std::size_t i = 0; i < v.fCVs.size(); i++)
    {
      auto* buf = v.fCVs[i].data();
      const auto& in = m_inlets[first_cv + i]->template cast<ossia::audio_port>();
      if(const auto chans = in.channels(); chans > 0)
        readChannel(in.channel(voice_idx < chans ? voice_idx : 0), buf, m_span);
      else
        std::fill_n(buf, m_span.samples, 0.f);
    }
  }

  //! The CV outputs of voice 0, after the control outlets.
  std::size_t first_cv_outlet() const noexcept
  {
    return (data.audio_out_ports.size() > 0 ? 1 : 0) + data.midi_out_ports.size()
           + data.atom_out_ports.size() + data.control_out_ports.size();
  }

  void writeCVOutputs(voice& v) noexcept
  {
    const std::size_t first_cv = first_cv_outlet();
    for(std::size_t i = 0; i < v.fCVOuts.size(); i++)
    {
      auto& out = static_cast<ossia::audio_outlet*>(m_outlets[first_cv + i])->data;
      out.set_channels(1);
      writeChannel(out.channel(0), v.fCVOuts[i].data(), m_span);
    }
  }

  //! The transport position, preceded by a stopped one on the first run of a
  //! play or when stopping.
  void writeTime(const voice& v, Iterator& it) noexcept
  {
    auto write = [&](const uint8_t* buf) {
      const LV2_Atom* atom = (const LV2_Atom*)buf;
      it.write(0, 0, atom->type, atom->size, (const uint8_t*)LV2_ATOM_BODY(atom));
    };
    if(!timePositionBuffer || !m_timeForged)
      return;
    if(m_sendStopped || m_stopping || v.instance_holder->missed_stop)
      write(stoppedPositionBuffer.get());
    if(!m_stopping)
      write(timePositionBuffer.get());
  }

  //! The atom inputs that are not MIDI: the position first when they carry
  //! one, then what the UI sent to them.
  void writeAtomIns(voice& v) noexcept
  {
    for(std::size_t i = 0; i < v.atom_ins.size(); i++)
    {
      auto& lv2_port = v.atom_ins[i];
      Iterator it{lv2_port.buf};
      if(ossia::any_of(v.atom_timePosition_shared, [&](const auto& t) {
           return t.buffer == &lv2_port;
         }))
        writeTime(v, it);
      write_ui_messages(it, data.midi_in_ports.size() + i);
      write_late_patches(v, it, data.midi_in_ports.size() + i);
      std::size_t next_patch = 0;
      write_patches(v, it, data.midi_in_ports.size() + i, next_patch);
      ask_reports(v, it, data.midi_in_ports.size() + i);
    }
  }

  void postProcessVoice(voice& v) noexcept
  {
    patches_given(v);
    // Answers reach an instance that did not run this cycle too: in the
    // audio threading class, as work_response() is
    if(v.worker && can_run(v))
    {
      v.instance_holder->worker.deliver_responses(v.instance->lv2_handle);
      if(v.ran && v.worker->end_run)
        v.worker->end_run(v.instance->lv2_handle);
    }
    const bool left = std::exchange(v.notes_off_left, false);
    if(v.ran)
    {
      v.instance_holder->missed_notes_off = left;
      v.instance_holder->missed_stop = false;
    }
    v.ran = false;

    for(auto& port : v.midi_atom_ins)
      port.buf->reset(true);
    for(auto& port : v.atom_ins)
      port.buf->reset(true);
    for(auto& [_, buf] : v.atom_timePosition_owned)
      buf->buf->reset(true);
    for(auto& port : v.midi_atom_outs)
      port.buf->reset(false);
    for(auto& port : v.atom_outs)
      port.buf->reset(false);
    for(auto& port : v.atom_others)
      port.buf->reset(true);
  }

  // per_channel: inputs broadcast -> voice 0 outputs are canonical
  void surfaceVoiceZeroOutputs(int64_t offset)
  {
    auto& v0 = *voices[0];
    const auto audio_out_size = data.audio_out_ports.size();
    const auto midi_out_size = data.midi_out_ports.size();
    const auto control_out_size = data.control_out_ports.size();

    int first_midi_idx = (audio_out_size > 0 ? 1 : 0);
    for(std::size_t i = 0; i < v0.midi_atom_outs.size(); i++)
    {
      auto& ossia_port
          = this->m_outlets[i + first_midi_idx]->template cast<ossia::midi_port>();
      auto& lv2_port = v0.midi_atom_outs[i];
      auto& conv = v0.midi_1to2[i];

      lv2_port.buf->for_each_output_event([&](const LV2_Atom_Event& ev) {
        if(ev.body.type == data.host.midi_event_id)
        {
          auto bytes = (const uint8_t*)LV2_ATOM_BODY_CONST(&ev.body);
          // A system-exclusive message gives every SysEx7 packet it is
          // made of.
          conv.convert_packets(
              bytes, ev.body.size, offset + ev.time.frames,
              [&](const libremidi::ump& u) { ossia_port.messages.push_back(u); });
        }
        // Other events on a MIDI port are for the plug-in's UI
        // (send_ui_messages forwards them); FIXME also forward them (patch:Set...) to a value
        // outlet.
      });
    }

    const auto control_start
        = (audio_out_size > 0 ? 1 : 0) + midi_out_size + data.atom_out_ports.size();
    for(std::size_t i = 0; i < control_out_size; i++)
    {
      auto& out
          = m_outlets[control_start + i]->template cast<ossia::value_port>();
      out.write_value(v0.fOutControls[i] / fOutScale[i], offset);
    }

    auto& ui = ui_controls.write_buffer();
    for(std::size_t i = 0; i < ui.size() && i < v0.fOutControls.size(); i++)
      ui[i] = v0.fOutControls[i] / fOutScale[i];
    ui_controls.publish();
  }

  //! The frames of the run that tells a stop: the outputs go to scratch
  //! buffers, the length only has to be one the plug-in handles well
  uint32_t stop_run_samples() const noexcept
  {
    constexpr int64_t fallback = 64;
    const int64_t n = m_span.samples > 0 ? m_span.samples : fallback;
    return uint32_t(std::min<int64_t>(n, int64_t(max_block_size)));
  }

  //! The transport stopped: the plug-in hears it (a position with a speed of
  //! 0, what all_notes_off queued) in one run of stop_run_samples().
  void stop_voices() noexcept
  {
    for(std::size_t c = 0; c < voices.size(); c++)
    {
      auto& v = *voices[c];
      // Told in its next run
      if(!can_run(v))
        continue;
      read_controls(v, c);

      for(std::size_t i = 0; i < v.midi_atom_ins.size(); i++)
      {
        auto& lv2_port = v.midi_atom_ins[i];
        Iterator it{lv2_port.buf};
        if(ossia::any_of(v.atom_timePosition_shared, [&](const auto& t) {
             return t.buffer == &lv2_port;
           }))
          writeTime(v, it);
        write_notes_off(v, it, i);
        write_ui_messages(it, i);
        write_late_patches(v, it, i);
        std::size_t next_patch = 0;
        write_patches(v, it, i, next_patch);
      }
      writeAtomIns(v);
      for(auto& [_, buf] : v.atom_timePosition_owned)
      {
        Iterator it{buf->buf};
        writeTime(v, it);
      }

      for(std::size_t i = 0; i < v.audio_in_scratch.size(); i++)
      {
        auto& scratch = v.audio_in_scratch[i];
        std::fill(scratch.begin(), scratch.end(), 0.f);
        lilv_instance_connect_port(v.instance, data.audio_in_ports[i], scratch.data());
      }
      for(std::size_t i = 0; i < v.audio_out_scratch.size(); i++)
        lilv_instance_connect_port(
            v.instance, data.audio_out_ports[i], v.audio_out_scratch[i].data());

      // As long as the last tick, not a single frame: plug-ins dividing by
      // (sample_count - 1) to ramp a parameter (SWH's Constant Signal
      // Generator) turn their state to NaN on a run of one frame
      lilv_instance_run(v.instance, stop_run_samples());
      v.ran = true;
      postProcessVoice(v);
    }
    clear_ui_messages();
  }

  void run(const ossia::token_request& tk, ossia::exec_state_facade st) noexcept override
  {
    // The main thread may be loading a preset in the instance of voice 0
    auto* primary = voices.empty() ? nullptr : voices[0]->instance_holder.get();
    const bool entered = primary && primary->gate.try_enter();
    // Not with the new state and the controls from before
    m_primaryFree = !primary || (entered && primary->restores == m_restores);
    if(!m_primaryFree)
    {
      primary->missed_notes_off |= m_notesOff || has_midi_input();
      primary->missed_stop |= m_sendStopped || mustStop;
    }
    run_tick(tk, st);
    if(entered)
      primary->gate.leave();
  }

  bool has_midi_input() const noexcept
  {
    return ossia::any_of(m_inlets, [](const auto* in) {
      const auto* midi = in->template target<ossia::midi_port>();
      return midi && !midi->messages.empty();
    });
  }

  //! Whether this instance can run in this tick
  bool can_run(const voice& v) const noexcept
  {
    return m_primaryFree || &v != voices[0].get();
  }

  void run_tick(const ossia::token_request& tk, ossia::exec_state_facade st) noexcept
  {
    // Before the paused check: the tick requested by stop() is empty.
    if(mustStop > 0 && tk.paused())
    {
      m_stopping = true;
      stop_voices();
      m_stopping = false;
      mustStop--;
      m_sendStopped = true;
      return;
    }
    if(tk.paused())
      return;

    if(!data.time_Position_ports.empty())
      updateTime(tk, st);

    const auto [tick_start, samples] = st.timings(tk);
    const bool samples_valid
        = samples > 0 && std::size_t(samples) <= max_block_size && tick_start >= 0;
    m_span = {
        std::max<int64_t>(tick_start, 0), samples_valid ? samples : 0,
        std::max<int64_t>(st.bufferSize(), tick_start + samples)};

    on_start();
    // They wait for voice 0 to run again, and to have had the notes off, which
    // need the room
    if(m_primaryFree && (voices.empty() || !voices[0]->instance_holder->missed_notes_off))
      receive_ui_messages();
    read_patch_inlets();
    for(std::size_t c = 0; c < voices.size(); ++c)
      preProcessVoice(*voices[c], c);

    if(samples_valid)
    {
      for(std::size_t c = 0; c < voices.size(); ++c)
        feedCVInputs(*voices[c], c);
      switch(routing)
      {
        case voice_routing::single:
          runSingle(samples);
          break;
        case voice_routing::per_channel:
          runPerChannel(samples);
          break;
      }
    }

    const int64_t offset = tk.physical_start(st.modelToSamples());
    surfaceVoiceZeroOutputs(offset);
    read_reports(offset);
    send_ui_messages();
    read_patch_outputs();
    on_finished();

    for(auto& v : voices)
      postProcessVoice(*v);
    tell_patches();
    if(samples_valid)
      m_inletsUntil = inlets_end();
    clear_ui_messages();
    m_sendStopped = false;
  }

  //! The outputs of an instance that does not run: silence, not nothing, which
  //! a virtual audio address takes for "as before"
  void write_silence(ossia::audio_channel& ch) const noexcept
  {
    if(int64_t(ch.size()) < m_span.size)
      ch.resize(m_span.size);
    std::fill_n(ch.begin() + m_span.start, m_span.samples, 0.);
  }

  void silence_cv_outputs() noexcept
  {
    const std::size_t first_cv = first_cv_outlet();
    for(std::size_t i = 0; i < data.cv_out_ports.size(); i++)
    {
      auto& out = static_cast<ossia::audio_outlet*>(m_outlets[first_cv + i])->data;
      out.set_channels(1);
      write_silence(out.channel(0));
    }
  }

  void runSingle(int samples) noexcept
  {
    auto& v = *voices[0];
    const auto audio_ins = data.audio_in_ports.size();
    const auto audio_outs = data.audio_out_ports.size();

    if(!can_run(v))
    {
      if(audio_outs > 0)
      {
        auto& out = static_cast<ossia::audio_outlet*>(m_outlets[0])->data;
        out.set_channels(audio_outs);
        for(std::size_t i = 0; i < audio_outs; i++)
          write_silence(out.channel(i));
      }
      silence_cv_outputs();
      return;
    }

    if(audio_ins > 0)
    {
      const auto& audio_in = m_inlets[0]->template cast<ossia::audio_port>();
      const auto in_channels = audio_in.channels();
      for(std::size_t i = 0; i < audio_ins; i++)
      {
        auto& scratch = v.audio_in_scratch[i];
        if(in_channels > i)
          readChannel(audio_in.channel(i), scratch.data(), m_span);
        else
          std::fill_n(scratch.data(), samples, 0.0f);
        lilv_instance_connect_port(
            v.instance, data.audio_in_ports[i], scratch.data());
      }
    }

    for(std::size_t i = 0; i < audio_outs; i++)
      lilv_instance_connect_port(
          v.instance, data.audio_out_ports[i], v.audio_out_scratch[i].data());

    lilv_instance_run(v.instance, samples);
    v.ran = true;
    writeCVOutputs(v);

    if(audio_outs > 0)
    {
      auto& out = static_cast<ossia::audio_outlet*>(m_outlets[0])->data;
      out.set_channels(audio_outs);
      for(std::size_t i = 0; i < audio_outs; i++)
        writeChannel(out.channel(i), v.audio_out_scratch[i].data(), m_span);
    }
  }

  // voice c <-> channel c; MIDI/controls broadcast in preProcessVoice
  void runPerChannel(int samples) noexcept
  {
    if(voices.empty())
      return;

    const auto* audio_in_inlet
        = m_inlets.empty() ? nullptr : m_inlets[0]->template target<ossia::audio_port>();
    const auto in_channels = audio_in_inlet ? audio_in_inlet->channels() : 0;

    // Pure synths drive all voices; otherwise follow input channel count
    const auto requested
        = (audio_in_inlet ? std::max<std::size_t>(in_channels, 1) : voices.size());
    request_voice_count(requested);

    const auto active = std::min<std::size_t>(voices.size(), requested);

    auto& out = static_cast<ossia::audio_outlet*>(m_outlets[0])->data;
    out.set_channels(active);

    for(std::size_t c = 0; c < active; ++c)
    {
      auto& v = *voices[c];
      if(!can_run(v))
      {
        write_silence(out.channel(c));
        silence_cv_outputs();
        continue;
      }

      if(audio_in_inlet)
      {
        auto& in_scratch = v.audio_in_scratch[0];
        if(in_channels > c)
          readChannel(audio_in_inlet->channel(c), in_scratch.data(), m_span);
        else
          std::fill_n(in_scratch.data(), samples, 0.0f);
        lilv_instance_connect_port(
            v.instance, data.audio_in_ports[0], in_scratch.data());
      }

      auto& out_scratch = v.audio_out_scratch[0];
      lilv_instance_connect_port(
          v.instance, data.audio_out_ports[0], out_scratch.data());

      lilv_instance_run(v.instance, samples);
      v.ran = true;

      writeChannel(out.channel(c), out_scratch.data(), m_span);
      if(c == 0)
        writeCVOutputs(v);
    }
  }
};

} // namespace LV2
