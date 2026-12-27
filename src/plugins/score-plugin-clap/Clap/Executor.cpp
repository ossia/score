#include "Executor.hpp"

#include "MidiEvents.hpp"
#include "Transport.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/ExecutionContext.hpp>

#include <ossia/audio/audio_parameter.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/lockfree_queue.hpp>
#include <ossia/detail/nullable_variant.hpp>
#include <ossia/detail/thread.hpp>

#include <QCoreApplication>
#include <QDebug>
#include <QThread>
#include <QTimer>

#include <clap/ext/state.h>
#include <libremidi/detail/conversion.hpp>

#include <atomic>
#include <optional>
#include <ranges>

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace Clap
{
namespace
{
// Snapshot a plug-in's state via clap.state (returns empty if the plug-in
// doesn't implement the extension). [main-thread]
inline QByteArray snapshot_clap_state(const clap_plugin_t* plugin)
{
  QByteArray out;
  if(!plugin)
    return out;
  auto state = static_cast<const clap_plugin_state_t*>(
      plugin->get_extension(plugin, CLAP_EXT_STATE));
  if(!state || !state->save)
    return out;

  clap_ostream_t stream{};
  stream.ctx = &out;
  stream.write
      = [](const clap_ostream_t* s, const void* buf, uint64_t sz) -> int64_t {
    auto* b = static_cast<QByteArray*>(s->ctx);
    const auto old = b->size();
    b->resize(old + sz);
    std::memcpy(b->data() + old, buf, sz);
    return static_cast<int64_t>(sz);
  };

  if(!state->save(plugin, &stream))
    out.clear();
  return out;
}

// Apply a previously-captured snapshot to a fresh plug-in instance.
// [main-thread]
inline void apply_clap_state(const clap_plugin_t* plugin, const QByteArray& blob)
{
  if(!plugin || blob.isEmpty())
    return;
  auto state = static_cast<const clap_plugin_state_t*>(
      plugin->get_extension(plugin, CLAP_EXT_STATE));
  if(!state || !state->load)
    return;

  struct read_ctx
  {
    const char* data;
    qsizetype size;
    qsizetype pos;
  } ctx{blob.constData(), blob.size(), 0};

  clap_istream_t stream{};
  stream.ctx = &ctx;
  stream.read
      = [](const clap_istream_t* s, void* buf, uint64_t sz) -> int64_t {
    auto* c = static_cast<read_ctx*>(s->ctx);
    const auto remaining = c->size - c->pos;
    if(remaining <= 0)
      return 0;
    const auto to_read = std::min<int64_t>(sz, remaining);
    std::memcpy(buf, c->data + c->pos, to_read);
    c->pos += to_read;
    return to_read;
  };

  state->load(plugin, &stream);
}

// Per-voice slice; mirrors LV2's voice_control_value in score-plugin-lv2/LV2/Node.hpp.
inline std::optional<double>
voice_control_value(const ossia::value& val, std::size_t voice_idx) noexcept
{
  return ossia::apply_nonnull(
      [voice_idx](const auto& v) -> std::optional<double> {
    using T = std::decay_t<decltype(v)>;
    if constexpr(std::is_same_v<T, std::vector<ossia::value>>)
    {
      if(v.empty())
        return std::nullopt;
      const auto& elem = (voice_idx < v.size()) ? v[voice_idx] : v.back();
      return ossia::convert<double>(elem);
    }
    else if constexpr(std::is_same_v<T, ossia::vec2f>)
      return v[std::min<std::size_t>(voice_idx, 1)];
    else if constexpr(std::is_same_v<T, ossia::vec3f>)
      return v[std::min<std::size_t>(voice_idx, 2)];
    else if constexpr(std::is_same_v<T, ossia::vec4f>)
      return v[std::min<std::size_t>(voice_idx, 3)];
    else if constexpr(
        std::is_same_v<T, float> || std::is_same_v<T, double>
        || std::is_same_v<T, int> || std::is_same_v<T, bool>)
      return double(v);
    else
      return std::nullopt;
  },
      val.v);
}

inline bool is_vector_value(const ossia::value& val) noexcept
{
  return ossia::apply_nonnull([](const auto& v) noexcept -> bool {
    using T = std::decay_t<decltype(v)>;
    return std::is_same_v<T, std::vector<ossia::value>>
           || std::is_same_v<T, ossia::vec2f>
           || std::is_same_v<T, ossia::vec3f>
           || std::is_same_v<T, ossia::vec4f>;
  }, val.v);
}
}

static auto dummy_audio_buffer() noexcept
{
  clap_audio_buffer_t buffer{};
  buffer.data32 = nullptr;
  buffer.data64 = nullptr;
  buffer.channel_count = 0;
  buffer.latency = 0;
  buffer.constant_mask = 0;
  return buffer;
}

struct event_storage
{
  std::vector<clap_event_midi_t> midi_events;
  std::vector<clap_event_midi2_t> midi2_events;
  std::vector<clap_event_note_t> note_events;
  std::vector<clap_event_param_value_t> param_events;
  // Sysex events captured from plug-in output. clap/events.h has
  // clap_event_midi_sysex_t.buffer valid only for the duration of try_push:
  // each payload is copied in sysex_data, which the event points into.
  std::vector<clap_event_midi_sysex_t> sysex_events;
  std::vector<uint8_t> sysex_data;
  std::vector<clap_event_header_t*> all_events;
  //! What sorting all_events uses
  std::vector<uint64_t> sort_keys;
  std::vector<clap_event_header_t*> sort_scratch;

  void clear()
  {
    midi_events.clear();
    midi2_events.clear();
    note_events.clear();
    param_events.clear();
    sysex_events.clear();
    sysex_data.clear();
    all_events.clear();
  }

  //! What the plug-in sends out of a call goes in what was reserved for it
  //! when the node was made: clap/events.h, try_push "returns false if the
  //! event could not be pushed to the queue"
  void reserve_outputs()
  {
    midi_events.reserve(1024);
    midi2_events.reserve(1024);
    note_events.reserve(1024);
    param_events.reserve(1024);
    sysex_events.reserve(128);
    sysex_data.reserve(65536);
  }

  void reserve_sort(std::size_t n)
  {
    sort_keys.reserve(n);
    sort_scratch.reserve(n);
  }

  //! By time, the events of a same time in the order they were queued, as a
  //! note off has to stay before the note on that follows it; with no
  //! allocation once reserve_sort made room for them
  void sort()
  {
    auto by_time = [](const clap_event_header_t* a, const clap_event_header_t* b) {
      return a->time < b->time;
    };
    const auto n = all_events.size();
    if(n < 2 || std::is_sorted(all_events.begin(), all_events.end(), by_time))
      return;
    sort_keys.clear();
    for(std::size_t i = 0; i < n; i++)
      sort_keys.push_back((uint64_t(all_events[i]->time) << 32) | uint64_t(i));
    std::sort(sort_keys.begin(), sort_keys.end());
    sort_scratch.assign(all_events.begin(), all_events.end());
    for(std::size_t i = 0; i < n; i++)
      all_events[i] = sort_scratch[sort_keys[i] & 0xFFFFFFFFu];
  }
};

//! Whether a list may take one more event without growing
template <typename T>
bool has_room(const std::vector<T>& v) noexcept
{
  return v.size() < v.capacity();
}

//! The events of a call to the plug-in, from where they are kept
clap_input_events_t input_events_of(event_storage& storage) noexcept
{
  return clap_input_events_t{
      .ctx = &storage,
      .size = +[](const clap_input_events* list) -> uint32_t {
    return static_cast<event_storage*>(list->ctx)->all_events.size();
  },
      .get = +[](const clap_input_events* list,
                 uint32_t index) -> const clap_event_header_t* {
    auto* storage = static_cast<event_storage*>(list->ctx);
    return index < storage->all_events.size() ? storage->all_events[index] : nullptr;
  }};
}

bool on_audio_thread() noexcept
{
  const auto t = ossia::get_current_thread_type();
  return t == ossia::thread_type::Audio || t == ossia::thread_type::AudioTask;
}

class clap_node_base : public ossia::graph_node
{
public:
  std::shared_ptr<Clap::PluginHandle> handle;
  //! Its process was stopped: the ticks still running before the engine
  //! takes the next one do not start the plug-in again. A start of its
  //! process clears it.
  bool m_stopped{};
  //! Stops inside the buffer, each at the empty token it requested: what was
  //! requested before plays first.
  int m_stops{};
  bool stops_at(const ossia::token_request& t) noexcept
  {
    if(m_stops <= 0 || !t.paused())
      return false;
    m_stops--;
    stop_all();
    return true;
  }
  //! Where the main thread hears that an instance stopped processing
  std::weak_ptr<Execution::EditionCommandQueue> m_edit;

  clap_node_base(const Clap::Model& proc, double sample_rate, uint32_t block_size)
      : handle{proc.handle()}
      , m_param_ins{handle->m_parameters_ins}
      , m_param_outs{handle->m_parameters_outs}
      , m_midi_ins{handle->m_midi_ins}
      , m_midi_outs{handle->m_midi_outs}
      , m_param_out_index{handle->param_outs_by_id}
      , m_sample_rate{sample_rate}
      , m_buffer_size{block_size}
  {
    set_not_fp_safe();
    midi_ins.reserve(m_midi_ins.size());
    m_sysex_streams.resize(m_midi_ins.size());
    m_input_events.sysex_events.reserve(max_sysex_events);
    midi_outs.reserve(m_midi_outs.size());
    parameter_ins.reserve(m_param_ins.size());
    parameter_outs.reserve(m_param_outs.size());
    m_input_events.all_events.reserve(4096);
    m_input_events.reserve_sort(4096);
    m_output_events.reserve_outputs();
    m_initial_values.param_events.reserve(m_param_ins.size());
    m_initial_values.all_events.reserve(m_param_ins.size());
    m_last_values.reserve(m_param_ins.size());
    for(std::size_t i = 0; i < m_param_ins.size(); i++)
      m_param_in_index.emplace(m_param_ins[i].id, uint32_t(i));

    // Create ports based on the model
    for(auto inlet : proc.inlets())
    {
      if(qobject_cast<Process::AudioInlet*>(inlet))
      {
        audio_ins.push_back(new ossia::audio_inlet);
        m_inlets.push_back(audio_ins.back());
      }
      else if(qobject_cast<Process::MidiInlet*>(inlet))
      {
        midi_ins.push_back(new ossia::midi_inlet);
        m_inlets.push_back(midi_ins.back());
      }
      else if(auto inl = qobject_cast<Process::ControlInlet*>(inlet))
      {
        parameter_ins.push_back(new ossia::value_inlet);
        m_inlets.push_back(parameter_ins.back());
        parameter_ins.back()->data.write_value(inl->value(), 0);
        if(m_last_values.size() < m_param_ins.size())
        {
          const auto& info = m_param_ins[m_last_values.size()];
          m_last_values.push_back(std::clamp(
              voice_control_value(inl->value(), 0).value_or(info.default_value),
              info.min_value, info.max_value));
        }
      }
    }

    for(auto outlet : proc.outlets())
    {
      if(qobject_cast<Process::AudioOutlet*>(outlet))
      {
        audio_outs.push_back(new ossia::audio_outlet);
        m_outlets.push_back(audio_outs.back());
      }
      else if(qobject_cast<Process::MidiOutlet*>(outlet))
      {
        midi_outs.push_back(new ossia::midi_outlet);
        m_outlets.push_back(midi_outs.back());
      }
      else if(qobject_cast<Process::ControlOutlet*>(outlet))
      {
        parameter_outs.push_back(new ossia::value_outlet);
        m_outlets.push_back(parameter_outs.back());
      }
    }

    m_unsent.resize(m_param_ins.size());
    SCORE_ASSERT(parameter_ins.size() == m_param_ins.size());
    SCORE_ASSERT(parameter_outs.size() == m_param_outs.size());
    SCORE_ASSERT(audio_ins.size() == proc.audioInputs().size());
    SCORE_ASSERT(audio_outs.size() == proc.audioOutputs().size());
    SCORE_ASSERT(midi_ins.size() == proc.midiInputs().size());
    SCORE_ASSERT(midi_outs.size() == proc.midiOutputs().size());
  }

  std::string label() const noexcept override
  { //FIXME
    return "clap";
  }

  //! Notes that the main thread may now deactivate an instance, or restart
  //! it
  void notify_stopped(PluginInstance& inst) noexcept
  {
    if(auto q = m_edit.lock())
      q->try_enqueue([w = inst.weak_from_this()] {
        if(auto i = w.lock())
          i->reconcile();
      });
  }

  //! An instance this node processes, ready for this block: a restart asked
  //! for stops it until the main thread did it, an instance not processing
  //! yet starts with the values its parameters last had. A plug-in instance
  //! other than the one the parameters were listed from does not get their
  //! cookies: they point into that one.
  [[nodiscard]] bool
  ensure_processing(PluginInstance& inst, bool& processing, bool own_cookies) noexcept
  {
    if(inst.restart_pending.load(std::memory_order_acquire))
    {
      stop_instance(inst, processing);
      return false;
    }
    if(processing)
      return true;
    if(!inst.start_processing())
      return false;
    processing = true;
    flush_last_values(inst.plugin, inst.ext_params, own_cookies);
    return true;
  }

  void stop_instance(PluginInstance& inst, bool& processing) noexcept
  {
    if(!processing)
      return;
    inst.stop_processing();
    processing = false;
    notify_stopped(inst);
  }

  //! An instance this node let go of while it processed it, its stop for the
  //! audio thread lost with the execution queue: no audio thread reaches it
  //! any more, so this one is its audio thread. The main thread then
  //! deactivates it if nothing else holds it.
  static void release_instance(PluginInstance& inst, bool& processing) noexcept
  {
    if(!processing)
      return;
    {
      std::optional<ActingAsAudioThread> acting;
      if(!on_audio_thread())
        acting.emplace();
      inst.stop_processing();
    }
    processing = false;
    QMetaObject::invokeMethod(qApp, [w = inst.weak_from_this()] {
      if(auto i = w.lock())
        i->reconcile();
    }, Qt::QueuedConnection);
  }

  //! Stops every instance this node processes
  virtual void stop_all() noexcept = 0;

  //! The values the parameters last had, sent to the plug-in through
  //! clap.params.flush rather than process(): process() requires the
  //! plug-in's declared audio port layout (a plug-in may assert on it, e.g.
  //! Floe). clap/ext/params.h: flush is [active ? audio-thread :
  //! main-thread], and this is the audio thread, not within process().
  //! With `inputs_only`, only those of the parameters whose input carries a
  //! value in this block, and those `changed` marks.
  void flush_last_values(
      const clap_plugin_t* plugin, const clap_plugin_params_t* params,
      bool own_cookies, bool inputs_only = false,
      const std::vector<uint8_t>* changed = nullptr) noexcept
  {
    if(!plugin || m_param_ins.empty() || !params || !params->flush)
      return;

    // Reserved for every parameter when the node is made
    auto& in = m_initial_values;
    in.param_events.clear();
    in.all_events.clear();
    for(std::size_t i = 0; i < m_param_ins.size(); ++i)
    {
      if(inputs_only && !carries_value(i) && !(changed && (*changed)[i]))
        continue;
      const auto& param_info = m_param_ins[i];
      clap_event_param_value_t ev{};
      ev.header.size = sizeof(clap_event_param_value_t);
      ev.header.time = 0;
      ev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
      ev.header.type = CLAP_EVENT_PARAM_VALUE;
      ev.header.flags = 0;
      ev.param_id = param_info.id;
      ev.cookie = own_cookies ? param_info.cookie : nullptr;
      ev.note_id = -1;
      ev.port_index = -1;
      ev.channel = -1;
      ev.key = -1;
      ev.value = m_last_values[i];
      in.param_events.push_back(ev);
    }
    if(in.param_events.empty())
      return;
    for(auto& ev : in.param_events)
      in.all_events.push_back(reinterpret_cast<clap_event_header_t*>(&ev));

    clap_input_events evs = input_events_of(in);
    clap_output_events_t o_evs{
        .ctx = nullptr,
        .try_push = [](const struct clap_output_events*,
                       const clap_event_header_t*) -> bool { return false; }};

    params->flush(plugin, &evs, &o_evs);
    if(own_cookies)
    {
      if(inputs_only)
        sent_input_values();
      else
        std::fill(m_unsent.begin(), m_unsent.end(), 0);
    }
  }

  //! The first instance was given the values the parameter inputs carry
  void sent_input_values() noexcept
  {
    for(std::size_t i = 0; i < parameter_ins.size(); ++i)
      if(carries_value(i))
        m_unsent[i] = 0;
  }

  //! Whether the input of a parameter carries a value for every instance in
  //! this block
  bool carries_value(std::size_t i) const noexcept
  {
    for(const auto& tv : parameter_ins[i]->data.get_data())
      if(!is_vector_value(tv.value))
        return true;
    return false;
  }

  //! An instance that processes but is not given this block: the values the
  //! parameter inputs carry, which the graph clears once the node ran, reach
  //! it through clap.params.flush, as they would when it starts processing.
  //! [active ? audio-thread : main-thread], not concurrently to its process().
  //! The parameters `changed` marks get the value the plug-in last sent out
  //! for them, which it set after it was given the inputs' ones.
  void flush_input_values(
      PluginInstance& inst, bool processing, bool own_cookies,
      const std::vector<uint8_t>* changed = nullptr) noexcept
  {
    if(!processing)
      return;
    for(std::size_t i = 0; i < parameter_ins.size(); ++i)
    {
      if(changed && (*changed)[i])
        continue;
      const auto& info = m_param_ins[i];
      for(const auto& tv : parameter_ins[i]->data.get_data())
        if(!is_vector_value(tv.value))
          m_last_values[i] = std::clamp(
              ossia::convert<double>(tv.value), info.min_value, info.max_value);
    }
    flush_last_values(inst.plugin, inst.ext_params, own_cookies, true, changed);
  }

  //! The values the plug-in sent out for its writable parameters, from its
  //! editor: they are the ones it starts with again
  void remember_plugin_values() noexcept
  {
    for(const auto& ev : m_output_events.param_events)
      if(auto it = m_param_in_index.find(ev.param_id); it != m_param_in_index.end())
        m_last_values[it->second] = ev.value;
  }

  auto make_transport(const ossia::token_request& tk, ossia::exec_state_facade st)
  {
    (void)st;
    return Clap::make_transport(tk);
  }
  void process_controls(uint32_t samples)
  {
    // Process control inlets and create parameter events. Each ossia
    // timed_value carries its own frame offset within the block, so emit
    // one CLAP_EVENT_PARAM_VALUE per timestamp instead of collapsing them
    // all to frame 0 — that lets sample-accurate automation (LFO, curve,
    // MIDI mapping) drive plug-in smoothers correctly.
    for(std::size_t i = 0; i < parameter_ins.size(); ++i)
    {
      const auto& data = parameter_ins[i]->data.get_data();
      if(data.empty())
        continue;
      const auto& param_info = m_param_ins[i];
      for(const auto& tv : data)
      {
        // Vector values are addressed per-voice by prepare_voice_overrides.
        if(is_vector_value(tv.value))
          continue;
        double value = std::clamp(
            ossia::convert<double>(tv.value), param_info.min_value,
            param_info.max_value);
        m_last_values[i] = value;

        // Map ossia's signed frame offset onto CLAP's unsigned uint32 time
        // field. Port timestamps are relative to the audio buffer while the
        // plug-in only sees [m_tick_start; m_tick_start + samples[ of it, so
        // rebase first; anything outside still clamps into the block.
        const int64_t t = tv.timestamp - m_tick_start;
        if(!in_block(t))
          continue;
        const uint32_t time
            = t <= 0 ? 0u
                     : static_cast<uint32_t>(
                           std::min<int64_t>(t, samples > 0 ? samples - 1 : 0));

        clap_event_param_value_t param_event{};
        param_event.header.size = sizeof(clap_event_param_value_t);
        param_event.header.time = time;
        param_event.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
        param_event.header.type = CLAP_EVENT_PARAM_VALUE;
        param_event.header.flags = CLAP_EVENT_IS_LIVE;
        param_event.param_id = param_info.id;
        param_event.cookie = param_info.cookie;
        param_event.note_id = -1;
        param_event.port_index = -1;
        param_event.channel = -1;
        param_event.key = -1;
        param_event.value = value;

        m_input_events.param_events.push_back(param_event);
        m_input_events.all_events.push_back(
            reinterpret_cast<clap_event_header_t*>(
                &m_input_events.param_events.back()));
      }
    }
  }

  void process_midi()
  {
    const auto stamp = [this](int64_t ts) -> uint32_t {
      return uint32_t(std::clamp<int64_t>(
          ts - m_tick_start, 0, m_tick_frames > 0 ? m_tick_frames - 1 : 0));
    };
    uint16_t midi_port_index = 0;
    for(ossia::midi_inlet* midi_in : midi_ins)
    {
      const auto& spec = m_midi_ins[midi_port_index];
      const auto& msgs = midi_in->data.messages;

      // Anything held back from a tick that covered no whole sample belongs to
      // the first sample of this block.
      ossia::small_vector<std::pair<const libremidi::ump*, uint32_t>, 16> to_send;
      if(m_first_block)
        for(const auto& [port, held] : m_deferred_midi)
          if(port == midi_port_index)
            to_send.push_back({&held, 0u});
      for(const auto& m : msgs)
        if(in_block(m.timestamp - m_tick_start))
          to_send.push_back({&m, stamp(m.timestamp)});

      // Notes exist in all three dialects; control changes, pitch bend and
      // channel pressure exist only in the MIDI one. A plug-in advertising
      // CLAP|MIDI - which most synths do - therefore still needs its non-note
      // traffic as raw MIDI, otherwise the CLAP branch below silently drops
      // everything that is not a note on/off.
      const auto push_midi1 = [&](const libremidi::ump& m, uint32_t m_time) {
        if(Process::MidiSysexArena::isSysex(m))
        {
          auto& sysex_events = m_input_events.sysex_events;
          auto ev = toSysexEvent(
              m, m_time, midi_port_index, m_sysex_arena,
              m_sysex_streams[midi_port_index]);
          if(!ev || sysex_events.size() >= sysex_events.capacity())
            return;
          sysex_events.push_back(*ev);
          m_input_events.all_events.push_back(
              reinterpret_cast<clap_event_header_t*>(&sysex_events.back()));
          return;
        }

        uint8_t midi_bytes[16];
        const auto bytes_written = cmidi2_convert_single_ump_to_midi1(
            midi_bytes, sizeof(midi_bytes), (cmidi2_ump*)m.data);
        if(bytes_written <= 0 || bytes_written > 3)
          return;

        clap_event_midi_t ev{};
        ev.header.size = sizeof(clap_event_midi_t);
        ev.header.time = m_time;
        ev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
        ev.header.type = CLAP_EVENT_MIDI;
        ev.header.flags = 0;
        ev.port_index = midi_port_index;
        std::memcpy(ev.data, midi_bytes, bytes_written);

        m_input_events.midi_events.push_back(ev);
        m_input_events.all_events.push_back(
            reinterpret_cast<clap_event_header_t*>(
                &m_input_events.midi_events.back()));
      };

      if(spec.supported_dialects & clap_note_dialect::CLAP_NOTE_DIALECT_MIDI2)
      {
        for(const auto& [m_ptr, m_time] : to_send)
        {
          const auto& m = *m_ptr;
          clap_event_midi2_t ev{};
          ev.header.size = sizeof(clap_event_midi2_t);
          ev.header.time = m_time;
          ev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
          ev.header.type = CLAP_EVENT_MIDI2;
          ev.header.flags = 0;
          ev.port_index = midi_port_index;
          ev.data[0] = m.data[0];
          ev.data[1] = m.data[1];
          ev.data[2] = m.data[2];
          ev.data[3] = m.data[3];

          m_input_events.midi2_events.push_back(ev);
          m_input_events.all_events.push_back(
              reinterpret_cast<clap_event_header_t*>(
                  &m_input_events.midi2_events.back()));
        }
      }
      else if(spec.supported_dialects & clap_note_dialect::CLAP_NOTE_DIALECT_CLAP)
      {
        for(const auto& [m_ptr, m_time] : to_send)
        {
          const auto& m = *m_ptr;
          if(Process::MidiSysexArena::isSysex(m))
          {
            if(spec.supported_dialects & clap_note_dialect::CLAP_NOTE_DIALECT_MIDI)
              push_midi1(m, m_time);
            continue;
          }
          if(m.get_type() != libremidi::midi2::message_type::MIDI_2_CHANNEL)
            continue;
          clap_event_note_t ev{};
          ev.header.size = sizeof(clap_event_note_t);
          ev.header.time = m_time;
          ev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
          ev.header.flags = 0;
          ev.port_index = midi_port_index;
          ev.note_id = -1;
          switch(libremidi::message_type(m.get_status_code()))
          {
            case libremidi::message_type::NOTE_ON: {
              auto [channel, note, value] = libremidi::as_01::note_off(m);
              if(value > 0)
              {
                ev.header.type = CLAP_EVENT_NOTE_ON;
                ev.channel = channel;
                ev.key = note;
                ev.velocity = value;
              }
              else
              {
                ev.header.type = CLAP_EVENT_NOTE_OFF;
                ev.channel = channel;
                ev.key = note;
                ev.velocity = 0.0;
              }
              m_input_events.note_events.push_back(ev);
              m_input_events.all_events.push_back(
                  reinterpret_cast<clap_event_header_t*>(
                      &m_input_events.note_events.back()));
              break;
            }
            case libremidi::message_type::NOTE_OFF: {
              auto [channel, note, value] = libremidi::as_01::note_off(m);
              ev.header.type = CLAP_EVENT_NOTE_OFF;
              ev.channel = channel;
              ev.key = note;
              ev.velocity = value;
              m_input_events.note_events.push_back(ev);
              m_input_events.all_events.push_back(
                  reinterpret_cast<clap_event_header_t*>(
                      &m_input_events.note_events.back()));
              break;
            }
            default: {
              // Poly pressure, CC, pitch bend, channel pressure: no CLAP-note
              // representation, so pass them through in the MIDI dialect when
              // the port also accepts it.
              if(spec.supported_dialects & clap_note_dialect::CLAP_NOTE_DIALECT_MIDI)
                push_midi1(m, m_time);
              break;
            }
          }
        }
      }
      else if(spec.supported_dialects & clap_note_dialect::CLAP_NOTE_DIALECT_MIDI)
      {
        for(const auto& [m_ptr, m_time] : to_send)
          push_midi1(*m_ptr, m_time);
      }
      midi_port_index++;
    }
    // Not cleared here: converting an event is not delivering it. run() can
    // still return before process(), and anything held back has to survive
    // that and go out with the block that actually reaches the plug-in.
  }

  //! Keep this tick's events for the next block rather than dropping them: the
  //! span covers no whole sample, so every date in the tick maps to the sample
  //! the span starts on, which is offset 0 of the next block that covers one.
  void stash_midi()
  {
    uint16_t midi_port_index = 0;
    for(ossia::midi_inlet* midi_in : midi_ins)
    {
      for(const auto& m : midi_in->data.messages)
      {
        if(m_deferred_midi.size() >= 1024)
          return;
        m_deferred_midi.push_back({midi_port_index, m});
      }
      midi_port_index++;
    }
  }

  //! The plug-in was activated for at most m_buffer_size frames per process
  //! call, but the engine's ticks can outgrow the block size it had then: a
  //! longer one runs as consecutive ticks of at most that many frames, each
  //! with the transport where it starts. Returns whether it did.
  bool run_in_blocks(const ossia::token_request& t, ossia::exec_state_facade e) noexcept
  {
    const auto [offset, samples] = e.timings(t);
    if(m_buffer_size == 0 || samples <= int64_t(m_buffer_size))
      return false;

    const bool moves = t.date != t.prev_date;
    for(int64_t done = 0; done < samples;)
    {
      const int64_t n = std::min<int64_t>(m_buffer_size, samples - done);
      ossia::token_request sub = t;
      if(moves)
      {
        const auto span = t.date - t.prev_date;
        if(done + n < samples)
          sub.set_end_time(t.prev_date + span * (double(done + n) / samples));
        if(done > 0)
          sub.set_start_time(t.prev_date + span * (double(done) / samples));
      }
      sub.start_sample = offset + done;
      sub.length_sample = n;
      m_first_block = done == 0;
      m_last_block = done + n == samples;
      this->run(sub, e);
      done += n;
    }
    m_first_block = true;
    m_last_block = true;
    return true;
  }

  //! Whether an event dated `t` frames from the start of the block goes in
  //! it: a tick run in blocks gives the earlier ones to its first and the
  //! later ones to its last.
  bool in_block(int64_t t) const noexcept
  {
    return (m_first_block || t >= 0) && (m_last_block || t < m_tick_frames);
  }

  void prepare_input_events(int64_t offset, int samples)
  {
    m_tick_start = offset;
    m_tick_frames = samples;
    m_input_events.clear();
    m_output_events.clear();
    m_sysex_arena.clear();

    int param_event_count = 0;
    // all_events holds pointers into the per-kind vectors, so these
    // reservations have to cover what is held back and the notes off as
    // well: a reallocation would leave every pointer already pushed dangling.
    int midi_event_count = int(m_deferred_midi.size());
    for(auto port : this->parameter_ins)
      param_event_count += port->data.get_data().size();
    for(auto port : this->midi_ins)
      midi_event_count += port->data.messages.size();
    const bool notes_off
        = m_pending_all_notes_off.exchange(false, std::memory_order_acq_rel);
    int chokes = 0, controllers = 0, controllers2 = 0;
    if(notes_off)
    {
      for(const auto& port : m_midi_ins)
      {
        chokes += bool(port.supported_dialects & CLAP_NOTE_DIALECT_CLAP);
        controllers += bool(port.supported_dialects & CLAP_NOTE_DIALECT_MIDI) * 32;
        controllers2 += bool(port.supported_dialects & CLAP_NOTE_DIALECT_MIDI2) * 32;
      }
    }
    m_input_events.midi_events.reserve(midi_event_count * 1.1 + controllers);
    m_input_events.midi2_events.reserve(midi_event_count * 1.1 + controllers2);
    m_input_events.note_events.reserve(midi_event_count * 1.1 + chokes);
    m_input_events.param_events.reserve(param_event_count * 1.1 + 1);
    const std::size_t all = (param_event_count + midi_event_count + 1) * 1.1 + chokes
                            + controllers + controllers2;
    m_input_events.all_events.reserve(all);
    m_input_events.reserve_sort(all);

    if(notes_off)
      inject_all_notes_off();

    // Process parameter changes
    process_controls(samples);
    process_midi();

    // Deferral makes events sharing a time routine rather than rare, since
    // it puts everything it held back at time 0 alongside the block's own
    m_input_events.sort();
  }

  //! Each note input gets what its dialects say ends every note: a
  //! NOTE_CHOKE of all its keys, CC#120/123 on its 16 channels in MIDI 1 or
  //! MIDI 2, or all of them, as a plug-in may take several dialects and
  //! ignore chokes. A plug-in without note inputs gets nothing.
  void inject_all_notes_off()
  {
    for(std::size_t i = 0; i < m_midi_ins.size(); ++i)
    {
      const auto dialects = m_midi_ins[i].supported_dialects;
      const auto port = int16_t(i);
      if(dialects & CLAP_NOTE_DIALECT_CLAP)
      {
        clap_event_note_t ev{};
        ev.header.size = sizeof(clap_event_note_t);
        ev.header.time = 0;
        ev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
        ev.header.type = CLAP_EVENT_NOTE_CHOKE;
        ev.header.flags = 0;
        ev.note_id = -1;
        ev.port_index = port;
        ev.channel = -1;
        ev.key = -1;
        ev.velocity = 0.0;
        m_input_events.note_events.push_back(ev);
        m_input_events.all_events.push_back(
            reinterpret_cast<clap_event_header_t*>(&m_input_events.note_events.back()));
      }
      if(dialects & CLAP_NOTE_DIALECT_MIDI)
      {
        for(uint8_t ch = 0; ch < 16; ++ch)
        {
          for(uint8_t cc : {uint8_t(120), uint8_t(123)})
          {
            clap_event_midi_t ev{};
            ev.header.size = sizeof(clap_event_midi_t);
            ev.header.time = 0;
            ev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            ev.header.type = CLAP_EVENT_MIDI;
            ev.header.flags = 0;
            ev.port_index = uint16_t(port);
            ev.data[0] = uint8_t(0xB0 | ch);
            ev.data[1] = cc;
            ev.data[2] = 0;
            m_input_events.midi_events.push_back(ev);
            m_input_events.all_events.push_back(reinterpret_cast<clap_event_header_t*>(
                &m_input_events.midi_events.back()));
          }
        }
      }
      if(dialects & CLAP_NOTE_DIALECT_MIDI2)
      {
        for(uint8_t ch = 0; ch < 16; ++ch)
        {
          for(uint8_t cc : {uint8_t(120), uint8_t(123)})
          {
            const auto ump = uint64_t(cmidi2_ump_midi2_cc(0, ch, cc, 0));
            clap_event_midi2_t ev{};
            ev.header.size = sizeof(clap_event_midi2_t);
            ev.header.time = 0;
            ev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            ev.header.type = CLAP_EVENT_MIDI2;
            ev.header.flags = 0;
            ev.port_index = uint16_t(port);
            ev.data[0] = uint32_t(ump >> 32);
            ev.data[1] = uint32_t(ump & 0xFFFFFFFFu);
            m_input_events.midi2_events.push_back(ev);
            m_input_events.all_events.push_back(reinterpret_cast<clap_event_header_t*>(
                &m_input_events.midi2_events.back()));
          }
        }
      }
    }
  }

  void all_notes_off() noexcept override
  {
    m_pending_all_notes_off.store(true, std::memory_order_release);
  }

  // Forward any CLAP_EVENT_PARAM_VALUE events the plugin emitted during
  // process() to the matching `parameter_outs` value_outlet so downstream
  // ossia nodes (and the GUI bargraphs) see live values.
  void dispatch_param_outputs()
  {
    if(m_output_events.param_events.empty())
      return;

    for(const auto& ev : m_output_events.param_events)
    {
      auto it = m_param_out_index.find(ev.param_id);
      if(it == m_param_out_index.end())
        continue;
      const auto idx = it->second;
      if(idx < parameter_outs.size())
        parameter_outs[idx]->data.write_value(
            ossia::value{ev.value}, m_tick_start + static_cast<int64_t>(ev.header.time));
    }
  }

  ossia::small_vector<ossia::audio_inlet*, 2> audio_ins;
  ossia::small_vector<ossia::audio_outlet*, 2> audio_outs;
  ossia::small_vector<ossia::midi_inlet*, 2> midi_ins;
  ossia::small_vector<ossia::midi_outlet*, 2> midi_outs;
  std::vector<ossia::value_inlet*> parameter_ins;
  std::vector<ossia::value_outlet*> parameter_outs;
  clap_event_transport_t m_current_transport{};

  // Buffer span this tick was given, as reported by exec_state_facade::timings().
  int64_t m_tick_start{};
  int64_t m_tick_frames{};
  bool m_first_block{true};
  bool m_last_block{true};

  //! Events from ticks that covered no whole sample, with the port they came in
  //! on, waiting for the next block that does cover one.
  ossia::small_vector<std::pair<uint16_t, libremidi::ump>, 8> m_deferred_midi;

  //! The bytes of the system-exclusive messages of one process call, until
  //! the next; one stream per MIDI input port. The sysex events of a call stay
  //! within the capacity reserved up front, since all_events points at them.
  static constexpr std::size_t max_sysex_events = 128;
  Process::MidiSysexArena m_sysex_arena;
  std::vector<Process::MidiSysexArena::stream> m_sysex_streams;

  event_storage m_input_events;
  event_storage m_output_events;
  event_storage m_initial_values;

  //! Copied: the main thread updates the model's on a rescan of their
  //! information, and nothing the audio thread reads changes then
  //! (clap/ext/params.h: min, max and cookie change with RESCAN_ALL only,
  //! "while the plugin is deactivated")
  const std::vector<clap_param_info_t> m_param_ins;
  const std::vector<clap_param_info_t> m_param_outs;
  //! Each writable parameter's index, by its id
  ossia::flat_map<clap_id, uint32_t> m_param_in_index;
  //! The value each writable parameter last had, from score or from the
  //! plug-in: what it starts processing with
  std::vector<double> m_last_values;
  //! The parameters whose value from score the first instance was not given
  //! yet: what the main thread reads from the plug-in for them is older
  std::vector<uint8_t> m_unsent;
  const std::vector<clap_note_port_info_t>& m_midi_ins;
  const std::vector<clap_note_port_info_t>& m_midi_outs;
  const ossia::flat_map<clap_id, std::uint32_t>& m_param_out_index;
  double m_sample_rate{44100.0};
  uint32_t m_buffer_size{512};

  // Last clap_process_status returned by the plugin. CLAP_PROCESS_SLEEP
  // tells us "no more processing needed until next event or audio input
  // variation" — we use this to skip plugin->process on instruments that
  // are idle (audio_ins empty + no events). For effects (audio_ins
  // non-empty) we always process: detecting "audio input variation"
  // accurately would require a per-frame scan we don't want to pay for.
  clap_process_status m_last_status{CLAP_PROCESS_CONTINUE};

  std::atomic<bool> m_pending_all_notes_off{false};
};

// Normal implementation
class clap_node : public clap_node_base
{
public:
  std::vector<double> dummy_io_buffer;
  //! The executor activates the instance for the engine's rate and block
  //! size: the node only starts and stops its processing
  clap_node(const Clap::Model& proc, Clap::PluginHandle& handle, int sampleRate, int bs)
      : clap_node_base{proc, double(sampleRate), uint32_t(bs)}
      , m_instance{handle}
  {
    m_expected_audio_inputs = proc.audioInputs();
    m_expected_audio_outputs = proc.audioOutputs();
    dummy_io_buffer.resize(2 * bs);
  }

  //! On the main thread, where the execution's garbage is released, or on
  //! the audio thread; the stop the executor queued for the audio thread
  //! normally ended its processing already
  ~clap_node() { release_instance(m_instance, m_processing); }

  void stop_all() noexcept override { stop_instance(m_instance, m_processing); }

  //! The prologue of every run: the plug-in processes this block
  [[nodiscard]] bool ready(const ossia::token_request& t, ossia::exec_state_facade e)
  {
    if(!m_instance.plugin || m_stopped || stops_at(t))
      return false;
    if(run_in_blocks(t, e))
      return false;
    return ensure_processing(m_instance, m_processing, true);
  }

  //! Asleep: clap/process.h, CLAP_PROCESS_SLEEP "no more processing is
  //! required, until the next event or variation in audio input", or until
  //! the plug-in asks (clap/host.h, request_process). An effect is always
  //! processed, as finding a variation in its input would cost about as
  //! much as processing it.
  bool asleep() noexcept
  {
    if(m_last_status != CLAP_PROCESS_SLEEP || !audio_ins.empty()
       || !m_input_events.all_events.empty())
      return false;
    return !m_instance.wake.exchange(false, std::memory_order_acq_rel);
  }

  void do_process(
      clap_process_t& process, event_storage& input_storage,
      event_storage& output_storage)
  {
    process.steady_time = -1;
    process.transport = &m_current_transport;

    clap_input_events evs = input_events_of(input_storage);
    clap_output_events_t o_evs{
        .ctx = &output_storage,
        .try_push = [](const struct clap_output_events* list,
                       const clap_event_header_t* event) -> bool {
      auto* storage = static_cast<event_storage*>(list->ctx);
      if(!event || event->space_id != CLAP_CORE_EVENT_SPACE_ID)
        return false;
      switch(event->type)
      {
        case CLAP_EVENT_MIDI:
          if(event->size < sizeof(clap_event_midi_t) || !has_room(storage->midi_events))
            return false;
          storage->midi_events.push_back(
              *reinterpret_cast<const clap_event_midi_t*>(event));
          return true;
        case CLAP_EVENT_PARAM_VALUE:
          if(event->size < sizeof(clap_event_param_value_t)
             || !has_room(storage->param_events))
            return false;
          storage->param_events.push_back(
              *reinterpret_cast<const clap_event_param_value_t*>(event));
          return true;
        case CLAP_EVENT_NOTE_ON:
        case CLAP_EVENT_NOTE_OFF:
        case CLAP_EVENT_NOTE_END:
        case CLAP_EVENT_NOTE_CHOKE:
          // Plug-in voice events: useful both as plain MIDI fanout to a
          // downstream MidiOutlet (we convert later) and, for NOTE_END
          // specifically, so polyphonic hosts can release a voice slot.
          if(event->size < sizeof(clap_event_note_t) || !has_room(storage->note_events))
            return false;
          storage->note_events.push_back(
              *reinterpret_cast<const clap_event_note_t*>(event));
          return true;
        case CLAP_EVENT_MIDI2:
          // MIDI 2.0 / UMP packets — forward 1:1 to libremidi::ump in
          // the post-process step below.
          if(event->size < sizeof(clap_event_midi2_t)
             || !has_room(storage->midi2_events))
            return false;
          storage->midi2_events.push_back(
              *reinterpret_cast<const clap_event_midi2_t*>(event));
          return true;
        case CLAP_EVENT_MIDI_SYSEX: {
          // The buffer pointer is only valid for the duration of this
          // try_push call (clap/events.h): the bytes are copied where the
          // event then points
          if(event->size < sizeof(clap_event_midi_sysex_t)
             || !has_room(storage->sysex_events))
            return false;
          auto* sx = reinterpret_cast<const clap_event_midi_sysex_t*>(event);
          auto& bytes = storage->sysex_data;
          if(sx->size == 0 || sx->buffer == nullptr
             || bytes.capacity() - bytes.size() < sx->size)
            return false;
          const auto at = bytes.size();
          bytes.insert(bytes.end(), sx->buffer, sx->buffer + sx->size);
          clap_event_midi_sysex_t copy = *sx;
          copy.buffer = bytes.data() + at;
          storage->sysex_events.push_back(copy);
          return true;
        }
        default:
          return false;
      }
    }};

    process.in_events = &evs;
    process.out_events = &o_evs;

    m_last_status = m_instance.plugin->process(m_instance.plugin, &process);
    sent_input_values();
    // Delivered: anything held back from an empty tick has now reached the
    // plug-in and must not be sent again.
    m_deferred_midi.clear();

    remember_plugin_values();
    dispatch_param_outputs();

    // Process MIDI output
    forward_midi_outputs();
  }

  // Fan plug-in MIDI / note / sysex output events out to score's MIDI
  // outlets, converting to UMP packets. Shared between clap_node and
  // clap_node_mono so they don't drift.
  void forward_midi_outputs()
  {
    std::size_t midi_port_index = 0;
    for(std::size_t i = 0; i < m_outlets.size(); ++i)
    {
      if(auto midi_out = m_outlets[i]->target<ossia::midi_port>())
      {
        auto& port_messages = midi_out->messages;
        if(m_first_block)
          port_messages.clear();

        // CLAP_EVENT_MIDI: MIDI 1.0 → UMP via cmidi2.
        for(const auto& midi_event : m_output_events.midi_events)
        {
          if(midi_event.port_index != midi_port_index)
            continue;
          libremidi::ump msg;
          if(cmidi2_midi1_channel_voice_to_midi2(midi_event.data, 3, msg.data))
          {
            msg.timestamp = m_tick_start + midi_event.header.time;
            port_messages.push_back(msg);
          }
        }

        // CLAP_EVENT_NOTE_*: synthesize a MIDI 1.0 message and convert.
        // NOTE_END / NOTE_CHOKE have no direct MIDI equivalent — both
        // mean "this voice is over", so emit NOTE_OFF (velocity 0) so a
        // downstream MIDI device sees the voice released.
        for(const auto& ne : m_output_events.note_events)
        {
          if(ne.port_index != midi_port_index)
            continue;
          const uint8_t ch = static_cast<uint8_t>(ne.channel & 0x0F);
          const uint8_t key = static_cast<uint8_t>(std::clamp<int>(ne.key, 0, 127));
          uint8_t bytes[3]{};
          switch(ne.header.type)
          {
            case CLAP_EVENT_NOTE_ON: {
              const uint8_t vel = static_cast<uint8_t>(std::clamp(
                  static_cast<int>(ne.velocity * 127.0 + 0.5), 0, 127));
              bytes[0] = 0x90 | ch;
              bytes[1] = key;
              bytes[2] = vel;
              break;
            }
            case CLAP_EVENT_NOTE_OFF: {
              const uint8_t vel = static_cast<uint8_t>(std::clamp(
                  static_cast<int>(ne.velocity * 127.0 + 0.5), 0, 127));
              bytes[0] = 0x80 | ch;
              bytes[1] = key;
              bytes[2] = vel;
              break;
            }
            case CLAP_EVENT_NOTE_END:
            case CLAP_EVENT_NOTE_CHOKE:
              bytes[0] = 0x80 | ch;
              bytes[1] = key;
              bytes[2] = 0;
              break;
            default:
              continue;
          }
          libremidi::ump msg;
          if(cmidi2_midi1_channel_voice_to_midi2(bytes, 3, msg.data))
          {
            msg.timestamp = m_tick_start + ne.header.time;
            port_messages.push_back(msg);
          }
        }

        // CLAP_EVENT_MIDI2: already UMP-shaped — copy verbatim.
        for(const auto& m2 : m_output_events.midi2_events)
        {
          if(m2.port_index != midi_port_index)
            continue;
          libremidi::ump msg;
          std::memcpy(msg.data, m2.data, sizeof(m2.data));
          msg.timestamp = m_tick_start + m2.header.time;
          port_messages.push_back(msg);
        }

        // CLAP_EVENT_MIDI_SYSEX: encode the captured byte buffer into
        // one or more UMP sysex7 packets (6 data bytes per packet).
        for(const auto& sx : m_output_events.sysex_events)
        {
          if(sx.port_index != midi_port_index)
            continue;
          if(sx.size == 0 || sx.buffer == nullptr)
            continue;
          const std::size_t num_packets
              = cmidi2_ump_sysex_get_num_packets(sx.size, 6);
          for(std::size_t pkt = 0; pkt < num_packets; ++pkt)
          {
            libremidi::ump msg{};
            uint64_t r1 = 0, r2 = 0;
            cmidi2_ump_sysex_get_packet_of(
                &r1, &r2, /*group*/ 0, sx.size, sx.buffer,
                static_cast<int32_t>(pkt), CMIDI2_MESSAGE_TYPE_SYSEX7, 6,
                /*hasStreamId*/ false, /*streamId*/ 0);
            // sysex7 packets are 64-bit; libremidi::ump.data[0..1] holds it.
            msg.data[0] = static_cast<uint32_t>(r1 >> 32);
            msg.data[1] = static_cast<uint32_t>(r1 & 0xFFFFFFFFu);
            msg.timestamp = m_tick_start + sx.header.time;
            port_messages.push_back(msg);
          }
        }

        midi_port_index++;
      }
    }
  }

  PluginHandle& m_instance;
  //! Whether this node started the processing of its instance
  bool m_processing{};
  std::vector<clap_audio_port_info_t> m_expected_audio_inputs{};
  std::vector<clap_audio_port_info_t> m_expected_audio_outputs{};

  std::vector<clap_audio_buffer_t> input_buffers;
  std::vector<clap_audio_buffer_t> output_buffers;
};

class clap_node_32 final : public clap_node
{
  std::vector<std::vector<float>> input_channel_storage;
  std::vector<std::vector<float>> output_channel_storage;
  std::vector<std::vector<float*>> input_channel_ptrs;
  std::vector<std::vector<float*>> output_channel_ptrs;

public:
  using clap_node::clap_node;

  void run(const ossia::token_request& t, ossia::exec_state_facade e) noexcept override
  {
    if(!ready(t, e))
      return;

    auto [offset, samples] = e.timings(t);
    if(samples == 0)
    {
      // Never call a plug-in with an empty block; CLAP bounds the frame count
      // at [1, INT32_MAX]. The notes the tick carried go out at the top of
      // the next real one, its parameter values now.
      flush_input_values(m_instance, m_processing, true);
      stash_midi();
      return;
    }

    m_current_transport = make_transport(t, e);

    // Clear previous data
    input_buffers.clear();
    output_buffers.clear();
    input_channel_storage.clear();
    output_channel_storage.clear();
    input_channel_ptrs.clear();
    output_channel_ptrs.clear();

    prepare_input_events(offset, samples);

    if(asleep())
    {
      // Silence on the audio outputs, rather than the last block
      std::size_t out_idx = 0;
      for(ossia::audio_outlet* audio_out : audio_outs)
      {
        if(out_idx >= m_expected_audio_outputs.size())
          break;
        const auto& info = m_expected_audio_outputs[out_idx];
        audio_out->data.set_channels(info.channel_count);
        for(auto& ch : audio_out->data.get())
        {
          ch.resize(std::max<std::size_t>(ch.size(), e.bufferSize()));
          std::fill_n(ch.data() + offset, samples, 0.0);
        }
        out_idx++;
      }
      // Also clear any midi outlets so we don't repeat last block's MIDI.
      if(m_first_block)
        for(ossia::midi_outlet* midi_out : midi_outs)
          midi_out->data.messages.clear();
      return;
    }

    // Setup audio input buffers
    // We must create exactly the number of buffers the plugin expects
    int audio_in_idx = 0;
    for(ossia::audio_inlet* audio_in : audio_ins)
    {
      const auto& audio_info = this->m_expected_audio_inputs[audio_in_idx];
      clap_audio_buffer_t buffer = dummy_audio_buffer();
      buffer.channel_count = audio_info.channel_count;

      audio_in->data.set_channels(buffer.channel_count);
      auto& channels = audio_in->data.get();
      if(!channels.empty())
      {
        auto& storage = input_channel_storage.emplace_back();
        storage.resize(buffer.channel_count);

        auto& ptrs = input_channel_ptrs.emplace_back();
        ptrs.resize(buffer.channel_count);

        storage.resize(samples * buffer.channel_count + 16);
        for(uint32_t c = 0; c < buffer.channel_count; ++c)
        {
          ptrs[c] = storage.data() + c * samples;

          // Convert from double to float
          if(c < channels.size())
          {
            auto& channel = channels[c];
            //SCORE_SOFT_ASSERT(channel.size() >= e.bufferSize());
            channel.resize(std::max((int)channel.size(), (int)e.bufferSize()));
            const double* src = channels[c].data() + offset;
            float* dst = ptrs[c];
            for(uint32_t s = 0; s < samples; ++s)
            {
              dst[s] = static_cast<float>(src[s]);
            }
          }
          else
          {
            // Zero fill if no input data
            std::fill(ptrs[c], ptrs[c] + samples, 0.0f);
          }
        }

        buffer.data32 = ptrs.data();
      }

      input_buffers.push_back(buffer);
      audio_in_idx++;
    }

    // Setup output buffers
    int audio_out_idx = 0;
    const bool needs_stereo_main_out
        = audio_ins.empty() && !audio_outs.empty()
          && !midi_ins.empty(); // FIXME check if instrument?
    for(ossia::audio_outlet* audio_out : audio_outs)
    {
      const auto& audio_info = this->m_expected_audio_outputs[audio_out_idx];
      clap_audio_buffer_t buffer = dummy_audio_buffer();
      buffer.channel_count = audio_info.channel_count;

      const int ossia_channel_count = audio_out_idx == 0 && needs_stereo_main_out
                                          ? std::max((int)buffer.channel_count, 2)
                                          : buffer.channel_count;
      audio_out->data.set_channels(ossia_channel_count);
      auto& channels = audio_out->data.get();

      // Allocate float storage for output
      auto& storage = output_channel_storage.emplace_back();
      storage.resize(buffer.channel_count);

      auto& ptrs = output_channel_ptrs.emplace_back();
      ptrs.resize(buffer.channel_count);

      storage.clear();
      storage.resize(samples * buffer.channel_count + 16);
      for(uint32_t c = 0; c < ossia_channel_count; ++c)
      {
        channels[c].resize(e.bufferSize());
      }
      for(uint32_t c = 0; c < buffer.channel_count; ++c)
      {
        ptrs[c] = storage.data() + c * samples;
      }

      buffer.data32 = ptrs.data();
      output_buffers.push_back(buffer);
      audio_out_idx++;
    }

    // Ensure we have exactly the number of buffers the plugin expects
    // *before* taking .data() pointers below.
    while(input_buffers.size() < m_expected_audio_inputs.size())
      input_buffers.push_back(dummy_audio_buffer());
    while(output_buffers.size() < m_expected_audio_outputs.size())
      output_buffers.push_back(dummy_audio_buffer());

    clap_process_t process{};
    process.frames_count = samples;
    process.audio_inputs = input_buffers.data();
    process.audio_outputs = output_buffers.data();
    process.audio_inputs_count = m_expected_audio_inputs.size();
    process.audio_outputs_count = m_expected_audio_outputs.size();
    do_process(process, m_input_events, m_output_events);

    // Convert audio output from float back to double
    audio_out_idx = 0;
    for(ossia::audio_outlet* audio_out : audio_outs)
    {
      if(audio_out_idx < output_channel_storage.size())
      {
        auto& channels = audio_out->data.get();
        const auto& storage = output_channel_storage[audio_out_idx];
        const uint32_t plugin_channels
            = m_expected_audio_outputs[audio_out_idx].channel_count;

        if(audio_out_idx == 0 && needs_stereo_main_out && plugin_channels == 1)
        {
          // Basic mono instrument case (e.g. Nekobi): duplicate L → R only
          // when the plugin's main out is actually mono. For ≥2-channel
          // outs the second channel holds valid audio.
          const float* src = storage.data();
          double* dst_l = channels[0].data() + offset;
          double* dst_r = channels[1].data() + offset;
          for(uint32_t s = 0; s < samples; ++s)
          {
            dst_l[s] = static_cast<double>(src[s]);
            dst_r[s] = dst_l[s];
          }
        }
        else
        {
          const uint32_t channel_max
              = std::min<uint32_t>(channels.size(), plugin_channels);
          for(uint32_t c = 0; c < channel_max; ++c)
          {
            const float* src = storage.data() + c * samples;
            double* dst = channels[c].data() + offset;
            for(uint32_t s = 0; s < samples; ++s)
              dst[s] = static_cast<double>(src[s]);
          }
        }
      }
      audio_out_idx++;
    }
  }
};

class clap_node_64 final : public clap_node
{
  std::vector<std::vector<double*>> input_channel_ptrs;
  std::vector<std::vector<double*>> output_channel_ptrs;

public:
  using clap_node::clap_node;
  ~clap_node_64() { }
  void run(const ossia::token_request& t, ossia::exec_state_facade e) noexcept override
  {
    if(!ready(t, e))
      return;

    auto [offset, samples] = e.timings(t);
    if(samples == 0)
    {
      // Never call a plug-in with an empty block; CLAP bounds the frame count
      // at [1, INT32_MAX]. The notes the tick carried go out at the top of
      // the next real one, its parameter values now.
      flush_input_values(m_instance, m_processing, true);
      stash_midi();
      return;
    }

    m_current_transport = make_transport(t, e);

    // Prepare buffers
    input_buffers.clear();
    output_buffers.clear();
    m_input_events.clear();
    m_output_events.clear();

    // Process parameter changes
    prepare_input_events(offset, samples);

    if(asleep())
    {
      std::size_t out_idx = 0;
      for(ossia::audio_outlet* audio_out : audio_outs)
      {
        if(out_idx >= m_expected_audio_outputs.size())
          break;
        const auto& info = m_expected_audio_outputs[out_idx];
        audio_out->data.set_channels(info.channel_count);
        for(auto& ch : audio_out->data.get())
        {
          ch.resize(std::max<std::size_t>(ch.size(), e.bufferSize()));
          std::fill_n(ch.data() + offset, samples, 0.0);
        }
        out_idx++;
      }
      if(m_first_block)
        for(ossia::midi_outlet* midi_out : midi_outs)
          midi_out->data.messages.clear();
      return;
    }

    // Setup audio input buffers
    std::size_t audio_in_idx = 0;
    for(ossia::audio_inlet* audio_in : audio_ins)
    {
      const auto& audio_info = this->m_expected_audio_inputs[audio_in_idx];
      clap_audio_buffer_t buffer = dummy_audio_buffer();
      buffer.channel_count = audio_info.channel_count;

      audio_in->data.set_channels(buffer.channel_count);
      auto& channels = audio_in->data.get();
      if(!channels.empty())
      {
        // Exactly the channels the plug-in expects
        auto& ptrs = input_channel_ptrs.emplace_back();
        ptrs.resize(buffer.channel_count);

        for(uint32_t c = 0; c < buffer.channel_count; ++c)
        {
          if(c < channels.size())
          {
            auto& channel = channels[c];
            channel.resize(std::max<std::size_t>(channel.size(), e.bufferSize()));
            ptrs[c] = const_cast<double*>(channels[c].data() + offset);
          }
          else
          {
            ptrs[c] = dummy_io_buffer.data();
          }
        }

        buffer.data64 = ptrs.data();
      }

      this->input_buffers.push_back(buffer);
      audio_in_idx++;
    }

    // Setup output buffers
    std::size_t audio_out_idx = 0;
    const bool needs_stereo_main_out
        = audio_ins.empty() && !audio_outs.empty()
          && !midi_ins.empty(); // FIXME check if instrument?
    for(ossia::audio_outlet* audio_out : audio_outs)
    {
      const auto& audio_info = this->m_expected_audio_outputs[audio_out_idx];
      clap_audio_buffer_t buffer = dummy_audio_buffer();
      buffer.channel_count = audio_info.channel_count;

      const int ossia_channel_count = audio_out_idx == 0 && needs_stereo_main_out
                                          ? std::max((int)buffer.channel_count, 2)
                                          : buffer.channel_count;
      audio_out->data.set_channels(ossia_channel_count);
      auto& channels = audio_out->data.get();

      auto& ptrs = output_channel_ptrs.emplace_back();
      ptrs.resize(buffer.channel_count);

      for(uint32_t c = 0; c < ossia_channel_count; ++c)
      {
        channels[c].resize(e.bufferSize());
      }
      for(uint32_t c = 0; c < buffer.channel_count; ++c)
      {
        ptrs[c] = channels[c].data() + offset;
      }

      buffer.data64 = ptrs.data();
      this->output_buffers.push_back(buffer);
      audio_out_idx++;
    }

    // Pad both buffer lists *before* taking .data() pointers so we don't
    // hand the plugin a stale pointer after a reallocation, and so the two
    // counts actually match what the plugin is told below.
    while(this->input_buffers.size() < m_expected_audio_inputs.size())
      this->input_buffers.push_back(dummy_audio_buffer());
    while(this->output_buffers.size() < m_expected_audio_outputs.size())
      this->output_buffers.push_back(dummy_audio_buffer());

    clap_process_t process{};
    process.frames_count = samples;
    process.audio_inputs = this->input_buffers.data();
    process.audio_outputs = this->output_buffers.data();
    process.audio_inputs_count = m_expected_audio_inputs.size();
    process.audio_outputs_count = m_expected_audio_outputs.size();
    do_process(process, m_input_events, m_output_events);

    // Basic mono instrument case (e.g. Nekobi): only duplicate if the plug-in
    // really has a mono main out. For ≥2-channel outputs the right channel is
    // valid and must not be clobbered.
    if(needs_stereo_main_out && !m_expected_audio_outputs.empty()
       && m_expected_audio_outputs[0].channel_count == 1)
    {
      auto& l = audio_outs[0]->data.channel(0);
      auto& r = audio_outs[0]->data.channel(1);
      r.assign(l.begin(), l.end());
    }
  }
};

//! A mono plug-in run as one instance per channel: the first is the
//! process's, the others this node's
class clap_node_mono : public clap_node_base
{
public:
  //! At most as many instances as this; the main thread grows the pool up
  //! to it, with no reallocation on the audio thread
  static constexpr std::size_t max_instances = 256;

  struct poly_plugin
  {
    std::shared_ptr<PluginInstance> inst;
    //! Whether this node started its processing
    bool processing{};
  };

  clap_node_mono(
      const Clap::Model& proc, Clap::PluginHandle& handle, int sampleRate, int bs)
      : clap_node_base{proc, double(sampleRate), uint32_t(bs)}
      , m_instance{handle}
      , m_plugin_id{proc.pluginId().toUtf8()}
  {
    m_poly.reserve(max_instances);
    m_voice_overrides.resize(max_instances);
    m_voice0_changes.reserve(256);
    m_overridden.resize(m_param_ins.size());
    m_voice0_changed.resize(m_param_ins.size());
    m_voice_input.param_events.reserve(1024);
    m_voice_input.all_events.reserve(1024);
    m_voice_input.reserve_sort(1024);
    m_poly.push_back({this->handle, false});

    // Each starts from the first one's state, as the ones grown later do
    const QByteArray state = snapshot_clap_state(handle.plugin);
    for(int i = 0; i < 7; i++)
      if(auto p = make_poly_instance(sampleRate, bs, state))
        m_poly.push_back({std::move(p), false});
  }

  //! [main-thread] A new instance, initialised, with the state of the first
  //! one, then activated, as Model::loadPlugin restores the first one's
  //! state before it is activated; null if the plug-in does not make one
  std::shared_ptr<PluginInstance>
  make_poly_instance(int sampleRate, int bs, const QByteArray& state)
  {
    auto p = std::make_shared<PluginInstance>();
    p->owner = &m_instance;
    p->plugin = m_instance.factory->create_plugin(
        m_instance.factory, &p->host, m_plugin_id.data());
    if(!p->plugin)
    {
      qWarning() << "CLAP: could not create a plug-in instance";
      return {};
    }
    if(!p->plugin->init(p->plugin))
    {
      qWarning() << "CLAP: could not init a plug-in instance";
      p->plugin->destroy(p->plugin);
      p->plugin = nullptr;
      return {};
    }
    p->ext_params = static_cast<const clap_plugin_params_t*>(
        p->plugin->get_extension(p->plugin, CLAP_EXT_PARAMS));
    p->ext_thread_pool = static_cast<const clap_plugin_thread_pool_t*>(
        p->plugin->get_extension(p->plugin, CLAP_EXT_THREAD_POOL));
    apply_clap_state(p->plugin, state);
    p->nodes = 1;
    p->node_rate = sampleRate;
    p->node_block = bs;
    p->activate(sampleRate, bs);
    return p;
  }

  // [audio-thread] Called by grow_pool_tick via in_exec.
  void append_poly(std::shared_ptr<PluginInstance>& p) noexcept
  {
    if(m_poly.size() < m_poly.capacity())
      m_poly.push_back({std::move(p), false});
  }

  // [audio-thread] Tell the grower we need at least `n` total instances.
  // Monotonically-increasing: a brief drop to a smaller channel count
  // does not cause us to shrink the pool.
  void request_pool_size(std::size_t n) noexcept
  {
    auto prev = m_requested_pool.load(std::memory_order_relaxed);
    while(n > prev
          && !m_requested_pool.compare_exchange_weak(
              prev, n, std::memory_order_release, std::memory_order_relaxed))
      ;
  }

  //! On the main thread, where the execution's garbage is released, or on
  //! the audio thread. The instances other than the first are deactivated
  //! and destroyed on the main thread.
  ~clap_node_mono()
  {
    for(auto& p : m_poly)
      release_instance(*p.inst, p.processing);
    if(ossia::get_current_thread_type() == ossia::thread_type::Ui)
      return;
    QMetaObject::invokeMethod(
        qApp, [poly = std::move(m_poly), h = this->handle]() mutable { poly.clear(); },
        Qt::QueuedConnection);
  }

  void stop_all() noexcept override
  {
    for(auto& p : m_poly)
      stop_instance(*p.inst, p.processing);
  }

  //! When it goes, at the end of a block: the instances that process but
  //! the block did not reach, from `given` on, get its parameter values, and
  //! when the first instance was given it, what its editor changed in it
  struct skipped_voices
  {
    clap_node_mono& self;
    std::size_t given{};
    ~skipped_voices()
    {
      const auto* changed = given > 0 ? &self.m_voice0_changed : nullptr;
      for(std::size_t v = given; v < self.m_poly.size(); ++v)
        self.flush_input_values(
            *self.m_poly[v].inst, self.m_poly[v].processing, v == 0, changed);
    }
  };

  //! The prologue of every run, before the instances are processed
  [[nodiscard]] bool ready(const ossia::token_request& t, ossia::exec_state_facade e)
  {
    if(!m_instance.plugin || m_stopped || stops_at(t))
      return false;
    if(run_in_blocks(t, e))
      return false;
    // The instances this block does not use as well
    for(auto& p : m_poly)
      if(p.processing && p.inst->restart_pending.load(std::memory_order_acquire))
        stop_instance(*p.inst, p.processing);
    return true;
  }

  void do_process(
      const clap_plugin_t* plug, clap_process_t& process, event_storage& input_storage,
      event_storage& output_storage)
  {
    process.steady_time = -1;
    process.transport = &m_current_transport;

    clap_input_events evs = input_events_of(input_storage);
    clap_output_events_t o_evs{
        .ctx = &output_storage,
        .try_push = [](const struct clap_output_events* list,
                       const clap_event_header_t* event) -> bool {
      auto* storage = static_cast<event_storage*>(list->ctx);
      if(!event || event->space_id != CLAP_CORE_EVENT_SPACE_ID)
        return false;
      if(event->type == CLAP_EVENT_PARAM_VALUE
         && event->size >= sizeof(clap_event_param_value_t)
         && has_room(storage->param_events))
      {
        storage->param_events.push_back(
            *reinterpret_cast<const clap_event_param_value_t*>(event));
        return true;
      }
      return false;
    }};

    process.in_events = &evs;
    process.out_events = &o_evs;

    // CLAP_PROCESS_SLEEP is not acted on: each instance would need its own
    // status and its own input variation detection
    m_last_status = plug->process(plug, &process);
    m_deferred_midi.clear();
  }

  //! What the first instance's editor changed in this block, from the values
  //! it sent out: the other instances get them in the same block. Polling its
  //! values instead would call main-thread functions from the audio thread.
  void forward_voice0_changes() noexcept
  {
    remember_plugin_values();
    m_voice0_changes.clear();
    std::fill(m_voice0_changed.begin(), m_voice0_changed.end(), uint8_t{0});
    for(const auto& ev : m_output_events.param_events)
    {
      if(!has_room(m_voice0_changes))
        break;
      auto it = m_param_in_index.find(ev.param_id);
      if(it == m_param_in_index.end() || m_overridden[it->second])
        continue;
      m_voice0_changed[it->second] = 1;
      auto& fwd = m_voice0_changes.emplace_back(ev);
      fwd.header.size = sizeof(clap_event_param_value_t);
      fwd.cookie = nullptr;
    }
  }

  // Must run after prepare_input_events and before the per-voice loop.
  void prepare_voice_overrides(uint32_t samples) noexcept
  {
    for(std::size_t v = 0; v < m_poly.size(); ++v)
      m_voice_overrides[v].clear();
    std::fill(m_overridden.begin(), m_overridden.end(), false);

    for(std::size_t i = 0; i < parameter_ins.size(); ++i)
    {
      const auto& data = parameter_ins[i]->data.get_data();
      if(data.empty())
        continue;
      const auto& param_info = m_param_ins[i];
      for(const auto& tv : data)
      {
        if(!is_vector_value(tv.value))
          continue;
        m_overridden[i] = true;
        const int64_t t = tv.timestamp;
        const uint32_t time
            = t <= 0
                  ? 0u
                  : static_cast<uint32_t>(
                        std::min<int64_t>(t, samples > 0 ? samples - 1 : 0));
        for(std::size_t v = 0; v < m_poly.size(); ++v)
        {
          auto sliced = voice_control_value(tv.value, v);
          if(!sliced)
            continue;
          const double value = std::clamp(
              *sliced, param_info.min_value, param_info.max_value);
          clap_event_param_value_t ev{};
          ev.header.size = sizeof(clap_event_param_value_t);
          ev.header.time = time;
          ev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
          ev.header.type = CLAP_EVENT_PARAM_VALUE;
          ev.header.flags = CLAP_EVENT_IS_LIVE;
          ev.param_id = param_info.id;
          ev.cookie = param_info.cookie;
          ev.note_id = -1;
          ev.port_index = -1;
          ev.channel = -1;
          ev.key = -1;
          ev.value = value;
          m_voice_overrides[v].push_back(ev);
        }
      }
    }
  }

  //! This block's parameter values for one instance: the shared ones, its
  //! own, and for the others than the first the changes of the first one's
  //! editor. A mono node has no note input: parameters are its only events.
  void build_voice_input(event_storage& dst, std::size_t voice_idx)
  {
    dst.param_events.assign(
        m_input_events.param_events.begin(), m_input_events.param_events.end());
    const auto& overrides = m_voice_overrides[voice_idx];
    dst.param_events.insert(dst.param_events.end(), overrides.begin(), overrides.end());
    if(voice_idx > 0)
    {
      dst.param_events.insert(
          dst.param_events.end(), m_voice0_changes.begin(), m_voice0_changes.end());
      // The cookies are the first instance's
      for(auto& ev : dst.param_events)
        ev.cookie = nullptr;
    }

    dst.all_events.clear();
    for(auto& ev : dst.param_events)
      dst.all_events.push_back(reinterpret_cast<clap_event_header_t*>(&ev));
    dst.reserve_sort(dst.all_events.size());
    dst.sort();
  }

  PluginHandle& m_instance;
  std::vector<poly_plugin> m_poly;
  std::string m_plugin_id;

  std::atomic<std::size_t> m_requested_pool{0};

  std::vector<std::vector<clap_event_param_value_t>> m_voice_overrides;

  //! The parameters given a value per instance in this block, by index
  std::vector<bool> m_overridden;

  std::vector<clap_event_param_value_t> m_voice0_changes;
  //! The parameters m_voice0_changes has a value for, by index
  std::vector<uint8_t> m_voice0_changed;

  event_storage m_voice_input;
};

class clap_node_mono_32 final : public clap_node_mono
{
  std::vector<float> input_channel_storage;
  std::vector<float> output_channel_storage;

public:
  using clap_node_mono::clap_node_mono;

  void run(const ossia::token_request& t, ossia::exec_state_facade e) noexcept override
  {
    if(!ready(t, e))
      return;

    skipped_voices skipped{*this};

    auto [offset, samples] = e.timings(t);
    if(samples == 0)
    {
      // Never call a plug-in with an empty block; CLAP bounds the frame count
      // at [1, INT32_MAX]. The notes the tick carried go out at the top of
      // the next real one, its parameter values now.
      stash_midi();
      return;
    }

    m_current_transport = make_transport(t, e);

    // Clear previous data
    input_channel_storage.clear();
    output_channel_storage.clear();
    input_channel_storage.resize(samples);
    output_channel_storage.resize(samples);

    prepare_input_events(offset, samples);
    prepare_voice_overrides(samples);

    float* ins_pointer[1]{input_channel_storage.data()};
    float* outs_pointer[1]{output_channel_storage.data()};

    // Setup audio input buffers
    const auto audio_in = audio_ins[0];
    const auto audio_out = audio_outs[0];
    auto& in_channels = audio_in->data.get();
    const auto upstream_channels = audio_in->data.channels();
    if(upstream_channels == 0)
      return;
    request_pool_size(upstream_channels);
    const std::size_t poly_channels
        = std::min<std::size_t>(upstream_channels, m_poly.size());
    // FIXME constant mode of audio inputs
    if(std::all_of(
           audio_in->data.begin(), audio_in->data.end(),
           [](const auto& channel) { return channel.size() == 0; }))
      return;
    audio_out->data.set_channels(poly_channels);
    auto& out_channels = audio_out->data.get();
    const uint32_t buffer_size = e.bufferSize();
    clap_audio_buffer_t in_buffer = dummy_audio_buffer();
    clap_audio_buffer_t out_buffer = dummy_audio_buffer();
    in_buffer.channel_count = 1;
    in_buffer.data32 = ins_pointer;
    out_buffer.channel_count = 1;
    out_buffer.data32 = outs_pointer;

    for(std::size_t current_channel = 0; current_channel < poly_channels;
        ++current_channel)
    {
      auto& cur = m_poly[current_channel];
      if(!ensure_processing(*cur.inst, cur.processing, current_channel == 0))
        return;

      auto& channel = in_channels[current_channel];

      // 1. Copy input (extend the upstream buffer to the full block size in
      //    case the producer wrote fewer frames than the engine block).
      {
        channel.resize(std::max<std::size_t>(channel.size(), buffer_size));
        SCORE_ASSERT(input_channel_storage.size() >= samples);
        const double* src = channel.data() + offset;
        float* dst = input_channel_storage.data();
        for(uint32_t s = 0; s < samples; ++s)
          dst[s] = static_cast<float>(src[s]);
      }

      // 2. Clear output
      std::fill_n(output_channel_storage.data(), samples, 0);

      // 3. Process this channel
      clap_process_t process{};
      process.frames_count = samples;
      process.audio_inputs = &in_buffer;
      process.audio_outputs = &out_buffer;
      process.audio_inputs_count = 1;
      process.audio_outputs_count = 1;
      build_voice_input(m_voice_input, current_channel);
      do_process(cur.inst->plugin, process, m_voice_input, m_output_events);
      skipped.given = current_channel + 1;
      if(current_channel == 0)
      {
        sent_input_values();
        forward_voice0_changes();
      }

      // 4. Copy float back to matching output channel. Resize to the full
      //    block size first — writing samples frames starting at `offset`
      //    would otherwise overflow when `offset > 0`.
      {
        auto& out_channel = out_channels[current_channel];
        out_channel.resize(std::max<std::size_t>(out_channel.size(), buffer_size));
        const float* src = output_channel_storage.data();
        double* dst = out_channel.data() + offset;
        for(uint32_t s = 0; s < samples; ++s)
          dst[s] = static_cast<double>(src[s]);
      }
    }

    dispatch_param_outputs();
  }
};

class clap_node_mono_64 final : public clap_node_mono
{
public:
  using clap_node_mono::clap_node_mono;
  void run(const ossia::token_request& t, ossia::exec_state_facade e) noexcept override
  {
    if(!ready(t, e))
      return;

    skipped_voices skipped{*this};

    auto [offset, samples] = e.timings(t);
    if(samples == 0)
    {
      // Never call a plug-in with an empty block; CLAP bounds the frame count
      // at [1, INT32_MAX]. The notes the tick carried go out at the top of
      // the next real one, its parameter values now.
      stash_midi();
      return;
    }

    m_current_transport = make_transport(t, e);

    prepare_input_events(offset, samples);
    prepare_voice_overrides(samples);

    double* ins_pointer[1]{};
    double* outs_pointer[1]{};

    // Setup audio input buffers
    const auto audio_in = audio_ins[0];
    const auto audio_out = audio_outs[0];
    const auto upstream_channels = audio_in->data.channels();
    if(upstream_channels == 0)
      return;
    request_pool_size(upstream_channels);
    const std::size_t poly_channels
        = std::min<std::size_t>(upstream_channels, m_poly.size());
    // FIXME constant mode of audio inputs
    if(std::all_of(
           audio_in->data.begin(), audio_in->data.end(),
           [](const auto& channel) { return channel.size() == 0; }))
      return;
    const uint32_t buffer_size = e.bufferSize();
    for(auto& channel : audio_in->data.get())
    {
      channel.resize(std::max<std::size_t>(channel.size(), buffer_size));
    }
    audio_out->data.set_channels(poly_channels);
    auto& out_channels = audio_out->data.get();
    for(std::size_t c = 0; c < poly_channels; ++c)
    {
      out_channels[c].resize(
          std::max<std::size_t>(out_channels[c].size(), buffer_size));
    }
    clap_audio_buffer_t in_buffer = dummy_audio_buffer();
    clap_audio_buffer_t out_buffer = dummy_audio_buffer();
    in_buffer.channel_count = 1;
    in_buffer.data64 = ins_pointer;
    out_buffer.channel_count = 1;
    out_buffer.data64 = outs_pointer;

    auto& in_channels = audio_in->data.get();
    for(std::size_t current_channel = 0; current_channel < poly_channels;
        ++current_channel)
    {
      auto& cur = m_poly[current_channel];
      if(!ensure_processing(*cur.inst, cur.processing, current_channel == 0))
        return;

      // 1. The slice of the buffers this tick covers
      ins_pointer[0] = const_cast<double*>(in_channels[current_channel].data())
                       + offset;
      auto* out_chan = out_channels[current_channel].data() + offset;
      outs_pointer[0] = out_chan;
      std::fill_n(out_chan, samples, 0.0);

      // 2. Process this channel
      clap_process_t process{};
      process.frames_count = samples;
      process.audio_inputs = &in_buffer;
      process.audio_outputs = &out_buffer;
      process.audio_inputs_count = 1;
      process.audio_outputs_count = 1;
      build_voice_input(m_voice_input, current_channel);
      do_process(cur.inst->plugin, process, m_voice_input, m_output_events);
      skipped.given = current_channel + 1;
      if(current_channel == 0)
      {
        sent_input_values();
        forward_voice0_changes();
      }
    }

    dispatch_param_outputs();
  }
};

struct clap_process final : public ossia::node_process
{
  using ossia::node_process::node_process;
  void start() override { static_cast<clap_node_base*>(this->node.get())->m_stopped = false; }
  void stop() override
  {
    auto* clap = static_cast<clap_node_base*>(this->node.get());
    if(clap->requested_tokens.empty())
    {
      clap->m_stopped = true;
      clap->stop_all();
    }
    else
    {
      clap->request_stop_token();
      clap->m_stops++;
    }
  }
  void pause() override { }
  void resume() override { }
};

Executor::Executor(Clap::Model& proc, const Execution::Context& ctx, QObject* parent)
    : Execution::ProcessComponent_T<Clap::Model, ossia::node_process>{
          proc, ctx, "ClapComponent", parent}
{
  proc.setExecuting(true);

  const auto& h = proc.handle();
  if(!h)
    throw std::runtime_error("Plug-in unavailable");

  const bool monophonic = proc.midiInputs().size() == 0 && proc.audioInputs().size() == 1
                          && proc.audioInputs()[0].channel_count == 1
                          && proc.audioOutputs().size() == 1
                          && proc.audioOutputs()[0].channel_count == 1;

  auto& e = *ctx.execState;
  std::shared_ptr<clap_node_base> clap{};
  if(monophonic)
  {
    if(proc.supports64())
      clap = ossia::make_node<clap_node_mono_64>(
          *ctx.execState, proc, *h, e.sampleRate, e.setupBufferSize());
    else
      clap = ossia::make_node<clap_node_mono_32>(
          *ctx.execState, proc, *h, e.sampleRate, e.setupBufferSize());

    // Drive the polyphonic-pool grower on the main thread. The mono node
    // pre-allocates 8 instances in its constructor; if the upstream channel
    // count exceeds that the audio thread bumps m_requested_pool and this
    // timer creates more on the main thread (CLAP requires create_plugin /
    // init / activate / state.load to all run there).
    // The instances it made, before the node reaches the audio thread
    const auto& mono = static_cast<const clap_node_mono&>(*clap);
    for(std::size_t i = 1; i < mono.m_poly.size(); i++)
      m_pool.push_back(mono.m_poly[i].inst);
    connect(&proc, &Clap::Model::presetLoaded, this, [this] { loadPresetInPool(); });

    constexpr std::size_t kInitialPoly = 8;
    m_pool_sample_rate = e.sampleRate;
    m_pool_buffer_size = e.setupBufferSize();
    m_pool_pushed = kInitialPoly;
    m_pool_max_requested = kInitialPoly;
    m_grow_timer = new QTimer(this);
    m_grow_timer->setInterval(50);
    connect(m_grow_timer, &QTimer::timeout, this, [this] { grow_pool_tick(); });
    m_grow_timer->start();
  }
  else
  {
    if(proc.supports64())
      clap = ossia::make_node<clap_node_64>(
          *ctx.execState, proc, *h, e.sampleRate, e.setupBufferSize());
    else
      clap = ossia::make_node<clap_node_32>(
          *ctx.execState, proc, *h, e.sampleRate, e.setupBufferSize());
  }

  SCORE_ASSERT(clap);
  clap->m_edit = weak_edit;
  this->node = clap;
  clap->reserve_requests(ossia::graph_node::split_requests);
  m_ossia_process = std::make_shared<clap_process>(clap);

  // Active while this node holds it, at the engine's rate and block size;
  // again if it was active with others
  h->nodes++;
  if(h->state.load(std::memory_order_acquire) != PluginInstance::Inactive
     && (h->node_rate != e.sampleRate || h->node_block != uint32_t(e.setupBufferSize())))
    h->restart_pending.store(true, std::memory_order_release);
  h->node_rate = e.sampleRate;
  h->node_block = e.setupBufferSize();
  h->reconcile();
  m_handle = h;

  // A control moved in score reaches the node, which keeps it as the value
  // its parameter starts with; one that follows the plug-in's own value
  // only sets that
  std::size_t control_idx = 0;
  for(auto* inlet : proc.inlets())
  {
    if(auto* control = qobject_cast<Process::ControlInlet*>(inlet))
    {
      auto* inl = clap->parameter_ins[control_idx];

      control->setupExecution(*inl, this);
      connect(
          control, &Process::ControlInlet::valueChanged, this,
          [this, inl, idx = control_idx,
           weak_node = std::weak_ptr{clap}](const ossia::value& v) {
        const bool from_plugin = this->process().currentlyReadingValues;
        in_exec([inl, val = v, weak_node, idx, from_plugin]() mutable {
          auto n = weak_node.lock();
          if(!n)
            return;
          if(!is_vector_value(val) && !(from_plugin && n->m_unsent[idx]))
          {
            const auto& info = n->m_param_ins[idx];
            n->m_last_values[idx] = std::clamp(
                ossia::convert<double>(val), info.min_value, info.max_value);
            n->m_unsent[idx] = !from_plugin;
          }
          if(!from_plugin)
            inl->target<ossia::value_port>()->write_value(std::move(val), 0);
        });
      });
      control_idx++;
    }
  }
}

Executor::~Executor()
{
  releaseHandle();
}

void Executor::releaseHandle()
{
  if(auto h = std::exchange(m_handle, nullptr))
  {
    h->nodes--;
    h->reconcile();
  }
}

void Executor::cleanup()
{
  // A process removed from an interval that plays is not stopped by it: its
  // plug-in stops processing here, on the audio thread, before the node is
  // let go of, and the main thread then deactivates it
  if(m_ossia_process)
    in_exec([proc = m_ossia_process] { proc->stop(); });
  releaseHandle();
  ProcessComponent_T::cleanup();
}

void Executor::loadPresetInPool()
{
  auto handle = this->process().handle();
  if(!handle || !handle->plugin)
    return;
  const QByteArray state = snapshot_clap_state(handle->plugin);
  if(state.isEmpty())
    return;
  for(const auto& w : m_pool)
    if(auto p = w.lock(); p && p->plugin)
      apply_clap_state(p->plugin, state);
}

void Executor::grow_pool_tick()
{
  auto mono = std::dynamic_pointer_cast<clap_node_mono>(this->node);
  if(!mono)
    return;

  // Promote brief spikes into the long-term high-water mark so we don't
  // miss a 2 → 512 → 2 transient.
  const auto requested = std::min(
      mono->m_requested_pool.load(std::memory_order_acquire),
      clap_node_mono::max_instances);
  if(requested > m_pool_max_requested)
    m_pool_max_requested = requested;

  if(m_pool_pushed >= m_pool_max_requested)
    return;

  // Snapshot primary's state so new instances inherit loaded models/presets.
  auto handle = this->process().handle();
  if(!handle || !handle->plugin)
    return;
  const QByteArray state = snapshot_clap_state(handle->plugin);

  // Few per tick: each instance can be expensive (e.g. AIDA-X neural model load).
  constexpr std::size_t kBatch = 4;
  const std::size_t to_add = std::min(kBatch, m_pool_max_requested - m_pool_pushed);
  auto weak_node = std::weak_ptr{this->node};
  for(std::size_t i = 0; i < to_add; ++i)
  {
    auto p = mono->make_poly_instance(m_pool_sample_rate, m_pool_buffer_size, state);
    if(!p)
    {
      qWarning() << "CLAP: failed to grow the instances of a mono plug-in";
      break;
    }
    m_pool.push_back(p);
    // Not taken, it goes with the command, which the main thread releases
    in_exec([weak_node, p = std::move(p)]() mutable {
      if(auto n = weak_node.lock())
        static_cast<clap_node_mono*>(n.get())->append_poly(p);
    });
    ++m_pool_pushed;
  }
}
}
