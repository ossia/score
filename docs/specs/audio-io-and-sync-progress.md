# Implementation progress: audio I/O, sync, Link

Plan: `audio-io-and-sync-plan.md`. Build dir: `build/` (symlink to `/mnt/build/score-ableton-link`, lld + job pools, `SCORE_TESTING=ON`, add-ons `score-addon-ndi;score-addon-ltc`).

Repositories touched (nothing committed yet):

- score `feature/ableton-link`
- libossia `feature/audio-bridge-sync` (from 9123607)
- `score-addon-ndi` `feature/audio` (from c80a796)

## Done

### Audio bridge (libossia)

- `ossia/audio/audio_ring`: the single ring, built on `ossia::spsc_queue`. Chunk pool with free and filled queues, per-chunk timestamps, overrun accounting.
- `ossia/audio/audio_bridge`:
  - drift controller (PI on filtered fill), libsamplerate callback resampler on the reader side;
  - modes automatic, fixed, locked, back_pressure;
  - `set_writer_rate` (any thread) and `set_reader_rate` (reader thread).
- `ossia/audio/bridged_audio_parameter`: input (`pre_tick`) and output (`push_value` + `post_tick` writes silence).
- `ossia/audio/bridged_audio_protocol`: an `audio_protocol` for a second card. The tree is the same as the main card's, and mapped and virtual parameters work. `audio_protocol` is no longer `final`.
- `protocol_base::post_tick`, called by `execution_state::commit`.

### Bugs fixed

- `make_audio_engine` ignored its back-end argument.
- `dummy_engine` hid the base class's `effective_sample_rate` and `effective_buffer_size`. It can now also have channels.
- `BaseScenarioComponent` found the audio device by `dynamic_cast`; it is now an exact type check.
- Settings models always wrote to the global QSettings. `SettingsDelegateModel::setPersistent(false)` stops that, in the macro and in the hand-written audio setters.

### Devices moved onto the bridge

- **GStreamer in and out.** The output feeds from its own thread. `GStreamerAudioBuffer.hpp` and its test are deleted.
- **libav in:** every sample format through `LibavStreamInput::to_planar_float`; back-pressure for files, automatic for live sources.
- **libav record:** encodes on its own thread.

### New devices and settings

- **"Audio interface" device:** `Audio::SecondaryAudioDevice`, factory, and a settings widget that reuses the back-ends' own widgets on a non-persistent model.
- **Shared pieces:** `Audio::BridgeSettings` with its widget, and `Audio::engineFormat`.
- **NDI:**
  - input audio: `/audio` node, the channel count and buffering in the settings;
  - output audio: `/audio` node, sent from its own thread, with an audio channel count in the settings;
  - `Ndi::describeAudioFrame`.

### Tests

All of these were negative-controlled:

- `test_unit_audio_bridge`
- `test_unit_audio_engine_factory`
- `test_unit_secondary_audio_device`
- `score_addon_ndi_audio_loopback` (real SDK)
- `LibavDecodeTest` updated (sample formats)
- `VideoCodecMatrixTest` updated

### Sync (libossia)

- **Host time:** `audio_tick_state::host_time_ns`, filled by PipeWire and JACK, with `ossia::host_time_filter` (least-squares) as the fallback.
- **`ossia/sync` codecs:**
  - `smpte` (drop-frame aware)
  - `messages` (the real-time message variant)
  - `mtc` (quarter-frame generator and decoder, full frame)
  - `midi_clock` (generator, decoder, SPP)
  - `sysex` (MMC and MSC)
  - `artnet_sync` (TimeCode, Trigger)

  The MSC codes were checked against the MSC 1.0 PDF. MMC Shuttle and Step are left out, because their byte formats are unverified.
- **`ossia/sync` runtime:**
  - `source` (seqlock-published clock samples)
  - `chase` (PI chase engine: locate, freewheel, jam sync, musical domain)
  - `endpoint` base
  - `midi_endpoint`
  - `artnet_endpoint`
  - `hub` (follow and lead bindings on `ossia::time_interval`)
- **Protocol hooks:** `raw_listener_set` on `midi_protocol` (system messages) and `artnet_input_protocol` (non-DMX packets); `artnet_protocol::try_send_raw`.
- **Tests:**
  - `test_unit_sync_codecs`
  - `test_unit_sync_runtime`
  - a cross-check in `test_unit_avnd_midi_sync_in`: avendish MIDISyncIn reads our MTC and clock
- **Finding:** avendish `MIDISyncIn` converts drop-frame MTC to seconds from the label, not the frame count, so it is up to about 0.06 s off at 29.97 DF. Not fixed (separate repository).

### Sync (score)

- **Device settings:** `Device::DeviceSettings::sync`, a list of `SyncEndpointSettings{kind, receive, send, options}`.
  - DataStream: written behind a marker, only when not empty, so a device without endpoints writes the bytes of the format before. Old streams load.
  - JSON key `Sync`.
- **Device dialog:** a `Device::SyncSettingsFactory` interface (score-lib-device). The dialog adds a Sync section right under the protocol's settings: one check box per sync protocol the device can carry, its options disabled until it is ticked. The direction comes from the device (`EndpointFactory::canReceive/canSend(protocol)`): a MIDI input receives, a MIDI output sends; an Art-Net device does what its mode allows. Device ID 127 reads "All", units are spin box suffixes.
- **`score-plugin-sync`:**
  - `Sync::EndpointFactory` interface, for add-ons: kind, clock or commands, domain, the protocols it supports, options, `make(device, settings)`.
  - Built-in endpoints: MTC, MIDI Clock, MMC, MSC (MIDI in and out devices), Art-Net TimeCode, Art-Net Trigger.
  - `Sync::DocumentPlugin`:
    - builds the endpoints of every device from its settings, again when the device reconnects;
    - publishes `score:/sync/<device>/<kind>/{position, running, smpte | tempo}` for clocks and `/received` for commands;
    - MMC, MSC and Art-Net Trigger senders get command parameters (`play`, `locate`, `go` "17.5/2", `fire`...);
    - routes what command endpoints receive onto `score:/play`, `/stop`, `/transport`, and cues onto `score:/triggers/<list>/<cue>`, then `score:/triggers/<cue>`;
    - arming: a Follow Timeline Sync on the root interval starts the transport when its clock starts. A Stop while the clock runs holds until the clock stops and starts again;
    - `score:/position`, `/smpte`, `/bar`, `/beat`, `/subdivision`, `/tempo` (effective: at the chase speed), `/speed`, read-only, while playing. Bars and beats are `Scenario::musicalPosition` on the root's signature map, as the transport display shows them: beats in the signature's unit, a bar cut short by a change counted as a bar.
  - `Sync::HubAction` (an `ExecutionAction`): runs the hub around each tick, with the tick's host time or the filtered one, and snapshots the root interval after it.
  - **Timeline Sync process** (Timing category): an Endpoint inlet pointing at `score:/sync/<device>/<kind>`, Role (Follow or Lead), Offset, Jump threshold, Freewheel, Jam sync. Its binding lives while its interval runs; option edits reach the running binding.
- **Clock menu** (`Sync::ClockButton`, its own toolbar right after Transport): Internal, every clock endpoint that receives (`midi1 MTC`), then "Project timecode…". Choosing one creates or edits the root interval's Follow Timeline Sync process through one undoable "Set the clock" command; Internal removes it. A new process's offset maps the project's start timecode onto the root's start. The button shows the chase state while playing: grey waiting, normal locked, orange freewheel. (The plan put the state in the time display, which lives in the scenario plug-in.)
- **Project Sync page** (`Sync::ProjectSettings`, saved with the document): Frame rate, Start timecode. `score:/smpte` is the position from the start timecode. The plan's chase fields are per Timeline Sync process instead: one document can follow several clocks.
- **Send follows the transport** (plan 6.4): an endpoint with Send ticked, that no Lead process binds, follows the root interval of its document while it plays. `Sync::HubAction` holds the endpoints of every document in fixed atomic slots; each tick it gives audio to those that use it (`endpoint::audio_in/audio_out`), and leads with the root interval it is handed (`afterTick(st, root)`), so no interval pointer outlives an execution. A removed endpoint is freed once the audio thread moved two ticks on, or the engine stopped. The lead logic is `ossia::sync::lead_tick/lead_stop`, shared with the hub.
- **Offsets are what a device sends:** the Offset option is send-only (`Option::sendOnly`) and hidden on inputs; following a clock uses the Timeline Sync offset.
- **LTC** (`score-addon-ltc`, registered through the generated plug-in's `AVND_CUSTOM_FACTORIES` when score-plugin-sync is built): `ao::ltc_endpoint` reads an input channel of the main audio device with libltc and writes LTC to an output channel while it leads; locate, stop, drift relock, drop-frame. Kind `ltc`, options Input, Output, Frame rate, Offset. Test `score_addon_ltc_sync_loopback`: sent and read back within 0.05 ms at 24, 25, 30 and 29.97 DF, offset, locate, stop.
- **NDI timecode** (`score-addon-ndi`, when score-plugin-sync is built): `Ndi::TimecodeEndpoint`, owned by the input stream (fed each video frame's timecode, published as a time of day) and by the output node (its video frames carry the leading timeline's timecode plus the offset, the SDK's own otherwise). Kind `ndi-timecode`: inputs receive, outputs send. Test `score_addon_ndi_timecode_loopback` (real SDK): read back within 0.2 ms. NDI audio frames keep the SDK's timecode.
- **Scheduled start (R6):** `Execution::DocumentPlugin::scheduleStart(host_ns)`. Until then the execution writes silence and the score does not move (the actions get `startTick`/`endTick`, so nothing leads); in the buffer the time falls in, `execution_state::pending_start_frame` makes `ossia::buffer_tick` start the root token that many frames in (`start_sample`, `offset`). Host time from the tick, or filtered from the steady clock. The Precise tick mode ignores it. Tests: `test_unit_scheduled_start` (token span and date through buffer_tick), and the hold and start in `test_integration_sync_document`.
- **Ableton Link** (Link 4.1.1 with Link Audio, vendored untracked at `3rdparty/libossia/3rdparty/link`; `OSSIA_ENABLE_LINK`. Link builds on score's Boost.Asio 1.38.1 through a two-header shim (`ossia/sync/link_asio/`), so its asio submodule is not needed; Link's include paths stay confined to `link_endpoint.cpp`):
  - `ossia::sync::link_session`: one per process. `link_endpoint`: follows Link as a musical clock **in phase** (`source_sample::wrap` = the quantum: the chase corrects the phase difference and never locates to the session's beat count); leads by setting the tempo (at most 20 changes a second) and the beat on start and locate, and start/stop with start/stop sync. A Link start announced for later is `endpoint::take_scheduled_start()`: the arm watcher schedules the execution there (R6), sample-accurately.
  - **Link Audio:** `link_audio_receiver` (a peer's channel through an `audio_bridge`, from the Link thread, at the peer's rate; mono to both sides; lost buffers counted) and `link_audio_sender` (engine audio, int16, committed with the session state of the tick).
  - **score:** an "Ableton Link" device (score-plugin-sync): `/tempo`, `/playing` (settable), `/quantum`, `/beat`, `/phase`, `/peers`; settings Start/stop sync, Quantum, Latency offset, Audio, Audio sends. With Audio, `/audio/recv/<peer>/<channel>` appear and vanish as peers announce channels, and `/audio/send/1..N` are stereo outputs. Its Sync section has Link ticked to receive: it is in the Clock menu.
  - Tests: `test_unit_link_endpoint` (real session: clock, lead, scheduled start), `test_unit_link_audio_loopback` (two processes, two peers: a 1 kHz tone at 0.5 arrives at 0.4999 and 1001 Hz, nothing lost), and in `test_integration_sync_document` the device, the Clock menu, a quantized start, and Link Audio channels appearing, carrying audio and vanishing with their peer.
- **Buffering rows:** GStreamer and libav dialogs have a Buffering row (`Audio::BridgeSettingsWidget`), saved as `audio_buffering`; libav hides it for a file. Test `test_unit_buffering_rows`.
- **Engine:** `ExecutionAction::beforeTick` / `afterTick(st, root)`, defaulting to `startTick` / `endTick`.
- **libossia:** `time_process::parent_interval`, set by `time_interval::add_time_process`.
- **Past the end (libossia):** `time_interval::start()` stopped any interval started at or past its nominal duration. It now stops only at or past a finite max: an interval with an infinite max plays on, one with a max or a rigid one ends there. The scenario's interval play button clamped its start to the nominal end for the old rule; it now clamps to the max. A follower located past the end therefore follows when its interval is open-ended, and stops with it otherwise.
- **Tests (each negative-controlled):**
  - `test_unit_device_sync_settings`
  - `test_integration_sync_document` (fake endpoints in the real app: publishing, cue routing, removal, following the clock from 20 s, transport nodes, arming)
  - `test_unit_sync_runtime` (+ parent interval, + out of range)
  - the device dialog's Sync section (in `test_integration_sync_document`)

### Full suite, 2026-11-23

All 1132 tests were run. Each failure not on the list below was rerun on its own and compared with `/mnt/build/score-pathtracing-tests`, a build without this work:

- **Fail in both builds:**
  - `record_while_playing`
  - `pipewire_gst_matrix`
  - `process_views_exec_1of4`
  - `ply_fingerprint`
- **Environment of this build:**
  - `port_value_restore`: `build/` is a symlink, so the canonical path differs.
  - Shader sweeps, `pipewire_video_output` and the gfx GPU tests: this tree renders on `opengl-llvmpipe`, the other on `vulkan-nvidia`.
  - `lv2_editor_window`: the LV2 scanner puppet does not start.
- **From HEAD's bitmap-cursor commit:** `window_layout`.
- **Not flaky after all:** `secondary_audio_device` failed under ctest only. ctest's own config (`build/test-home/config/ossia/score-test.conf`) still held `CardIn=second` from the persistence bug fixed earlier (only `/tmp/score-tests` had been cleaned). With `SCORE_AUDIO_BACKEND=dummy` the main card then equals the test's. Cleaned; it passes, and the file stays clean.

### Failures that predate this work

12 ctest failures are already there on the untouched tree (checked by building it). Most are display or path environment problems:

- ndi settings_round_trip, preview, encode_renderer and format_sweep (no display)
- looper_state_sync, play_from_here, clap_add_while_playing
- miniaudio_alsa
- js and preset path tests
- text_render, shader_corpus_targets
- PipewireRoundtrip_input and _s2s

### Sync tab (2026-11-27)

- The device dialog shows the protocol's page and the Sync rows as two tabs, Device and Sync ("Sync (2)" when two rows are on). A device whose settings carry no sync has no tab bar.
- `Device::ProtocolFactory::syncDirections(settings)`: which ways a device, as set, can carry sync (both by default). Art-Net: send in Send DMX mode, receive in Receive DMX mode, nothing on sACN or DMX USB. The dialog applies it on every change of the Device tab, and `Sync::DocumentPlugin::rebuild` masks the running endpoints with it.
- Rows the device cannot carry are hidden and not saved; their ticks come back when it can again. Send-only options are hidden and not saved on a device that does not send.
- Tests: "an Art-Net device carries sync only on Art-Net, in the way it is set" and "the device dialog puts the Sync rows in their own tab" (`test_integration_sync_document`, which now links score-plugin-protocols when present). Negative controls: no directions in `rebuild`, Art-Net's default directions, the dialog not refreshing: each fails.

### LTC on bridged devices (2026-11-27)

- `ossia::audio_tap` (libossia), held by an `audio_bridge` (`set_tap`/`tap`): `bridged_audio_input_parameter::pre_tick` and `bridged_audio_protocol::pre_tick` give it the frames of the tick and how long ago the first one came in (what is read plus what is still buffered); `bridged_audio_output_parameter::post_tick` and `bridged_audio_protocol::post_tick` let it add to the frames before they are sent.
- `bridged_audio_output_parameter` now sums every `push_value` of a tick and writes once in `post_tick`: two processes writing one output used to push two blocks.
- `ossia::sync::endpoint::detach()`: `Sync::DocumentPlugin::release` calls it before the two-tick wait.
- `ao::ltc_bridge_endpoint` (score-addon-ltc): reads LTC in the tap, stamped from the first frame's arrival; generates in `afterTick` one tick ahead (`transport` locates at the next tick's start) and the tap adds it to the next tick. Taps are set by `attach()` after `prepare()`.
- The LTC row is on the main audio device, sound cards, GStreamer, libav, NDI in/out and Ableton Link; channels count over the device's bridged parameters in tree order. Its Input option is `receiveOnly`, Offset and Output `sendOnly`.
- Video inputs (`Gfx::SharedInputProtocolFactory`) receive and video outputs send (`syncDirections`).
- Tests: bridged output summing, the tap on parameters and on a sound card's protocol (`test_unit_audio_bridge`); LTC through a bridged loopback at 25/30/29.97DF and across a jump, within 0.5 ms, and detach (`score_addon_ltc_sync_loopback`); LTC on a Link device's send and release (`test_integration_sync_document`); NDI directions and LTC without input on an NDI output. Negative controls: write on every push, a protocol ignoring its tap, no locate-ahead in `transport`, input stamped without the block read (one block late, 10.67 ms), no `detach` on release, LTC input not `receiveOnly`: each fails.

### Link: commits before a session settles (2026-11-27)

- Link resets a session on its own thread just after enabling it (`Controller::updateEnabled` → `resetState`): a start committed in that window lost its tempo and beat (`test_unit_link_endpoint` failed about 1 in 3). `link_session::settled()` (200 ms after creation); a start or locate made before is committed again on the first tick after. Test: six fresh sessions, each led from its first moment; without the resend 2 to 6 of them fail per run.
- The Link tests share `RESOURCE_LOCK ableton_link`: sessions in processes on one machine join each other.

### OSC (2026-11-27)

- `ossia::sync::osc_endpoint` (libossia, core sync sources): `osc_parse` / `osc_format` for three namespaces. score: `/play /stop /pause /resume /locate /go /cue/<n>/go /cue/<n>/stop`. QLab: `/go` (next cue; also score's start), `/stop /panic /pause /resume /cue/<n>/start|stop|load`. Eos: reads `/eos/out/event/cue/<list>/<n>/fire` and `/eos/cue/[<list>/]<n>/fire`, writes `/eos/cue/[<list>/]<n>/fire`, `/eos/key/go_0`, `/eos/key/stop_back`.
- Receives through the device's `on_unhandled_message` and `on_message`; sends with `push_raw`, from the execution thread like any OSC value. `detach()` disconnects; the device pointer is atomic.
- Position: `<prefix>/position` (seconds + offset), `/smpte`, `/playing`, `/tempo` at a set rate, and at every start, stop and jump; the same messages received make a clock (score following another score over OSC).
- score: Sync rows "OSC commands" (Namespace) and "OSC position" (Address, Rate, Frame rate, Offset) on OSC and OSCQuery devices; `Option::String`; command nodes under `score:/sync/<dev>/osc/` (play, stop, pause, resume, go, load, locate).
- Device teardown: when a device's ossia device goes (`deviceChanged` with an old device, `deviceClearing`), its endpoints are released and the hub's two ticks waited out before it is destroyed. Before, an endpoint could use a destroyed protocol on the audio thread for the rest of a tick.
- Tests: `test_unit_osc_endpoint` (round trips, QLab and Eos addresses, two UDP devices for commands, detach, position with rate and offset); "an OSC device takes QLab's commands and sends them" (a document's OSC device, a peer device, `received`, the `go` node, teardown). Negative controls: `detach` not disconnecting, no position rate limit, no wait on teardown: each fails.
- `Catch::Approx` adds a relative epsilon (≈1.2e-5 × value) to `.margin()`: at 3610 s that is ±43 ms. The rate-limit control stayed green until `.epsilon(0)`; two older checks in `SyncRuntimeTest` (positions near 3600 s) had the same hole and are tightened, and still pass.

### JACK transport (2026-11-27)

- `ossia::sync::jack_endpoint` (libossia, with JACK): receives `jack_transport_query` every tick as a seconds clock (tempo from BBT when there); sends score's start, stop and jumps as `jack_transport_locate` / `start` / `stop`.
- Sync row "JACK transport" on the main audio device, offered only while the audio driver is JACK; it uses score's JACK client (`JackFactory::acquireClient`). The Audio settings' JACK transport combo is left as it was: moving it into the documents is for later (a document setting replacing an application one).
- Tests: `test_unit_jack_endpoint` against the running JACK server (follows another client's locate and start; leads a start at 30 s, a jump to 100 s and a stop), skipped without a server; the row is absent under another driver. In-app with the JACK driver is not tested. Negative control: no locate on start fails.

### DVS, Mackie Control (2026-11-27)

- `ao::dvs_endpoint` (score-addon-ltc): xwax reads two channels of the main audio device, or of a bridged one through its bridge's tap; the clock is the position on the record (minus the lead-in), running while |pitch| > 0.1. Sync row "Control vinyl" (Input, Vinyl, Speed, Lead-in) wherever LTC is offered; receive only.
- Test `score_addon_ltc_dvs_clock`: a Serato 2A signal made in the test as xwax reads it (quadrature 1 kHz tones, one LFSR bit per cycle in the primary's peak) is followed within 0.1 ms at 1× and 1.05×, and a stopped record stops the clock. Negative control: lead-in ignored fails. In the document, the row makes a clock under `score:/sync/<audio>/dvs`.
- Mackie Control needs no row: the MCU device already drives the transport from its buttons and shows the time on its display through `Process::RemoteControlInterface`. Its display shows hours:minutes:seconds:ms, not the project's timecode.

### Video timecode, AJA (2026-11-27)

- `ossia::sync::frame_timecode_endpoint` (libossia): `received(label, host_ns)` from a capture thread makes a clock (a frame later than its label, running on consecutive labels); `label_at(host_ns, rate)` gives an output the label of a frame going out where the leading timeline is (with an offset), nothing when no timeline leads. The timeline point crosses threads in a seqlock.
- `to_smpte12m` / `from_smpte12m`: the SMPTE 12M time address that LTC, VITC and RP188 carry, BCD, drop-frame in bit 10 of the low word; frame pairs above 30 fps (the pair flag is not written). `nearest_frame_rate(fps)`.
- score-addon-videoio (worktree on `feature/sync-timecode`, now built here): the Direct Video input and output devices own a `frame_timecode_endpoint`; AJA's settings carry it. `CaptureSession::readTimecodes` feeds it the RP188 it already reads; `AjaOutputBackend` stamps RP188 from it, as the frame will leave after the queued frames, and keeps the free-running count otherwise. Sync row "Video timecode" (`video-timecode`) on AJA devices (`syncDirections`: inputs receive, outputs send), Offset on outputs.
- The free-running count used to set the drop-frame flag at bit 27 of the high word; SMPTE 12M has it at bit 10 of the low word, which `to_smpte12m` now writes. To be checked on a card.
- Tests: `test_unit_frame_timecode_endpoint` (clock from labels, labels from a timeline with offset and drop-frame, 12M words against the standard layout and round trips over a day at 24, 30, 29.97DF, frame pairs at 50); "a Direct Video input with AJA gives the timecode of its frames" (factory, directions, the device's own endpoint, an output's label with offset). Negative control: a label taken at its start, not a frame later, fails.
- Not verified on hardware: there is no AJA card on this machine; the AJA test boxes take commits, not patches. DeckLink: the add-on builds it only on Windows (COM headers from `widl`), so it is not wired.
- Loading a default Direct Video input (AJA, GPU-direct on) in the headless test application crashes on this machine (no card); the test makes the device without connecting it. Not investigated.

### Link: Peer role, beat-locked audio (2026-11-28)

- Peer (`binding_role::peer`, Timeline Sync role "Peer"): followed like Follow; on its first tick it starts the endpoint (`share_running`), its own tempo map's changes go out (`share_tempo`, from `base_tempo`, so the tempo it plays to follow is never sent back), and when it goes it stops it. The Link endpoint implements both: tempo always, start and stop with start/stop sync. Peer-bound endpoints are not led by the root. Tests: a peer joining, sharing 120→150 once, following a session at 165 without sending it back, stopping (`test_unit_sync_runtime`); the Link session receiving them (`test_unit_link_endpoint`); a Peer process keeping the root from leading (`test_integration_sync_document`). Negative control: sharing the played tempo sends it 38 times.
- Beat-locked Link Audio: `link_audio_receiver(…, beat_delay_ms, quantum)` holds each buffer until `beat_delay_ms` after its beat time in this session: it measures how late buffers arrive after their beat (smoothed) and asks its bridge (`audio_bridge::request_target`, picked up by the reader) for that latency. The Link device's "Beat delay" setting (Off by default). Score's own sends are stamped with the device's latency offset (`link_audio_sender::send(…, latency)`), as Link Audio expects. Test `test_unit_link_audio_beat_locked`: another process sends the session's beat phase as a sawtooth, heard 30 ms after sending; received with a 60 ms beat delay, every sample is within 1.4–2 ms of the phase 60 ms earlier (threshold 3 ms); without the target requests it is 33 ms off.
- The Link Audio receiver's bridge is prepared for 1024-frame writes (Link Audio buffers are about 125 frames), which lowers its minimum latency from about 250 ms.
- The in-app Link Audio flake, traced further: in a failing run the sending peer has a subscriber but sends no audio packets at all (strace: only discovery traffic). Link resolves a sink's route to a subscriber when the request arrives (`Receivers::receive` → `forPeer`), and the request is renewed every 5 s. Asking again after a second did not help, so it was removed; not root-caused. Link 5.0's arrangement sync: still beta, not started.

### Status display (2026-11-28)

- Every audio parameter that crosses a bridge (GStreamer, libav, NDI, Link Audio) gets `status/latency`, `status/drift`, `status/underruns`, `status/overruns`, refreshed 4 times a second (`Audio::updateBridgeStatus`, from the audio application plug-in's timer; sound cards keep their own `/status`).
- Running out of audio is a warning in the Messages panel, at most once every 5 s per address; losing the clock (a binding going from locked to freewheel or waiting, not a stop) is one, at most once every 2 s per process.
- Device explorer: a device that is the score's clock shows a clock icon, one that sends sync an arrow (`DeviceInterface::syncIndicators`, set by `Sync::DocumentPlugin`, the row refreshed on change).
- Tests: `test_unit_bridge_status`; "audio that crosses a bridge has status nodes", "the device explorer shows the clock and the devices that send", "losing the clock is in the messages, not more than once every 2 s". Negative controls: no status update, no indicators, no rate limits: each fails.

### Host time after a stall; screenshot tour (2026-11-28)

- `host_time_filter` restarts when a reading is more than a buffer (at least 20 ms) off its line. A card that loses time (stall, xrun, the dummy driver capping a late tick at one buffer) made the least-squares line straddle the jump: in the app the tick time ran 215 ms ahead for about 5 s, so a followed clock's fresh samples looked older than the 100 ms limit and the binding sat in freewheel. Test "host_time_filter follows a card that lost time in a stall": 273 ms before, under 5 ms after.
- Hidden test "screenshot tour of the sync features" (`[.tour]`, `SCORE_SYNC_SCREENSHOT_DIR`): device dialogs of every protocol with Sync rows, the Clock button following, the Timeline Sync inspector, the explorer. Review page with the pictures and a comment box per feature: https://claude.ai/artifact/3fT9xi8EiHsbrhLNJv5CEE
- UX to decide: the "sends sync" explorer icon (`arrow_right_on.png`) looks like a tree expand arrow.
- Review build: `lenovo-cachyos:/mnt/score-ableton-link` (branch `review/sync-link`, snapshot commits of the uncommitted work, `refs/wip/sync-review` locally).

### Unification, steps 1-6 (2026-11-28)

Plan: `sync-unification-plan.md`. Decisions D1-D5 and D9 taken by the user; D7 and D8 explained, not decided.

- **Pinned first** (`test_unit_interval_drive`): an interval's speed, the Tempo process's Tempo / Speed / Position inlets, a follower. Two cases written as expected failures confirmed defects of the hub: on a tempo-curve interval at 60 a timecode was followed at twice the speed (B6: the date is not seconds), and a follower plus a driven Speed inlet multiplied into each other (38 relocations in 10 s). Both now pass.
- **One host time per tick:** `Audio::withHostTime` stamps every tick score runs (execution, pause, dataflow clock) from the backend or one filter; `execution_state::host_time_ns`, `exec_state_facade::hostTime()`. HubAction and ExecutionTick lost their own filters.
- **One controller:** the Timecode Synchronizer's algorithm is `ossia::sync::timecode_synchronizer` (libossia). The process (moved to `score-plugin-avnd/AvndProcesses/TimecodeSynchronizer.hpp`, same UUID and c_name) is a shell over it; its outputs are bit-identical to before (golden test against a frozen copy of the old header: 162 configurations × 6000 ticks; a one-character change makes it fail). The history is a fixed ring sized in `prepare`. `jam_sync` added as an option, off. `resync(position)` (D9). The avendish example is deleted (D1). `chase_engine` is deleted.
- **One way into the interval:** `time_interval::set_driven / set_drive_speed`: a follower owns the speed factor, which multiplies the user's speed (never replaces it) with or without a tempo curve; the Speed and Position inlets are ignored while driven and `drive_conflict()` is set (D2). `physical_seconds(date)` / `date_at_physical(s)` integrate the tempo map; `relocations()` counts transports; `quarters()` is the date over the quarter duration.
- **Followers** (`ossia::sync::follower`): read the source at the tick's host time, feed the synchronizer in real seconds (musical sources in seconds at the interval's own tempo, phase-only sources unwrapped near the model), turn its speed into the drive factor so that the interval's real rate is that speed (compensating the user's and the parent's speed), its jumps into locates in physical time, and resync after outside relocations. A stopped source locates the interval exactly; a stopped phase-only source (Link) is not followed. Leading sends physical seconds too (B6 for MTC/LTC out).
  - Design change from the plan: followers run in the pre-pass before the scenario tick, not inside the interval's own tick, because the scenario computes a child's step (`advance_for`) before ticking it.
- **The hub belongs to the execution:** `Execution::Context::syncHub`, run by the engine's tick around the scenario; any process adds bindings to it. HubAction only runs endpoints now.
- **Any process can drive its interval:** avendish `halp::clock_sample` and `avnd::has_clock_output` (a member `clock_out`), `tick_musical::host_time_ns` filled by the ossia binding. score: `ProcessFlags::ClockSource`, `Process::FollowSettings` on the base process model (Drive on by default, the synchronizer's options, offset; serialized, `SetFollowSettings` undoable), `Execution::IntervalDrive`, and in the avnd executor a node layer publishing `clock_out` to a `clock_endpoint` after each run plus a process that starts and stops the drive.
- **One decoder per protocol, LTC and DVS:** `ao::ltc_decoder` and `ao::dvs_decoder` (score-addon-ltc) used by the endpoints and by LTC Input / XWax DVS, which now publish `clock_out`. Behaviour changes: LTC Input's timecode is the frame's real time (drop-frame was up to 60 ms off at minute 9 of each ten), its Auto frame rate is read from the last whole second (it read 25 fps LTC as 24 fps most of the time), and it reports invalid after 500 ms from the host time; DVS clocks carry the record's pitch as their speed; XWax rounds samples to 16 bits instead of truncating.
- Tests: interval drive (8), followers (resync, freewheel/stop, musical, phase, drift) in `test_unit_sync_runtime`, `test_unit_timecode_synchronizer`, `test_unit_tick_host_time`, `score_addon_ltc_input`, DVS speed and XWax clock in `score_addon_ltc_dvs_clock`. Each guard negative-controlled.

### Unification, steps 6-10 (2026-11-28)

- **Step 6:** Timeline Sync uses the process follow settings (`ProcessFlags::ClockFollower`: the shared widget without the Drive toggle) and can follow a process's clock (`clockProcess`, `SetClockProcess`). `Execution::ProcessClocks` gives one clock endpoint per process to whoever asks first. The Clock menu lists every clock process as "process (interval)". Two followers on one interval: the first drives it, the other shows `chase_state::conflict`. Conflicts (a second follower, the Tempo inlets while driven) count on `time_interval::drive_conflicts()`; the interval header gets a red frame while they go on. Tests: `test_integration_process_clock_drive` (LTC from a Sound process in the root drives an LTC Input's child interval; Drive off; undo), the two-followers case in `test_unit_sync_runtime`.
- **Step 7:** MIDI Sync In moved to `AvndProcesses/MidiSyncIn.hpp` (same UUID, ports, Clock out stage) on libossia's `mtc_decoder` and `midi_clock_decoder` (which gained an averaging window, an initial tempo and `snap_first`), with a clock output. Behaviour change: the first clock after Start or Continue is the position itself, as the MIDI spec has it; the old object counted it. `MIDIClockEngine.hpp` moved to libossia as `sync/midi_clock_engine.hpp` (namespace `ossia::sync::midi_clock`, the GPL header dropped: relicensed to libossia's LGPL); the MIDI endpoint generates its clock with `timeline_clock` in quarter time and locates on the next sixteenth; `generate_midi_clock` is gone. `ao::ltc_encoder` is shared by the LTC endpoints and the LTC Generator, which now follows jumps, goes silent when stopped and changes rate live (`score_addon_ltc_generator`).
- **Step 8:** a source can be `engine_locked` (JACK): followers locate it to the sample and never chase. JACK client mode is a follow binding of the root on a `jack_endpoint` made by the execution tick; the `position_in_frames` block of `ExecutionTick` is gone, and with it B6 for JACK. The JACK status no longer stops the graph from ticking: a stopped transport holds the root still. Test: `test_integration_jack_transport_follow` against the running JACK server.
- **Step 9:** `ossia::sync::osc_commands` (JSON, `{cue}` / `{list}` / `{smpte}`), shipped in the user library's `Sync/OSC/` (score, QLab, Eos; copies in `tests/fixtures/sync/osc`, checked equal to the library's when it is there). The OSC commands row lists the files of the packages and the user library.
- **Step 10:** echo suppression (`endpoint::expect_echo`, set by the router, consumed by `lead_tick` / `lead_stop`); real bar / beat / subdivision for remote controllers, and the MCU's SMPTE/Beats display. MIDI board draft reworded.
- **Link Audio flake, investigated, not fixed:** in 3 of 4 runs the in-app test's peer is found within a second, Link counts 1 peer and the channel is listed, but `LinkAudioSource` never calls back, even when subscribed again every 500 ms. The unit loopback never fails. Not score's side as far as this goes; next is to trace Link Audio's own channel requests.

### Moved to the MIDI board (ossia/ GitHub project 45)

- Drafts "Sync: MIDI sync output allocates on the audio thread" and "Sync: sample-accurate MTC and MIDI clock output".

## Remaining, in order

1. Endpoints: AJA on a card; DeckLink timecode (Windows build); OSC commands described by files of the user library instead of the namespaces compiled in. The add-on's own LTC Generator process keeps its FIXMEs (transport, live frame rate).
2. Link: the in-app Link Audio flake; 5.0's arrangement sync when it leaves beta.
3. The plan's points left as they are (lock state on the Clock button, chase options per process, `score:/sync/<device>`, no Transport / Timecode Format processes, JACK transport combo, MCU display): to decide.
4. Register `3rdparty/link` as a libossia submodule (left untracked so as not to touch the index). Its `modules/asio-standalone` submodule does not need to be checked out.

Known limits:
- Following a timecode clock locates the interval there: an interval with an infinite max plays on past its nominal end, one with a max or a rigid one ends at it (`time_interval::start` now stops only past a finite max).
- NDI audio frames keep the SDK's own timecode.
- The MIDI command endpoints' `locate` parameter reads 25 fps timecode.
- `test_integration_sync_document`'s Link Audio case fails about half the time on ai-workstation-01 (20+ interfaces: Docker, Tailscale, veths). Traced 2026-11-27: the peer's sink gets a subscriber and commits every buffer, score's receiver is created once and its callback never runs, so the buffers never reach score's socket. Same rate with standalone asio and Boost.Asio, alone or after other cases; the forked `test_unit_link_audio_loopback` passes 8/8. Not yet root-caused inside Link's per-interface gateways.
- MIDI sync output is written at buffer granularity: the per-message times `generate_mtc` / `generate_midi_clock` compute are not passed to libremidi scheduling yet, and `write` allocates a `libremidi::message` on the audio thread.
