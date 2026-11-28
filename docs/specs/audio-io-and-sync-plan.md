# External audio I/O, show control and Ableton Link: plan

2026-11-22 · status: proposal · against `feature/ableton-link` @ ef0dd3ce5e

Three tracks that turn out to share most of their infrastructure:

1. **Audio from and to anything that is not the main soundcard**: secondary soundcards, GStreamer, libav, NDI, Link Audio.
2. **Transport and timecode through the device explorer**: every device that can carry timecode can send it, receive it, or slave score to it.
3. **Ableton Link**: tempo, beat and start/stop sync, plus Link Audio channels.

The shared parts are: one lock-free **audio bridge** with drift compensation (tracks 1 and 3), one **sync hub** with per-device **sync endpoints** (tracks 2 and 3), and the pure protocol codecs from `show_control.hpp` (track 2).

---

## Part 0. What exists today

### Audio

- **One engine, one device per document.** `ApplicationPlugin::audio` (`score-plugin-audio/Audio/AudioApplicationPlugin.hpp:36`) and `DeviceList::audioDevice()` (`score-plugin-deviceexplorer/Explorer/DeviceList.hpp:41`). The engine's callback *is* the execution tick (`Execution/ExecutionTick.cpp:257`).
- **Devices that are not audio engines already carry audio**, through one pattern:
  - The device is a plain `protocol_base`.
  - Its `ossia::audio_parameter` subclass owns `float_vector` storage.
  - For input, `protocol_base::pre_tick(buffer_size)` (`libossia/network/base/protocol.hpp:184`, called from `execution_state::begin_tick`) refills that storage from a ring. Inlets then read it through the non-virtual `clone_value`.
  - For output, the virtual `audio_parameter::push_value(const audio_port&)` is called from `commit_common` on the audio thread.
  - The device declares `NodeKind::AudioIn/AudioOut` and the port combo box accepts it.

  This pattern is sound and is what Part 1 builds on.
- **The ring buffers are copy-pasted and naive.** `Gfx/GStreamer/GStreamerAudioBuffer.hpp` and `Video/LibavStreamInput.hpp:28` (commented "Same design as Gfx::GStreamer AudioBuffer. FIXME use a proper one"):
  - 64k frames per channel, atomic read and write indices.
  - **No overflow check**: the writer laps the reader silently.
  - On underrun the whole block becomes silence and partial data is held back.
  - **No drift compensation** at all.
  - Sample-rate conversion is static and set up front, to the *settings* rate rather than the engine's effective rate:
    - GStreamer inserts `audioresample` (`GStreamerPipelineParse.hpp:159`).
    - libav stores `sample_rate` but never uses it.
- **Output paths do non-real-time work on the audio thread.**
  - `gstreamer_output_audio_parameter::push_value` (`GStreamerOutputDevice.cpp:~913`) calls `m_interleaved.assign` (which can allocate), then `gst_buffer_new_allocate` and `app_src_push_buffer`.
  - Its timestamps come from `do-timestamp`, i.e. the wall clock at push time.
  - `libav_record_audio_parameter::push_value` calls `LibavEncoder::add_frame` synchronously. That function takes `m_muxMutex`, which is shared with the video thread, runs r8brain, and does vector insert/erase on a FIFO.
- **NDI has no audio.**
  - `Ndi/InputNode.cpp:271` passes a null audio pointer to `recv_capture_v3`.
  - The sender is created with `clock_audio=false` and only video is wrapped.
  - The SDK table we dlopen does expose `send_send_audio_v2/v3`, `util_send_send_audio_interleaved_32f` and `framesync_capture_audio`.
- **There is no secondary soundcard support.** The only drift compensation anywhere is the macOS private aggregate device in `miniaudio_protocol.hpp:644` (`join_devices`), used for duplex with different in and out devices.
- **Lock-free building blocks we have:**
  - `ossia::spsc_queue` / `mpmc_queue` (moodycamel)
  - `ossia::triple_buffer`
  - libsamplerate, r8brain and rubberband in libossia/3rdparty. **libsamplerate is the only one that supports a time-varying ratio**, which drift compensation needs.

**Bugs found while surveying** (fix first; each is a small PR):

| # | Where | Bug |
|---|---|---|
| B1 | `LibavStreamInput.cpp:75` `AudioRingBuffer::read_into_output` | Writes `block_size` samples into vectors sized to the *settings* buffer size and never resizes them, so it writes out of bounds when the engine tick is larger (PipeWire dynamic quantum, settings changed). Also `refresh_from_ring()` is never called, so the spans go stale. |
| B2 | Both rings | The writer can lap the reader with no overrun detection. |
| B3 | `GStreamerOutputDevice.cpp` and `LibavDevice.cpp:251` | Allocation, a mutex and GStreamer calls on the audio thread. |
| B4 | `libossia/audio/audio_engine.cpp:134` | `make_audio_engine` overwrites its `proto` argument with `"JACK"`. Only `ossia::audio_device` uses it, but the API lies. |
| B5 | `libossia/protocols/midi/midi_protocol.cpp:~640` | System messages (MTC, clock, SPP, SysEx) return before the channel switch, so a MIDI *device* can never see timecode. Only raw-stream processes can. |
| B6 | `ExecutionTick.cpp:193`, `JackTransport.cpp:99` | The external position is converted to time without the tempo map (TODOs in the code). |

### Transport, timecode, show control

Status of each protocol in the spec against ossia score:

| Protocol | Receive | Send | Where / how |
|---|---|---|---|
| MTC (quarter frame + full frame) | ✅ process | ✅ process | `MIDISyncIn` (avendish `Midi/MidiSyncInput.hpp`), `MIDISyncOut` (`AvndProcesses/MIDISync.hpp`) |
| MIDI Clock, Start/Stop/Continue, SPP | ✅ process | ✅ process | same; `MIDISyncOut` has a free-running mode and tap tempo |
| JACK transport | ✅ (client) | ✅ (master, BBT) | `Execution::JackTransport`, `ExecutionTick.cpp:167` (frame-based, no tempo map) |
| Mackie Control transport | ✅ play/stop/rec | ✅ timecode display | `Protocols/MCU`, through `RemoteControlInterface` |
| score: OSCQuery `/play /stop /transport` | ✅ | ⚠️ only `/running`; **no position output** | `Engine/ApplicationPlugin.cpp:375` |
| WebSocket remote | ✅ | ⚠️ bar/beat are placeholders `(1,1,1,1)` | `score-plugin-remotecontrol` |
| MMC | ❌ | ❌ | |
| MSC | ❌ | ❌ | |
| LTC | ✅ process | ✅ process | `score-addon-ltc`: LTC Input and LTC Generator on libltc. The generator has FIXMEs for transport and live frame-rate changes, ignores sub-second frames when it seeks, scales its speed by `120 / tempo`, and offers no 29.97 DF |
| DVS control vinyl (Serato, Traktor…) | ✅ process | n/a | `score-addon-ltc`: XWax DVS (position, speed, quality) |
| Art-Net ArtTimeCode (OpTimeCode 0x9700) | ❌ | ❌ | `protocols/artnet` uses our own asio socket, so adding opcodes is easy |
| Art-Net ArtTrigger (0x9900) | ❌ | ❌ | same |
| Ableton Link | ❌ | ❌ | nothing on this branch yet |
| NDI timecode (frame `timecode` field, 100 ns) | ❌ | ❌ | NDI addon ignores it |
| SDI RP188 / ATC timecode (AJA, DeckLink) | ❌ | ❌ | those devices live in the interop stack; their SDKs expose it |
| Sony 9-pin, VDCP, MIDI 2.0 Transport profile | ❌ | ❌ | |

**Processes in Timing:**

- **Sync I/O:** MIDI Sync In, MIDI Sync Out.
- **Chase engine:** Timecode Synchronizer (dead reckoning, jump threshold, freewheel).
- **Detection:** Beat Tracker (audio → tempo/phase, made to feed the Synchronizer).
- **Metronomes:** Metronome (audio click, sample-accurate), Beat metronome / TimingSplitter, Free metronome, plus the deprecated ones.
- **MIDI timing effects:** quantify, humanize, delay, sustain.
- Tempo curves are an Automation-category process per interval.

**Architectural gaps.** These matter more than the missing protocols:

1. **Sync lives in the patch, not in the transport.** MIDISyncIn outputs a float. The only way to slave score to it is to wire it to `score:/transport` (a seek, which glitches) or to an interval's speed. Only JACK can actually be the time master, and it is hardwired in `ExecutionTick`.
2. **There is no canonical transport state.** Position, bar/beat, tempo, speed and play state are computed in the tick (`ossia::tick_transport_info` already has tempo, signature and the musical positions), but nothing publishes them in one place. Senders (MIDISyncOut, MCU, WebSocket, score:) each re-derive them or have nothing.
3. **`TransportInterface` conflates two roles.** It is a singleton picked from the audio settings (Direct or JACK), and it mixes "who sends me commands" with "who owns the clock". Many command sources and one clock master are different things.
4. **Devices have no sync surface.** `DeviceInterface` has node kinds and capabilities but nothing about timecode, transport or tempo. A MIDI device cannot say "I carry MTC".
5. **Timecode code exists twice.** MTC and clock encode/decode sit in two processes from different code bases (avendish and score-plugin-avnd), with no shared SMPTE type. No such type exists anywhere in score.

---

## Part 1. The audio bridge (libossia)

One component, used by every non-main audio source and sink: `ossia/audio/bridge/`.

### 1.1 `audio_ring`: the lock-free carrier

- **One ring for the whole code base, built on `ossia::spsc_queue`.**
  - A pool of fixed-capacity planar chunks is allocated off-thread.
  - Two `spsc_queue<chunk*>` circulate them: a *free* queue (consumer → producer) and a *filled* queue (producer → consumer). Both are pre-sized, so `try_enqueue` never allocates.
  - The producer takes a free chunk, deinterleaves into it, stamps it and enqueues it as filled.
  - The consumer keeps one partially read chunk and a read offset, so block sizes on the two sides are independent (PipeWire quantum, NDI frame sizes, Link's 16-bit buffers, codec frame sizes).
- An atomic count of queued frames gives the fill level the drift controller needs.
- **Overrun:** when no free chunk is left, the writer drops the data, counts the dropped frames in an atomic, and marks the next chunk as a `discontinuity`. The reader then re-centres. This fixes B2.
- **Timestamps:** each chunk carries `{frame_index, host_time_ns, optional media_time}` from its producer block. This is what makes latency reporting, A/V alignment and Link beat alignment possible.

### 1.2 `drift_controller`: configurable buffering with a safe automatic mode

Each bridge has a target fill level and a resampling ratio that keeps the measured fill at that target. The control loop is a second-order DLL / PI controller, the same approach as `zita-ajbridge` / `alsa_in`. Its error input is the fill level, low-pass filtered, sampled right after each consumer read.

```
ratio = nominal_ratio * (1 + Kp * e + Ki * ∫e),  e = (fill − target) / target
nominal_ratio = producer_rate / consumer_rate
clamp(ratio − nominal) to ±max_ppm  (1000 ppm steady state; 5% while converging)
```

| Mode | Target | Resampling | For |
|---|---|---|---|
| **Auto** (default) | Learned: `P_max + C_max + 3σ(arrival jitter) + 1 ms` | adaptive | live sources with an unknown clock: second soundcard, NDI, GStreamer live, Link Audio |
| **Fixed (ms)** | user value | adaptive | users who want a known, constant latency |
| **Locked** | user value or Auto | none, apart from a static SRC if rates differ; emergency drop/duplicate on excursions | clocks known to be shared: word clock, same hardware, PTP-locked AES67 |
| **Back-pressure** | n/a | static SRC only | non-live sources and sinks: files (libav input), encoders (libav record). The producer blocks when the ring is full, and it is the engine that paces it. |

**Auto, the safe automatic mode:**

- Measure the producer's maximum block size `P_max`, the consumer's maximum block size `C_max`, and the inter-arrival jitter. Use an EWMA plus a windowed maximum.
- Start at the computed target, with prefill before the first read. Output silence until prefill completes, then cross-fade in.
- On underrun, grow the target ×1.5 (bounded by `max_latency`, default 250 ms). Fade out, prefill, fade in, and count the event.
- After 30 s without an event, shrink the target 5% toward the computed floor. A shrink is absorbed by the ratio, never by a jump.
- Expose the state, so the user sees whether Auto settled at 4 ms or at 80 ms.

**Where the resampler sits:** always on the **reader's** side, so the reader produces exactly the frames its own clock asks for.

- For input bridges, that is the engine side, in `pre_tick`. It produces `C` frames and consumes `C·ratio` frames.
- For output bridges, that is the foreign device's thread.

**Which resampler:** libsamplerate `SRC_SINC_FASTEST` by default. Its `src_process` takes a per-call ratio and handles smooth changes. `SRC_SINC_MEDIUM` and `SRC_LINEAR` are offered as a quality setting. r8brain stays where it is: a fixed ratio is all it is used for.

### 1.3 `input_bridge` / `output_bridge` and the two parameters

New classes, in libossia so that both score and libossia-only users get them:

```cpp
namespace ossia {
struct bridge_config { bridge_mode mode; double fixed_ms; double max_ms; int quality; };
struct bridge_stats  { std::atomic<float> latency_ms, fill, ratio_ppm;
                       std::atomic<uint32_t> underruns, overruns, resyncs; };

class input_bridge {   // foreign thread writes, engine reads
public:
  void prepare(int channels, double producer_rate, double engine_rate, int max_engine_block);
  // producer side, real-time safe, any thread:
  void write_planar(const float* const* ch, int frames, int64_t host_ns);
  void write_interleaved(const float*, int frames, int channels, int64_t host_ns);
  void write_s16_interleaved(const int16_t*, int frames, int channels, int64_t host_ns);
  // engine side, called from pre_tick:
  void read(std::span<std::span<float>> out, int frames);
  const bridge_stats& stats() const;
};
class output_bridge { /* mirror image: engine writes in push_value, foreign thread reads */ };

class bridged_audio_input_parameter  final : public audio_parameter { /* owns storage reserved
     at max block size, pre_tick → bridge.read, spans always valid */ };
class bridged_audio_output_parameter final : public audio_parameter { /* push_value → bridge.write;
     never allocates, never locks */ };
}
```

**Refactors that go with this:**

- **R1.** Replace `Gfx::GStreamer::AudioBuffer`, `gstreamer_audio_parameter`, `Video::AudioRingBuffer`, `libav_input_audio_parameter` and `libav_record_audio_parameter` with the bridged parameters. This deletes two rings and fixes B1, B2 and B3.
- **R2.** Size buffers from the engine's `effective_buffer_size` / `effective_sample_rate` (and the backend's maximum quantum), not from `Audio::Settings`. Add one helper, `Audio::engineFormat()`, and use it everywhere these devices read `getBufferSize()` / `getRate()`.
- **R3.** Generalize `mapped_audio_parameter` / `virtual_audio_parameter` registration. Today their constructors `static_cast` the protocol to `audio_protocol`. Move `register_parameter` / `unregister_parameter` into a small `audio_parameter_registry` interface that both `audio_protocol` and the new secondary device protocol implement. The secondary device then gets the same "custom address with channel mapping" dialog as the main one, for free.
- **R4.** Move `audio_protocol::setup_tree` (the `/in/main`, `/in/N`, `/out/...` layout) into a free function that both protocols use, so the main and secondary devices have identical trees.
- **R5.** Fix B4.

### 1.4 Secondary soundcards: a new "Audio interface" device

This lives in `score-plugin-audio`, with `SecondaryAudioDevice` and a `SecondaryAudioProtocolFactory`.

- **What it owns:** its own `ossia::audio_engine`, built from the **same** `AudioFactory` list the main engine uses (miniaudio, ALSA, PortAudio, CoreAudio, WASAPI…). All the enumeration and settings widgets are therefore reused.
- **Its tick is not an execution tick.** It is a fixed bridge function, installed once with `set_tick`: copy the device's inputs into one `input_bridge`, and fill its outputs from one `output_bridge`. It never touches the graph.
- **Tree:** the same as the main device (R4):
  - `/in/main`, `/in/1..N`, `/out/main`, `/out/1..N`, plus custom mapped and virtual addresses (R3).
  - A read-only `/status/{latency_ms, drift_ppm, underruns, overruns}` that shows the bridge stats in the explorer and is usable in a patch.
- **Settings dialog:**
  - backend
  - in and out device
  - rate (default: the main engine's rate)
  - buffer size
  - channel counts
  - buffering mode: Auto / Fixed ms / Locked
  - SRC quality
- **Lifecycle:**
  - The device owns its engine, so `reconnect()` rebuilds it, and so does a change to the main engine's rate.
  - The pre_tick hook is the device's protocol, so it is registered in `execution_state` like every other device. No special casing in ExecutionTick.
- **Backend rules:**
  - **JACK and PipeWire:** hide the option. Those graphs already move audio between cards with their own rate adaptation. The right answer there is more ports on the main client, and the dialog says so.
  - **ASIO:** one driver per process. The factory refuses a second ASIO engine with a clear message, and suggests WASAPI for the second card.
  - **CoreAudio:** also offer "Create an OS aggregate device" (reusing the `join_devices` code). Drift then stays in the OS.
  - **Same physical device as the main one:** refuse.

### 1.5 GStreamer, libav and NDI on the bridge

**GStreamer input**

- Keep `audioresample` in the pipeline, but only for the *static* conversion, to the engine's **effective** rate (R2). Drift is the bridge's job.
- Mode: Auto for `is-live` sources (alsasrc, pipewiresrc, AES67/ST2110-30 RTP). Back-pressure for files (`filesrc`, `uridecodebin` on a file).
- Replace the 10 ms polling loop with appsink `new-sample` callbacks, or one blocking pull thread per sink. The blocks get host timestamps that way.

**GStreamer output**

- `push_value` only writes to an `output_bridge`.
- A feeder thread, driven by appsrc's `need-data` signal, creates the `GstBuffer`s, with **explicit PTS** computed from a sample counter. Drop `do-timestamp`.
- Live sinks (alsasink, decklinkaudiosink) slave to their own clock inside GStreamer. For those, run the bridge in Locked mode with a fill target, so that GStreamer does the drift work.

**libav input**

- Back-pressure mode for files. The decode thread blocks on a full ring, which replaces the `execution_samples` busy-wait for audio. Video pacing keeps its existing logic.
- Auto mode for network and device inputs (rtsp, srt, v4l2+alsa).
- Do the static rate conversion with `swr`, which is already linked, instead of ignoring `sample_rate`.

**libav record**

- `push_value` writes to an `output_bridge` in back-pressure mode. The encoder thread drains it, cuts codec-sized frames, resamples and muxes.
- This takes `m_muxMutex` and the r8brain work off the audio thread (B3).
- The `m_audioFifo` vector insert/erase goes away too: the ring *is* the FIFO.

**NDI input** (new)

- Request audio in `recv_capture_v3`.
- NDI audio is planar float with a `channel_stride`, so it maps straight to `write_planar`.
- One `bridged_audio_input_parameter` per receiver, at `ndi_source:/audio`, in Auto mode.
- Use the frame `timestamp` / `timecode` fields as the bridge host timestamps. That gives A/V alignment against the video FrameQueue, and it is also a **timecode source** for Part 2.
- Do *not* use `framesync_capture_audio` by default. It does its own time-base correction, but it is meant to be called from an audio callback, and its real-time behaviour is undocumented. Offer it behind a "NDI FrameSync audio" setting for comparison, called from `pre_tick`, only after measuring it.

**NDI output** (new)

- Add an `AudioOut` node, `ndi_out:/audio`, as a `bridged_audio_output_parameter` in Locked mode (we are the clock).
- The sender thread drains fixed-size chunks (for example 1024 frames) and calls `send_send_audio_v3` with FLTP data.
- Keep `clock_audio=false`.
- Stamp **the same timecode** on audio and video frames, derived from the execution sample counter. Receivers line them up with it.
- Add the audio functions to `Ndi/Loader.hpp`.

**Link Audio** is covered in Part 3.4. It is the same bridge.

### 1.6 Tests (Catch2 only)

- **Ring:** an SPSC stress test with random block sizes under TSAN; overrun and discontinuity accounting.
- **Drift controller,** with a simulated producer at ±500 ppm and jittered block sizes against a consumer:
  - The fill converges.
  - The ratio error drops below 5 ppm within N seconds.
  - There are no underruns after settling.
  - Auto mode grows on an injected stall and shrinks back.
  - **Negative control:** the same test with drift compensation disabled must fail.
- **Golden data:** a 1 kHz sine through a 44.1 kHz → 48 kHz bridge with drift. Check the THD+N bound and continuity: no discontinuities in the phase-unwrapped signal.
- **Device-level:** run GStreamer `audiotestsrc is-live=true` through the gstreamer device with `run_in_app`, checking frequency and continuity at the inlet. Do the same through the libav input with a WAV file (back-pressure: bit-exact after the static SRC).
- **Real-time safety:** a malloc and lock trap (counting hooks, already in score_test) around `pre_tick` and `push_value` for every bridged parameter.

---

## Part 2. Transport and timecode through the device explorer

### 2.1 The model

The spec's three mental models map onto three roles in score:

| Role | Cardinality | What it is |
|---|---|---|
| **Time master** | exactly one per document | who owns the playhead: *Internal* (score's own clock, the default), or one chase source (MTC, LTC, ArtTimeCode, NDI/SDI timecode, MIDI Clock+SPP, JACK, Link) |
| **Command sources** | any number | who may say play / stop / pause / locate / cue: MMC, MSC, MIDI Start/Stop, ArtTrigger, OSC namespaces, MCU, score:, WebSocket, Link start/stop |
| **Timecode / tempo sinks** | any number | who gets told where we are: MTC, LTC, ArtTimeCode, MIDI Clock+SPP, Link, NDI and SDI timecode, OSC position, JACK master, MCU display |

The **sync hub** connects them. A **sync endpoint** is one device's participation in one of these roles.

```
 device explorer                         Sync hub (per document)                    execution
 ───────────────                         ───────────────────────                    ─────────
 midi:/  ──MTC in───┐                 ┌─ master selector ──► chase engine ──► speed / locate ─► ExecutionTick
 artnet:/ ─ArtTC in─┤  rt queues      │                                                         │
 audio:/in/3 ─LTC───┼───────────────► │                                                         │
 link:/ ─tempo,beat─┘                 │                                                         ▼
                                      ├─ command router ──► ExecutionController (play/stop/locate)
 midi:/ ─MMC,MSC─────────────────────►│                                                         │
 osc:/ ─QLab ns──────────────────────►│                                                         │
                                      └─ transport_snapshot (triple_buffer) ◄── published every tick
 midi:/ ◄──MTC/clock out──┐                       │
 audio:/out/7 ◄──LTC──────┼──────── sinks ◄───────┘
 artnet:/ ◄──ArtTC────────┤    (real-time sinks run inside the tick; others read the snapshot)
 link:/ ◄──tempo,beat─────┘
```

### 2.2 `ossia/sync`: codecs (the spec, implemented)

Implement `show_control.hpp` in libossia as `ossia/sync/`, with the spec's split kept intact: **pure translators with no I/O**.

**Core types:**

- `frame_rate`, `smpte_time` (drop-frame, 23.976, subframes), `musical_time` and `time_position`, with the spec's fallible conversions.
- These replace the ad hoc frame-rate enums in MIDISyncIn and MIDISyncOut.
- Answer to the spec's open question 1: **adopt option (b)**, a real-time message type `sc::rt::message`.
  - It has fixed-capacity strings (cue IDs ≤ 16 chars; MSC data is short anyway) and no `std::function`.
  - Codecs produce and consume `rt::message`.
  - The allocating `sc::message` stays for the GUI, scripting and OSC namespace files.

**Codecs:**

- **Lifted from existing code:**
  - MTC decode/encode: the quarter-frame assembly with +2 frames, full-frame SysEx, the dead-reckoning MTC rate.
  - MIDI Clock + SPP: tempo estimation filter, start shift.
  - Both are lifted out of `MidiSyncInput.hpp` and `MIDISync.hpp`, and the two processes are then rewritten on top of them, so there is no behaviour change and only one implementation.
- **New:**
  - MMC (including Locate with subframes, and responses)
  - MSC 1.0, with 1.1 two-phase commit behind a flag
  - ArtTimeCode and ArtTrigger
  - **LTC is not in this list:** it already exists in `score-addon-ltc` (libltc + xwax), see 2.3.
- **Later:**
  - Sony 9-pin/VDCP (once the facts are verified; serial carrier through the existing serial protocol)
  - the MIDI 2.0 Transport profile (once published)

**Tests:** captured-packet corpora per codec and per vendor (Eos, QLab, MA, Resolume, Reaper MTC), plus round-trip property tests: SMPTE ↔ seconds at every rate, drop-frame boundaries.

### 2.3 Sync endpoints: how a device participates

Endpoints are defined by **carrier**, not by device class. That is how "every device that can carry timecode can do it" stays true without per-device work:

| Carrier (what the device has) | Endpoints available | Devices that get them |
|---|---|---|
| MIDI in/out stream (`NodeKind::MidiIn/Out`) | MTC, MIDI Clock + SPP, MMC, MSC: each in and/or out | MIDI devices (DIN, USB, RTP-MIDI, Network MIDI 2.0 if libremidi exposes it), virtual ports, JACK MIDI, wasm WebMIDI |
| Audio channel (`NodeKind::AudioIn/Out`) | LTC in on channel *k*, LTC out on channel *k*; DVS in on a stereo pair | main soundcard, **secondary soundcards**, GStreamer, libav, NDI audio, Link Audio: anything from Part 1 |
| Art-Net socket | ArtTimeCode in/out, ArtTrigger in/out | Art-Net devices |
| OSC / OSCQuery socket | position out (`/sc/position` + SMPTE string), command in/out through **namespace files** (QLab, Eos, score's own) | OSC, OSCQuery, score: |
| Video frame metadata | timecode in/out | NDI (frame `timecode`), and AJA/DeckLink (RP188/ATC) when the interop devices land |
| Native transport API | master/slave | JACK (existing, moved here), Link (Part 3) |

**Interface** (in `score-lib-device`, to avoid a dependency on the hub plugin):

```cpp
namespace Device {
enum class SyncRole : uint8_t { TimecodeIn = 1, TimecodeOut = 2, CommandsIn = 4,
                                CommandsOut = 8, TempoIn = 16, TempoOut = 32 };
struct SyncEndpointDescriptor { QString kind;        // "mtc", "ltc", "artnet-tc", "mmc", "link"...
                                SyncRole roles; ossia::net::node_base* anchor; };
// DeviceInterface:
virtual std::vector<SyncEndpointDescriptor> syncEndpoints() const;   // default: derived from nodeKinds
}
namespace Sync {
class Endpoint {             // created by the hub from a descriptor + its settings
public:
  // input side: written by the carrier's I/O thread
  bool poll(sc::rt::message&);                               // spsc, drained in the tick
  std::optional<timecode_sample> latest() const;              // {position, host_ns, speed, locked}
  // output side: called inside the execution tick, real-time safe
  virtual void emit(const transport_snapshot&, const ossia::audio_tick_state&) {}
};
}
```

**Carrier hooks needed in libossia:**

- **MIDI (fixes B5):**
  - Add a system-message callback to `midi_protocol`. It receives `F1`/`F2`/`F8`–`FC` and universal SysEx with timestamps, on the MIDI thread, *in addition to* the existing raw stream.
  - Sending uses `midi_protocol`'s output with libremidi timestamps where the backend supports scheduling: ALSA seq queue, CoreMIDI timestamps, WinMM/MIDI Services. Clock and quarter frames are then sample-accurately placed relative to the buffer instead of jittering by a buffer.
  - Where scheduling is unsupported, keep MIDISyncOut's dedicated clock thread approach, fed by the snapshot.
- **Art-Net:** `artnet_protocol` gains `send_timecode(smpte)`, `send_trigger(...)` and an `on_opcode` receive callback for 0x9700 and 0x9900. It is our own socket code, so this is a small change.
- **Audio:** none. LTC endpoints read and write the bridged or mapped audio parameters directly in the tick. LTC out is mixed into the target channel's buffer during `commit`; LTC in reads the inlet span after `pre_tick`.

**Endpoint kinds are plug-in factories.** `Sync::EndpointFactory` is a score interface list, so add-ons contribute endpoint kinds:

- **`score-addon-ltc`** registers the LTC and DVS endpoint factories, reusing its libltc and xwax code. libltc stays in the add-on, and core score has no LTC code.
- The add-on's LTC Generator is fixed while doing this. It needs to:
  - follow transport jumps;
  - handle frame-rate changes while running;
  - stop scaling its speed by the tempo;
  - get 29.97 drop-frame;
  - encode frames, not only whole seconds, when it seeks.

  The generator and the endpoint share one encoder class, so these fixes apply to both.

**In the device explorer:**

- **Sync tab:** each device's settings dialog gets a "Sync" tab listing the endpoints its carriers allow. For example a MIDI device can enable MTC in/out, MIDI Clock in/out, MMC in/out with a device ID, and MSC in/out with a device ID and command format.
- **Saved with the device:** endpoint settings are serialized with the device settings, so they travel with the document.
- **Nodes under `/sync/<kind>/`:** every enabled endpoint publishes ordinary parameters, so the data stays usable in a patch without the hub:
  - `/sync/mtc/position` (float seconds, read), `/sync/mtc/smpte` (string, read), `/sync/mtc/fps`, `/sync/mtc/locked`
  - `/sync/mmc/{play,stop,locate}` (impulse/value, read for "in", write for "out")
  - `/sync/ltc/...` on audio devices, `/sync/artnet-tc/...`
- **Explorer column:** the explorer shows a sync column: a clock icon on the current time master, an arrow on active sinks.

### 2.4 The sync hub (`score-plugin-transport`, per document)

`score-plugin-transport` already owns `TransportInterface`, so the hub belongs there.

**Transport snapshot:**

- Computed once per tick, at tick start, from what `ExecutionTick` and `tick_transport_info` already know:

  ```cpp
  struct transport_snapshot {
    int64_t sample_time; int64_t host_ns_at_buffer;      // for Link and timestamped MIDI
    double seconds; double speed; play_state state;
    double tempo; ossia::time_signature sig;
    double bar_start_quarters, quarters;                // via the document tempo map (fixes B6)
    std::optional<sc::smpte_time> smpte;                // with the document's configured fps + offset
  };
  ```

- Real-time sinks get it directly, inside the tick.
- Everyone else (GUI, OSC position out, WebSocket, MCU, the score: tree) reads it through `ossia::triple_buffer` from a 60 Hz main-thread timer.
- That gives the WebSocket remote and MCU real bar/beat values, and it lets the `score:` tree gain read-only `/position`, `/smpte`, `/bar`, `/beat`, `/tempo` and `/speed`. Closes gap 2.

**Master selector and chase engine:**

- Lift `TimecodeSynchronizer`'s logic out of avendish into a library class: jump threshold, max correction, time constant, dead reckoning, "if no sync" = stall / zero / keep-speed (freewheel).
- When the master is not Internal, each tick:
  1. Drain the master endpoint.
  2. Compare its position (extrapolated to *this buffer's* host time using its timestamp) with the score position.
  3. If the error is over the jump threshold, **locate**: the existing `itv->offset/transport` path, queued like `on_transport`.
  4. Otherwise apply a **speed correction** on the root interval's execution speed: the same mechanism `/speed` uses, ramped.
  5. Publish lock state and error to `/sync/...` and the explorer.
- This replaces the hardwired JACK block in `ExecutionTick.cpp:167` with "JACK is one endpoint kind". `ExternalTransport` in Audio settings becomes a migration shim that sets the document's master to the JACK endpoint.
- **Options** (the spec's vocabulary):
  - chase on/off
  - offset
  - jam sync: on lock, freewheel with our own clock and only re-lock on a discontinuity
  - freewheel duration
  - "locate while stopped" for MTC full-frame
  - lock-in thresholds
- **Musical masters** (MIDI Clock, Link) are chased in the *beat* domain: the error is in quarters, through the tempo map, and the correction acts on speed. **SMPTE masters** are chased in seconds.

**Command router:**

- Each command endpoint has an accept policy: on/off, device-ID filter, allowed message families.
- **The router targets the existing `score:` control tree,** not a new API. Accepted `rt::message`s become writes to `score:/play`, `/stop`, `/transport` and `/triggers/...`, which already call `ExecutionController` (`request_play_*`, `request_stop`, `on_transport`). Everything a sync command can do is therefore also doable from OSCQuery, JS or a state, and stays tested in one place.
- **The command → score mapping:**

  | Command | Becomes |
  |---|---|
  | `transport::command` play / stop / pause / resume | request_play / stop / pause / resume |
  | `transport::locate` | request_transport, and `play_after` triggers play |
  | `cue::command` go (cue *n*, list *l*) | an impulse on `score:/triggers/<n>`, or on `score:/triggers/<l>/<n>` if that node exists. These are the **Scriptable** time syncs, published by their name, which already exist. With no cue number, the next waiting trigger fires. This gives score a real "GO" for theatre use. |
  | `cue::macro`, `show::load` | user-mappable through namespace files |

- **Feedback loops:** a command that arrives from endpoint X is never re-emitted to X as an echo. Every message is tagged with its origin endpoint.

**What happens to TransportInterface:**

- `DirectTransport` stays as the internal path.
- `JackTransport`'s *command* half becomes a JACK command endpoint, and its *clock* half becomes a JACK master/slave endpoint.
- The interface is kept for the scrub API, so no UI change is needed.

### 2.5 Processes: keep the patch-level path, add what's missing

- **MIDI Sync In / Out:** rewritten on the shared codecs, identical behaviour (golden tests on recorded MIDI before the swap).
- **New in Timing:**
  - **LTC Decoder** (audio → timecode, fps, locked, speed)
  - **LTC Generator** (follow score, or free / jam, with fps and offset → audio)
  - **Transport** (outputs the transport snapshot: playing, seconds, SMPTE string, bar, beat, tempo, speed)
  - **Timecode Format** (seconds ↔ SMPTE string)
- These cover the cases where the hub is the wrong tool: generating LTC on a sub-timeline, decoding a second timecode for display only.
- The Beat Tracker → Timecode Synchronizer chain can also be selected as a hub master through a "Patch" endpoint, a value inlet process ("Sync Source"), so users can build their own chase sources.

### 2.6 Tests

- **Codec corpora and round trips:** see 2.2.
- **Chase engine, simulated:**
  - A master at speed 1.0 ± 300 ppm with jitter.
  - A dropout followed by a resume.
  - A jump of 10 s.
  - Expected: lock within N frames, no locate for small errors, a locate for large ones, freewheel for the configured duration.
  - **Negative control:** with chase disabled, the error must grow.
- **End-to-end, headless** (`run_in_app`):
  - MTC out of one virtual MIDI port into MTC in of another, master = that endpoint, check `score:/position` follows.
  - The same with LTC through a JACK or PipeWire loopback, or through the secondary soundcard bridge with a null backend.
  - ArtTimeCode over loopback UDP.

---

## Part 3. Ableton Link: sync and audio

Facts from `include/ableton/LinkAudio.hpp` (Link 4.x):

- `LinkAudio` replaces `Link`. The two must not coexist in one process.
- Channels are announced by `LinkAudioSink` and received by `LinkAudioSource`.
  - Sinks only send while some peer subscribes.
  - The audio is **16-bit interleaved, mono or stereo**, with a sample rate and a beat time per buffer.
- `LinkAudioSink::BufferHandle` retain and `commit(sessionState, beatsAtBufferBegin, quantum, frames, channels, rate)` are **real-time safe**, and must use the same session state that was used to render the buffer.
- `LinkAudioSource` delivers buffers through a callback on a **Link-managed thread**. `Info::beginBeats(sessionState, quantum)` maps them onto the local beat timeline.
- The channel list changes are signalled through `setChannelsChangedCallback`, also on the Link thread and not real-time.
- Licence: GPLv2+ or proprietary. That is compatible with score's GPLv3; a non-GPL distribution of score would need Ableton's licence.

### 3.1 Where Link lives

- **A single instance per application:** one `ableton::LinkAudio` owned by a `Link::ApplicationPlugin`, because one process is one peer.
- **A device per document:** an "Ableton Link" device in the explorer, with at most one per document, like the audio device. Its tree:

| Node | Type | Dir | Meaning |
|---|---|---|---|
| `/enabled` | bool | rw | join or leave the session |
| `/start_stop_sync` | bool | rw | Link v3 start/stop sync opt-in |
| `/tempo` | float | rw | session BPM |
| `/quantum` | float | rw | local quantum; defaults to the bar length from the time signature at the playhead |
| `/beat`, `/phase` | float | r | sampled once per tick from the audio session state |
| `/playing` | bool | rw | session play state |
| `/peers` | int | r | `setNumPeersCallback` |
| `/audio/send/<name>` | audio, 1–2 ch | out | one `LinkAudioSink` per node; the user adds them like custom audio addresses |
| `/audio/recv/<peer>/<channel>` | audio | in | created and removed from `channels()` on the change callback, marshalled to the GUI thread |

- **Sync endpoints:** the device also declares tempo in/out, transport in/out and musical-position in/out, so the hub can use it as a master, a sink or a command source, like any other device.
- **Build:**
  - Vendor `Ableton/link` as a submodule of libossia, behind `OSSIA_ENABLE_LINK`, off on wasm at first.
  - Link brings standalone asio (`::asio`), and libossia uses `boost::asio`. The namespaces differ, so there is no ODR clash, but build Link's asio include path *only* in the Link plugin's targets.
  - Check with `ninja -t deps` that no other target picks it up.

### 3.2 Host time per buffer (the precondition for everything Link)

- **The problem:** Link maps beats to *host time*, but our tick only has the sample counter.
- **Host time:**
  - Add `host_time_ns` (time at the buffer's first sample) to `audio_tick_state`.
  - Backends that know it fill it: CoreAudio `mHostTime`, JACK `jack_get_cycle_times`, PipeWire `spa_io_position.clock.nsec`, ALSA `snd_pcm_status` htstamp, WASAPI QPC position.
  - The rest get `ableton::link::HostTimeFilter` over `execution_samples`, so every backend ends up with a filtered value.
- **Output latency:**
  - Link wants the time the buffer *hits the speaker*. That is `host_time_ns + output_latency`, and `audio_engine` already reports latency.
  - A user offset (ms) is exposed on the device for unreported latency.
- **Reuse:** this is the same timestamp the audio bridge (1.1), the timestamped MIDI sinks (2.3) and the chase engine (2.4) need. **It is the first change to land**, and it has its own tests (monotonicity, slope ≈ 1/rate).

### 3.3 Tempo, beat and start/stop sync

Everything runs in the execution tick, in a Link sync endpoint, using `captureAudioSessionState()` / `commitAudioSessionState()`. Both are real-time safe.

Three modes, set on the device:

1. **Follow (Link is the master).** The hub's chase engine runs in the beat domain.
   - Target beat at this buffer = `state.beatAtTime(host_ns + latency, quantum)`.
   - Score beat = quarters from the snapshot (tempo map applied).
   - Phase error → speed correction. A phase error above half a quantum → re-align by locate, at the next quantum boundary, for musical sanity.
   - Tempo: score's **root tempo** follows the session tempo.
     - Internally that is a speed ratio `link_bpm / doc_bpm(position)`.
     - The document's tempo curve is therefore respected *relatively*: a ritardando in the score stays a ritardando against the Link tempo.
     - Option "Absolute": ignore the document tempo curve and use Link's BPM as is.
2. **Lead (score is the master).**
   - Each tick, if `doc_bpm(position)` changed by more than ε, `state.setTempo(bpm, host_ns)`. The rate is limited, because Link propagates each change over the network.
   - Score's beat is published with `requestBeatAtTime` on play and locate, so peers phase-align to score's bar grid.
3. **Peer (Link's own model).** Tempo is shared both ways. Anyone can change it, and a change from a peer behaves as in Follow.

**Start/stop sync** (only with `/start_stop_sync` on):

- **Link → score:**
  - When `isPlaying` flips to true, compute `timeForIsPlaying()` and the beat at that time through `requestBeatAtStartPlayingTime(0, quantum)`.
  - Start score **at that host time, sample-accurately.** This needs a "start at sample offset *k* of a future buffer" in `ExecutionTick` (see the R6 refactor below).
  - It is the spec's `transport::quantized_start`.
- **Score → Link:**
  - On play: `setIsPlayingAndRequestBeatAtTime(true, now, beat_of_score_position, quantum)`.
  - On stop: `setIsPlaying(false, now)`.
  - Origin tagging keeps the two directions from echoing (2.4).

**R6: a scheduled start in ExecutionTick.** Today play starts at the next buffer. Add a pending `start_at_sample` that the tick consumes, so it can begin mid-buffer:

- the first `k` frames stay paused or silent;
- the graph runs on the remaining frames with the existing sub-tick offset mechanism.

R6 is also needed for MIDI Start (`FA`, which takes effect at the next clock tick) and for MMC Deferred Play.

### 3.4 Link Audio on the bridge

**Receive** (`/audio/recv/<peer>/<channel>`):

- The `LinkAudioSource` callback runs on the Link thread and is the producer. It converts the 16-bit buffer to float into an `input_bridge` with `write_s16_interleaved`, using the buffer's `sessionBeatTime`, `tempo` and `count` as the timestamp record.
- `count` gaps are packet loss, and they are counted as discontinuities.
- **Alignment mode: beat-locked.** This is a new mode on the drift controller, next to the fill-based ones:
  - The controller's error input is the difference between the beat of the next sample we will read and the beat our tick is playing, minus a configurable beat latency.
  - In plain terms: we play peer audio *at the beat it was rendered for*, minus a fixed safety latency in beats or ms. This is what Link Audio exists for.
  - The fill level becomes a consequence of that target, not the target.
  - Fallback: Auto, fill-based, when the peer's beats are unmappable (`beginBeats` returns nullopt).

**Send** (`/audio/send/<name>`):

- `bridged_audio_output_parameter` would add needless latency here, because the sink API is real-time safe and wants the *rendering* session state.
- So this is a dedicated `link_audio_output_parameter`. Its `push_value`, on the audio thread, does `BufferHandle h{sink}`, then `if (h)` converts float to s16 with TPDF dither, then `h.commit(tick_session_state, beat_at_buffer_begin, quantum, frames, ch, rate)`.
- The session state is the one captured at tick start by the Link endpoint. It is passed through the hub snapshot, so that state, `beat_at_buffer_begin` and the audio are consistent, as the header requires.
- `maxNumSamples` = engine max block × channels, requested at prepare time.
- Channels are limited to 1–2 per sink, so the "add address" dialog only offers mono or stereo.

**Discovery:**

- The channel-change callback rebuilds the `recv` subtree on the GUI thread.
- Inlets connected to a vanished channel keep their address. They output silence and show "offline", and they reconnect by `ChannelId`, falling back to peer name + channel name across restarts.

---

## Part 4. Order of work

Each step is a PR or a short stack. Every step is tested, and each regression guard is shown failing without its fix first.

| # | Step | Depends on | Unblocks |
|---|---|---|---|
| 0 | Bug fixes B1–B5 (each with a failing test first) | none | everything |
| 1 | `host_time_ns` in `audio_tick_state` + per-backend fill + HostTimeFilter fallback | none | 3, 8, 10, 12 |
| 2 | `ossia/audio/bridge`: ring, drift controller (Auto/Fixed/Locked/Back-pressure), bridged parameters, tests | none | 3–6, 12 |
| 3 | R1/R2: GStreamer and libav onto the bridge; output paths off the audio thread | 2 | none |
| 4 | R3/R4 + secondary soundcard device | 2 | LTC on extra cards |
| 5 | NDI audio in/out (+ NDI timecode as metadata) | 2 | 9 |
| 6 | `ossia/sync` core types + MTC/clock codecs lifted; MIDISyncIn/Out rewritten on them (golden-tested) | none | 7–9 |
| 7 | Transport snapshot + `score:` read-only position nodes + real bar/beat to WebSocket/MCU | none (uses 1 if present) | 8 |
| 8 | Sync hub: endpoints API, master selector, chase engine (lifted from TimecodeSynchronizer), command router; JACK moved onto it | 6, 7 | 9, 11 |
| 9 | Endpoints: MIDI (MTC, clock, MMC, MSC) incl. the midi_protocol system callback; Art-Net (TimeCode, Trigger); LTC codec + audio endpoints + LTC processes; NDI timecode; OSC namespace files (QLab, Eos, score) | 8 | none |
| 10 | R6: scheduled sample-accurate start | 1 | 11, MIDI Start/MMC Deferred Play |
| 11 | Link device + sync endpoint (Follow/Lead/Peer, start/stop sync) | 1, 8, 10 | 12 |
| 12 | Link Audio send/recv on the bridge with the beat-locked mode | 2, 11 | none |
| 13 | Later: SDI RP188 in the interop devices, Sony 9-pin/VDCP, MIDI 2.0 Transport profile, MSC 1.1 | 9 | none |

Steps 1, 2, 6 and 7 are independent and can proceed in parallel.

## Part 5. Open questions

1. ~~Root speed vs. a global clock rate for chase corrections.~~ Decided: the root interval's speed.
2. **Audio-rate varispeed under chase.** A speed correction of ±0.1% on sound files: should it resample (pitch shift) or time-stretch? The proposed default is resample, matching tape behaviour; it is per-process configurable today through the time-stretch mode.
3. **Several Link-aware documents open at once.** There is one peer per process. The proposed rule: only the playing document talks to Link.
4. **OSC namespace file format.** A small JSON schema mapping OSC patterns to and from `sc::message` alternatives, or a JS file using score's existing JS engine. The JS route reuses score's API instead of inventing a mini-language, and it is preferred if its latency is acceptable.
5. **NDI FrameSync audio vs. our bridge.** Decide after measuring both on a real NDI source: stability of drift over one hour, worst-case `pre_tick` time.
6. **Spec items still to verify** (MSC 18–1E and 20–26, MMC 45–48) gate step 9 for MSC and MMC only. MTC, clock, ArtTimeCode, ArtTrigger and LTC are not blocked.

---

## Part 6. UI workflows

Conventions:

- UI text stays lean: no hint lines and no long tooltips. Depth goes in the score-docs manual.
- Everything a feature adds to the device tree is an ordinary address, usable anywhere in a patch.

### 6.1 A second soundcard

1. In the Device explorer, click **+** and pick **Audio interface**.
2. Fill the dialog. Each field:

   | Field | What it sets |
   |---|---|
   | Name | the device's name in the explorer |
   | Backend | the main audio settings' list. JACK and PipeWire are not offered; with those, add ports to the main device instead. |
   | Input device, Output device | the hardware to open |
   | Inputs, Outputs | channel counts |
   | Rate | defaults to the main engine's rate |
   | Buffer size | the card's own block size |
   | Buffering | Auto / Fixed / Locked |
   | Latency (ms) | Fixed only |
   | Quality | resampler quality |

3. The tree appears: `card2:/in/main`, `/in/1..N`, `/out/main`, `/out/1..N`, and read-only `/status/latency`, `/status/drift`, `/status/underruns`.
4. Use it the way the main card is used:
   - choose `card2:/in/main` in an audio inlet's address field, or drag the node onto a port;
   - pick `card2:/out/3` as an outlet or bus target.
5. For a custom channel group (a stereo pair, say): right-click the device, then **Add address**. It is the same mapping dialog as the main audio device.
6. To edit: double-click the device. The card reconnects with the new settings.

### 6.2 GStreamer, libav and NDI audio

- **GStreamer and libav:** the existing dialogs gain one **Buffering** row (Auto / Fixed / Locked). It is hidden for file inputs, which are back-pressured.
- **NDI input:** an **Audio** checkbox, on by default. The device gains `ndi:/audio`.
- **NDI output:** an **Audio channels** spinbox, where 0 means none. The device gains `ndi_out:/audio` as an audio output target.

### 6.3 Ableton Link

1. In the Device explorer, click **+** and pick **Ableton Link**, with at most one per document. Its dialog:

   | Field | What it sets |
   |---|---|
   | Name | the device's name |
   | Start/stop sync | the Link v3 opt-in |
   | Publish tempo | Lead: score's tempo curve sets the session tempo |
   | Latency offset (ms) | output latency the driver doesn't report |

2. The tree appears: `/tempo`, `/playing`, `/quantum`, `/beat`, `/phase`, `/peers`.
3. **Receiving peer audio:** `/audio/recv/<peer>/<channel>` nodes appear and vanish by themselves as peers announce channels. Drag one onto an audio inlet.
4. **Sending audio:** right-click, then **Add address**, then **Link audio channel** (a name, mono or stereo). This creates `/audio/send/<name>`, which you use as an outlet target.
5. **Following the session** means choosing **Link** as the clock (6.5).

### 6.4 Timecode and commands on any device: the Sync tab

Every device whose carrier allows it gets a **Sync** tab in its settings dialog. Each row has **Receive** and **Send** checkboxes plus its own few fields:

| Device | Rows |
|---|---|
| MIDI | MTC (fps, offset) · MIDI Clock · MMC (device ID) · MSC (device ID, command format) |
| Audio (main, secondary, GStreamer, NDI, Link Audio) | LTC (receive channel, send channel, fps, level) |
| Art-Net | TimeCode (type) · Trigger (OEM code) |
| OSC, OSCQuery | Commands (namespace: QLab, Eos, score, file) · Position (rate) |
| NDI | Timecode |
| Main audio device on JACK | JACK transport (replaces the combo in Audio settings; old documents migrate) |

**What the checkboxes do:**

- **Send** follows score's transport: position, play state and tempo.
  - For MMC and MSC, Send mirrors score's transport as commands: Play, Stop, Locate.
  - Every MMC and MSC command is also an address, so it can be sent by hand (6.7).
- **Receive** on a timecode row makes that source selectable as the clock (6.5).
- **Receive** on a command row lets that device drive score's transport (6.6).
- Every enabled row adds `/sync/<kind>/...` nodes under the device, e.g. `midi1:/sync/mtc/smpte` and `/sync/mtc/locked`.

### 6.5 Choosing the clock (chase)

- **The Clock menu:** the transport toolbar gets a **Clock** menu next to the time display.
  - It lists **Internal**, then every timecode or tempo source with Receive on, e.g. `midi1 MTC`, `card2 LTC`, `Link`, `artnet TimeCode`.
  - The last entry, **Chase settings…**, opens the Sync page of the project settings.
- **Lock state:** the time display shows it: grey while waiting, normal when locked, orange when freewheeling.
- **The Play button while chasing:** pressing it **arms** the transport. Score then follows the clock: it starts when timecode runs and stops after the freewheel time when timecode stops. Stop disarms.
- **The Sync page of the project settings**, saved with the document, has these fields:

  | Field | What it sets |
  |---|---|
  | Frame rate, Start offset | the document's SMPTE frame (e.g. 25 fps, 01:00:00:00); used by every SMPTE output and display |
  | Chase offset | constant offset added to the incoming timecode |
  | Jump threshold | how far off before a locate instead of a speed correction |
  | Freewheel | how long to keep running when timecode drops out |
  | Jam sync | on lock, keep our own clock and re-lock only on a jump |
  | Locate while stopped | follow MTC full frames while not playing |
  | Musical sources | tempo relative / absolute |

- **Time display formats:** time, bars (already on this branch), and now SMPTE.

### 6.6 Receiving commands

- Tick **Receive** on MMC, MSC, MIDI Clock (Start/Stop), Art-Net Trigger or an OSC namespace. From then on, Play, Stop, Pause and Locate from that device drive score's transport.
- **Cues:** there is no new field. A time sync becomes a cue by ticking **Scriptable** in its inspector, which publishes it as `score:/triggers/<name>`.
  - MSC `GO 17.5`, or QLab `/cue/17.5/start`, fires `score:/triggers/17.5`.
  - With an MSC cue list *l*, `score:/triggers/<l>/17.5` is tried first.
  - A `GO` with no number triggers the next waiting trigger.
  - The existing Scriptable tooltip shows the address.

### 6.7 Sending commands from a score

- The `/sync` nodes are plain addresses.
- To fire a cue from a state: drag `midi1:/sync/msc/go` onto an event's state and set the value to `17.5`. That sends MSC GO 17.5 when the event happens.
- MMC Locate or Art-Net triggers are set the same way.

### 6.8 In a patch, and remotely

- **Processes in the Timing category:** LTC Input, LTC Generator and XWax DVS already exist in `score-addon-ltc`. New: Transport (outputs the playing state, seconds, SMPTE, bar, beat, tempo and speed) and Timecode Format.
- **MIDI Sync In / Out** keep working as before.
- **Remote:** `score:` gains read-only `/position`, `/smpte`, `/bar`, `/beat`, `/tempo` and `/speed`, so OSCQuery and WebSocket remotes can show where score is.

### 6.9 Status

- **Device icons:** the clock source shows a clock icon in the explorer, and devices sending sync show an arrow.
- **Bridge state:** latency, drift and underruns are the `/status` nodes, so they show in the explorer's value column and can be monitored like any address.
- **Messages panel:** underruns and lock loss are logged there, rate-limited.

---

## Part 7. Which timeline a sync drives: bindings to intervals

### 7.1 What score already has

- **Every interval is a timeline.** It has its own date, speed (the interval's `speed`), and optionally its own tempo curve. The tempo curve is a `TempoProcess` inside the interval, read by `IntervalComponentBase` and turned into `ossia::time_interval::set_tempo_curve`. It can also have its own time-signature map and quantization rate.
- **Intervals with a tempo curve are independent of their parent.** They are *tempo-locked*: `time_interval::local_time_factor` divides by the parent speed, so they run at their own tempo whatever the parent does. Intervals without one inherit their tempo, through `closestParentWithTempo`, and are scaled by the parent's speed.
- **The execution side already has every value a sync needs, per interval:**
  - `time_interval::current_transport_info()`: date, current tempo, signature, musical positions;
  - `set_speed`;
  - the interval node's Speed inlet (`speed_override`).

### 7.2 Design: a binding is a process in the interval

This follows the `TempoProcess` pattern: time behaviour of an interval is a process placed in it.

- **The process.** A new **Timeline Sync** process, in Timing. One instance binds *its parent interval* to *one sync endpoint*. Its properties:

  | Property | Values |
  |---|---|
  | Endpoint | a device address, chosen with the existing address widgets: `link:/`, `midi1:/sync/mtc`, `card2:/sync/ltc`, `artnet:/sync/timecode`… |
  | Role | **Follow** (the endpoint drives this interval), **Lead** (this interval drives the endpoint), or **Peer** (Link only: tempo both ways) |
  | Options | offset, jump threshold, freewheel, jam sync, tempo relative/absolute |

  Each role is shown only when the endpoint supports it.
- **What a process gives us for free:** serialization, undo, copy/paste, the inspector, the "add process" menus, presets, and the process's visual presence on the timeline. Several Timeline Sync processes can sit in one interval (MTC out and MIDI Clock out of the same timeline), and different intervals can bind different endpoints.
- **The Clock menu** in the transport toolbar (6.5) is a view of the Timeline Sync processes of the **root** interval. Choosing `midi1 MTC` there creates or edits the root's Follow process with an undoable command. Choosing Internal removes it. The toolbar and the timeline never disagree.

### 7.3 Execution

- **Discovery:** `IntervalComponentBase` already discovers its `TempoProcess`. It discovers Timeline Sync processes the same way, and for each one hands a `Sync::Binding` to the document's hub. The binding holds:
  - `std::shared_ptr<ossia::time_interval>`
  - the endpoint
  - the role and options
- **Bindings live and die with the interval's execution.** An interval that hasn't started or has finished has an idle binding. Outputs then send nothing (MTC stops, Link Lead stops publishing), and Follow has nothing to correct.
- **Every tick, for each active binding, in the execution thread:**
  - **Lead or Send:** read `current_transport_info()` of *that* interval (position, tempo, signature, bar/beat) and emit it through the endpoint. MTC from a sub-interval is that interval's own time, plus the binding's offset.
  - **Follow:** compare the endpoint's position with *that* interval's date (seconds for SMPTE sources, beats through that interval's tempo for musical ones).
    - Small errors become a speed correction: `set_speed(user_speed × correction)`. This is the interval's own speed, as decided, and the user's speed is restored when the binding ends.
    - Large errors become a locate. On the root, that is the existing `on_transport` path. On a sub-interval, it is `time_interval::offset` on that interval, which the execution queue already supports.
- **Nesting resolves itself.** A tempo-locked child bound to Link keeps Link's tempo while its parent chases LTC, because the child does not inherit the parent's speed. An inherited-tempo child bound to something still converges, because Follow is closed-loop on the child's *measured* position, whatever its parent is doing.

### 7.4 Rules, checked by the hub and shown in the process

- **One stream per endpoint direction.** An output endpoint (MTC out on midi1, Link Lead) carries one interval. A second binding to the same output is marked as conflicting in its process, and only the first active one is used. The same holds for an input endpoint with Follow.
- **One Follow per interval.** Any number of Lead and Send bindings per interval are allowed.
- **Link is one session per application.** Its tempo and phase follow or lead one interval; Link Audio channels are independent of that.
- **Commands are document-wide:** MMC, MSC, Start/Stop, ArtTrigger. Play, stop and locate act on the transport, and cues fire `score:/triggers/...`. They have no timeline binding.
- **Link start/stop sync** applies to the root binding only.

### 7.5 Extensibility

- **New endpoint kinds** come from `Sync::EndpointFactory` (score-addon-ltc registers LTC and DVS). The Timeline Sync process knows nothing about protocols. It sees endpoints through the `Sync::Endpoint` interface and their declared roles.
- **New roles or options** go into the endpoint's own inspector section, which the endpoint factory provides, the way protocol factories provide their settings widgets.
- **Patches** can still do everything by hand. The `/sync/...` nodes, MIDI Sync In/Out and the Timecode Synchronizer stay available, and Follow's speed output can be watched on the process's outlets.
