#pragma once
#if defined(__clang__) && defined(__has_warning)
#pragma clang diagnostic push
#if __has_warning("-Wdeprecated-declarations")
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif
#endif

#include <lv2/lv2plug.in/ns/ext/atom/atom.h>
#include <lv2/lv2plug.in/ns/ext/atom/forge.h>
#include <lv2/lv2plug.in/ns/ext/buf-size/buf-size.h>
#include <lv2/lv2plug.in/ns/ext/data-access/data-access.h>
#include <lv2/lv2plug.in/ns/ext/dynmanifest/dynmanifest.h>
#include <lv2/lv2plug.in/ns/ext/event/event.h>
#include <lv2/lv2plug.in/ns/ext/instance-access/instance-access.h>
#include <lv2/lv2plug.in/ns/ext/log/log.h>
#include <lv2/lv2plug.in/ns/ext/midi/midi.h>
#include <lv2/lv2plug.in/ns/ext/morph/morph.h>
#include <lv2/lv2plug.in/ns/ext/options/options.h>
#include <lv2/lv2plug.in/ns/ext/parameters/parameters.h>
#include <lv2/lv2plug.in/ns/ext/patch/patch.h>
#include <lv2/lv2plug.in/ns/ext/port-groups/port-groups.h>
#include <lv2/lv2plug.in/ns/ext/port-props/port-props.h>
#include <lv2/lv2plug.in/ns/ext/presets/presets.h>
#include <lv2/lv2plug.in/ns/ext/resize-port/resize-port.h>
#include <lv2/lv2plug.in/ns/ext/state/state.h>
#include <lv2/lv2plug.in/ns/ext/time/time.h>
#include <lv2/lv2plug.in/ns/ext/uri-map/uri-map.h>
#include <lv2/lv2plug.in/ns/ext/urid/urid.h>
#include <lv2/lv2plug.in/ns/ext/worker/worker.h>
#include <lv2/lv2plug.in/ns/extensions/ui/ui.h>
#include <lv2/lv2plug.in/ns/extensions/units/units.h>

#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/lockfree_queue.hpp>
#include <ossia/detail/pod_vector.hpp>
#include <ossia/detail/small_vector.hpp>

#include <LV2/PatchParameter.hpp>
#include <boost/bimap.hpp>

#include <QString>

#include <lilv/lilvmm.hpp>

#include <lightweightsemaphore.h>
#include <readerwriterqueue.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <functional>
#include <memory>
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>

#include <score_plugin_lv2_export.h>
#include <suil-0/suil/suil.h>

namespace LV2
{
struct EffectContext;
struct GlobalContext;
struct InstanceHandle;
class WorkerThread;
//! Refcounted LilvInstance. The instance is freed on the main thread, whichever
//! thread lets go of it last (see InstanceDeleter).
using SharedInstance = std::shared_ptr<InstanceHandle>;

struct HostContext
{
  Lilv::Node make_node(const char* desc)
  {
    Lilv::Node n{nullptr};
    n.me = lilv_new_uri(world.me, desc);
    return n;
  }

  LV2::GlobalContext* global{};
  LV2_Feature const* const* features{};
  Lilv::World& world;

  Lilv::Node input_class{make_node(LILV_URI_INPUT_PORT)};
  Lilv::Node output_class{make_node(LILV_URI_OUTPUT_PORT)};
  Lilv::Node control_class{make_node(LILV_URI_CONTROL_PORT)};
  Lilv::Node audio_class{make_node(LILV_URI_AUDIO_PORT)};
  Lilv::Node atom_class{make_node(LV2_ATOM__AtomPort)};
  Lilv::Node atom_object_class{make_node(LV2_ATOM__Object)};
  Lilv::Node event_class{make_node(LILV_URI_EVENT_PORT)};
  Lilv::Node midi_event_class{make_node(LILV_URI_MIDI_EVENT)};
  Lilv::Node cv_class{make_node(LV2_CORE__CVPort)};
  Lilv::Node work_interface{make_node(LV2_WORKER__interface)};
  Lilv::Node work_schedule{make_node(LV2_WORKER__schedule)};

  Lilv::Node resize_minimum_size{make_node(LV2_RESIZE_PORT__minimumSize)};

  Lilv::Node time_time_class{make_node(LV2_TIME__Time)};
  Lilv::Node time_Position_class{make_node(LV2_TIME__Position)};
  Lilv::Node time_rate_class{make_node(LV2_TIME__Rate)};
  //Lilv::Node time_position_class{make_node(LV2_TIME__position)};
  Lilv::Node time_barBeat_class{make_node(LV2_TIME__barBeat)};
  Lilv::Node time_bar_class{make_node(LV2_TIME__bar)};
  Lilv::Node time_beat_class{make_node(LV2_TIME__beat)};
  Lilv::Node time_beatUnit_class{make_node(LV2_TIME__beatUnit)};
  Lilv::Node time_beatsPerBar_class{make_node(LV2_TIME__beatsPerBar)};
  Lilv::Node time_beatsPerMinute_class{make_node(LV2_TIME__beatsPerMinute)};
  Lilv::Node time_frame_class{make_node(LV2_TIME__frame)};
  Lilv::Node time_framesPerSecond_class{make_node(LV2_TIME__framesPerSecond)};
  Lilv::Node time_speed_class{make_node(LV2_TIME__speed)};

  Lilv::Node optional_feature{make_node(LV2_CORE__optionalFeature)};
  Lilv::Node fixed_size{make_node(LV2_UI__fixedSize)};
  Lilv::Node no_user_resize{make_node(LV2_UI__noUserResize)};

  Lilv::Node state_loadDefaultState_node{make_node(LV2_STATE__loadDefaultState)};

  Lilv::Node integer_property{make_node("http://lv2plug.in/ns/lv2core#integer")};
  Lilv::Node toggled_property{make_node("http://lv2plug.in/ns/lv2core#toggled")};
  Lilv::Node enumeration_property{
      make_node("http://lv2plug.in/ns/lv2core#enumeration")};
  Lilv::Node logarithmic_property{make_node(LV2_PORT_PROPS__logarithmic)};
  Lilv::Node notOnGUI_property{make_node(LV2_PORT_PROPS__notOnGUI)};
  Lilv::Node sampleRate_property{make_node(LV2_CORE__sampleRate)};
  Lilv::Node trigger_property{make_node(LV2_PORT_PROPS__trigger)};

  Lilv::Node units_unit{make_node(LV2_UNITS__unit)};
  Lilv::Node units_symbol{make_node(LV2_UNITS__symbol)};

  Lilv::Node control_designation{make_node(LV2_CORE__control)};
  Lilv::Node port_property{make_node(LV2_CORE__portProperty)};
  Lilv::Node patch_writable{make_node(LV2_PATCH__writable)};
  Lilv::Node patch_readable{make_node(LV2_PATCH__readable)};
  Lilv::Node patch_Message{make_node(LV2_PATCH__Message)};
  Lilv::Node rdfs_range{make_node(LILV_NS_RDFS "range")};
  Lilv::Node rdfs_label{make_node(LILV_NS_RDFS "label")};
  Lilv::Node lv2_default{make_node(LV2_CORE__default)};
  Lilv::Node lv2_minimum{make_node(LV2_CORE__minimum)};
  Lilv::Node lv2_maximum{make_node(LV2_CORE__maximum)};
  Lilv::Node mod_fileTypes{make_node("http://moddevices.com/ns/mod#fileTypes")};

  Lilv::Node host_ui_type{make_node("http://lv2plug.in/ns/extensions/ui#Qt6UI")};

  int32_t midi_buffer_size = 2048;
  LV2_URID midi_event_id{};
  LV2_URID atom_chunk_id{};
  LV2_URID atom_sequence_id{};
  LV2_URID atom_object_id{};
  LV2_URID null_id{};
  LV2_URID atom_eventTransfer{};

  // state:port-restore payload types; see Ardour set_port_value (lv2_plugin.cc:313)
  LV2_URID atom_Float_id{};
  LV2_URID atom_Double_id{};
  LV2_URID atom_Int_id{};
  LV2_URID atom_Long_id{};
  LV2_URID atom_Bool_id{};
  LV2_URID atom_String_id{};
  LV2_URID atom_Path_id{};
  LV2_URID atom_URID_id{};
  LV2_URID atom_Blank_id{};

  LV2_URID patch_Get_id{};
  LV2_URID patch_Set_id{};
  LV2_URID patch_property_id{};
  LV2_URID patch_value_id{};

  LV2_URID time_Time_id{};
  LV2_URID time_Position_id{};
  LV2_URID time_rate_id{};
  // LV2_URID time_position_id{};
  LV2_URID time_barBeat_id{};
  LV2_URID time_bar_id{};
  LV2_URID time_beat_id{};
  LV2_URID time_beatUnit_id{};
  LV2_URID time_beatsPerBar_id{};
  LV2_URID time_beatsPerMinute_id{};
  LV2_URID time_frame_id{};
  LV2_URID time_framesPerSecond_id{};
  LV2_URID time_speed_id{};
};

//! One request to work(), or one answer to work_response(): a copy of what
//! the plug-in gives, at most `capacity` bytes.
struct WorkerPacket
{
  static constexpr uint32_t capacity = 4096 - sizeof(uint32_t);
  uint32_t size{};
  alignas(8) char data[capacity];
};

//! The worker:schedule feature of one instance, and the two queues between the
//! threads that run the instance and the worker thread: requests one way,
//! answers the other. Both are allocated with the instance, a fixed number of
//! packets each; when one is full, schedule_work or respond answer
//! LV2_WORKER_ERR_NO_SPACE.
struct SCORE_PLUGIN_LV2_EXPORT InstanceWorker
{
  static constexpr std::size_t queue_size = 7;
  using queue = ossia::spsc_queue<WorkerPacket>;

  LV2_Worker_Schedule schedule{this, &InstanceWorker::schedule_work};
  LV2_Feature feature{LV2_WORKER__schedule, &schedule};

  WorkerThread* thread{};
  const LV2_Worker_Interface* iface{};
  std::unique_ptr<queue> requests;
  std::unique_ptr<queue> responses;
  //! Where the worker thread reads a request, and the audio thread an answer
  std::unique_ptr<WorkerPacket> request_scratch, response_scratch;

  //! [main thread] Requests can be queued once this is done.
  void start(WorkerThread& t, const LV2_Worker_Interface* i);

  //! [run context] What the plug-in's schedule_work calls.
  static LV2_Worker_Status
  schedule_work(LV2_Worker_Schedule_Handle h, uint32_t size, const void* data) noexcept;
  //! [worker thread] What the plug-in's work calls to answer.
  static LV2_Worker_Status
  respond(LV2_Worker_Respond_Handle h, uint32_t size, const void* data) noexcept;

  //! [worker thread] Calls work() for each request queued.
  void run_works(LV2_Handle handle) noexcept;
  //! [run context] Calls work_response() for each answer queued.
  void deliver_responses(LV2_Handle handle) noexcept;
};

//! Between the audio thread, which runs an instance, and the main thread, which
//! calls its functions that may not be called while it runs. The audio thread
//! never waits: it does without the instance until it is free again.
class InstanceGate
{
public:
  //! [audio thread] False when the main thread has the instance
  bool try_enter() noexcept
  {
    if(m_wanted.load(std::memory_order_relaxed))
      return false;
    auto expected = state::free;
    return m_state.compare_exchange_strong(
        expected, state::running, std::memory_order_acquire, std::memory_order_relaxed);
  }
  void leave() noexcept { m_state.store(state::free, std::memory_order_release); }

  //! [main thread] Waits for the end of the tick it is in, at most: it does not
  //! enter another one
  void lock() noexcept
  {
    m_wanted.store(true, std::memory_order_relaxed);
    auto expected = state::free;
    while(!m_state.compare_exchange_weak(
        expected, state::held, std::memory_order_acquire, std::memory_order_relaxed))
    {
      expected = state::free;
      std::this_thread::sleep_for(std::chrono::microseconds{50});
    }
    m_wanted.store(false, std::memory_order_relaxed);
  }
  void unlock() noexcept { m_state.store(state::free, std::memory_order_release); }

private:
  enum class state : uint8_t
  {
    free,
    running,
    held
  };
  std::atomic<state> m_state{state::free};
  std::atomic_bool m_wanted{false};
  static_assert(std::atomic<state>::is_always_lock_free);
};

struct InstanceHandle
{
  LilvInstance* instance{};
  bool activated{false};
  //! What its ports are connected to now: the buffers of this voice of an
  //! lv2_node, or nothing
  const void* connected_to{};

  //! What the instance was created with: the features of the host, with the
  //! worker:schedule of this instance.
  std::vector<const LV2_Feature*> features;
  InstanceWorker worker;
  //! Held by the worker thread while work() runs for this instance, and by
  //! the main thread around its Instantiation functions (activate,
  //! deactivate, state restore), which may not run concurrently with any
  //! other function of the instance. Never taken by the audio thread.
  std::mutex instantiation_lock;
  //! Taken by the main thread, after instantiation_lock, when a node may be
  //! running the instance.
  InstanceGate gate;
  //! How many states were restored in it, changed with the gate held: a node runs
  //! it again once it has the controls of the last one
  uint32_t restores{};

  //! [audio thread] What it was not told while it could not run, for its next
  //! run, which may be in another play
  bool missed_notes_off{};
  bool missed_stop{};

  InstanceHandle() = default;
  explicit InstanceHandle(LilvInstance* i) noexcept
      : instance{i}
  {
  }
  InstanceHandle(const InstanceHandle&) = delete;
  InstanceHandle& operator=(const InstanceHandle&) = delete;
  InstanceHandle(InstanceHandle&&) = delete;
  InstanceHandle& operator=(InstanceHandle&&) = delete;
  ~InstanceHandle() noexcept
  {
    if(!instance)
      return;
    if(activated)
      lilv_instance_deactivate(instance);
    lilv_instance_free(instance);
  }
};

struct EffectContext
{
  Lilv::Plugin plugin{nullptr};
  // alias for instance_holder->instance
  LilvInstance* instance{};
  SharedInstance instance_holder{};
  LV2_Extension_Data_Feature data{};
  const LilvUI* ui{};
  const LilvNode* ui_type{};
  SuilInstance* ui_instance{};
};

//! Frees an instance on the main thread: lilv_instance_free calls the
//! plug-in's cleanup(), of the instantiation threading class.
struct SCORE_PLUGIN_LV2_EXPORT InstanceDeleter
{
  void operator()(InstanceHandle* h) const noexcept;
};

//! Runs the works the plug-ins schedule, one after the other: an instance
//! never has two at once, as the worker extension requires, and the
//! convolvers that plan their FFTs in a work (zita-convolver) never run FFTW's
//! planner, which is not reentrant, on two threads.
class SCORE_PLUGIN_LV2_EXPORT WorkerThread
{
public:
  WorkerThread();
  ~WorkerThread();
  WorkerThread(const WorkerThread&) = delete;
  WorkerThread& operator=(const WorkerThread&) = delete;

  //! [main thread] The works of this instance are run from now on. It is
  //! held only while one runs.
  void add(const SharedInstance& h);

  //! [run context] A request was queued. Wait-free: wakes the thread up.
  void notify() noexcept { m_sem.signal(); }

private:
  void run_pending();

  moodycamel::LightweightSemaphore m_sem;
  //! Shared by the main thread and the worker thread only
  std::mutex m_lock;
  std::vector<std::weak_ptr<InstanceHandle>> m_instances;
  std::vector<SharedInstance> m_pending;
  std::atomic_bool m_running{true};
  std::thread m_thread;
};

struct SCORE_PLUGIN_LV2_TEST_EXPORT GlobalContext
{
public:
  GlobalContext(int buffer_size, LV2::HostContext& host);
  //! Sets LV2_PATH to the system plug-in directories, then mapHostUrids
  void loadPlugins();
  //! The URIDs every instance is run with: atom, MIDI and time
  void mapHostUrids();
  LV2_Feature const* const* features() const { return lv2_features.data(); }

  //! [main thread] An instance of the plug-in, with a worker of its own when
  //! it has the worker interface; null when lilv cannot make one.
  SharedInstance instantiate(const LilvPlugin* plugin, double rate);

  using urid_map_t = boost::bimap<std::string, LV2_URID>;
  LV2::HostContext& host;
  WorkerThread works;
  //! The rate the audio runs at; a double, as the lv2:sampleRate option
  //! points at it as an atom:Double.
  double sampleRate = 44100.;
  //! The same, for the param:sampleRate option, an atom:Float: what the
  //! UIs read it from, DPF's among others.
  float paramSampleRate = 44100.f;
  //! Sets both, as the options plug-ins and UIs are given point at them
  void setSampleRate(double rate) noexcept
  {
    sampleRate = rate;
    paramSampleRate = float(rate);
  }

  std::vector<LV2_Options_Option> options;

  LV2_URID urid_map_cur = 1;
  ossia::hash_map<std::string, LV2_URID> urid_map_left;
  ossia::hash_map<LV2_URID, std::string> urid_map_right;

  LV2_URI_Map_Feature uri_map{};
  LV2_URID uri_map_cur = 1;
  ossia::hash_map<std::string, LV2_URID> uri_map_left;

  LV2_URID_Map map{};
  LV2_URID_Unmap unmap{};
  LV2_Event_Feature event{};
  //! What an instance not made by instantiate() is given: it cannot schedule.
  LV2_Worker_Schedule worker{};
  LV2_Worker_Schedule worker_state{};

  LV2_Log_Log logger{};
  LV2_Extension_Data_Feature ext_data{nullptr};

  LV2_Resize_Port_Resize ext_port_resize{};
  LV2_State_Make_Path state_make_path{};

  LV2_Feature uri_map_feature{"http://lv2plug.in/ns/ext/uri-map", &uri_map};
  LV2_Feature map_feature{LV2_URID__map, &map};
  LV2_Feature unmap_feature{LV2_URID__unmap, &unmap};
  LV2_Feature event_feature{LV2_EVENT_URI, &event};
  LV2_Feature options_feature{LV2_OPTIONS__options, nullptr};
  LV2_Feature worker_feature{LV2_WORKER__schedule, &worker};
  LV2_Feature worker_state_feature{LV2_WORKER__schedule, &worker};
  LV2_Feature logger_feature{LV2_LOG__log, &logger};
  LV2_Feature ext_data_feature{LV2_DATA_ACCESS_URI, &ext_data};
  LV2_Feature ext_port_resize_feature{LV2_RESIZE_PORT_URI, &ext_port_resize};
  LV2_Feature state_make_path_feature{LV2_STATE__makePath, &state_make_path};

  LV2_Feature state_load_default_feature{LV2_STATE__loadDefaultState, nullptr};
  // LV2_Feature
  // state_thread_safe_restore_feature{LV2_STATE__threadSafeRestore, nullptr};

  LV2_Feature bounded{LV2_BUF_SIZE__boundedBlockLength, nullptr};
  LV2_Feature pow2{LV2_BUF_SIZE__powerOf2BlockLength, nullptr};

  std::vector<LV2_Feature*> lv2_features;

  SuilHost* ui_host{};

  const LV2_Feature data_feature{LV2_DATA_ACCESS_URI, &ext_data};
};

struct SCORE_PLUGIN_LV2_TEST_EXPORT LV2Data
{
  LV2Data(LV2::HostContext& h, LV2::EffectContext& ctx);

  ~LV2Data() { }

  LV2::HostContext& host;
  LV2::EffectContext& effect;
  ossia::small_vector<int, 4> audio_in_ports, audio_out_ports;
  ossia::small_vector<int, 8> control_in_ports, control_out_ports, control_other_ports;
  ossia::small_vector<int, 2> midi_in_ports, midi_out_ports, midi_other_ports;
  //! CV inputs (and audio ports with no direction); CV outputs.
  ossia::small_vector<int, 2> cv_ports, cv_out_ports;
  ossia::small_vector<int, 2> atom_in_ports, atom_out_ports;
  //! Atom ports, MIDI or not, that are neither an input nor an output.
  ossia::small_vector<int, 2> atom_other_ports;

  ossia::small_vector<int, 2> time_Position_ports{};

  //! The parameters the plug-in takes in patch:Set messages, in the order of
  //! their URIs, and the input port these go to. None without such a port.
  std::vector<PatchParameter> patch_parameters;
  int patch_port{-1};
  //! Those it only tells: patch:readable and not patch:writable, in the order
  //! of their URIs. None without an atom output.
  std::vector<PatchParameter> patch_reports;

  //! Bytes to allocate for the buffer of atom port `port_index`: at least
  //! what the plug-in asks for with rsz:minimumSize.
  uint32_t atomBufferSize(int port_index) const noexcept
  {
    constexpr uint32_t default_size = 2048;
    if(port_index >= 0 && std::size_t(port_index) < atom_minimum_sizes.size())
      return std::max(default_size, atom_minimum_sizes[port_index]);
    return default_size;
  }

  //! lv2:minimum, lv2:maximum and lv2:default of each port, by port index.
  //! What the plug-in leaves out is filled in: minimum 0, maximum one more
  //! than the minimum (or twice the default above it), default the minimum.
  void portRanges(
      ossia::float_vector& min, ossia::float_vector& max,
      ossia::float_vector& init) const;

  //! lv2:sampleRate: the bounds of the port are fractions of the sample rate.
  //! score keeps its value so, the plug-in gets it times the sample rate.
  bool isSampleRatePort(int port_index) const;

  bool hasProperty(int port_index, const Lilv::Node& property) const;

  //! What to write after a value in the units:unit of a port, of a parameter:
  //! " dB", "%"
  QString portUnitSuffix(int port_index) const;
  QString parameterUnitSuffix(const PatchParameter& p) const;

  //! rsz:minimumSize of each port, by port index; 0 when not given.
  std::vector<uint32_t> atom_minimum_sizes;

private:
  void readPatchParameters();
  std::optional<PatchParameter> readPatchParameter(const LilvNode* node) const;
};

struct Message
{
  uint32_t index;
  uint32_t protocol;
  ossia::small_vector<uint8_t, 32> body;
};

SCORE_PLUGIN_LV2_TEST_EXPORT QString get_lv2_plugin_name(const Lilv::Plugin& node);
}

#if defined(__clang__) && defined(__has_warning)
#pragma clang diagnostic pop
#endif
