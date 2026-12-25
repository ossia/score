/* Minimal LV2 gain plug-in used by the LV2 loading/processing tests.
 *
 * Ports:
 *   0  audio  in   "in"
 *   1  audio  out  "out"
 *   2  control in  "gain"   [0, 4] default 1
 *   3  control out "level"  peak absolute value of the last block
 *   4  control in  "mode"   integer [0, 3] default 0 (ignored by run)
 *   5  control in  "bypass" toggled default 0        (ignored by run)
 */
#include <lv2/lv2plug.in/ns/ext/atom/util.h>
#include <lv2/lv2plug.in/ns/ext/midi/midi.h>
#include <lv2/lv2plug.in/ns/ext/patch/patch.h>
#include <lv2/lv2plug.in/ns/ext/state/state.h>
#include <lv2/lv2plug.in/ns/ext/time/time.h>
#include <lv2/lv2plug.in/ns/ext/urid/urid.h>
#include <lv2/lv2plug.in/ns/ext/worker/worker.h>
#include <lv2/lv2plug.in/ns/lv2core/lv2.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sched.h>
#include <unistd.h>
#endif

#define SCORE_TEST_GAIN_URI "urn:score:test:gain"

typedef struct
{
  const float* in;
  float* out;
  const float* gain;
  float* level;
} test_gain;

static LV2_Handle
instantiate(
    const LV2_Descriptor* descriptor, double rate, const char* bundle_path,
    const LV2_Feature* const* features)
{
  (void)descriptor;
  (void)rate;
  (void)bundle_path;
  (void)features;
  return calloc(1, sizeof(test_gain));
}

static void connect_port(LV2_Handle instance, uint32_t port, void* data)
{
  test_gain* self = (test_gain*)instance;
  switch(port)
  {
    case 0:
      self->in = (const float*)data;
      break;
    case 1:
      self->out = (float*)data;
      break;
    case 2:
      self->gain = (const float*)data;
      break;
    case 3:
      self->level = (float*)data;
      break;
  }
}

static void run(LV2_Handle instance, uint32_t n_samples)
{
  test_gain* self = (test_gain*)instance;
  const float gain = self->gain ? *self->gain : 1.f;
  float peak = 0.f;

  if(self->in && self->out)
  {
    for(uint32_t i = 0; i < n_samples; i++)
    {
      const float v = self->in[i] * gain;
      self->out[i] = v;
      const float a = fabsf(v);
      if(a > peak)
        peak = a;
    }
  }

  if(self->level)
    *self->level = peak;
}

static void cleanup(LV2_Handle instance)
{
  free(instance);
}

static const LV2_Descriptor descriptor
    = {SCORE_TEST_GAIN_URI, instantiate, connect_port, NULL, run, NULL,
       cleanup,             NULL};

/* Same doap:name as urn:score:test:gain — regression fixture for
 * descriptor-pinned lookup vs. display-name collisions. */
static const LV2_Descriptor descriptor2
    = {SCORE_TEST_GAIN_URI "2", instantiate, connect_port, NULL, run, NULL,
       cleanup,                  NULL};

/* urn:score:test:notify: answers the first event of each block on its atom
 * input with one NOTIFY_SIZE-byte event on its atom output, as a plug-in
 * sends its whole state to a UI that just opened. Both ports
 * ask for rsz:minimumSize 65536; an answer that does not fit the output
 * buffer is dropped, as an LV2 atom forge drops what overflows.
 *
 * Ports:
 *   0  atom in  "control"  atom:Sequence, supports midi:MidiEvent
 *   1  atom out "notify"   atom:Sequence, supports midi:MidiEvent
 */
#define NOTIFY_SIZE 10000

typedef struct
{
  const LV2_Atom_Sequence* in;
  LV2_Atom_Sequence* out;
} test_notify;

static LV2_Handle instantiate_notify(
    const LV2_Descriptor* descriptor, double rate, const char* bundle_path,
    const LV2_Feature* const* features)
{
  (void)descriptor;
  (void)rate;
  (void)bundle_path;
  (void)features;
  return calloc(1, sizeof(test_notify));
}

static void connect_port_notify(LV2_Handle instance, uint32_t port, void* data)
{
  test_notify* self = (test_notify*)instance;
  if(port == 0)
    self->in = (const LV2_Atom_Sequence*)data;
  else if(port == 1)
    self->out = (LV2_Atom_Sequence*)data;
}

static void run_notify(LV2_Handle instance, uint32_t n_samples)
{
  (void)n_samples;
  test_notify* self = (test_notify*)instance;
  if(!self->in || !self->out)
    return;

  const uint32_t capacity = self->out->atom.size;
  self->out->atom.type = self->in->atom.type; /* atom:Sequence */
  self->out->atom.size = sizeof(LV2_Atom_Sequence_Body);
  self->out->body.unit = 0;
  self->out->body.pad = 0;

  LV2_ATOM_SEQUENCE_FOREACH(self->in, ev)
  {
    const uint32_t needed = sizeof(LV2_Atom_Sequence_Body) + sizeof(LV2_Atom_Event)
                            + lv2_atom_pad_size(NOTIFY_SIZE);
    if(needed > capacity)
      break;
    LV2_Atom_Event* out = lv2_atom_sequence_end(&self->out->body, self->out->atom.size);
    out->time.frames = 0;
    out->body.type = ev->body.type;
    out->body.size = NOTIFY_SIZE;
    memset(out + 1, 0x5a, NOTIFY_SIZE);
    self->out->atom.size += sizeof(LV2_Atom_Event) + lv2_atom_pad_size(NOTIFY_SIZE);
    break;
  }
}

static const LV2_Descriptor descriptor_notify
    = {"urn:score:test:notify", instantiate_notify, connect_port_notify, NULL,
       run_notify,              NULL,               cleanup,             NULL};

/* urn:score:test:atom-notify: the same, on atom ports that support no MIDI,
 * as B.Choppr's: a UI sends its messages there and reads the answers.
 *
 * Ports:
 *   0  atom in  "control"  atom:Sequence
 *   1  atom out "notify"   atom:Sequence
 */
static const LV2_Descriptor descriptor_atom_notify
    = {"urn:score:test:atom-notify", instantiate_notify, connect_port_notify, NULL,
       run_notify,                   NULL,               cleanup,             NULL};

/* urn:score:test:transport: reads time:Position objects, as a sequencer
 * following the host transport does (starting on a change of time:speed
 * from 0).
 *
 * Ports:
 *   0  atom in     "control"  atom:Sequence, supports time:Position
 *   1  control out "speed"    the last time:speed received
 *   2  control out "starts"   how many times the speed went from 0 to non-0
 *   3  control out "frame"    the last time:frame received
 *   4  control out "beat"     the last time:beat received
 */
typedef struct
{
  const LV2_Atom_Sequence* in;
  float* speed_out;
  float* starts_out;
  float* frame_out;
  float* beat_out;
  LV2_URID object, position, speed_key, frame_key, beat_key;
  float speed;
  float starts;
  float frame;
  float beat;
} test_transport;

static LV2_Handle instantiate_transport(
    const LV2_Descriptor* descriptor, double rate, const char* bundle_path,
    const LV2_Feature* const* features)
{
  (void)descriptor;
  (void)rate;
  (void)bundle_path;
  LV2_URID_Map* map = NULL;
  for(int i = 0; features && features[i]; i++)
    if(!strcmp(features[i]->URI, LV2_URID__map))
      map = (LV2_URID_Map*)features[i]->data;
  if(!map)
    return NULL;
  test_transport* self = (test_transport*)calloc(1, sizeof(test_transport));
  self->object = map->map(map->handle, LV2_ATOM__Object);
  self->position = map->map(map->handle, LV2_TIME__Position);
  self->speed_key = map->map(map->handle, LV2_TIME__speed);
  self->frame_key = map->map(map->handle, LV2_TIME__frame);
  self->beat_key = map->map(map->handle, LV2_TIME__beat);
  return self;
}

static void connect_port_transport(LV2_Handle instance, uint32_t port, void* data)
{
  test_transport* self = (test_transport*)instance;
  if(port == 0)
    self->in = (const LV2_Atom_Sequence*)data;
  else if(port == 1)
    self->speed_out = (float*)data;
  else if(port == 2)
    self->starts_out = (float*)data;
  else if(port == 3)
    self->frame_out = (float*)data;
  else if(port == 4)
    self->beat_out = (float*)data;
}

static void run_transport(LV2_Handle instance, uint32_t n_samples)
{
  (void)n_samples;
  test_transport* self = (test_transport*)instance;
  if(self->in)
  {
    LV2_ATOM_SEQUENCE_FOREACH(self->in, ev)
    {
      if(ev->body.type != self->object)
        continue;
      const LV2_Atom_Object* obj = (const LV2_Atom_Object*)&ev->body;
      if(obj->body.otype != self->position)
        continue;
      const LV2_Atom* speed = NULL;
      const LV2_Atom* frame = NULL;
      const LV2_Atom* beat = NULL;
      lv2_atom_object_get(
          obj, self->speed_key, &speed, self->frame_key, &frame, self->beat_key, &beat,
          0);
      if(frame && frame->size == sizeof(int64_t))
        self->frame = (float)((const LV2_Atom_Long*)frame)->body;
      if(beat && beat->size == sizeof(double))
        self->beat = (float)((const LV2_Atom_Double*)beat)->body;
      if(!speed || speed->size != sizeof(float))
        continue;
      const float s = ((const LV2_Atom_Float*)speed)->body;
      if(self->speed == 0.f && s != 0.f)
        self->starts += 1.f;
      self->speed = s;
    }
  }
  if(self->speed_out)
    *self->speed_out = self->speed;
  if(self->starts_out)
    *self->starts_out = self->starts;
  if(self->frame_out)
    *self->frame_out = self->frame;
  if(self->beat_out)
    *self->beat_out = self->beat;
}

/* activate() leaves the transport state alone, so the instance keeps it
 * from one play to the next. */
static void activate_transport(LV2_Handle instance)
{
  (void)instance;
}

static const LV2_Descriptor descriptor_transport
    = {"urn:score:test:transport", instantiate_transport, connect_port_transport,
       activate_transport,         run_transport,          NULL,
       cleanup,                    NULL};

/* urn:score:test:counter: no activate(); counts its runs since it was
 * instantiated, as a generator keeps its position.
 *
 * Ports:
 *   0  control out "runs"
 */
typedef struct
{
  float* out;
  float runs;
} test_counter;

static LV2_Handle instantiate_counter(
    const LV2_Descriptor* descriptor, double rate, const char* bundle_path,
    const LV2_Feature* const* features)
{
  (void)descriptor;
  (void)rate;
  (void)bundle_path;
  (void)features;
  return calloc(1, sizeof(test_counter));
}

static void connect_port_counter(LV2_Handle instance, uint32_t port, void* data)
{
  if(port == 0)
    ((test_counter*)instance)->out = (float*)data;
}

static void run_counter(LV2_Handle instance, uint32_t n_samples)
{
  (void)n_samples;
  test_counter* self = (test_counter*)instance;
  self->runs += 1.f;
  if(self->out)
    *self->out = self->runs;
}

static const LV2_Descriptor descriptor_counter
    = {"urn:score:test:counter", instantiate_counter, connect_port_counter, NULL,
       run_counter,              NULL,                cleanup,              NULL};

/* urn:score:test:envelope
 *   0  CV in "gate"
 *   1  control in "time" (minimum only)
 *   2  CV out "out" = gate + time
 *   3  control in "level"
 */
typedef struct
{
  const float* gate;
  const float* time;
  float* out;
} test_envelope;

static LV2_Handle instantiate_envelope(
    const LV2_Descriptor* descriptor, double rate, const char* bundle_path,
    const LV2_Feature* const* features)
{
  (void)descriptor;
  (void)rate;
  (void)bundle_path;
  (void)features;
  return calloc(1, sizeof(test_envelope));
}

static void connect_port_envelope(LV2_Handle instance, uint32_t port, void* data)
{
  test_envelope* self = (test_envelope*)instance;
  switch(port)
  {
    case 0:
      self->gate = (const float*)data;
      break;
    case 1:
      self->time = (const float*)data;
      break;
    case 2:
      self->out = (float*)data;
      break;
    default:
      break;
  }
}

static void run_envelope(LV2_Handle instance, uint32_t n_samples)
{
  test_envelope* self = (test_envelope*)instance;
  for(uint32_t i = 0; i < n_samples; i++)
    self->out[i] = self->gate[i] + *self->time;
}

static const LV2_Descriptor descriptor_envelope
    = {"urn:score:test:envelope", instantiate_envelope, connect_port_envelope, NULL,
       run_envelope,              NULL,                 cleanup,               NULL};

/* urn:score:test:rate
 *   0  control in "rate" (lv2:sampleRate)
 *   1  control in "gain"
 *   2  audio out "out" = rate
 *   3  control out "rate_echo" (lv2:sampleRate) = rate
 *   4  control out "gain_echo" = gain
 */
typedef struct
{
  const float* rate;
  const float* gain;
  float* out;
  float* rate_echo;
  float* gain_echo;
} test_rate;

static LV2_Handle instantiate_rate(
    const LV2_Descriptor* descriptor, double rate, const char* bundle_path,
    const LV2_Feature* const* features)
{
  (void)descriptor;
  (void)rate;
  (void)bundle_path;
  (void)features;
  return calloc(1, sizeof(test_rate));
}

static void connect_port_rate(LV2_Handle instance, uint32_t port, void* data)
{
  test_rate* self = (test_rate*)instance;
  switch(port)
  {
    case 0:
      self->rate = (const float*)data;
      break;
    case 1:
      self->gain = (const float*)data;
      break;
    case 2:
      self->out = (float*)data;
      break;
    case 3:
      self->rate_echo = (float*)data;
      break;
    case 4:
      self->gain_echo = (float*)data;
      break;
    default:
      break;
  }
}

static void run_rate(LV2_Handle instance, uint32_t n_samples)
{
  test_rate* self = (test_rate*)instance;
  for(uint32_t i = 0; i < n_samples; i++)
    self->out[i] = *self->rate;
  *self->rate_echo = *self->rate;
  *self->gain_echo = *self->gain;
}

static const LV2_Descriptor descriptor_rate
    = {"urn:score:test:rate", instantiate_rate, connect_port_rate, NULL,
       run_rate,              NULL,             cleanup,           NULL};

/* urn:score:test:thru
 *   0  atom in "in" (MIDI, time:Position)
 *   1  atom out "out" (MIDI, time:Position): every event of "in"
 *   2  control out "shortest": the fewest frames of a run so far
 *   3  control out "sequence": 1 when "in" is an atom:Sequence, as plug-ins
 *      checking the type of their input (JUCE's) require
 * Connecting any port writes "shortest" where it is connected so far, as
 * Rubber Band updates its latency: score_test_thru_first_write() says where
 * the first of those went since score_test_thru_forget().
 */
static const void* thru_first_write;
LV2_SYMBOL_EXPORT const void* score_test_thru_first_write(void)
{
  return thru_first_write;
}
LV2_SYMBOL_EXPORT void score_test_thru_forget(void)
{
  thru_first_write = NULL;
}

typedef struct
{
  const LV2_Atom_Sequence* in;
  LV2_Atom_Sequence* out;
  float* shortest;
  float* sequence;
  uint32_t min_frames;
  LV2_URID atom_Sequence;
} test_thru;

static LV2_Handle instantiate_thru(
    const LV2_Descriptor* descriptor, double rate, const char* bundle_path,
    const LV2_Feature* const* features)
{
  (void)descriptor;
  (void)rate;
  (void)bundle_path;
  test_thru* self = (test_thru*)calloc(1, sizeof(test_thru));
  if(!self)
    return NULL;
  self->min_frames = UINT32_MAX;
  for(int i = 0; features && features[i]; i++)
    if(!strcmp(features[i]->URI, LV2_URID__map))
    {
      LV2_URID_Map* map = (LV2_URID_Map*)features[i]->data;
      self->atom_Sequence = map->map(map->handle, LV2_ATOM__Sequence);
    }
  return self;
}

static void connect_port_thru(LV2_Handle instance, uint32_t port, void* data)
{
  test_thru* self = (test_thru*)instance;
  if(self->shortest)
  {
    *self->shortest = (float)self->min_frames;
    if(!thru_first_write)
      thru_first_write = self->shortest;
  }
  switch(port)
  {
    case 0:
      self->in = (const LV2_Atom_Sequence*)data;
      break;
    case 1:
      self->out = (LV2_Atom_Sequence*)data;
      break;
    case 2:
      self->shortest = (float*)data;
      break;
    case 3:
      self->sequence = (float*)data;
      break;
    default:
      break;
  }
}

// Present so that the instance lives from one play to the next
static void activate_thru(LV2_Handle instance)
{
  (void)instance;
}

static void run_thru(LV2_Handle instance, uint32_t n_samples)
{
  test_thru* self = (test_thru*)instance;
  if(n_samples < self->min_frames)
    self->min_frames = n_samples;
  *self->shortest = (float)self->min_frames;
  *self->sequence = self->in->atom.type == self->atom_Sequence ? 1.f : 0.f;

  const uint32_t capacity = self->out->atom.size;
  const LV2_URID type = self->in->atom.type;
  lv2_atom_sequence_clear(self->out);
  self->out->atom.type = type;
  LV2_ATOM_SEQUENCE_FOREACH(self->in, ev)
  {
    lv2_atom_sequence_append_event(self->out, capacity, ev);
  }
}

static const LV2_Descriptor descriptor_thru
    = {"urn:score:test:thru", instantiate_thru, connect_port_thru, activate_thru,
       run_thru,              NULL,             cleanup,           NULL};

/* urn:score:test:handover
 *   0  control out "active": 1 between activate() and deactivate()
 *   1  atom port "side" (MIDI), neither an input nor an output
 *   2  atom port "aux", neither an input nor an output
 * score_test_handover_connected(p) says where port p was last connected,
 * score_test_handover_ran_with(p) where it pointed in the last run.
 */
static const void* handover_connected[3];
static const void* handover_ran_with[3];
LV2_SYMBOL_EXPORT const void* score_test_handover_connected(uint32_t port)
{
  return port < 3 ? handover_connected[port] : NULL;
}
LV2_SYMBOL_EXPORT const void* score_test_handover_ran_with(uint32_t port)
{
  return port < 3 ? handover_ran_with[port] : NULL;
}

typedef struct
{
  void* ports[3];
  float active;
} test_handover;

static LV2_Handle instantiate_handover(
    const LV2_Descriptor* descriptor, double rate, const char* bundle_path,
    const LV2_Feature* const* features)
{
  (void)descriptor;
  (void)rate;
  (void)bundle_path;
  (void)features;
  return calloc(1, sizeof(test_handover));
}

static void connect_port_handover(LV2_Handle instance, uint32_t port, void* data)
{
  test_handover* self = (test_handover*)instance;
  if(port < 3)
  {
    self->ports[port] = data;
    handover_connected[port] = data;
  }
}

static void activate_handover(LV2_Handle instance)
{
  ((test_handover*)instance)->active = 1.f;
}

static void deactivate_handover(LV2_Handle instance)
{
  ((test_handover*)instance)->active = 0.f;
}

static void run_handover(LV2_Handle instance, uint32_t n_samples)
{
  (void)n_samples;
  test_handover* self = (test_handover*)instance;
  for(int p = 0; p < 3; p++)
    handover_ran_with[p] = self->ports[p];
  if(self->ports[0])
    *(float*)self->ports[0] = self->active;
}

static const LV2_Descriptor descriptor_handover
    = {"urn:score:test:handover", instantiate_handover, connect_port_handover,
       activate_handover,         run_handover,         deactivate_handover,
       cleanup,                   NULL};

/* urn:score:test:mute
 *   0  audio in   "in"
 *   1  audio out  "out": the input
 *   2  atom out   "midi_out" (MIDI): never written, as some plug-ins leave an
 *      output they have nothing to say on
 */
typedef struct
{
  const float* in;
  float* out;
} test_mute;

static LV2_Handle instantiate_mute(
    const LV2_Descriptor* descriptor, double rate, const char* bundle_path,
    const LV2_Feature* const* features)
{
  (void)descriptor;
  (void)rate;
  (void)bundle_path;
  (void)features;
  return calloc(1, sizeof(test_mute));
}

static void connect_port_mute(LV2_Handle instance, uint32_t port, void* data)
{
  test_mute* self = (test_mute*)instance;
  if(port == 0)
    self->in = (const float*)data;
  else if(port == 1)
    self->out = (float*)data;
}

static void run_mute(LV2_Handle instance, uint32_t n_samples)
{
  test_mute* self = (test_mute*)instance;
  if(self->in && self->out)
    memmove(self->out, self->in, n_samples * sizeof(float));
}

static const LV2_Descriptor descriptor_mute
    = {"urn:score:test:mute", instantiate_mute, connect_port_mute, NULL,
       run_mute,              NULL,             cleanup,           NULL};

/* urn:score:test:worker
 *   0  audio in   "in"
 *   1  audio out  "out": the input
 * Its first run schedules one work, which takes 300 ms, as loading a file
 * does. score_test_worker_done() counts the works that ran,
 * score_test_worker_responses() the answers that reached the plug-in,
 * score_test_worker_after_cleanup() the works that ran on an instance
 * already cleaned up: its memory is kept, marked, so that they can be told.
 * score_test_worker_concurrent() counts the works that began while another
 * one ran.
 */
#define SCORE_TEST_WORKER_ALIVE 0x600dU
#define SCORE_TEST_WORKER_DEAD 0xdeadU
static volatile int worker_done;
static volatile int worker_responses;
static volatile int worker_after_cleanup;
static int worker_running;
static volatile int worker_concurrent;
LV2_SYMBOL_EXPORT int score_test_worker_concurrent(void)
{
  return worker_concurrent;
}
LV2_SYMBOL_EXPORT int score_test_worker_done(void)
{
  return worker_done;
}
LV2_SYMBOL_EXPORT int score_test_worker_responses(void)
{
  return worker_responses;
}
LV2_SYMBOL_EXPORT int score_test_worker_after_cleanup(void)
{
  return worker_after_cleanup;
}

typedef struct
{
  unsigned magic;
  const float* in;
  float* out;
  LV2_Worker_Schedule* schedule;
  int scheduled;
} test_worker;

static LV2_Handle instantiate_worker(
    const LV2_Descriptor* descriptor, double rate, const char* bundle_path,
    const LV2_Feature* const* features)
{
  (void)descriptor;
  (void)rate;
  (void)bundle_path;
  test_worker* self = (test_worker*)calloc(1, sizeof(test_worker));
  if(!self)
    return NULL;
  self->magic = SCORE_TEST_WORKER_ALIVE;
  for(int i = 0; features && features[i]; i++)
    if(!strcmp(features[i]->URI, LV2_WORKER__schedule))
      self->schedule = (LV2_Worker_Schedule*)features[i]->data;
  return self;
}

static void connect_port_worker(LV2_Handle instance, uint32_t port, void* data)
{
  test_worker* self = (test_worker*)instance;
  if(port == 0)
    self->in = (const float*)data;
  else if(port == 1)
    self->out = (float*)data;
}

static void run_worker(LV2_Handle instance, uint32_t n_samples)
{
  test_worker* self = (test_worker*)instance;
  if(self->in && self->out)
    memmove(self->out, self->in, n_samples * sizeof(float));
  if(!self->scheduled && self->schedule)
  {
    static const char job[4] = "job";
    if(self->schedule->schedule_work(self->schedule->handle, sizeof(job), job)
       == LV2_WORKER_SUCCESS)
      self->scheduled = 1;
  }
}

static LV2_Worker_Status work_worker(
    LV2_Handle instance, LV2_Worker_Respond_Function respond,
    LV2_Worker_Respond_Handle handle, uint32_t size, const void* data)
{
  (void)size;
  (void)data;
  test_worker* self = (test_worker*)instance;
  if(__atomic_add_fetch(&worker_running, 1, __ATOMIC_SEQ_CST) > 1)
    worker_concurrent++;
#ifdef _WIN32
  Sleep(300);
#else
  usleep(300000);
#endif
  __atomic_sub_fetch(&worker_running, 1, __ATOMIC_SEQ_CST);
  if(self->magic != SCORE_TEST_WORKER_ALIVE)
  {
    worker_after_cleanup++;
    return LV2_WORKER_ERR_UNKNOWN;
  }
  worker_done++;
  static const char answer[5] = "done";
  return respond(handle, sizeof(answer), answer);
}

static LV2_Worker_Status
work_response_worker(LV2_Handle instance, uint32_t size, const void* body)
{
  (void)instance;
  (void)size;
  (void)body;
  worker_responses++;
  return LV2_WORKER_SUCCESS;
}

static const LV2_Worker_Interface worker_interface
    = {work_worker, work_response_worker, NULL};

static const void* extension_data_worker(const char* uri)
{
  return !strcmp(uri, LV2_WORKER__interface) ? &worker_interface : NULL;
}

static void cleanup_worker(LV2_Handle instance)
{
  // Not freed: a work still running on it must find it marked
  ((test_worker*)instance)->magic = SCORE_TEST_WORKER_DEAD;
}

static const LV2_Descriptor descriptor_worker
    = {"urn:score:test:worker", instantiate_worker,    connect_port_worker, NULL,
       run_worker,              NULL,                  cleanup_worker,      extension_data_worker};

/* urn:score:test:x11ui: a control the plug-in does nothing with, which its
 * X11 UI (score_test_x11ui.c) reads.
 *
 * Ports:
 *   0  control in  "size"  [0, 1] default 0
 */
static LV2_Handle instantiate_x11ui(
    const LV2_Descriptor* descriptor, double rate, const char* bundle_path,
    const LV2_Feature* const* features)
{
  (void)descriptor;
  (void)rate;
  (void)bundle_path;
  (void)features;
  return calloc(1, 1);
}

static void connect_port_x11ui(LV2_Handle instance, uint32_t port, void* data)
{
  (void)instance;
  (void)port;
  (void)data;
}

static void run_x11ui(LV2_Handle instance, uint32_t n_samples)
{
  (void)instance;
  (void)n_samples;
}

static const LV2_Descriptor descriptor_x11ui
    = {"urn:score:test:x11ui", instantiate_x11ui, connect_port_x11ui, NULL,
       run_x11ui,              NULL,              cleanup,            NULL};

/* urn:score:test:worker-echo: copies its input; each run schedules a work
 * that carries the instance, whose answer carries it back, as does the work
 * that answer schedules in its turn from work_response().
 *
 * Ports:
 *   0  audio  in   "in"
 *   1  audio  out  "out"
 *
 * The counters are shared by all instances; "misrouted" counts the works and
 * answers that reached an instance other than the one they carry;
 * "overlapped" counts the calls to activate() and deactivate() made while a
 * work ran, which the LV2 threading rules forbid. score_test_echo_hold(1)
 * makes each work wait, from its start, until score_test_echo_hold(0);
 * score_test_echo_running() gives the works running.
 */
typedef struct
{
  const void* self;
  int from_response;
} echo_packet;

static int echo_scheduled;
static int echo_schedule_unknown;
static int echo_schedule_no_space;
static int echo_works;
static int echo_misrouted;
static int echo_responses;
static int echo_response_scheduled;
static int echo_response_schedule_failed;
static int echo_overlapped;
static int echo_running;
static int echo_held;

#define ECHO_COUNTER(name)                                \
  LV2_SYMBOL_EXPORT int score_test_echo_##name(void)      \
  {                                                       \
    return __atomic_load_n(&echo_##name, __ATOMIC_SEQ_CST); \
  }
ECHO_COUNTER(scheduled)
ECHO_COUNTER(schedule_unknown)
ECHO_COUNTER(schedule_no_space)
ECHO_COUNTER(works)
ECHO_COUNTER(misrouted)
ECHO_COUNTER(responses)
ECHO_COUNTER(response_scheduled)
ECHO_COUNTER(response_schedule_failed)
ECHO_COUNTER(overlapped)
ECHO_COUNTER(running)
#undef ECHO_COUNTER

LV2_SYMBOL_EXPORT void score_test_echo_hold(int held)
{
  __atomic_store_n(&echo_held, held, __ATOMIC_SEQ_CST);
}

LV2_SYMBOL_EXPORT void score_test_echo_reset(void)
{
  int* all[] = {&echo_scheduled, &echo_schedule_unknown, &echo_schedule_no_space,
                &echo_works,     &echo_misrouted,        &echo_responses,
                &echo_response_scheduled, &echo_response_schedule_failed,
                &echo_overlapped};
  for(unsigned i = 0; i < sizeof(all) / sizeof(all[0]); i++)
    __atomic_store_n(all[i], 0, __ATOMIC_SEQ_CST);
}

typedef struct
{
  const float* in;
  float* out;
  LV2_Worker_Schedule* schedule;
} test_echo;

static LV2_Handle instantiate_echo(
    const LV2_Descriptor* descriptor, double rate, const char* bundle_path,
    const LV2_Feature* const* features)
{
  (void)descriptor;
  (void)rate;
  (void)bundle_path;
  test_echo* self = (test_echo*)calloc(1, sizeof(test_echo));
  if(!self)
    return NULL;
  for(int i = 0; features && features[i]; i++)
    if(!strcmp(features[i]->URI, LV2_WORKER__schedule))
      self->schedule = (LV2_Worker_Schedule*)features[i]->data;
  return self;
}

static void connect_port_echo(LV2_Handle instance, uint32_t port, void* data)
{
  test_echo* self = (test_echo*)instance;
  if(port == 0)
    self->in = (const float*)data;
  else if(port == 1)
    self->out = (float*)data;
}

static void run_echo(LV2_Handle instance, uint32_t n_samples)
{
  test_echo* self = (test_echo*)instance;
  if(self->in && self->out)
    memmove(self->out, self->in, n_samples * sizeof(float));
  if(!self->schedule)
    return;
  echo_packet p = {self, 0};
  switch(self->schedule->schedule_work(self->schedule->handle, sizeof(p), &p))
  {
    case LV2_WORKER_SUCCESS:
      __atomic_add_fetch(&echo_scheduled, 1, __ATOMIC_SEQ_CST);
      break;
    case LV2_WORKER_ERR_NO_SPACE:
      __atomic_add_fetch(&echo_schedule_no_space, 1, __ATOMIC_SEQ_CST);
      break;
    default:
      __atomic_add_fetch(&echo_schedule_unknown, 1, __ATOMIC_SEQ_CST);
      break;
  }
}

static LV2_Worker_Status work_echo(
    LV2_Handle instance, LV2_Worker_Respond_Function respond,
    LV2_Worker_Respond_Handle handle, uint32_t size, const void* data)
{
  __atomic_add_fetch(&echo_running, 1, __ATOMIC_SEQ_CST);
  while(__atomic_load_n(&echo_held, __ATOMIC_SEQ_CST))
#ifdef _WIN32
    Sleep(0);
#else
    sched_yield();
#endif
  __atomic_add_fetch(&echo_works, 1, __ATOMIC_SEQ_CST);
  echo_packet p;
  LV2_Worker_Status st = LV2_WORKER_ERR_UNKNOWN;
  if(size != sizeof(p))
  {
    __atomic_add_fetch(&echo_misrouted, 1, __ATOMIC_SEQ_CST);
  }
  else
  {
    memcpy(&p, data, sizeof(p));
    if(p.self != instance)
      __atomic_add_fetch(&echo_misrouted, 1, __ATOMIC_SEQ_CST);
    st = respond(handle, sizeof(p), &p);
  }
  __atomic_sub_fetch(&echo_running, 1, __ATOMIC_SEQ_CST);
  return st;
}

static void instantiation_echo(LV2_Handle instance)
{
  (void)instance;
  if(__atomic_load_n(&echo_running, __ATOMIC_SEQ_CST) > 0)
    __atomic_add_fetch(&echo_overlapped, 1, __ATOMIC_SEQ_CST);
}

static LV2_Worker_Status
work_response_echo(LV2_Handle instance, uint32_t size, const void* body)
{
  test_echo* self = (test_echo*)instance;
  __atomic_add_fetch(&echo_responses, 1, __ATOMIC_SEQ_CST);
  echo_packet p;
  if(size != sizeof(p))
  {
    __atomic_add_fetch(&echo_misrouted, 1, __ATOMIC_SEQ_CST);
    return LV2_WORKER_ERR_UNKNOWN;
  }
  memcpy(&p, body, sizeof(p));
  if(p.self != instance)
    __atomic_add_fetch(&echo_misrouted, 1, __ATOMIC_SEQ_CST);
  if(!p.from_response && self->schedule)
  {
    p.from_response = 1;
    if(self->schedule->schedule_work(self->schedule->handle, sizeof(p), &p)
       == LV2_WORKER_SUCCESS)
      __atomic_add_fetch(&echo_response_scheduled, 1, __ATOMIC_SEQ_CST);
    else
      __atomic_add_fetch(&echo_response_schedule_failed, 1, __ATOMIC_SEQ_CST);
  }
  return LV2_WORKER_SUCCESS;
}

static const LV2_Worker_Interface echo_interface
    = {work_echo, work_response_echo, NULL};

static const void* extension_data_echo(const char* uri)
{
  return !strcmp(uri, LV2_WORKER__interface) ? &echo_interface : NULL;
}

static const LV2_Descriptor descriptor_echo
    = {"urn:score:test:worker-echo", instantiate_echo,   connect_port_echo,
       instantiation_echo,           run_echo,           instantiation_echo,
       cleanup,                      extension_data_echo};

/* urn:score:test:mono-notify: a mono effect, run as one instance per channel,
 * whose UI talks to it on a MIDI input and on an atom input that is not
 * MIDI. It answers the first event of each block, on either input, with one
 * NOTIFY_SIZE-byte event on its output, and counts what it is given.
 *
 * Ports:
 *   0  audio in   "in"
 *   1  audio out  "out"      a copy of "in"
 *   2  atom in    "control"  atom:Sequence, supports midi:MidiEvent
 *   3  atom in    "atoms"    atom:Sequence
 *   4  atom out   "notify"   atom:Sequence
 *   5  control out "notes_off"  CC 120 and 123 received on "control", in all
 *   6  control out "received"   events received on "atoms", in all
 */
typedef struct
{
  const float* in;
  float* out;
  const LV2_Atom_Sequence* control;
  const LV2_Atom_Sequence* atoms;
  LV2_Atom_Sequence* notify;
  float* notes_off;
  float* received;
  LV2_URID midi_event;
  float notes_off_count;
  float received_count;
} test_mono_notify;

static LV2_Handle instantiate_mono_notify(
    const LV2_Descriptor* descriptor, double rate, const char* bundle_path,
    const LV2_Feature* const* features)
{
  (void)descriptor;
  (void)rate;
  (void)bundle_path;
  test_mono_notify* self = (test_mono_notify*)calloc(1, sizeof(test_mono_notify));
  for(int i = 0; features && features[i]; i++)
    if(!strcmp(features[i]->URI, LV2_URID__map))
    {
      LV2_URID_Map* map = (LV2_URID_Map*)features[i]->data;
      self->midi_event = map->map(map->handle, LV2_MIDI__MidiEvent);
    }
  return self;
}

static void connect_port_mono_notify(LV2_Handle instance, uint32_t port, void* data)
{
  test_mono_notify* self = (test_mono_notify*)instance;
  switch(port)
  {
    case 0: self->in = (const float*)data; break;
    case 1: self->out = (float*)data; break;
    case 2: self->control = (const LV2_Atom_Sequence*)data; break;
    case 3: self->atoms = (const LV2_Atom_Sequence*)data; break;
    case 4: self->notify = (LV2_Atom_Sequence*)data; break;
    case 5: self->notes_off = (float*)data; break;
    case 6: self->received = (float*)data; break;
    default: break;
  }
}

static void run_mono_notify(LV2_Handle instance, uint32_t n_samples)
{
  test_mono_notify* self = (test_mono_notify*)instance;
  if(!self->in || !self->out || !self->control || !self->atoms || !self->notify)
    return;
  memcpy(self->out, self->in, n_samples * sizeof(float));

  int answer = 0;
  LV2_ATOM_SEQUENCE_FOREACH(self->control, ev)
  {
    answer = 1;
    const uint8_t* msg = (const uint8_t*)(ev + 1);
    if(ev->body.type == self->midi_event && ev->body.size == 3
       && (msg[0] & 0xF0) == 0xB0 && (msg[1] == 120 || msg[1] == 123))
      self->notes_off_count += 1.f;
  }
  LV2_ATOM_SEQUENCE_FOREACH(self->atoms, ev)
  {
    answer = 1;
    self->received_count += 1.f;
  }
  if(self->notes_off)
    *self->notes_off = self->notes_off_count;
  if(self->received)
    *self->received = self->received_count;

  const uint32_t capacity = self->notify->atom.size;
  self->notify->atom.type = self->atoms->atom.type; /* atom:Sequence */
  self->notify->atom.size = sizeof(LV2_Atom_Sequence_Body);
  self->notify->body.unit = 0;
  self->notify->body.pad = 0;
  const uint32_t needed = sizeof(LV2_Atom_Sequence_Body) + sizeof(LV2_Atom_Event)
                          + lv2_atom_pad_size(NOTIFY_SIZE);
  if(!answer || needed > capacity)
    return;
  LV2_Atom_Event* out
      = lv2_atom_sequence_end(&self->notify->body, self->notify->atom.size);
  out->time.frames = 0;
  out->body.type = self->midi_event + 1; /* any type that is not MIDI */
  out->body.size = NOTIFY_SIZE;
  memset(out + 1, 0x5a, NOTIFY_SIZE);
  self->notify->atom.size += sizeof(LV2_Atom_Event) + lv2_atom_pad_size(NOTIFY_SIZE);
}

static const LV2_Descriptor descriptor_mono_notify
    = {"urn:score:test:mono-notify", instantiate_mono_notify, connect_port_mono_notify,
       NULL,                         run_mono_notify,         NULL,
       cleanup,                      NULL};

/* urn:score:test:patch: a mono effect, run as one instance per channel, whose
 * parameters are patch:writable, saved in its state under their own URIs, but
 * for "secret" which it does not save. It
 * says on its output which file it was given, and sets its "amount" to 0.75
 * by itself when its "text" becomes "auto"; only the oldest instance does when
 * it becomes "first", only the others when it becomes "others". When that
 * becomes "count", it
 * sets it to another long text at each of 150 runs, then to "done". While it
 * is "unwritable", its state cannot be written as text.
 * It only tells "status", "load" and "runs": what they are when a patch:Get asks
 * for them, and, when its "text" becomes "report", another status of two lines
 * and a load of 25 at sample 7 of the run. When it becomes "largest", its status
 * is the longest its output has room for.
 *
 * Ports:
 *   0  audio in    "in"
 *   1  audio out   "out"      a copy of "in"
 *   2  atom in     "control"  atom:Sequence, supports patch:Message
 *   3  atom out    "notify"   atom:Sequence
 *   4  control in  "fire"     toggled, pprops:trigger
 *   5  control in  "level"    in dB
 *   6  control in  "hidden"   pprops:notOnGUI
 *   7  control in  "custom"   in a unit of its own
 */
#define PATCH_URI "urn:score:test:patch#"
#define PATCH_TEXT 256
enum { PATCH_FILE, PATCH_NAME, PATCH_AMOUNT, PATCH_COUNT, PATCH_ON, PATCH_HIDDEN, PATCH_N };
static const char* const patch_uris[PATCH_N]
    = {PATCH_URI "file",  PATCH_URI "text", PATCH_URI "amount",
       PATCH_URI "count", PATCH_URI "on",   PATCH_URI "secret"};

/* Those it only tells, after the others */
enum { PATCH_STATUS = PATCH_N, PATCH_LOAD, PATCH_RUNS, PATCH_ALL };
static const char* const patch_report_uris[PATCH_ALL - PATCH_N]
    = {PATCH_URI "status", PATCH_URI "load", PATCH_URI "runs"};

typedef struct test_patch
{
  const float* in;
  float* out;
  const LV2_Atom_Sequence* control;
  LV2_Atom_Sequence* notify;
  const float* fire;
  LV2_URID keys[PATCH_ALL], types[PATCH_ALL];
  LV2_URID sequence, object, urid, get, set, property, value;
  char status[4096];
  float load;
  int64_t runs;
  char text[2][PATCH_TEXT];
  float amount;
  int32_t ints[3];
  int counting;
  int last_run, fired, longest, streak;
  const float* level;
  int busy; /* 1: in run, 2: in restore */
  int restored;
  struct test_patch* next;
} test_patch;

/* The instances alive, and what they were sent in all. The host keeps some
 * ready for channels it does not have: only those it runs now are counted. */
static test_patch* patch_instances;
static int patch_sets;
static int patch_clock;
/* The sample of the last message for each parameter; how many came after a
 * later one in their block */
static int patch_frames[PATCH_N];
static int patch_unordered;
/* How many patch:Get came, and how many of the next ones get no answer */
static int patch_gets;
static int patch_deaf;
static int patch_lock_flag;

static void patch_lock(void)
{
  while(__atomic_exchange_n(&patch_lock_flag, 1, __ATOMIC_ACQUIRE))
    ;
}
static void patch_unlock(void)
{
  __atomic_store_n(&patch_lock_flag, 0, __ATOMIC_RELEASE);
}

static int patch_runs(const test_patch* self)
{
  return self->last_run > 0 && patch_clock - self->last_run < 32;
}

static void* patch_body(test_patch* self, int i, uint32_t* size)
{
  if(i <= PATCH_NAME)
  {
    *size = (uint32_t)strlen(self->text[i]) + 1;
    return self->text[i];
  }
  if(i == PATCH_STATUS)
  {
    *size = (uint32_t)strlen(self->status) + 1;
    return self->status;
  }
  if(i == PATCH_RUNS)
  {
    *size = 8;
    return &self->runs;
  }
  *size = 4;
  if(i == PATCH_LOAD)
    return &self->load;
  return i == PATCH_AMOUNT ? (void*)&self->amount : (void*)&self->ints[i - PATCH_COUNT];
}

static void patch_assign(test_patch* self, int i, const void* body, uint32_t size)
{
  if(i <= PATCH_NAME)
  {
    if(size > PATCH_TEXT)
      size = PATCH_TEXT;
    memcpy(self->text[i], body, size);
    self->text[i][PATCH_TEXT - 1] = 0;
  }
  else if(size == 4)
  {
    uint32_t mine;
    memcpy(patch_body(self, i, &mine), body, 4);
  }
}

LV2_SYMBOL_EXPORT int score_test_patch_sets(void)
{
  return __atomic_load_n(&patch_sets, __ATOMIC_SEQ_CST);
}

LV2_SYMBOL_EXPORT int score_test_patch_frame(int i)
{
  patch_lock();
  const int n = patch_frames[i];
  patch_unlock();
  return n;
}
LV2_SYMBOL_EXPORT int score_test_patch_gets(void)
{
  patch_lock();
  const int n = patch_gets;
  patch_unlock();
  return n;
}
LV2_SYMBOL_EXPORT void score_test_patch_deaf(int gets)
{
  patch_lock();
  patch_deaf = gets;
  patch_unlock();
}
LV2_SYMBOL_EXPORT int score_test_patch_unordered(void)
{
  patch_lock();
  const int n = patch_unordered;
  patch_unlock();
  return n;
}

LV2_SYMBOL_EXPORT int score_test_patch_instances(void)
{
  int n = 0;
  patch_lock();
  for(test_patch* it = patch_instances; it; it = it->next)
    n += patch_runs(it);
  patch_unlock();
  return n;
}

/* How many times they ran in all */
LV2_SYMBOL_EXPORT int score_test_patch_runs(void)
{
  patch_lock();
  const int n = patch_clock;
  patch_unlock();
  return n;
}

/* A restore waits for this many runs of the other instances, 5 s at most; how
 * many ran while in one, which is not allowed; how many runs of the others took
 * place during the last one; the level at the first run after it */
static int patch_restore_wait;
static int patch_overlaps;
static int patch_restore_runs;
static float patch_restored_level;
LV2_SYMBOL_EXPORT void score_test_patch_slow_restore(int runs)
{
  __atomic_store_n(&patch_restore_wait, runs, __ATOMIC_SEQ_CST);
}
LV2_SYMBOL_EXPORT float score_test_patch_restored_level(void)
{
  patch_lock();
  const float v = patch_restored_level;
  patch_unlock();
  return v;
}
LV2_SYMBOL_EXPORT int score_test_patch_overlaps(void)
{
  return __atomic_load_n(&patch_overlaps, __ATOMIC_SEQ_CST);
}
LV2_SYMBOL_EXPORT int score_test_patch_restore_runs(void)
{
  return __atomic_load_n(&patch_restore_runs, __ATOMIC_SEQ_CST);
}

/* How many instances have this text (file: 0, text: 1) */
LV2_SYMBOL_EXPORT int score_test_patch_with_text(int i, const char* text)
{
  int n = 0;
  patch_lock();
  for(test_patch* it = patch_instances; it; it = it->next)
    n += patch_runs(it) && !strcmp(it->text[i], text);
  patch_unlock();
  return n;
}

/* How many instances have this value (amount: 2, count, on, secret) */
LV2_SYMBOL_EXPORT int score_test_patch_with_value(int i, double v)
{
  int n = 0;
  patch_lock();
  for(test_patch* it = patch_instances; it; it = it->next)
    n += patch_runs(it)
         && fabs((i == PATCH_AMOUNT ? (double)it->amount : (double)it->ints[i - PATCH_COUNT]) - v)
                < 1e-5;
  patch_unlock();
  return n;
}

/* The least runs any instance had its trigger on for, and the most in a row */
LV2_SYMBOL_EXPORT int score_test_patch_fired(void)
{
  int n = -1;
  patch_lock();
  for(test_patch* it = patch_instances; it; it = it->next)
    if(patch_runs(it) && (n < 0 || it->fired < n))
      n = it->fired;
  patch_unlock();
  return n;
}
LV2_SYMBOL_EXPORT int score_test_patch_longest(void)
{
  int n = 0;
  patch_lock();
  for(test_patch* it = patch_instances; it; it = it->next)
    if(it->longest > n)
      n = it->longest;
  patch_unlock();
  return n;
}

static LV2_Handle instantiate_patch(
    const LV2_Descriptor* descriptor, double rate, const char* bundle_path,
    const LV2_Feature* const* features)
{
  (void)descriptor;
  (void)rate;
  (void)bundle_path;
  LV2_URID_Map* map = NULL;
  for(int i = 0; features && features[i]; i++)
    if(!strcmp(features[i]->URI, LV2_URID__map))
      map = (LV2_URID_Map*)features[i]->data;
  if(!map)
    return NULL;

  test_patch* self = (test_patch*)calloc(1, sizeof(test_patch));
  static const char* const types[PATCH_N]
      = {LV2_ATOM__Path, LV2_ATOM__String, LV2_ATOM__Float,
         LV2_ATOM__Int,  LV2_ATOM__Bool,   LV2_ATOM__Int};
  for(int i = 0; i < PATCH_N; i++)
  {
    self->keys[i] = map->map(map->handle, patch_uris[i]);
    self->types[i] = map->map(map->handle, types[i]);
  }
  static const char* const report_types[PATCH_ALL - PATCH_N]
      = {LV2_ATOM__String, LV2_ATOM__Float, LV2_ATOM__Long};
  for(int i = PATCH_N; i < PATCH_ALL; i++)
  {
    self->keys[i] = map->map(map->handle, patch_report_uris[i - PATCH_N]);
    self->types[i] = map->map(map->handle, report_types[i - PATCH_N]);
  }
  strcpy(self->status, "ready");
  self->sequence = map->map(map->handle, LV2_ATOM__Sequence);
  self->object = map->map(map->handle, LV2_ATOM__Object);
  self->urid = map->map(map->handle, LV2_ATOM__URID);
  self->get = map->map(map->handle, LV2_PATCH__Get);
  self->set = map->map(map->handle, LV2_PATCH__Set);
  self->property = map->map(map->handle, LV2_PATCH__property);
  self->value = map->map(map->handle, LV2_PATCH__value);
  self->amount = 0.5f;

  patch_lock();
  self->next = patch_instances;
  patch_instances = self;
  patch_unlock();
  return self;
}

static void cleanup_patch(LV2_Handle instance)
{
  patch_lock();
  for(test_patch** it = &patch_instances; *it; it = &(*it)->next)
    if(*it == instance)
    {
      *it = (*it)->next;
      break;
    }
  patch_unlock();
  free(instance);
}

static void connect_port_patch(LV2_Handle instance, uint32_t port, void* data)
{
  test_patch* self = (test_patch*)instance;
  switch(port)
  {
    case 0: self->in = (const float*)data; break;
    case 1: self->out = (float*)data; break;
    case 2: self->control = (const LV2_Atom_Sequence*)data; break;
    case 3: self->notify = (LV2_Atom_Sequence*)data; break;
    case 4: self->fire = (const float*)data; break;
    case 5: self->level = (const float*)data; break;
    default: break;
  }
}

static void patch_say_at(test_patch* self, uint32_t capacity, int i, int64_t frame)
{
  uint32_t size;
  const void* body = patch_body(self, i, &size);
  const uint32_t object = 8 + (16 + 8) + 16 + size;
  if(self->notify->atom.size + 16 + lv2_atom_pad_size(object) > capacity)
    return;
  LV2_Atom_Event* ev
      = lv2_atom_sequence_end(&self->notify->body, self->notify->atom.size);
  memset(ev, 0, 16 + lv2_atom_pad_size(object));
  ev->time.frames = frame;
  ev->body.type = self->object;
  ev->body.size = object;
  uint32_t* w = (uint32_t*)(ev + 1);
  w[1] = self->set;
  w[2] = self->property;
  w[4] = 4;
  w[5] = self->urid;
  w[6] = self->keys[i];
  w[8] = self->value;
  w[10] = size;
  w[11] = self->types[i];
  memcpy(w + 12, body, size);
  self->notify->atom.size += 16 + lv2_atom_pad_size(object);
}

static void patch_say(test_patch* self, uint32_t capacity, int i)
{
  patch_say_at(self, capacity, i, 0);
}

static void run_patch(LV2_Handle instance, uint32_t n_samples)
{
  test_patch* self = (test_patch*)instance;
  if(!self->in || !self->out || !self->control || !self->notify || !self->fire)
    return;
  if(__atomic_exchange_n(&self->busy, 1, __ATOMIC_SEQ_CST))
    __atomic_add_fetch(&patch_overlaps, 1, __ATOMIC_SEQ_CST);
  memcpy(self->out, self->in, n_samples * sizeof(float));

  const uint32_t capacity = self->notify->atom.size;
  self->notify->atom.type = self->sequence;
  self->notify->atom.size = sizeof(LV2_Atom_Sequence_Body);
  self->notify->body.unit = 0;
  self->notify->body.pad = 0;

  self->runs++;
  int report = 0;

  patch_lock();
  self->last_run = __atomic_add_fetch(&patch_clock, 1, __ATOMIC_SEQ_CST);
  if(self->restored && self->level)
  {
    self->restored = 0;
    patch_restored_level = *self->level;
  }
  int64_t last_frame = 0;
  if(*self->fire > 0.f)
  {
    self->fired++;
    if(++self->streak > self->longest)
      self->longest = self->streak;
  }
  else
    self->streak = 0;

  LV2_ATOM_SEQUENCE_FOREACH(self->control, ev)
  {
    const LV2_Atom_Object* obj = (const LV2_Atom_Object*)&ev->body;
    if(ev->body.type != self->object)
      continue;
    const LV2_Atom *property = NULL, *value = NULL;
    lv2_atom_object_get(obj, self->property, &property, self->value, &value, 0);
    if(obj->body.otype == self->get && property && property->type == self->urid)
      for(int i = PATCH_N; i < PATCH_ALL; i++)
        if(((const LV2_Atom_URID*)property)->body == self->keys[i])
        {
          patch_gets++;
          if(patch_deaf > 0)
            patch_deaf--;
          else
            patch_say(self, capacity, i);
        }
    if(obj->body.otype != self->set)
      continue;
    if(!property || !value || property->type != self->urid)
      continue;
    for(int i = 0; i < PATCH_N; i++)
    {
      if(((const LV2_Atom_URID*)property)->body != self->keys[i]
         || value->type != self->types[i])
        continue;
      __atomic_add_fetch(&patch_sets, 1, __ATOMIC_SEQ_CST);
      patch_assign(self, i, value + 1, value->size);
      patch_frames[i] = (int)ev->time.frames;
      patch_unordered += ev->time.frames < last_frame;
      last_frame = ev->time.frames;
      if(i == PATCH_FILE)
        patch_say(self, capacity, PATCH_FILE);
      if(i == PATCH_NAME)
        self->counting = strcmp(self->text[PATCH_NAME], "count") ? 0 : 150;
      if(i == PATCH_NAME && !strcmp(self->text[PATCH_NAME], "report"))
        report = 1;
      if(i == PATCH_NAME && !strcmp(self->text[PATCH_NAME], "largest"))
      {
        /* A sequence body, an event, a patch:Set, and the final zero */
        const uint32_t n = capacity - 8 - 16 - 48 - 1;
        memset(self->status, 'x', n);
        self->status[n] = 0;
      }
      if(i == PATCH_NAME
         && (!strcmp(self->text[PATCH_NAME], "auto")
             || !strcmp(self->text[PATCH_NAME], self->next ? "others" : "first")))
      {
        self->amount = 0.75f;
        patch_say(self, capacity, PATCH_AMOUNT);
      }
    }
  }
  if(self->counting > 0)
  {
    char* text = self->text[PATCH_NAME];
    if(--self->counting == 0)
      strcpy(text, "done");
    else
    {
      memset(text, 'a' + self->counting % 26, 200);
      text[200] = 0;
    }
    patch_say(self, capacity, PATCH_NAME);
  }
  if(report)
  {
    strcpy(self->status, "first line\nsecond line");
    self->load = 25.f;
    patch_say_at(self, capacity, PATCH_STATUS, 7);
    patch_say_at(self, capacity, PATCH_LOAD, 7);
  }
  patch_unlock();
  __atomic_store_n(&self->busy, 0, __ATOMIC_SEQ_CST);
}

static LV2_State_Status save_patch(
    LV2_Handle instance, LV2_State_Store_Function store, LV2_State_Handle handle,
    uint32_t flags, const LV2_Feature* const* features)
{
  (void)flags;
  test_patch* self = (test_patch*)instance;
  LV2_State_Map_Path* map = NULL;
  for(int i = 0; features && features[i]; i++)
    if(!strcmp(features[i]->URI, LV2_STATE__mapPath))
      map = (LV2_State_Map_Path*)features[i]->data;
  for(int i = 0; i < PATCH_N; i++)
  {
    if(i == PATCH_HIDDEN)
      continue;
    uint32_t size;
    const void* body = patch_body(self, i, &size);
    char* abstract = NULL;
    if(i == PATCH_FILE && map && size > 1)
    {
      body = abstract = map->abstract_path(map->handle, self->text[PATCH_FILE]);
      size = (uint32_t)strlen(abstract) + 1;
    }
    store(
        handle, self->keys[i], body, size, self->types[i],
        LV2_STATE_IS_POD | LV2_STATE_IS_PORTABLE);
    free(abstract);
  }
  /* A URID of nothing, which lilv cannot write */
  if(!strcmp(self->text[PATCH_NAME], "unwritable"))
  {
    const LV2_URID none = 0;
    store(
        handle, self->property, &none, sizeof(none), self->urid,
        LV2_STATE_IS_POD | LV2_STATE_IS_PORTABLE);
  }
  return LV2_STATE_SUCCESS;
}

static LV2_State_Status restore_patch(
    LV2_Handle instance, LV2_State_Retrieve_Function retrieve, LV2_State_Handle handle,
    uint32_t flags, const LV2_Feature* const* features)
{
  (void)flags;
  test_patch* self = (test_patch*)instance;
  LV2_State_Map_Path* map = NULL;
  for(int i = 0; features && features[i]; i++)
    if(!strcmp(features[i]->URI, LV2_STATE__mapPath))
      map = (LV2_State_Map_Path*)features[i]->data;
  if(__atomic_exchange_n(&self->busy, 2, __ATOMIC_SEQ_CST))
    __atomic_add_fetch(&patch_overlaps, 1, __ATOMIC_SEQ_CST);
  const int wait = __atomic_load_n(&patch_restore_wait, __ATOMIC_SEQ_CST);
  if(wait > 0)
  {
    const int from = __atomic_load_n(&patch_clock, __ATOMIC_SEQ_CST);
    int runs = 0;
    for(int ms = 0; ms < 5000 && runs < wait; ms++)
    {
#if defined(_WIN32)
      Sleep(1);
#else
      const struct timespec t = {0, 1000000L};
      nanosleep(&t, NULL);
#endif
      runs = __atomic_load_n(&patch_clock, __ATOMIC_SEQ_CST) - from;
    }
    __atomic_store_n(&patch_restore_runs, runs, __ATOMIC_SEQ_CST);
  }
  patch_lock();
  for(int i = 0; i < PATCH_N; i++)
  {
    size_t size = 0;
    uint32_t type = 0, f = 0;
    const void* body = retrieve(handle, self->keys[i], &size, &type, &f);
    if(!body)
      continue;
    char* absolute = NULL;
    if(i == PATCH_FILE && map && size > 1)
    {
      body = absolute = map->absolute_path(map->handle, (const char*)body);
      size = strlen(absolute) + 1;
    }
    patch_assign(self, i, body, (uint32_t)size);
    free(absolute);
  }
  self->restored = 1;
  patch_unlock();
  __atomic_store_n(&self->busy, 0, __ATOMIC_SEQ_CST);
  return LV2_STATE_SUCCESS;
}

static const LV2_State_Interface patch_state = {save_patch, restore_patch};

static const void* extension_data_patch(const char* uri)
{
  return !strcmp(uri, LV2_STATE__interface) ? &patch_state : NULL;
}

static const LV2_Descriptor descriptor_patch
    = {"urn:score:test:patch", instantiate_patch, connect_port_patch, NULL,
       run_patch,              NULL,              cleanup_patch,      extension_data_patch};

LV2_SYMBOL_EXPORT const LV2_Descriptor* lv2_descriptor(uint32_t index)
{
  switch(index)
  {
    case 0:
      return &descriptor;
    case 1:
      return &descriptor2;
    case 2:
      return &descriptor_notify;
    case 3:
      return &descriptor_transport;
    case 4:
      return &descriptor_counter;
    case 5:
      return &descriptor_envelope;
    case 6:
      return &descriptor_rate;
    case 7:
      return &descriptor_thru;
    case 8:
      return &descriptor_handover;
    case 9:
      return &descriptor_mute;
    case 10:
      return &descriptor_worker;
    case 11:
      return &descriptor_atom_notify;
    case 12:
      return &descriptor_x11ui;
    case 13:
      return &descriptor_echo;
    case 14:
      return &descriptor_mono_notify;
    case 15:
      return &descriptor_patch;
    default:
      return NULL;
  }
}
