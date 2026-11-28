# Unified Show Control: Protocol Survey and C++23 API Specification

Nov 22, 2026 · @Jean-Michaël

## Purpose and scope

Four open protocols define a fixed vocabulary for cue triggering and transport: MIDI Show Control (MSC), MIDI Machine Control (MMC), Art-Net ArtTrigger and Ableton Link. A fifth, the MIDI 2.0 Transport Control and Location Profile, is nearing completion. This spec defines a C++23 API, `sc::`, that wraps all of them behind one `std::variant` message type and three time domains: SMPTE, musical and seconds.

The document covers three things:

- **The research.** A survey of show control network protocols, their common traits, and the subset that carries standardized Go / Play / Stop semantics.
- **The vocabulary.** What locate, shuttle, jog, scrub, chase, loop and punch mean, and how each protocol spells them.
- **The design.** The API, how every protocol maps onto it, the open questions and an implementation plan.

In scope: cue triggering, transport control, tempo sync, timecode distribution, and show and scene recall. Out of scope, except as context: lighting levels (DMX, sACN), media transport (NDI, AES67, Link Audio) and position tracking (PSN, OTP). Those carry data, not commands.

Status: draft. The API compiles in principle but has no implementation or tests yet. Hex values recalled rather than read from a spec are marked for verification.

## The questions asked

Eleven questions shaped this work. Each one narrowed the field or pushed the design a step further:

1. **Survey.** Which standard show control network protocols could a piece of software integrate, and what do they have in common?
2. **Narrowing.** Which protocols carry *standardized* cue triggering and Play / Pause / Stop messages? Generic carriers such as OSC or MIDI notes, where users define their own messages, don't count.
3. **Ableton Link.** Isn't Link one of them?
4. **Deeper research.** Is there really nothing else?
5. **Art-Net.** Doesn't Art-Net have a feature for this? (It does: ArtTrigger.)
6. **Vocabulary.** What separates jog, scrub, chase, sync, locate, go-to and shuttle?
7. **First design.** A generic protocol, shaped like an OSC tree, that all the others map onto.
8. **Second design.** The OSC tree is unwieldy. What would a small, clean C++23 API look like instead?
9. **Musical time.** Link thinks in beats, not SMPTE. How can transport support both?
10. **Update, November 2026.** What has changed since the first round of research?
11. **This document.** Update the header and write the whole plan down.

**Corrections made along the way.** The first answers missed several things, all fixed in this document:

- Ableton Link, Art-Net ArtTrigger, Network MIDI 2.0 (UDP) and ESTA's Object Transform Protocol (OTP) were all left out at first.
- Some MSC command-format codes were wrong, and some MSC and MMC commands were missing from the earlier tables.

## Survey of show control network protocols

Thirty-odd protocols carry show data in practice. Most move *levels*, *time* or *media*. Only a handful carry *commands* with fixed meanings. The table groups them by family; the bold rows are the ones this API wraps directly.

| Protocol | Family | What it carries | Transport | Owner / standard |
| --- | --- | --- | --- | --- |
| **[MIDI Show Control (MSC)](https://en.wikipedia.org/wiki/MIDI_Show_Control)** | MIDI | Cue commands (GO, STOP, LOAD, FIRE…) per subsystem | MIDI SysEx over DIN, USB, RTP-MIDI, Network MIDI 2.0 | MMA, 1991; v1.1 adds two-phase commit |
| **[MIDI Machine Control (MMC)](https://en.wikipedia.org/wiki/MIDI_Machine_Control)** | MIDI | Transport commands (Play, Stop, Locate, Shuttle, Step…) | MIDI SysEx | MMA |
| **[MIDI Time Code (MTC)](https://en.wikipedia.org/wiki/MIDI_timecode)** | MIDI / timecode | SMPTE position as quarter-frame and full-frame messages | MIDI | MMA |
| **MIDI Clock + Song Position Pointer** | MIDI / tempo | 24 PPQN ticks, Start / Stop / Continue, position in 16th notes | MIDI system real-time | MMA |
| MIDI notes / CC / program change | MIDI | Untyped triggers and values; meaning set per device | MIDI | MMA |
| [RTP-MIDI (AppleMIDI)](https://en.wikipedia.org/wiki/RTP-MIDI) | MIDI transport | MIDI 1.0 over RTP with sessions and loss recovery | UDP, two ports, Bonjour | IETF RFC 6295 + Apple session protocol |
| [Network MIDI 2.0 (UDP)](https://midi.org/network-midi-2-0) | MIDI transport | UMP (MIDI 1.0 and 2.0) with discovery and sessions | UDP | MIDI Association / AMEI, Nov 2024 |
| MIDI 2.0 Transport Control and Location Profile | MIDI 2.0 profile | Transport, record arm, cycle markers, punch points | MIDI-CI over any MIDI 2.0 transport | MIDI Association, in progress |
| **SMPTE LTC** | Timecode | 80-bit frame words as an audio signal | Audio (XLR) | SMPTE 12M |
| **Art-Net ArtTimeCode** | Timecode | SMPTE position | UDP 6454 | Artistic Licence |
| **Art-Net ArtTrigger** | Lighting network | Macro, soft-key and show-file triggers | UDP 6454 | Artistic Licence |
| [Art-Net 4 (ArtDmx, ArtPoll…)](https://art-net.org.uk/downloads/art-net.pdf) | Lighting | DMX universes, discovery, RDM tunnelling | UDP 6454 | Artistic Licence, royalty-free with OEM code |
| DMX512-A | Lighting | 512 8-bit slots per universe, about 44 Hz | RS-485 | ANSI E1.11 |
| RDM | Lighting | Discovery, addressing, monitoring over DMX | RS-485, half-duplex | ANSI E1.20 |
| sACN | Lighting | DMX universes with priority and sync | UDP multicast 5568 | ANSI E1.31-2026 (IPv4 + IPv6) |
| **[OSC](https://en.wikipedia.org/wiki/Open_Sound_Control)** | Generic messaging | Typed messages on a path namespace; meaning set per app | UDP, TCP, SLIP | CNMAT, 1.0 (2002), 1.1 |
| [OSCQuery](https://github.com/Vidvox/OSCQueryProposal) | Generic messaging | Discovery and description of an OSC namespace | HTTP + WebSocket | Vidvox / ossia proposal |
| [ADM-OSC](https://aes2.org/publications/elibrary-page/?id=22722) | Audio objects | A fixed OSC namespace for spatial audio object positions | OSC | Industry group, v1.0 (2024) |
| [CITP / MSEX](https://plsn.com/articles/video-digerati/citp-is-msexy-1/) | Media servers | Thumbnails, preview streams, library browsing, patch | UDP multicast discovery + TCP | Open, originally Capture |
| NDI | Video | Video, audio and metadata with discovery | IP | Vizrt, free SDK |
| [PosiStageNet (PSN)](https://github.com/vyv/psn-cpp) | Tracking | Tracker position, orientation, speed | UDP multicast 56565 | VYV + MA Lighting, open |
| [OTP](https://www.livedesignonline.com/news/twenty-two-esta-draft-standards-review-four-newly-published) | Tracking | Object position, orientation, velocity | UDP, ACN subset | ANSI E1.59-2021 (R2025) |
| [RTTrP](https://rttrp.github.io/RTTrP-Wiki/SPAT.html) | Tracking | Motion (RTTrPM) and lighting (RTTrPL) tracking data | UDP | CAST / BlackTrax, open |
| [AES67](https://aimsalliance.org/aes67-faq/) | Audio | Multichannel audio streams, PTP clocked | RTP / UDP | AES |
| [AES70 (OCA)](https://ocaalliance.com/what-is-aes70/) | Audio control | Object model for control, monitoring, connection management | TCP (OCP.1), UDP | AES, 2016; AES70-2024 |
| Dante | Audio | Audio streams; AES67 mode | IP | Audinate, proprietary |
| [Link / Link Audio](https://ableton.github.io/link/) | Tempo | Shared tempo, beat phase, start/stop; audio channels since 2026 | UDP, peer-to-peer | Ableton, open source (GPL) |
| [PJLink](https://www.beckhoff.com/en-en/industries/av-and-media-technology/audio-and-video-control/) | Displays | Projector power, input, mute, status | TCP 4352, text | JBMIA |
| [TSL UMD](https://tslproducts.com/wp-content/uploads/Manuals/Control/tsl-umd-protocol.pdf) | Broadcast | Tally lights and under-monitor labels | Serial, UDP, TCP | TSL, de facto (v3.1 to v5) |
| **[Sony 9-pin (P2) / VDCP / AMP](https://en.wikipedia.org/wiki/9-Pin_Protocol)** | Broadcast deck control | Play, stop, cue-up to timecode, jog / var / shuttle, preroll, chase; VDCP adds clip cueing for disk servers | RS-422 serial; AMP also over IP | Sony (de facto, 1980s); VDCP derived from it; AMP by Blackmagic |
| GPI / contact closure | Hardware | One bit: closed = trigger | Wire | None |
| [EtherCAT](https://en.wikipedia.org/wiki/EtherCAT) | Automation | Cyclic process data, distributed clocks | Raw Ethernet 0x88A4 | ETG, IEC 61158 |
| CAN | Automation | Prioritized short frames | Two-wire bus | ISO 11898 |
| DALI / KNX | Building | Architectural dimming and scenes / building automation | Two-wire bus, gateways | IEC 62386 / ISO/IEC 14543 |
| [E1.73 UDR](https://tsp.esta.org/new/news/news_details.php?newsID=726) | Device description | Machine-readable fixture and device models | File format | ESTA, draft (8 parts) |

Two families matter less for command work than they appear to. Lighting data protocols (DMX, sACN, ArtDmx) are often abused for triggering: a channel value selects a cue. That works, but the meaning lives in a patch sheet, not in the protocol. Tracking protocols (PSN, OTP, RTTrP) are continuous state streams, closer to timecode than to commands.

## Common characteristics

Most of these protocols share five traits: real-time over reliable delivery, a hierarchical address space, a master or publisher model, discovery as an add-on, and timecode as the shared spine.

**By function**

| Function | Protocols |
| --- | --- |
| Cue triggering | MSC, ArtTrigger, OSC (vendor namespaces), MIDI notes / CC, GPI |
| Transport control | MMC, Link start/stop, MIDI Clock Start / Stop / Continue, MIDI 2.0 Transport profile |
| Continuous time | MTC, LTC, ArtTimeCode, MIDI Clock + SPP, Link beat timeline |
| Levels and parameters | DMX, sACN, ArtDmx, MSC SET, AES70, OSC |
| Device management | RDM, ArtPoll, AES70, PJLink, OSCQuery, MIDI-CI |
| Position | PSN, OTP, RTTrP, ADM-OSC |
| Media | NDI, CITP/MSEX, AES67, Dante, Link Audio |
| Status and tally | TSL UMD, MMC responses, AES70, CITP |

**By transport**

| Transport | Protocols |
| --- | --- |
| Serial (RS-485, MIDI DIN, audio) | DMX, RDM, MIDI 1.0 family, LTC |
| UDP unicast or broadcast | Art-Net, OSC, RTP-MIDI, Network MIDI 2.0 |
| UDP multicast | sACN, PSN, AES67, CITP discovery, Link |
| TCP | CITP data, AES70 (OCP.1), PJLink, OSC (optional), OSCQuery |
| Raw Ethernet | EtherCAT |

**Shared patterns**

- **UDP first.** Lost packets are tolerated or patched over by redundancy: Network MIDI 2.0 repeats commands as forward error correction, RTP-MIDI keeps a recovery journal. TCP appears only for configuration and bulk data.
- **Hierarchical addressing.** Device ID and command format in MSC; Net / Sub-Net / Universe in Art-Net; cue list / cue path in MSC; path segments in OSC.
- **One sender, many receivers.** MSC, MMC, DMX and timecode are master to slave. Link is the only peer-to-peer protocol in the set: any peer can change the tempo or press stop.
- **Discovery added later.** ArtPoll, sACN universe discovery, PSN server announcements, Bonjour for RTP-MIDI, MIDI-CI, AES70 discovery.
- **The move to two-way.** DMX gained RDM, MSC 1.0 gained 1.1's two-phase commit, MIDI 1.0 gained MIDI-CI, OSC gained OSCQuery.
- **Timecode as the spine.** Nearly every command system can be slaved to SMPTE time, and most tracking and media protocols carry timestamps of their own.

## Protocols with standardized cue and transport semantics

Five open protocols fix the *meaning* of their cue or transport messages: MSC, MMC, ArtTrigger, Link (from v3) and MIDI Clock with Song Position Pointer. A sixth, the MIDI 2.0 Transport Control and Location Profile, is nearing completion. Sony 9-pin and VDCP are fixed-vocabulary deck-control protocols too, but proprietary de facto standards.

| Protocol | Start / stop | Cue or macro IDs | Locate | Variable speed | Tempo | Feedback | Topology |
| --- | --- | --- | --- | --- | --- | --- | --- |
| MSC 1.0 / 1.1 | GO, STOP, RESUME, GO\_OFF | Cue + list + path, macros | No (clock set only) | No | No | 1.1 only (two-phase) | Master to devices, groups, all-call |
| MMC | Play, Stop, Pause, Deferred Play | No | Yes, SMPTE + subframes | Shuttle, Variable Play, Step | No | Response messages (sub-ID 07) | Master to devices |
| Art-Net ArtTrigger | Via soft keys (device-defined) | Macro number, show number | No | No | No | No | Controller to nodes |
| Ableton Link v3 | Start, stop (quantized) | No | No | No | Shared BPM, phase, quantum | Shared session state | Peer to peer |
| MIDI Clock + SPP | Start, Stop, Continue | No | Yes, in 16th notes | No | 24 PPQN ticks | No | Master to slaves |
| MIDI 2.0 Transport profile | Yes | Markers | Yes (unit not public) | Unknown | Unknown | MIDI-CI, two-way | Controller to Function Block |
| Sony 9-pin / VDCP | Play, Stop, Standby | VDCP clip IDs | Cue-up to timecode | Jog, Var, Shuttle | No | Status sense | Controller to deck |

### MIDI Show Control

Message shape: `F0 7F <device_ID> 02 <command_format> <command> <data> F7`. Device IDs 00–6F address one device, 70–7E a group and 7F all devices. Cue, list and path are ASCII digits with `2E` for the decimal point, separated by `00`. So cue 17.5 in list 2 is `31 37 2E 35 00 32`.

The command format names the target subsystem by its high nibble: 01 lighting, 10 sound, 20 machinery, 30 video, 40 projection, 50 process control (fog, haze, water), 60 pyro, 7F all types. Each family has sub-types, such as 02 moving lights or 41 film projectors. The earlier OSC draft gave machinery, video, projection, process control and pyro the wrong codes; these are the corrected ones.

| Hex | Command | Data | Meaning |
| --- | --- | --- | --- |
| 01 | GO | cue, list, path (all optional) | Run a cue, or the next cue |
| 02 | STOP | cue, list, path | Halt running cue(s) |
| 03 | RESUME | cue, list, path | Continue halted cue(s) |
| 04 | TIMED\_GO | time, cue, list, path | GO with an override time |
| 05 | LOAD | cue, list, path | Put a cue in standby |
| 06 | SET | control number (14-bit), value (14-bit), time | Set a fader or parameter |
| 07 | FIRE | macro number (7-bit) | Run a macro |
| 08 | ALL\_OFF | none | Release everything, restorable |
| 09 | RESTORE | none | Undo ALL\_OFF |
| 0A | RESET | none | Return to the top of the show |
| 0B | GO\_OFF | cue, list, path | Release one cue |
| 10 | GO/JAM\_CLOCK | cue, list, path | GO and jam the clock to the cue's time |
| 11 / 12 | STANDBY\_+ / STANDBY\_- | list | Move the standby cue forward / back |
| 13 / 14 | SEQUENCE\_+ / SEQUENCE\_- | list | Move to the next / previous parent cue |
| 15 / 16 / 17 | START / STOP / ZERO\_CLOCK | list | Control a list's internal clock |
| 18 | SET\_CLOCK | time, list | Set a list's clock |
| 19 / 1A | MTC\_CHASE\_ON / OFF | list | Slave a list's clock to MTC |
| 1B / 1C | OPEN / CLOSE\_CUE\_LIST | list | Activate / deactivate a list |
| 1D / 1E | OPEN / CLOSE\_CUE\_PATH | path | Activate / deactivate a path |
| 20–26 | STANDBY, STANDING\_BY, GO\_2PC, COMPLETE, CANCEL, CANCELLED, ABORT | checksum, sequence, cue data | MSC 1.1 two-phase commit for safety-critical gear |

Codes 18–1E and 20–26 are recalled from the MSC 1.0/1.1 specification, not read from it this round. Check them against the [specification PDF](http://www.richmondsounddesign.com/docs/midi-show-control-specification.pdf) before implementing.

### MIDI Machine Control

Message shape: `F0 7F <device_ID> 06 <command> [data] F7`; responses use sub-ID `07`. Locate is `44 06 01 hr mn sc fr ff`: a full SMPTE address including subframes (1/100 frame).

| Hex | Command | Meaning |
| --- | --- | --- |
| 01 | Stop | Stop transport |
| 02 | Play | Play at normal speed |
| 03 | Deferred Play | Play once a pending locate finishes |
| 04 / 05 | Fast Forward / Rewind | Wind at the device's fast speed |
| 06 / 07 | Record Strobe / Record Exit | Punch in / punch out |
| 08 | Record Pause | Enter record-ready pause |
| 09 | Pause | Hold position |
| 0A | Eject | Unload media |
| 0B | Chase | Follow incoming timecode |
| 0D | MMC Reset | Return to default state |
| 40 / 42 | Write / Read | Set or query information fields; track arming is a Write to the Track Record Ready field |
| 44 | Locate | Go to a time or a stored locate point |
| 45 | Variable Play | Play at a signed speed |
| 46 | Search | Variable speed with picture, for spotting |
| 47 | Shuttle | Signed variable speed |
| 48 | Step | Move by a signed number of frames (jog) |

The earlier table listed Reset as `0F` and Record Ready as `08`. The corrected values are above. Codes 45–48 and the information fields come from the MMC specification (MMA RP-013) as recalled, so verify them before implementing.

### Art-Net ArtTrigger

ArtTrigger is OpCode `0x9900`: OEM code (16-bit), Key, SubKey and a 512-byte payload. With OEM `0xFFFF` the keys are generic. With any other OEM code, Key and SubKey belong to that manufacturer.

| Key | Name | SubKey |
| --- | --- | --- |
| 0 | KeyAscii | An ASCII character, as if typed |
| 1 | KeyMacro | Macro number |
| 2 | KeySoft | Soft-key number; the device decides what it does (DMXKing maps them to play, stop, record) |
| 3 | KeyShow | Show-file number |

The earlier draft called Key 2 "transport". It is really a soft key whose meaning each device sets, so transport through ArtTrigger needs a per-device mapping.

### Ableton Link

Link shares four things across a session: tempo, a beat timeline (beats as a double at a host time), phase relative to a quantum, and since v3 a start/stop state. Start/stop is opt-in and follows user actions only; each peer starts at its own next quantum boundary, so peers do not start at the same instant. Link Audio (2026) adds audio channels on the same timeline. There are no cue IDs and no locate.

### MIDI Clock and Song Position Pointer

`F8` ticks at 24 per quarter note, plus Start `FA`, Continue `FB` and Stop `FC`. Song Position Pointer `F2 lsb msb` locates in 16th notes ("MIDI beats") while stopped. It is the oldest musical-time transport and the one most hardware still speaks.

### MIDI 2.0 Transport Control and Location Profile

A Function Block profile covering transport control, record arm, cycle markers and punch in/out points. It is meant to replace Mackie Control. As of May 2026 it was "nearing completion"; the command set and time format are not public yet.

### Sony 9-pin and VDCP

The Sony 9-pin (P2) protocol runs on RS-422, and many disk and SSD recorders still emulate it. Commands are two bytes plus data: `20 01` Play, `20 10` Fast Forward, `20 20` Rewind, `2X 11` Jog forward, `2X 12` Var forward, `2X 13` Shuttle forward, `24 31` Cue up with data, `20 30` Preroll. Speed is logarithmic: tape speed = 10^((N/32) − 2). [VDCP](https://wwwapps.grassvalley.com/manuals/k2_summit_v9.8.4/core/x-cc/content/topic/k2/protocol/c_VDCPUsing.html) extends it for broadcast playout servers; Blackmagic's AMP is a modern dialect. Show controllers such as [Medialon](https://portal.7thsense.one/medialon-help/mxmSonyRS422.html) and DAWs such as [Pro Tools](https://avid.com/products/pro-tools-machinecontrol) speak it. It is the richest jog/var/shuttle vocabulary of any protocol here.

### The grey zone

These have fixed vocabularies, but each belongs to one vendor or only carries other protocols:

- **Vendor OSC namespaces.** ETC Eos (`/eos/cue/1/fire`) and QLab (`/cue/17/start`, `/go`, `/panic`) are stable and documented, but they don't interoperate without translation.
- **Mackie Control / HUI.** The de facto DAW control-surface protocol, built from MIDI notes; the MIDI 2.0 profile targets it.
- **Show-controller APIs.** Alcorn McBride, Medialon, Pharos, Crestron, Extron, QSC.
- **Carriers.** RTP-MIDI and Network MIDI 2.0 carry MSC, MMC and MTC but add no commands of their own.
- **GPI / contact closure.** One bit with no vocabulary, yet still a common GO.

## Timeline navigation vocabulary

The navigation terms differ in one respect: what drives the playhead. It can be an absolute target, a fixed speed, a speed the user varies, a position the user varies, or another machine's clock. The terms come from tape transports and kept their meaning in digital systems.

| Term | What it does | Driven by | Output while moving | Spelled as |
| --- | --- | --- | --- | --- |
| Locate / go-to | Jump to an absolute position, then stop there | Target position | None (a silent seek) | MMC Locate `44`; Sony Cue up `24 31`; SPP |
| Cue-up | Locate, then park ready to play | Target position | None | Sony Cue up; MMC Locate + Deferred Play |
| Pre-roll | Locate a set time *before* a target, then play into it | Target + offset | Real time once rolling | Sony Preroll `20 30` |
| Play | Run forward at 1× | Fixed speed | Real time | MMC Play; MIDI Start / Continue; Link start |
| Quantized start | Play from the next quantum boundary (a bar, say) | Tempo grid | Real time | Link start/stop sync |
| Varispeed / variable play | Play at a set, sustained speed other than 1× | Fixed speed | Real time, pitch-shifted | MMC Variable Play `45`; Sony Var `2X 12` / `2X 22` |
| Shuttle | Scan at a speed the user sets, until it changes | Velocity | Fast scan, both directions | MMC Shuttle `47`; Sony Shuttle `2X 13` / `2X 23` |
| Jog | Step by discrete frames (or beats), stopping between | Position deltas | Per step, if any | MMC Step `48`; Sony Jog `2X 11` / `2X 21` |
| Scrub | Playhead follows the hand 1:1 with continuous audio | Absolute position stream | Continuous, both directions | No dedicated message; a stream of locates or jogs |
| Search | Variable-speed scan that keeps the picture | Velocity | Picture held | MMC Search `46` |
| Chase / sync | Follow an external clock: locate, lock, then hold lock | Incoming timecode or beat clock | Real time, slaved | MMC Chase `0B`; MSC MTC\_CHASE\_ON; Sony Chase |
| Freewheel | Keep running when chased timecode drops out, for a set time | Last known speed | Real time | Device setting |
| Pause | Halt, keep the position, ready to resume at once | Hold | None | MMC Pause `09`; MSC STOP (for cues) |
| Stop | Halt; may release the transport or reset | None | None | MMC Stop `01`; MIDI Stop `FC`; Link stop |
| Loop / cycle | Repeat a region between two points | Region bounds | Real time, wraps | MIDI 2.0 Transport profile cycle markers |
| Punch in / out | Record only between two points while playing | Region bounds | Real time, recording | MMC Record Strobe / Exit; MIDI 2.0 profile punch points |

Three distinctions are easy to blur:

- **Shuttle versus jog.** Shuttle sets a *velocity* and the transport keeps moving. Jog sends *displacements* and the transport stops after each. Many controllers do both from one wheel: turned slowly it jogs, turned fast it shuttles.
- **Jog versus scrub.** Jog moves in quantized steps and may be silent between them. Scrub tracks a continuous position and plays the audio at whatever speed and direction the hand moves. That is the tape-rocking sound.
- **Var versus shuttle.** On broadcast decks, Var is a sustained, broadcast-quality speed change that stays in sync. Shuttle is a fast search. Both carry a signed speed, but a receiver treats them differently.

## Updates since the first round of research

MSC, MMC, Art-Net 4, ArtTrigger and OSC 1.1 are unchanged. The one change that affects this design is the MIDI 2.0 Transport Control and Location Profile, which brings cycle markers and punch points into a standard for the first time. The entry for November 2024 predates the first research; it was missed then.

| Date | Item | What changed |
| --- | --- | --- |
| Jul 2026 | [ESTA publishes five standards](https://www.abtt.org.uk/?p=58459) | Includes E1.37-4-2026, RDM file transfer and firmware upload |
| May 2026 | [MIDI 2.0 profiles at SUPERBOOTH26](https://midi.org/superbooth26-shows-midi-2-0-becoming-reality) | Transport and Location profile "nearing completion"; Macro Control profile to follow |
| May 5, 2026 | [Ableton Live 12.4 ships Link Audio](https://www.ableton.com/en/blog/live-12-4-is-out-now/) | Audio channels on the Link timeline, in the open-source Link repo; still an alpha API |
| Apr–Jun 2026 | [BSR E1.88 FENCE in public review](https://www.abtt.org.uk/?p=57303) | Draft framework for entertainment network cybersecurity |
| Mar 2026 | [ESTA publishes E1.31-2026 and others](https://www.abtt.org.uk/estas-technical-standards-program-updates/) | sACN revision covers IPv6 and IPv4; OTP (E1.59) reaffirmed |
| Mar 2026 | [Next Generation Control Model in review](https://www.usitt.org/news/twenty-two-esta-draft-standards-are-now-in-public-review) | All eight parts of E1.73 (UDR, device description) in public review |
| Feb 17, 2026 | [MIDI 2.0 in Windows 11](https://blogs.windows.com/fr/windowsexperience/2026/02/17/making-music-with-midi-just-got-a-real-boost-in-windows-11/) | Windows MIDI Services brings MIDI 2.0 to the OS |
| Jan 2026 | [DAW Control Profiles at NAMM](https://midi.org/daw-control-profiles-update-at-namm-2026) | Transport/Location, Dynamic Control and Mixing profiles announced to replace Mackie Control |
| Nov 2024 | [Network MIDI 2.0 (UDP) ratified](https://midi.org/network-midi-2-0) | Standard UDP transport for UMP, with discovery, sessions and FEC |

For the API, the profile adds three things to the transport model:

- A cycle (loop) region.
- Punch-in/out points.
- Markers as named locate targets.

The Network MIDI 2.0 work also points to remote management of network endpoints as a future backend concern.

## Design rationale

The API keeps three mental models apart, lets time take three forms, and treats every protocol as a translator to and from one message variant. These choices came out of a draft OSC namespace that proved too unwieldy.

**Three mental models, kept separate**

| Model | Thinks in | Native protocols | Typical devices | Namespace |
| --- | --- | --- | --- | --- |
| Theatrical | Cues in lists and paths, fired by a stage manager | MSC, ArtTrigger, vendor OSC | Lighting desks, sound playback, show controllers | `sc::cue`, `sc::param` |
| Tape machine | A linear timeline, a playhead, a transport | MMC, Sony 9-pin, MIDI 2.0 Transport profile | Media servers, DAWs, recorders | `sc::transport` |
| Musical | A shared tempo grid, beats and bars | Link, MIDI Clock + SPP | DAWs, drum machines, live-coding tools | `sc::tempo` |

A device implements the models it has. A lighting desk needs only `cue`. A media server needs `cue` and `transport`. A DAW needs `transport` and `tempo`. None of the three is forced into another's shape: "GO cue 17" is not a locate, and "start on the next bar" is not Play.

**Three time domains**

SMPTE, musical and seconds positions are different types, held in one `time_position` variant. A `locate`, `loop`, `punch` or `scrub` can target any of them, and the receiver handles whichever it gets. Converting between domains is explicit and returns `std::optional`, because it can fail:

- Musical → seconds needs a tempo and an origin.
- Seconds → MTC fails at 23.976 or 29.97 non-drop, which MTC cannot express.

Devices declare a primary domain, which also defines what one `jog` step means: a frame, a beat or a millisecond.

**Addressing as data, not path**

The OSC draft put the device in the path (`/sc/lighting/cue/go`). The C++ API makes it a value, `device_address`, next to the message. Backends map names to their native IDs: MSC device and group IDs, MMC device IDs, an ArtTrigger OEM code with unicast or broadcast, a Link session.

**Commands and state never share a type**

Commands flow toward devices as `message`. Facts flow back as `state::snapshot` through callbacks. This removes the classic OSC ambiguity between "do this" and "this happened".

**A variant, not a class hierarchy**

Every interaction is one of 28 small value types. Dispatch is `std::visit`, and an unhandled alternative is easy to see. Backends are pure translators: `decode(bytes) → messages` and `encode(message) → bytes?`. They own no sockets or threads, so they can be unit-tested on captured packets.

**How the design evolved**

1. **OSC tree.** A `/sc/{device}/{cue|transport|tempo|…}` namespace with a separate `/sc/state` tree. It was complete but heavy, and its argument conventions were loose.
2. **C++23 API v1.** The same coverage as typed structs in one variant, but SMPTE only.
3. **v2.** Polymorphic time (SMPTE, musical, seconds), after the observation that Link has no SMPTE, plus `quantized_start`.
4. **v3, this spec.** Loop, punch and markers from the MIDI 2.0 profile; pre-roll and cue-up; cue paths, MSC SET, list and path actions, and MSC 1.1 two-phase commit; subframes and the full frame-rate set.

## C++23 API specification (v3)

The API is one header, `show_control.hpp`, in namespace `sc`. It defines:

- Time types and identifiers.
- A 28-alternative `sc::message` variant with its addressed form.
- Device state snapshots.
- `controller` and `device` interfaces.
- A `backend` translator contract.

It compiles with `g++ 13 -std=c++23 -Wall -Wextra` and no warnings; the function bodies are not written yet.

&#91;embedded content: sc:: architecture · five layers, nine backends\]

Commands flow down from the application through one variant, a router and stateless backends to the wire. Device state flows back up the same path.

### Time

| Type | Fields | Notes |
| --- | --- | --- |
| `frame_rate` | 23.976, 24, 25, 29.97, 29.97 DF, 30, 48, 50, 59.94, 59.94 DF, 60 | MTC carries only 24, 25, 29.97 DF and 30; `nominal_fps`, `is_drop_frame` and `exact_fps` are helpers |
| `smpte_time` | hours, minutes, seconds, frames, subframes (0–99), fps | Subframes match MMC Locate |
| `musical_time` | beats (double), quantum, bpm | Beats since the session origin; `phase()` = beats mod quantum |
| `seconds_time` | seconds (double) | Lowest common denominator |
| `time_position` | `variant<smpte_time, musical_time, seconds_time>` | Used by locate, scrub, loop, punch, marker, timecode |
| `time_range` | start, end | Loop and punch regions |
| `time_domain` | smpte, musical, seconds | What a device or backend speaks |

The conversions `to_seconds`, `to_smpte` and `to_musical` all return `std::optional`.

### Identifiers and addressing

- `cue_id`, `cue_list_id` and `cue_path_id` are strings: "17.5" and "A3" are valid cue IDs.
- `ref_id` is `variant<int, std::string>`, for things that are numbered in one protocol and named in another: macros, shows, scenes, markers, parameters.
- `device_address` targets one device, a named group, or everyone.

### Message catalogue

| Type | Fields | Meaning |
| --- | --- | --- |
| `cue::command` | what (go, stop, resume, load, release, timed\_go, go\_jam), cue?, list?, path?, fade\_time? | Act on one cue, or on the next / all |
| `cue::global_action` | release\_all, restore, reset, standby\_next / prev, sequence\_next / prev | Whole-show operations |
| `cue::list_action` | open / close, list | Activate or deactivate a cue list |
| `cue::path_action` | open / close, path | Activate or deactivate a cue path |
| `cue::macro` | id | Fire a macro |
| `param::set` | control, value (0–1), fade\_time? | Set a fader or parameter |
| `transport::command` | what (play, stop, pause, resume, eject), speed? | Basic transport; speed ≠ 1 is varispeed |
| `transport::locate` | position, preroll\_seconds?, play\_after | Go to, cue up, pre-roll |
| `transport::quantized_start` | quantum? | Start on the next boundary (device level) |
| `transport::shuttle` | speed (−32 … +32) | Sustained variable speed |
| `transport::jog` | steps | Discrete steps in the primary domain |
| `transport::scrub` | position | Playhead follows the controller 1:1 |
| `transport::chase` | enable, source? | Slave to an external clock |
| `transport::record` | start, stop, arm, disarm; track? | Recording and track arming |
| `transport::loop` | range?, enabled? | Cycle region |
| `transport::punch` | range?, enabled? | Auto-punch region |
| `transport::marker` | go\_to, next, prev, add, remove; id?, position? | Named locate targets |
| `tempo::set_bpm` / `set_quantum` | bpm / beats | Session tempo and grid |
| `tempo::start` / `stop` | none | Session-level start and stop (Link) |
| `show::load` / `save` | id / name? | Show files |
| `scene::recall` / `store` | id | Scenes, snapshots, presets |
| `tc::position` | time | Streamed master clock (MTC, LTC, ArtTimeCode, MIDI Clock) |
| `tc::clock_command` | start, stop, zero, jam; jam\_to?, list? | Internal clocks, including MSC's per-list clocks |
| `safety::two_phase` | phase, sequence, cue?, list?, path?, status? | MSC 1.1 standby, confirm, go, complete or abort |

`addressed_message` pairs a `device_address` with a `message`.

### State

`state::snapshot` combines four parts:

- `device`: id, name, type, primary and supported domains, online, error.
- `transport`: mode, position, speed, chase lock, loop and punch ranges with their enabled flags.
- `cue`: current, standby, list, progress.
- `tempo::state`: bpm, phase, quantum, beats, playing, peers.

Transport modes are stopped, playing, paused, recording, shuttling, jogging, locating, chasing and error.

### Interfaces

- **`controller`** sends messages with `send`, `broadcast` and `send_to`. It subscribes with `on_receive`, `on_device_state`, `on_timecode_received` and `on_tempo_changed`.
- **`device`** is what software implements to be controllable: `info()`, `receive(message)` and `snapshot()`.

### Backend contract

- `decode(span<const uint8_t>)` returns zero or more messages. Decoders may be stateful: MTC needs eight quarter-frames before it yields a position.
- `encode(addressed_message)` returns `nullopt` when the protocol can't express the message. It never approximates silently: MMC has no cue concept, so `cue::command` encodes to nothing.
- `caps()` declares the families a backend handles and its time domains. A router uses it to choose a backend and convert time first.
- Configuration belongs to each backend, not to messages. That includes device-name to native-ID maps, MSC command format per device type, ArtTrigger soft-key maps, and the OSC namespace to emit.
- Backends own no I/O. MIDI ports, UDP sockets and the Link SDK sit in a separate layer, so every backend can be tested on captured packets.

### Full listing: `show_control.hpp` v3

This listing is the normative form of the API; the tables above summarize it.

```cpp
#pragma once

// show_control.hpp — Unified Show Control API (v3)

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace sc {

// ─── Time domains ────────────────────────────────────────────────────
//   • SMPTE   — MMC, MTC, LTC, Art-Net TimeCode, Sony 9-pin
//   • Musical — Ableton Link, MIDI Clock + Song Position Pointer
//   • Seconds — generic players, DAWs, media servers

enum class frame_rate : uint8_t {
  fps_23_976,    // 24 × 1000/1001 (not representable in MTC)
  fps_24,
  fps_25,
  fps_29_97,     // non-drop (not representable in MTC)
  fps_29_97df,   // drop-frame
  fps_30,
  fps_48,
  fps_50,
  fps_59_94,
  fps_59_94df,
  fps_60,
};

[[nodiscard]] constexpr int    nominal_fps(frame_rate) noexcept;   // 24, 25, 30, 48, 50, 60
[[nodiscard]] constexpr bool   is_drop_frame(frame_rate) noexcept;
[[nodiscard]] constexpr double exact_fps(frame_rate) noexcept;     // e.g. 30000.0 / 1001.0

struct smpte_time {
  uint8_t    hours     = 0;   // 0–23
  uint8_t    minutes   = 0;   // 0–59
  uint8_t    seconds   = 0;   // 0–59
  uint8_t    frames    = 0;   // 0 … nominal_fps − 1
  uint8_t    subframes = 0;   // 0–99 (1/100 frame; MMC Locate carries these)
  frame_rate fps       = frame_rate::fps_30;

  auto operator<=>(const smpte_time&) const = default;

  [[nodiscard]] double to_seconds() const noexcept;
  [[nodiscard]] static smpte_time from_seconds(double s, frame_rate fps) noexcept;
};

// Beats since an agreed origin (the Link session timeline, or MIDI Start).
// Conversion to seconds assumes a constant bpm since beat 0.
struct musical_time {
  double beats   = 0.0;     // fractional, unbounded
  double quantum = 4.0;     // beats per quantum (4 = one 4/4 bar)
  double bpm     = 120.0;

  auto operator<=>(const musical_time&) const = default;

  [[nodiscard]] double phase() const noexcept;        // beats mod quantum
  [[nodiscard]] double to_seconds() const noexcept;   // beats * 60 / bpm
  [[nodiscard]] static musical_time from_seconds(double s, double bpm, double quantum) noexcept;
};

struct seconds_time {
  double seconds = 0.0;
  auto operator<=>(const seconds_time&) const = default;
};

using time_position = std::variant<smpte_time, musical_time, seconds_time>;

struct time_range {             // loop / cycle, punch, selection
  time_position start{};
  time_position end{};
};

enum class time_domain : uint8_t { smpte, musical, seconds };

// ─── Identifiers ─────────────────────────────────────────────────────

using cue_id      = std::string;     // "1", "17.5", "A3"
using cue_list_id = std::string;
using cue_path_id = std::string;
using ref_id      = std::variant<int, std::string>;   // numbered or named

struct device_address {
  std::string id{};      // empty = not a single device
  std::string group{};   // empty = not a group; both empty = everyone

  [[nodiscard]] static device_address all()                   { return {}; }
  [[nodiscard]] static device_address named(std::string n)    { return {.id = std::move(n)}; }
  [[nodiscard]] static device_address in_group(std::string g) { return {.group = std::move(g)}; }
};

// ─── Cues (MSC, ArtTrigger KeyMacro, vendor OSC) ─────────────────────

namespace cue {
  enum class action : uint8_t {
    go, stop, resume, load, release /* GO_OFF */, timed_go, go_jam /* GO/JAM_CLOCK */,
  };

  struct command {
    action                     what;
    std::optional<cue_id>      cue{};         // nullopt = next / all
    std::optional<cue_list_id> list{};
    std::optional<cue_path_id> path{};
    std::optional<double>      fade_time{};   // seconds, for timed_go

    [[nodiscard]] static command go(cue_id c = {}, cue_list_id l = {});
    [[nodiscard]] static command stop(cue_id c = {});
    [[nodiscard]] static command resume(cue_id c = {});
    [[nodiscard]] static command load(cue_id c, cue_list_id l = {});
    [[nodiscard]] static command release(cue_id c = {});
    [[nodiscard]] static command timed_go(cue_id c, double fade, cue_list_id l = {});
  };

  enum class global_action : uint8_t {
    release_all, restore, reset,
    standby_next, standby_prev, sequence_next, sequence_prev,
  };

  struct list_action { enum class what : uint8_t { open, close }; what action; cue_list_id list{}; };
  struct path_action { enum class what : uint8_t { open, close }; what action; cue_path_id path{}; };
  struct macro       { ref_id id; };
}

// ─── Parameters (MSC SET, faders) ───────────────────────────────────

namespace param {
  struct set {
    ref_id                control{};     // MSC control number, or a name
    double                value;         // normalized 0.0–1.0
    std::optional<double> fade_time{};   // seconds
  };
}

// ─── Transport (MMC, Sony 9-pin, MIDI Clock, MIDI 2.0 profile) ────────

namespace transport {
  enum class action : uint8_t { play, stop, pause, resume, eject };

  struct command {
    action                what;
    std::optional<double> speed{};   // play only: ≠ 1 = varispeed
  };

  struct locate {                    // go to, cue up, pre-roll
    time_position         position{};
    std::optional<double> preroll_seconds{};
    bool                  play_after = false;
  };

  struct quantized_start { std::optional<double> quantum; };  // device-level
  struct shuttle         { double speed; };          // −32 … +32, 0 = still
  struct jog             { int steps; };             // frames, beats or ms
  struct scrub           { time_position position; };

  struct chase {                     // "ltc-1", "mtc", "link", "artnet-tc", "midi-clock"
    bool                       enable;
    std::optional<std::string> source{};
  };

  struct record {
    enum class what : uint8_t { start, stop, arm, disarm };
    what               action;
    std::optional<int> track{};
  };

  struct loop  { std::optional<time_range> range{}; std::optional<bool> enabled{}; };
  struct punch { std::optional<time_range> range{}; std::optional<bool> enabled{}; };

  struct marker {
    enum class what : uint8_t { go_to, next, prev, add, remove };
    what                         action;
    std::optional<ref_id>        id{};
    std::optional<time_position> position{};   // add; nullopt = playhead
  };
}

// ─── Tempo (session-level, peer-to-peer: Link, MIDI Clock) ────────────

namespace tempo {
  struct state {
    double bpm = 120.0, phase = 0.0, quantum = 4.0, beats = 0.0;
    bool   playing = false;
    int    peers   = 0;
  };
  struct set_bpm     { double bpm; };
  struct set_quantum { double beats_per_quantum; };
  struct start       {};
  struct stop        {};
}

// ─── Show / scene (ArtTrigger KeyShow, scene recall) ───────────────────

namespace show  { struct load   { ref_id id; }; struct save  { std::optional<std::string> name; }; }
namespace scene { struct recall { ref_id id; }; struct store { ref_id id; }; }

// ─── Timecode distribution (MTC, LTC, ArtTimeCode, MIDI Clock, Link) ────

namespace tc {
  struct position { time_position time; };
  enum class clock_action : uint8_t { start, stop, zero, jam };
  struct clock_command {
    clock_action                 what;
    std::optional<time_position> jam_to{};   // jam only (MSC SET_CLOCK)
    std::optional<cue_list_id>   list{};     // MSC per-list clocks
  };
}

// ─── Safety (MSC 1.1 two-phase commit; layout to verify) ──────────────

namespace safety {
  enum class phase : uint8_t { standby, standing_by, go, complete, cancel, cancelled, abort };
  struct two_phase {
    phase                      what;
    uint16_t                   sequence = 0;
    std::optional<cue_id>      cue{};
    std::optional<cue_list_id> list{};
    std::optional<cue_path_id> path{};
    std::optional<uint16_t>    status{};
  };
}

// ─── The unified message ────────────────────────────────────────────

using message = std::variant<
  cue::command, cue::global_action, cue::list_action, cue::path_action, cue::macro,
  param::set,
  transport::command, transport::locate, transport::quantized_start,
  transport::shuttle, transport::jog, transport::scrub, transport::chase,
  transport::record, transport::loop, transport::punch, transport::marker,
  tempo::set_bpm, tempo::set_quantum, tempo::start, tempo::stop,
  show::load, show::save, scene::recall, scene::store,
  tc::position, tc::clock_command,
  safety::two_phase
>;

struct addressed_message {
  device_address target;
  message        msg;
};

// ─── Device state (feedback) ────────────────────────────────────────

namespace state {
  enum class transport_mode : uint8_t {
    stopped, playing, paused, recording, shuttling, jogging, locating, chasing, error,
  };

  struct transport {
    transport_mode            mode = transport_mode::stopped;
    time_position             position{};      // device's native domain
    double                    speed = 0.0;
    bool                      chase_locked = false;
    std::optional<time_range> loop{};
    bool                      loop_enabled = false;
    std::optional<time_range> punch{};
    bool                      punch_enabled = false;
  };

  struct cue {
    std::optional<cue_id>      current{}, standby{};
    std::optional<cue_list_id> current_list{};
    std::optional<double>      progress{};     // 0.0–1.0
  };

  struct device {
    std::string                id{}, name{}, type{};   // type: "lighting", "sound", …
    time_domain                primary_domain = time_domain::smpte;
    std::vector<time_domain>   supported_domains{};
    bool                       online = false;
    std::optional<std::string> error{};
  };

  struct snapshot {
    device       info;
    transport    transport_state;
    cue          cue_state;
    tempo::state tempo_state;
  };
}

// ─── Time conversions (fallible) ────────────────────────────────────

[[nodiscard]] std::optional<double>       to_seconds(const time_position&) noexcept;
[[nodiscard]] std::optional<smpte_time>   to_smpte(const time_position&, frame_rate) noexcept;
[[nodiscard]] std::optional<musical_time> to_musical(const time_position&, double bpm, double quantum) noexcept;

[[nodiscard]] constexpr time_domain domain_of(const time_position& t) noexcept {
  if (std::holds_alternative<smpte_time>(t))   return time_domain::smpte;
  if (std::holds_alternative<musical_time>(t)) return time_domain::musical;
  return time_domain::seconds;
}

// ─── Callbacks (I/O threads only; these allocate) ──────────────────────

using on_message  = std::function<void(const addressed_message&)>;
using on_state    = std::function<void(const state::snapshot&)>;
using on_timecode = std::function<void(const tc::position&)>;
using on_tempo    = std::function<void(const tempo::state&)>;

// ─── Controller / device ─────────────────────────────────────────────

class controller {
public:
  virtual ~controller() = default;
  virtual void send(const addressed_message& msg) = 0;

  void broadcast(message msg) {
    send({.target = device_address::all(), .msg = std::move(msg)});
  }
  void send_to(std::string_view dev, message msg) {
    send({.target = device_address::named(std::string(dev)), .msg = std::move(msg)});
  }

  virtual void on_receive(on_message) = 0;
  virtual void on_device_state(on_state) = 0;
  virtual void on_timecode_received(on_timecode) = 0;
  virtual void on_tempo_changed(on_tempo) = 0;
};

class device {
public:
  virtual ~device() = default;
  virtual state::device   info() const = 0;
  virtual void            receive(const message&) = 0;
  virtual state::snapshot snapshot() const = 0;
};

// ─── Backends: pure translators, no I/O ──────────────────────────────

namespace backends {
  struct capabilities {
    bool cue_commands = false, transport = false, loops_and_punch = false, markers = false,
         timecode = false, tempo_sync = false, show_management = false, parameters = false,
         two_phase = false, state_feedback = false;
    std::vector<time_domain> time_domains{};
  };

  class backend {
  public:
    virtual ~backend() = default;
    virtual std::string_view name() const = 0;
    virtual capabilities     caps() const = 0;
    // Native → unified: zero, one or several messages per packet.
    virtual std::vector<addressed_message> decode(std::span<const uint8_t>) = 0;
    // Unified → native: nullopt = not expressible.
    virtual std::optional<std::vector<uint8_t>> encode(const addressed_message&) = 0;
  };
}

} // namespace sc
```

The listing above is condensed: some short structs sit on one line and comments are trimmed. The attached `show_control.hpp` declares the same types and members.

## Protocol mappings

Every standardized command in MSC, MMC, ArtTrigger, Link, MIDI Clock and Sony 9-pin has an `sc::message` equivalent. Where a protocol lacks a concept, `encode` returns `nullopt`.

### MSC

| MSC | `sc::` message |
| --- | --- |
| GO / STOP / RESUME / LOAD / GO\_OFF | `cue::command` go / stop / resume / load / release |
| TIMED\_GO | `cue::command` timed\_go + fade\_time |
| GO/JAM\_CLOCK | `cue::command` go\_jam |
| SET | `param::set` (14-bit value ↔ 0–1) |
| FIRE | `cue::macro` (int) |
| ALL\_OFF / RESTORE / RESET | `cue::global_action` release\_all / restore / reset |
| STANDBY\_± / SEQUENCE\_± | `cue::global_action` standby\_next / prev, sequence\_next / prev |
| START / STOP / ZERO\_CLOCK | `tc::clock_command` start / stop / zero + list |
| SET\_CLOCK | `tc::clock_command` jam + jam\_to + list |
| MTC\_CHASE\_ON / OFF | `transport::chase` enable, source "mtc" (per list via backend config) |
| OPEN / CLOSE\_CUE\_LIST | `cue::list_action` |
| OPEN / CLOSE\_CUE\_PATH | `cue::path_action` |
| 1.1 STANDBY … ABORT | `safety::two_phase` |
| Device ID / group ID / 7F | `device_address` named / in\_group / all |
| Command format | Derived from the target's `state::device::type` |

### MMC

| MMC | `sc::` message |
| --- | --- |
| Stop / Play / Pause / Eject | `transport::command` stop / play / pause / eject |
| Deferred Play | `transport::locate` play\_after = true |
| Fast Forward / Rewind | `transport::shuttle` +N / −N (N from backend config) |
| Record Strobe / Exit | `transport::record` start / stop |
| Record Pause | `transport::record` start while paused; open question |
| Write (Track Record Ready) | `transport::record` arm / disarm + track |
| Chase | `transport::chase` enable |
| MMC Reset | `cue::global_action` reset |
| Locate (target) | `transport::locate` smpte\_time with subframes |
| Locate (locate point) | `transport::marker` go\_to + int id |
| Variable Play | `transport::command` play + speed |
| Search / Shuttle | `transport::shuttle` |
| Step | `transport::jog` |
| Responses (sub-ID 07) | `state::transport` updates |

### Art-Net

| Art-Net | `sc::` message |
| --- | --- |
| ArtTrigger KeyAscii | `cue::macro` with a one-character string, or a configured mapping |
| ArtTrigger KeyMacro | `cue::macro` (int) |
| ArtTrigger KeySoft | Per-device map, such as soft key 1 → `transport::command` play |
| ArtTrigger KeyShow | `show::load` (int) |
| ArtTrigger, OEM ≠ 0xFFFF | Per-manufacturer plug-in map |
| ArtTimeCode | `tc::position` smpte\_time (Film 24, EBU 25, DF 29.97, SMPTE 30) |

### Ableton Link

| Link | `sc::` message |
| --- | --- |
| Session tempo change | `tempo::set_bpm` |
| Start / stop sync (v3) | `tempo::start` / `tempo::stop` |
| Beat timeline | `tc::position` musical\_time, sampled by the I/O layer |
| Quantum | `tempo::set_quantum`, local to each peer (Link shares phase, not quantum) |
| Peer count | `tempo::state::peers` |

### MIDI Clock and Song Position Pointer

| MIDI | `sc::` message |
| --- | --- |
| F8 clock | `tc::position` musical\_time (24 ticks per beat; bpm estimated) |
| FA Start | `transport::locate` beats = 0, then `transport::command` play (decode yields two messages) |
| FB Continue | `transport::command` resume |
| FC Stop | `transport::command` stop |
| F2 SPP | `transport::locate` musical\_time (16th notes ÷ 4 = beats) |

### Timecode

| Source | `sc::` message |
| --- | --- |
| MTC quarter-frames | `tc::position` smpte\_time, after 8 pieces, + 2 frames to cover assembly |
| MTC full frame | `tc::position`, and `transport::locate` while stopped (backend option) |
| LTC | `tc::position` (decoded from audio by the I/O layer) |
| ArtTimeCode | `tc::position` |

### Sony 9-pin

| 9-pin | `sc::` message |
| --- | --- |
| 20 00 Stop / 20 01 Play | `transport::command` stop / play |
| 20 10 FF / 20 20 Rewind | `transport::shuttle` +N / −N |
| 2X 11 / 2X 21 Jog | `transport::jog` (data → steps) |
| 2X 12 / 2X 22 Var | `transport::command` play + speed |
| 2X 13 / 2X 23 Shuttle | `transport::shuttle` (10^((N/32) − 2)) |
| 24 31 Cue up with data | `transport::locate` |
| 20 30 Preroll | `transport::locate` + preroll\_seconds |
| 20 02 Record | `transport::record` start |
| 20 0F Eject | `transport::command` eject |

### MIDI 2.0 Transport Control and Location Profile (provisional)

The profile's message format isn't public yet, so these rows map features only:

| Profile feature | `sc::` message |
| --- | --- |
| Transport control | `transport::command`, `transport::locate` |
| Record arm | `transport::record` arm / disarm |
| Cycle markers | `transport::loop` |
| Punch in / out points | `transport::punch` |
| Markers / location | `transport::marker` |

### Vendor OSC namespaces (examples)

| OSC | `sc::` message |
| --- | --- |
| QLab `/go`, `/cue/{n}/start`, `/cue/{n}/stop`, `/panic` | `cue::command` go, go + cue, stop + cue; `cue::global_action` release\_all |
| Eos `/eos/cue/{list}/{n}/fire` | `cue::command` go + cue + list |

OSC namespaces are data files for one generic OSC backend, not code: each maps address patterns to message alternatives and back.

## Open questions, risks and plan

The biggest open item is real-time safety: `sc::message` allocates, so it can't be produced on an audio thread as it stands. After that come tempo maps, two unresolved API shapes, and a set of hex codes to verify.

### Open questions

| # | Question | Options | Leaning |
| --- | --- | --- | --- |
| 1 | Real-time safety: `std::string`, `std::variant` of strings and `std::function` allocate | (a) audio-thread code posts to a lock-free queue and never builds messages; (b) a parallel `sc::rt::message` with fixed-capacity strings, cue data being short in MSC anyway | (b) for producers, (a) for callbacks |
| 2 | Tempo maps: `musical_time` → seconds assumes one tempo since beat 0 | Add a `tempo_map` interface passed to conversions, or keep conversions local to backends | Interface, optional |
| 3 | `jog` units are set by the device's primary domain | Keep implicit, or add a unit field (frames, beats, ms) | Add the field in v4 if two backends disagree |
| 4 | `tempo::start` (session) next to `transport::quantized_start` (device) | Keep both, or merge into one with a scope flag | Keep both: Link's start/stop is shared, a device's is not |
| 5 | Shuttle, Search and Var collapse into `shuttle` and play + speed | Add a mode field to `shuttle` | Wait for a receiver that needs it |
| 6 | MMC Record Pause has no clean equivalent | Map to record start while paused, or add `record::what::pause` | Add the enum value |
| 7 | One-way protocols give no feedback (MSC 1.0, ArtTrigger, MIDI Clock) | State only from other channels; mark it stale | Expose a per-device "feedback available" capability |
| 8 | Discovery has no `sc::` surface | Surface ArtPoll, Bonjour, MIDI-CI and Link peers as `state::device` online | Add `on_device_discovered` |
| 9 | Numeric MSC groups versus named groups | Backend config maps names to group IDs 70–7E | Config |

### Facts to verify before writing backends

- [ ] MSC codes 18–1E and the 1.1 two-phase commands 20–26, with their field layout, against the MSC 1.1 PDF.
- [ ] MMC codes 45–48, the Locate subcommands and the information-field layout against MMA RP-013.
- [ ] Sony 9-pin command table and speed encoding against Sony document 9-977-544-13 or a vendor implementation chart.
- [ ] MIDI 2.0 Transport Control and Location Profile message format, once published.

### Risks

- **Vendor drift.** Implementations bend the standards. Some MSC receivers ignore list and path, some refuse the 7F all-call, and CITP peers disagree on ports. Each backend needs per-vendor quirk flags and a test corpus of captured packets.
- **Licensing.** The Ableton Link SDK is GPL-2.0-or-later, so proprietary builds need a licence from Ableton. Art-Net products need an OEM code from Artistic Licence.
- **Specification access.** Sony 9-pin and VDCP aren't freely published, and MIDI 2.0 profiles need MIDI Association access.
- **Profile timing.** If the MIDI 2.0 Transport profile's time format differs from all three `sc::` domains, `time_position` may need a fourth alternative (ticks).

### Implementation plan

1. **Core.** Implement the header's bodies: frame-rate helpers, SMPTE ↔ seconds with drop-frame and 23.976, musical conversions, factories. Unit-test the round trips.
2. **MIDI backends.** MSC, MMC, MTC, MIDI Clock and SPP as pure translators, on a MIDI I/O layer such as libremidi (DIN, USB, RTP-MIDI, Network MIDI 2.0).
3. **Art-Net backend.** ArtTrigger, ArtTimeCode and ArtPoll replies. Check against the Art-Net Conformance Tester (ACT).
4. **Link backend.** Through the Ableton Link SDK. The I/O layer samples the beat timeline into `tc::position` and forwards start/stop sync.
5. **Router.** Pick a backend per `device_address` from `caps()`, convert `time_position` to the target's domain, and refuse rather than approximate.
6. **OSC backend.** One generic backend plus namespace files for QLab, Eos and the host app; OSCQuery for discovery.
7. **Deck control.** Sony 9-pin and VDCP over RS-422; AMP over IP.
8. **MIDI 2.0 Transport profile.** Once published: confirm the loop, punch and marker mappings, decide on ticks.
9. **Conformance.** A captured-packet corpus per protocol and vendor, run in CI; Wireshark dissectors where they exist (Art-Net, MIDI).

## Sources

The research was done in two rounds: the first before this conversation's update, and the second on November 22, 2026. Most pages were read through search results; the DAW control profiles page was opened in full.

**MIDI family**

- [MIDI Show Control — Wikipedia](https://en.wikipedia.org/wiki/MIDI_Show_Control)
- [MIDI Show Control specification (Richmond Sound Design)](http://www.richmondsounddesign.com/docs/midi-show-control-specification.pdf)
- [Understanding the MSC commands Eos receives and transmits — ETC](https://support.etcconnect.com/ETC/Consoles/Eos_Family/Software_and_Programming/Understanding_the_MSC_Commands_Eos_Family_Receives_and_Transmits)
- [MSC in-depth programming for Expression — ETC](https://support.etcconnect.com/ETC/Consoles/Express_Expression_and_Insight/Expression/MIDI_Show_Control_MSC_In_Depth_Programming_Information_for_Expression)
- [MIDI Show Control — Roma Robot](https://www.romarobot.com/midi-show-control)
- [MIDI Machine Control — Wikipedia](https://en.wikipedia.org/wiki/MIDI_Machine_Control)
- [MIDI timecode — Wikipedia](https://en.wikipedia.org/wiki/MIDI_timecode)
- [MIDI Time Code reference — teragonaudio](http://midi.teragonaudio.com/tech/mtc.htm)
- [RTP-MIDI — Wikipedia](https://en.wikipedia.org/wiki/RTP-MIDI)
- [MIDI Network Driver Protocol — Apple](https://developer.apple.com/library/archive/documentation/Audio/Conceptual/MIDINetworkDriverProtocol/MIDI/MIDI.html)
- [Network MIDI 2.0 (UDP) — MIDI Association](https://midi.org/network-midi-2-0)
- [The State of MIDI 2.0, Feb 2026 — MIDI Association](https://midi.org/the-state-of-midi-2-0-high-resolution-performance-and-the-rise-of-profiles-update-feb-2026)
- [DAW Control Profiles update at NAMM 2026 — MIDI Association](https://midi.org/daw-control-profiles-update-at-namm-2026)
- [SUPERBOOTH26 shows MIDI 2.0 becoming reality — MIDI Association](https://midi.org/superbooth26-shows-midi-2-0-becoming-reality)
- [MIDI 2.0 in Windows 11 — Microsoft](https://blogs.windows.com/fr/windowsexperience/2026/02/17/making-music-with-midi-just-got-a-real-boost-in-windows-11/)

**Lighting, ESTA and Art-Net**

- [Art-Net 4 specification — Artistic Licence](https://art-net.org.uk/downloads/art-net.pdf)
- [Art-Net FAQs — Artistic Licence](https://artisticlicence.com/pages/art-net-faqs)
- [ArtTrigger in an open-source showfile player](https://www.orangepi-dmx.org/8-dmx-showfile-player/art-net-trigger)
- [go-artnet ArtTrigger implementation](https://github.com/jsimonetti/go-artnet/blob/master/packet/arttrigger.go)
- [Show control — Wikipedia](https://en.wikipedia.org/wiki/Show_control)
- [ESTA Technical Standards Program updates, Mar 2026 — ABTT](https://www.abtt.org.uk/estas-technical-standards-program-updates/)
- [Five ESTA standards published, Jul 2026 — ABTT](https://www.abtt.org.uk/?p=58459)
- [Eight ESTA drafts in public review, Apr 2026 — ABTT](https://www.abtt.org.uk/?p=57303)
- [Twenty-two ESTA drafts in review — USITT](https://www.usitt.org/news/twenty-two-esta-draft-standards-are-now-in-public-review)
- [E1.73 Next Generation Entertainment Control Model — ESTA TSP](https://tsp.esta.org/new/news/news_details.php?newsID=726)

**OSC, media, tracking and audio**

- [Open Sound Control — Wikipedia](https://en.wikipedia.org/wiki/Open_Sound_Control)
- [OSCQuery proposal](https://github.com/Vidvox/OSCQueryProposal)
- [Triggering Eos from QLab using OSC — ETC](https://support.etcconnect.com/ETC/Consoles/Eos_Family/Software_and_Programming/Triggering_Eos_from_QLab_using_OSC)
- [Implementation of ADM-OSC v1.0 — AES](https://aes2.org/publications/elibrary-page/?id=22722)
- [CITP is MSEXy — PLSN](https://plsn.com/articles/video-digerati/citp-is-msexy-1/)
- [psn-cpp — VYV](https://github.com/vyv/psn-cpp)
- [RTTrP wiki](https://rttrp.github.io/RTTrP-Wiki/SPAT.html)
- [What is AES70 — OCA Alliance](https://ocaalliance.com/what-is-aes70/)
- [AES67 FAQ — AIMS](https://aimsalliance.org/aes67-faq/)
- [Audio and video control (PSN, PJLink) — Beckhoff](https://www.beckhoff.com/en-en/industries/av-and-media-technology/audio-and-video-control/)
- [EtherCAT — Wikipedia](https://en.wikipedia.org/wiki/EtherCAT)
- [TSL UMD protocol — TSL](https://tslproducts.com/wp-content/uploads/Manuals/Control/tsl-umd-protocol.pdf)

**Link and deck control**

- [Link documentation — Ableton](https://ableton.github.io/link/)
- [Link features and functions FAQ — Ableton](https://help.ableton.com/hc/en-us/articles/209776125-Link-features-and-functions-FAQ)
- [Live 12.4 is out now — Ableton](https://www.ableton.com/en/blog/live-12-4-is-out-now/)
- [Void LinkAudio — CDM](https://cdm.link/void-link-audio/)
- [9-Pin Protocol — Wikipedia](https://en.wikipedia.org/wiki/9-Pin_Protocol)
- [Sony P2 slave implementation chart — Merging](https://merging.com/uploads/assets/Merging_pdfs/Common/Controllers/Sony/Merging%20SonyP2%20Slave.pdf)
- [Sony 9-pin support — Sound Devices](https://auvergne-rhone-alpes.novelty-group.com/download/abaques/video-devices_pix270i_rs422.pdf)
- [Using VDCP with K2 — Grass Valley](https://wwwapps.grassvalley.com/manuals/k2_summit_v9.8.4/core/x-cc/content/topic/k2/protocol/c_VDCPUsing.html)
- [Sony RS-422 driver — Medialon](https://portal.7thsense.one/medialon-help/mxmSonyRS422.html)
