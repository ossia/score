# Sync unification: one controller, one way into the interval, one codec per protocol

2026-11-28 · status: proposal · follows `audio-io-and-sync-plan.md` (the plan) and `audio-io-and-sync-progress.md` (what was built)

The sync work so far added a second path for following and leading a clock, next to one score already had. This document:
- lists everything that exists on both paths;
- checks every request made since the start against what was built;
- proposes how to merge the two paths behind generic interfaces, in tested steps.

---

## 1. Requests since the start, and where they stand

| Date | Request | Status |
|---|---|---|
| 11-22 | Track 1: audio from other soundcards, GStreamer, libav and NDI, through a lock-free queue, with configurable buffering and a safe automatic mode, reusing existing code | Done (bridge, secondary card, GStreamer, libav, NDI, Link Audio) |
| 11-22 | Track 2: every device that can receive or send timecode can do it; transport control through the device explorer; analyse the Timing processes; an extensible plan | Built, **but as a parallel path**: the Timing processes were analysed and then not reused (section 2) |
| 11-23 | Use one ring, built on `ossia::spsc_queue` | Done |
| 11-23 | Chase corrections go through the root interval's speed | Done through `time_interval::set_speed`, which is also the user's speed slider. Revised in 4.2 to go through the interval's speed input |
| 11-23 | Tests at every step, validated on real code, triple-checked | Done, every guard negative-controlled. Gap: no test covers the existing dataflow path, so the overlap went unseen |
| 11-23 | Past the end: an infinite max never stops; a max or a rigid interval stops past the max | Done (`time_interval::start`) |
| 11-23 | Review the Sync UI; `/bar` follows time signatures like a DAW | Done |
| 11-28 | Link on score's Boost instead of the asio fork | Done (shim) |
| 11-28 | Sync as a tab; audit which devices get it (MIDI, Art-Net, NDI, PSN, tracking) | Done. Checked against the specs: PSN v2.03 (µs since the server started), OTP E1.59 (µs since the producer's time origin; read through OTPLib and OTPKit, the ESTA text was not reachable) and RTTrP (frame counters, ms latencies) carry no timecode, transport or cues, nor a clock shared with the receiver, so they get no rows |
| 11-28 | AJA and DeckLink are in score-addon-videoio | AJA done, unverified on a card. DeckLink not wired (Windows-only build) |
| 11-28 | OSC command mappings belong in the user library, not compiled in | Done. `ossia::sync::osc_commands` reads them from `Sync/OSC/*.json` of the library; score, QLab and Eos ship there |
| 11-28 | MIDI board drafts: allocation on the audio thread; sample-accurate MTC and clock output | Filed. The second is reworded: share MIDI Sync Out's dated sender with the endpoint |
| 11-28 | Link roles and status display | Done. The Link Audio in-app flake is open |
| 11-28 | Review page and a review build on lenovo-cachyos | Done. Found and fixed the host-time stall bug |
| 11-28 | One chase engine; one way into the interval; one decoder per protocol; generic interfaces; minimal duplication; any process can drive an interval, behind a toggle that is on by default | This document |

Items of the plan still open, apart from the above:

| Item | State |
|---|---|
| B6: an external position converted to time without the tempo map (JACK, `ExecutionTick.cpp:194`) | Done: followers locate through `date_at_physical`, JACK included |
| JACK transport as one endpoint kind, replacing the block in `ExecutionTick` and migrating the Audio settings combo | Done but the migration: client mode is a follow binding on the root, an engine-locked source. The Audio combo stays (D6 undecided) |
| Lift the Timecode Synchronizer into a library class (plan 2.4) | Done (step 3) |
| MIDI Sync In/Out rewritten on the shared codecs (plan 2.2, 2.5) | Done: MIDI Sync In on libossia's decoders, `midi_clock_engine` in libossia for MIDI Sync Out and the endpoint |
| The LTC Generator and the endpoint share one encoder, and the Generator's FIXMEs are fixed (plan 2.3) | Done: `ao::ltc_encoder` |
| A "Patch" endpoint, so a Beat Tracker → Synchronizer chain can be a master (plan 2.5) | Not done. Superseded by 4.3 |
| Transport and Timecode Format processes (plan 2.5) | Done (D7) |
| Real bar and beat for the WebSocket remote and MCU (plan 2.4) | Done: the remote controllers get them; the MCU's SMPTE/Beats button switches its display |
| Command echo suppression by origin (plan 2.4) | Done: `endpoint::expect_echo` |
| Register Link as a libossia submodule | Done, staged |

---

## 2. What exists: the original dataflow path and the new transport path

### 2.1 The original path

| Part | What it does | Limits |
|---|---|---|
| **Tempo process** inlets on the interval node (`nodes::interval`, `forward_node.hpp`) | **Tempo** overrides the curve, latched. **Speed** is a latched multiplier (`speed_override`), folded into the tempo given to children. **Position** seeks, in ms, at the next tick | They exist only while the interval has a Tempo process, and `speed_override` is applied only in that case (`get_speed`). They reach the timeline one tick later. Several cables into one inlet: the last value wins |
| **Timecode Synchronizer** (avendish example) | Timecode, Speed and Validity in, Speed and Timecode correction out. Modes Both / Speed / Timecode (speed estimated by a regression over a window), jump threshold, max correction, time constant, smoothing, dead reckoning with Stall / Zero / KeepSpeed | Compares the input with **its own integrated position**, not the interval's date, so it doesn't close the loop on the timeline. No timestamps: works in tick time. Allocates on the audio thread (`std::deque`). Its Tempo output is speed × 120 |
| **MIDI Sync In** (avendish example) | MTC (quarter and full frame, frame rate auto or forced, offset) and MIDI Clock (tempo estimate with a filter, clock divide, start shift, SPP, a clock-out pass-through with a delay). Outputs: timecode, tempo, SPP, valid, rate, activity | Drop-frame MTC converted from the label: up to 0.06 s off at 29.97 DF. Timestamps from `steady_clock::now()` in the audio thread |
| **MIDI Sync Out** (score-plugin-avnd, `MIDISync.hpp` + `MIDIClockEngine.hpp`) | Clock and MTC locked to the timeline with **sample-accurate timestamps**, Start/Stop modes, MTC offset. A **free clock** on its own precise thread: BPM, Start/Stop/Continue, tap tempo, nudge up/down, clock rate factor, clock offset. Tested with a fake clock | Patch-level only |
| **LTC Input** / **LTC Generator** (score-addon-ltc, libltc) | Decode: timecode, valid, rate, drop frame, reverse, volume. Generate from the timeline with an offset and a frame rate | Generator: FIXMEs for transport and live rate changes, seeks to whole seconds, speed scaled by 120/tempo, no 29.97 DF |
| **XWax DVS** (score-addon-ltc) | Position, raw timecode, speed, tempo, quality, valid; vinyl, speed, pitch filter, lead-in, output format | Values only |
| **Beat Tracker** (score-plugin-avnd) | Audio, or beat events, to tempo, phase, pulses and confidence. Its outputs are shaped to feed the Synchronizer and the interval's Tempo, Speed and Position inlets | Values only |
| **JACK transport** (application setting, `ExecutionTick::main_tick`, `JackTransport`) | Client: the score relocates to JACK's frame on discontinuities; no chase is needed, as the engine runs on JACK's clock. Master: JACK commands | Frames converted without the tempo map (B6); application-wide, not per document |

### 2.2 What the new path built

Track 1, audio, which has no counterpart on the original path:
- `audio_ring` on `spsc_queue` (overrun accounting, timestamps).
- `audio_bridge` with drift resampling. Modes: Automatic (learned latency), Fixed (runtime target), Locked, Back-pressure.
- `audio_tap`, which lets LTC and DVS read and write any bridged device.
- Bridged parameters and protocol: an output sums a tick's writes once.
- The "Audio interface" device (a second card): ASIO refusal, Buffering.
- GStreamer in and out, libav in and record, and NDI in and out on the bridge, with Buffering rows. This fixed B1–B3.
- `status/{latency,drift,underruns,overruns}` on every bridged parameter.
- Underrun warnings, rate-limited.
- B4 and B5 fixed. `dummy_engine` fixes. Settings persistence fix.

Track 2, sync:

| Area | Built | Overlap with 2.1 |
|---|---|---|
| Host time | `audio_tick_state::host_time_ns` from JACK and PipeWire. `host_time_filter` for the other backends, now restarting after a stall | None |
| Timecode maths | `smpte` (every rate, drop frame), SMPTE 12M words, `nearest_frame_rate` | Partly. The processes have their own frame-rate enums |
| Codecs | MTC encode and decode; MIDI Clock and SPP encode and decode; MMC; MSC (checked against MSC 1.0); Art-Net TimeCode and Trigger; OSC namespaces (score, QLab, Eos) | **MTC and Clock duplicate** MIDI Sync In/Out. MMC, MSC, Art-Net and OSC are new |
| Clock samples | `source_sample` published through a seqlock: position, host time, tempo, domain, wrap. **No speed**: `position_at` assumes the source runs at 1× | None |
| Chase | `chase_engine`: PI with a filtered error, a jump threshold, freewheel, jam sync, locate while stopped, phase wrap (Link), musical domain. Runs before the scenario tick and extrapolates each sample to the tick's host time, **closed loop on the interval's date** | **Duplicates the Timecode Synchronizer** with a different algorithm |
| Hub | Follow, Lead and Peer bindings; `lead_tick` / `lead_stop`; tempo shared both ways for Peer; finish restores speed | **A second way into the interval**: `set_speed` and `transport()`, beside the Tempo inlets |
| Endpoints | Base class: source, commands, send, transport, audio in/out, scheduled start, detach, share. Kinds: MIDI, Art-Net, OSC commands, OSC position, JACK, Link, frame timecode (NDI, AJA), LTC (main and bridged), DVS | **LTC and DVS duplicate** the decoding of LTC Input and XWax, with the same libraries. **JACK duplicates** the `ExecutionTick` block |
| Scheduled start | R6: start at an exact sample of a buffer | None |
| Past the end | `time_interval::start` rule | None |
| `time_process::parent_interval` | Set by `add_time_process` | None |
| Device settings | `DeviceSettings::sync` rows (binary and JSON, old files load), `syncDirections` per factory, the Sync tab, send-only and receive-only options | None |
| Sync plug-in | `EndpointFactory` list for add-ons. Per-document endpoints, `score:/sync/...` nodes and command nodes. Commands routed to `/play`, `/stop`, `/transport` and `score:/triggers`. Arming. Send follows the transport. Teardown waits for the audio thread. Explorer icons. Lock-loss warnings | None. The original path had no device-level sync |
| Transport nodes | `score:/position`, `/smpte`, `/bar`, `/beat`, `/subdivision`, `/tempo`, `/speed` | None |
| Timeline Sync process | An endpoint address with Follow / Lead / Peer, offset, jump, freewheel, jam | **Overlaps** with decoder → Synchronizer → Tempo inlets for Follow |
| Clock button and Project Sync page | Clock menu, undoable "Set the clock", lock state; frame rate and start timecode | None |
| Link | Session (with the settled resend), endpoint (Follow in phase, Lead, Peer, start/stop sync, scheduled start), Link Audio receive (beat-locked) and send (stamped with latency), Link device and nodes, the Boost shim | None |
| Video | `frame_timecode_endpoint`; AJA RP188 in and out; NDI timecode | None |
| Tests | About 20 test files and integration cases, every guard negative-controlled, and the screenshot tour | The original path has no tests here |

### 2.3 Corrections to what I said earlier

- "Nothing in the processes moves the timeline" was wrong. Decoder → Timecode Synchronizer → Tempo inlets does, and Beat Tracker was designed for it.
- The MIDI board draft "sample-accurate MTC and MIDI clock output" describes what MIDI Sync Out already does. What's missing is that the endpoint doesn't use `MIDIClockEngine`. The draft should say that instead.
- The progress doc says there is no AJA card on ai-workstation-01. The `ajantv2` driver is loaded, but there are no device nodes. To be checked rather than assumed.

---

## 3. Target: three generic interfaces

```
 clock sources                          interval drive (libossia, per interval)          the timeline
 ─────────────                          ───────────────────────────────────────          ────────────
 device endpoints (MTC, LTC, Link…) ─┐
 processes with a clock output    ───┼─► follower: the Synchronizer ──┐
   (LTC Input, MIDI Sync In, XWax,   │   core (the only controller),   ├─► drive stage ─► speed factor × user speed
    Beat Tracker…)                   │   fed host-time extrapolated    │   (one per        tempo override
                                     │                                 │    interval)      locate
 Tempo process inlets ──────────────────────────────────────────────────┘
   (Tempo, Speed, Position: direct control, unchanged meaning)

 encoders (one per protocol) ◄── lead: an interval's transport ── endpoints with Send, Lead/Peer bindings,
                                                                  and leading processes (LTC Generator, MIDI Sync Out)
```

1. **A clock source** is anything that publishes timestamped clock samples: a device endpoint, or a process that declares a clock output. Both look the same to the follower.
2. **The drive stage** is the only way into an interval's time. A follower and the Tempo inlets both write to it, under one precedence rule.
3. **Codecs** exist once per protocol, in the lowest layer both sides can use. Processes and endpoints are thin shells around them.

---

## 4. Design

### 4.1 One controller: the Timecode Synchronizer's, refactored

There is one speed/position controller in the code base: the Timecode Synchronizer's algorithm. It is refactored out of the avendish example into a plain class, `ossia::sync::timecode_synchronizer` (libossia), with **the same behaviour and the same options**:
- modes Both / Speed / Timecode;
- jump threshold;
- max speed correction relative to the base speed, reverse included;
- correction time constant;
- smoothing factor;
- If no sync: Stall / Zero / KeepSpeed, and the dead reckoning timeout;
- speed estimation window and filter strength (the regression);
- input and output formats.

`chase_engine` is deleted, with the PI loop it contains. Nothing else may implement speed or position correction: followers, the Synchronizer process, Timeline Sync and the hub all call this class.

**The refactor itself, behaviour-preserving:**
- Golden tests first. Recorded input sequences go through the current process (jumps, dropouts in each If-no-sync mode, each Sync Mode, reverse, speed changes), and its outputs are kept. The class must reproduce them exactly.
- The process becomes a thin avnd shell over the class: ports in, `update()`, ports out.
- The only change inside: the `std::deque` history becomes fixed-size storage (same window, same regression), so it no longer allocates on the audio thread. The golden tests check that it changed nothing.

**What feeds it differently when the source is an endpoint.** These are adapters around the class, not changes to its control law:

| Source property | Adapter, before the class |
|---|---|
| Timestamped samples | Extrapolate the sample to the tick's host time and pass it as the Timecode input; Validity from freshness |
| Source speed | Passed as the Speed input (Both mode), when the source knows it: DVS pitch, LTC and MTC direction, Link tempo ratio. Otherwise use Timecode mode, which estimates it |
| Musical sources (MIDI Clock, Link, Beat Tracker) | Position in quarters, speed = source tempo ÷ the interval's tempo. Thresholds are then in quarters |
| Phase-only sources (Link quantum) | Unwrap the phase to the quarter nearest the interval's own position before passing it |

Features of the deleted engine with no counterpart in the Synchronizer. For each one you decide whether it becomes an option of the class (default off, so the golden tests stay green) or is dropped:

| Feature | What it does | Proposal |
|---|---|---|
| Jam sync | Once locked, hold the speed and re-lock only on a jump | Option (D8) |
| Locate while stopped | Follow MTC full frames and a stopped LTC while not playing | Done in the adapter: a stopped source becomes a Position write, so the class is untouched |
| Resync after an outside locate | The Synchronizer integrates its own position. If the user, a trigger or the Position inlet moves the interval, its model no longer matches | A `resync(position)` call on the class when the interval is relocated by someone else (D9) |

The source's `speed` field is added to `source_sample` so the Both mode has something to read; `position_at` uses it.

### 4.2 One way into the interval (libossia `time_interval`)

**Drive stage.** One small per-interval struct, read once at the start of the interval's tick, before its date advances:

```cpp
namespace ossia {
struct interval_drive {
  double speed_factor{1.};            // multiplies the user's speed (m_speed), never replaces it
  std::optional<double> tempo;        // overrides the tempo curve
  std::optional<time_value> locate;   // consumed once
};
}
```

- The Tempo inlets write into it. Their meaning stays the same: Tempo overrides, Speed multiplies, Position seeks in ms. Old documents behave the same; a test pins that before the change.
- `speed_factor` applies with or without a tempo curve. Today the Speed inlet is silently ignored without one.
- `m_speed` stays the user's speed slider and nothing else. The hub stops calling `set_speed`, so the "restore the user speed on finish" logic goes away.

This is still "chase corrections go through the interval's speed", as decided on 11-23: the same Speed input the Tempo process exposes, not the slider.

**Followers.** `time_interval::set_follower(std::shared_ptr<sync::follower>)`. A follower holds:
- a clock source (`const sync::endpoint*`);
- a `timecode_synchronizer`;
- its options (the Synchronizer's).

At the start of the interval's tick, the follower:
- reads the source and adapts it (4.1);
- calls the Synchronizer class;
- writes its Speed output to `speed_factor`, and its Timecode output, when there is one, to `locate`. These are exactly what a patch wires into the Tempo process's Speed and Position inlets today.

This moves Follow out of the hub's pre-pass and into the interval's own tick. Nested intervals then follow at the right point of the tick, and a locate on a sub-interval uses the interval's own offset path, as plan 7.3 wanted.

**Precedence, one rule.** While a follower is attached, it owns `speed_factor` and `locate`. The Tempo inlets' Speed and Position are ignored, and the process wired into them shows a conflict mark. The Tempo inlet's tempo still applies: it is the base tempo the follower compares beats against.

The hub keeps:
- the endpoints' lifetime;
- Lead and Peer, through `lead_tick` and `share_*`;
- send-follows-the-transport;
- scheduled starts.

### 4.3 Any process can drive its interval (avendish → score)

**avendish (`halp`), which knows nothing of libossia:**

```cpp
namespace halp {
struct clock_sample {
  double position{};        // seconds, or quarters if musical
  double speed{1.};
  double tempo{};           // musical sources
  double wrap{};            // > 0: phase only, modulo this (a Link quantum, a beat)
  int64_t host_ns{};        // when `position` was true
  bool valid{}, running{}, musical{};
};
template <static_string Name>
struct clock_output { halp_meta(name, Name); enum { clock }; clock_sample value; };
}
// avnd concept: clock_output_port<T> = T has the `clock` tag and a clock_sample value
```

- `halp::tick_flicks` gains `int64_t host_ns`: the host time of the buffer's first frame. A decoder stamps a sample that arrived *k* frames in as `host_ns + k / rate`.
- avendish examples and tests cover the concept with no score involved.

**score:**
- The avnd binding sees a `clock_output_port`. The process model gets a **Drive interval** toggle, serialized and undoable, **on by default**, shown as a button in the process header and in its inspector. Processes without a clock output don't show it.
- Execution: each such process owns a `sync::process_endpoint`, which publishes its `clock_sample` each tick through the same seqlock as device endpoints. With the toggle on, the process component attaches a follower to `parent_interval()`. The follower options are the Synchronizer's own (4.1), plus an offset, as a common group in the process inspector, from one shared widget.
- That endpoint is also listed in the Clock menu, as "process name (interval)". Any decoder in the score can therefore become the root's clock without moving it.
- **Timeline Sync** becomes "the clock source is a device endpoint, chosen by address". It uses the same follower and the same option widget. Lead and Peer stay on it.

Processes that get a clock output, with the toggle on by default:

| Process | Notes |
|---|---|
| LTC Input | |
| XWax DVS | |
| MIDI Sync In | MTC or Clock, whichever is active |
| Beat Tracker | Musical, with a phase wrap of one beat or one bar |
| Timecode Synchronizer | Its Speed and Timecode outputs drive the interval directly; the cables to the Tempo inlets are no longer needed |

Their value outputs stay for patches.

### 4.4 Host time inside the execution

`execution_state` holds the tick's host time: the backend's, or the filtered one. It's set by the engine's tick and passed down in `token_request`. That gives the follower its "now", and avendish its `host_ns`. `HubAction`'s own filter is folded into this, so there's one filter per engine.

### 4.5 One codec per protocol

Each codec lives in one place, and every user calls it:

| Protocol | One implementation | Users after the change |
|---|---|---|
| MTC decode | libossia `sync/mtc` (drop-frame correct). The forced and auto frame-rate logic of MIDI Sync In is ported if missing | MIDI endpoint, MIDI Sync In |
| MIDI Clock decode | libossia `sync/midi_clock`, compared feature by feature with MIDI Sync In (filter, divide, start shift, SPP, pass-through, delay) and completed | MIDI endpoint, MIDI Sync In |
| MIDI Clock and MTC encode | `MIDIClockEngine` moved to libossia `sync/midi_clock_engine`: timeline-locked and sample-accurate, plus the free clock (tap, nudge, rate). Replaces the endpoint's own generator | MIDI endpoint, MIDI Sync Out |
| LTC decode and encode | `ao::ltc_decoder` and `ao::ltc_encoder` in score-addon-ltc. The encoder carries the endpoint's locate-ahead, drop frame and subframe seeks; this fixes the Generator's FIXMEs | LTC endpoints, LTC Input, LTC Generator |
| DVS | `ao::dvs_decoder` | DVS endpoint, XWax DVS |
| Speed and position correction | `sync::timecode_synchronizer` (the Synchronizer's algorithm) | followers, Timeline Sync, the Timecode Synchronizer process |
| SMPTE and frame rates | libossia `sync/smpte` | everything that shows or converts timecode |
| JACK | `sync::jack_endpoint` as an **engine-locked** source: it shares the engine's clock, so it only locates, exactly, never chases | The `ExecutionTick` block goes. The application setting migrates (D6) |

**Where the avendish examples go.** MIDI Sync In and Timecode Synchronizer are examples in avendish, which can't use libossia. score's versions move to `score-plugin-avnd/AvndProcesses`, keeping their UUIDs and `c_name`s so documents load unchanged, and the avendish copies are removed (D1).

### 4.6 Physical time and the tempo map (B6)

Following a timecode compares seconds. On an interval with a tempo curve, `time_interval::get_date()` advances at tempo/120, so it isn't seconds. JACK has the same problem (B6). The fix converts between the date and physical seconds by integrating the tempo map, both when comparing and when locating. A test with a tempo curve comes first, to see whether the hub is wrong today.

---

## 5. Steps

Each step is a commit stack in the repos named. Each starts with tests pinning today's behaviour and ends with the guards shown failing without their fix.

| # | Step | Repos | Tests first |
|---|---|---|---|
| 1 | Pin both paths: the Tempo inlets (tempo override, speed with and without a curve, position); decoder → Synchronizer → Tempo; a follower and a driven Speed inlet on one interval; timecode following on a tempo-curve interval (B6) | score, libossia | These tests are the step |
| 2 | Host time in `execution_state` / `token_request`; one filter per engine | libossia, score | Monotonic, stall restart (exists), the value seen in a process |
| 3 | Refactor the Timecode Synchronizer into `sync::timecode_synchronizer`, process as a shell; the hub moved onto it; `chase_engine` deleted | libossia, avendish, score | Golden recordings of the current process; the hub's follow tests (LTC, Link, MTC) re-run on the class |
| 4 | Drive stage and followers in `time_interval`; the hub's Follow moved onto them; Tempo inlets through the drive stage; precedence rule; B6 conversion | libossia, score-plugin-sync | Steps 1 and 3 still green; the conflict case resolved as specified |
| 5 | avendish `clock_sample`, `clock_output`, `tick_flicks::host_ns`; examples and concept tests | avendish | Concept and binding tests |
| 6 | score: Drive interval toggle, follower options group, `process_endpoint`, Clock menu entries, conflict mark; Timeline Sync on the same follower | score | Integration: a decoder in a child interval drives it; toggle off: it doesn't; undo; save and load |
| 7 | Codecs: MTC and Clock decode merged and MIDI Sync In moved; `MIDIClockEngine` into libossia, used by the MIDI endpoint and MIDI Sync Out; LTC encoder and decoder classes, Generator fixed; DVS decoder class | libossia, score, score-addon-ltc | Golden captures through the old processes before each swap |
| 8 | JACK as an engine-locked source; `ExecutionTick` block removed; setting migrated | libossia, score | The JACK server test; an old document with JACK client mode |
| 9 | OSC command mappings from user-library files; the compiled tables go | libossia, score, the user library package | Each shipped file round-trips the current tests |
| 10 | Open items: Link Audio flake, AJA on a card, DeckLink on Windows, Link submodule, board drafts reworded, echo suppression, Transport / Timecode Format processes if wanted | various | Per item |
| 11 | Split into reviewable commits per repo, commit, push, CI | all | Full suite per commit |

Steps 2, 3 and 5 are independent. Step 4 needs 2 and 3. Step 6 needs 4 and 5. Step 7 can run beside 4–6.

---

## 6. Decisions

Taken on 11-28 (evening): D6 yes (done: the JACK row of the audio device is the engine's transport mode, the old setting migrates once, the engine restarts on a change), D7 yes (Transport and Timecode Format processes, with a bar index counted by the interval), Link as a libossia submodule (staged). Earlier: D1, D2, D3, D4 and D9 as recommended; D5 with driving directly as a per-process choice, on by default (the Drive interval setting). D7 and D8 explained, not decided yet. Implementation notes: followers run in the hub's pre-pass, before the scenario tick (the scenario computes a child's step before ticking it), and the hub belongs to the execution (`Execution::Context::syncHub`).


| # | Question | Recommendation |
|---|---|---|
| D1 | Where the one Synchronizer class lives. libossia doesn't depend on avendish, so the avendish example can't share it | The class in libossia. score's Timecode Synchronizer and MIDI Sync In processes move to score-plugin-avnd with the same UUIDs and `c_name`s, and the avendish copies are removed, so no second controller or decoder remains. The alternative is a dependency-free header in avendish that libossia includes, which would add an avendish dependency to libossia |
| D2 | A follower and a cable into the Speed or Position inlet on one interval | The follower wins and the process wired into the inlet shows a conflict mark |
| D3 | Drive interval on by default | On for every process with a clock output, as you suggested |
| D4 | Follower options: on each process, or once per interval? | On each process. An interval follows one source at a time, and the options belong with the source. They are the Synchronizer's options, from one shared widget |
| D5 | Timecode Synchronizer process after the merge | Unchanged for users: same ports, same options, same UUID; a shell over the class. With a clock output (4.3) it can also drive its interval directly |
| D6 | JACK transport setting | Becomes the JACK row on the main audio device; old settings migrate once |
| D7 | Transport and Timecode Format processes (plan 2.5) | Drop. `tick_flicks` and `score:/position`, `/smpte`, `/bar`… already give processes and patches the same data |
| D8 | Jam sync | Add it as an option of the class, off by default, or drop it |
| D9 | Resync the Synchronizer's own position when someone else relocates the interval | Add `resync()`. Without it, a user seek while following leaves the model and the timeline apart until the next jump |
