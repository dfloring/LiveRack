# Decisions

Lasting choices and why, newest first. Add one when you decide something a
future change might otherwise undo. Format: what, why, what it costs.

## 2026-12-10: A side chain that can't be switched off
A plugin's side chain bus is turned on only when the rack has a source for it;
with no source it gets silence, never input 1. Some plugins say their side
chain bus can't be switched off. In the Linux test setup such a test plugin
reads as having the bus off when no source is set (cause not found, and it may be a test artifact; the intent is to keep it on, fed silence); the output is still right
(silence on the key, correct sum with a source). **Why we accepted it:** four
debug rounds showed no wrong sound, only the bus state, and the host handles it.
**Cost:** not checked on a real plugin of that kind; if one misbehaves on the
rig with no source set, open an issue with the plugin's name.

## 2026-11-20: Weekend freeze paused
The Friday-to-Sunday freeze on promotions and rig updates is not applied for
now. **Why:** the owner isn't worried about it at the moment and expects to
want it later. **Cost:** a bad update could land right before a service, so the
owner's own testing on the rig is the safeguard until it returns.

## 2026-11-19: Reliability work is back on
Isolation (#8, #9, #25, #32, #33), the watchdog (#7), the event log (#5), the soak test (#6)
and measuring latency (#12) move from `Later` to 0.31 at P2. **Why:** the owner
wants it, and PRs #28–#30 already started it (isolation also has #32 and #33). **Cost:** 0.31 is a big milestone.

## 2026-11-19: A Paperclip team, with the head developer outside it
COO, two engineers, Head of Design and Head of Review run in Paperclip on the
owner's MacBook (`docs/PAPERCLIP.md`), built on The Agency's personas plus
LiveRack's rules. The head developer assigns work and alone merges. **Why:** the
single Paperclip "Head Developer" agent worked unprompted on parked work and
merged without review; the owner wants more done in parallel. **Cost:** agents
share the owner's Claude usage and only run while the MacBook is awake.

## 2026-11-18: Colours and text sizes come from Theme.h
Screens take colours from `Theme::` and text sizes from `Theme::fontCaption`
to `fontHeading` (11, 12, 13, 14, 15, 17); display sizes (21, 24, 30) and one
bold 10 in the plugin dock stay where they're used. **Why:** one place to change the look, and the same look on
Native, Client and the rest. **Cost:** sizes moved by at most a point (16 became
15, 18 became 17), and some one-off colours (routing matrix cells, plugin picker
swatches, white-with-alpha text) are still local until a later pass.

## 2026-11-17: A small team process
Issues, branches and pull requests, automated tests in CI, a reviewer agent,
betas before stable, a weekend freeze. **Why:** LiveRack runs services; a bad
build on a Sunday is the worst outcome, and the owner tests rather than reads code.
**Cost:** a little ceremony per change.

## 2026-11-14: MIDI controllers belong to the computer they're plugged into
LiveRack Client runs its own MIDI controllers and shortcuts and sends the same
commands its screens do; MIDI isn't forwarded to the server. **Why:** controller
lights can follow the Client's own selection, no new protocol, two people with
two controllers don't fight. **Cost:** mappings live on each computer;
program-change snapshot recall stays a server setting for MIDI on the server.

## 2026-11-14: The Ryzen runs LiveRack from one fixed folder
`Documents\LiveRack\LiveRack.exe`, replaced in place on update. **Why:** Windows
Firewall remembers its answer per program location; a folder per version
blocked the Client after every update. **Cost:** no side-by-side older version
on the rig (the Releases page keeps them).

## 2026-11-14: One app for Native and Client
LiveRack Client is the same app in another mode (logo menu, or `--client`).
**Why:** the two ends always have the same version, one download. **Cost:** the
Client carries the engine code it doesn't use.

## 2026-11-14: Each Client has its own selection
Selecting a rack on one Client doesn't move the others; all follow the
console's channel select. **Why:** two people can work on different racks.

## 2026-11-12: Every screen reads the show through `LiveConnection`
**Why:** Native and Client stay the same code; the Client was mostly free once
the screens had moved. **Cost:** a feature touches three places
(`LiveConnection`, `LocalConnection`, `RemoteConnection`).

## 2026-11-12: The protocol is JSON over WebSocket, and only grows
State pushed by the server, commands and requests from clients, additive
changes only. **Why:** the iPad page, Companion and the Client all speak it;
old versions keep working against a newer server.

## 2026-11-08: Plugin windows on remotes are pictures, not remote GUIs
The server captures the real window and plays input back. **Why:** works with
any plugin. **Cost:** picture quality and latency (an overhaul is on the list).

## Yamaha consoles follow CUE, not SEL
RCP doesn't report SEL. Follow uses CUE on; CUE off does nothing (the owner is
fine with pressing CUE twice).

## The Mac app is self-signed, not notarised
**Why:** no Apple Developer account yet. **Cost:** Open Anyway on first launch, and
macOS may ask again (Local Network, Screen Recording) after updates.

## Versions stay 0.x
Until the owner decides it's 1.0.

## Changing the buffer size interrupts that driver's audio
LiveRack closes and reopens the audio device (JUCE's `setAudioDeviceSetup`), and
every plugin on it is released and prepared again for the new block size. The
output is silent for that time. **Why not hide it:** the device itself is down,
so no fade can be played, and plugins need the new block size. Preparing them
once with a big block size to skip that would change how some plugins behave on
a live rig. **Cost:** a short gap and one counted dropout when the buffer is
changed; the guide says to do it outside a service (#58).

## DiGiCo S21 link: two addresses are settings, DiGiCo's list is the default (#96)
DiGiCo's own OSC Commands list and a user's Companion notes (from a real S21)
disagree on two addresses: the channel name (`/channel/N/input/name` vs
`/channel/N/name`) and next/previous snapshot (`/digico/snapshots/next` vs
`/digico/snapshots/fire/next`). **Decision:** both are settings on the console
link, shown in its panel as editable lists holding both spellings. The default
is DiGiCo's own list, the vendor's document; the notes' version is one click
away. We can't tell which is right without a real console, so nothing is
guessed in code. Previous snapshot is the "next" address with `next` swapped for
`previous`. The snapshot number is read from `/digico/snapshots/fire` as an int
(also a setting): that address is our assumption from "most commands are
two-way", not something either document states. Only inputs 1-60 are followed.
Fader and mute are not part of the link (the CL and X32 links don't do them
either). Labelled "DiGiCo S21 (untested)" wherever a console type is chosen
until someone has tried it on a real S21. Typos in DiGiCo's list (polarity
address, band gain range) are not used.

## The ASIO SDK is pinned to Steinberg 2.3.4
CI downloads `ASIO-SDK_2.3.4_2025-10-15.zip` from download.steinberg.net and checks its
SHA-256. **Why:** `steinberg.net/asiosdk` always serves the newest SDK, and 2.3.5
(10 Dec 2026) no longer compiles with JUCE 8.0.4 (`long *` vs `ASIOInt32 *`, #98). 2.3.4 is
what the last green builds used. **Cost:** move the pin by hand when we upgrade JUCE.
The old fallback to a git mirror is gone, because a silent fallback to unknown code is
worse than a red build.

## Event log view: defaults until the owner answers the open questions (#5)
Head of Design's four open questions are still with the owner, so the Log view uses
the recommendations, each in one place so it is easy to change. **New service:** only
when the engineer presses "Start new service" (after a confirm, `LogPanel::askNewService`);
nothing starts one automatically (to start one when the server starts, call
`EventLog::startNewService()` once at startup). **Banner:** not built yet (step 4).
**Deleting logs:** no screen deletes anything; only the 90-day clean-up in `EventLog`
does. **Restart that worked:** logged as a Warning, not a Problem (`MainComponent`,
`IsolatedPlugin::onEvent`), because the plugin came back but may have caused a gap.
**Export:** the Client asks the server for the text (`get eventLogText`) and saves it on
the Client computer; an older service's lines come by `get eventLogLines`.
