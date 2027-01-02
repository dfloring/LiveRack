#!/usr/bin/env python3
"""LiveRack's automated tests.

Runs the Linux test build (configured with -DLIVERACK_PREVIEW=ON) headless
under Xvfb in a set of scenarios, and checks what it reports. Each scenario
gets a fresh home folder, so settings and shows never leak between them.

    python3 tests/run.py --app build-linux/LiveRack_artefacts/Release/LiveRack \\
                         --plugins build-plugins [--only client-basic,protocol]

Scenarios drive LiveRack through its test hooks (Source/PreviewHooks.h for
Native, Source/ClientPreview.h for LiveRack Client), which print lines such
as "REMOTE racks 7 same as the engine 1". Each scenario lists the lines it
must see (regular expressions). A crash fails the scenario.

Exit code 0 when every required check passed. Logs go to tests/out/.
"""

import argparse, os, re, shutil, signal, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "out")


class Proc:
    """One LiveRack (or helper) process with its own log."""

    def __init__(self, name, cmd, env, log_path, cwd=None):
        self.name, self.log_path = name, log_path
        self.log = open(log_path, "w")
        self.p = subprocess.Popen(cmd, env=env, stdout=self.log, stderr=subprocess.STDOUT, cwd=cwd,
                                  start_new_session=True)

    def alive(self):
        return self.p.poll() is None

    def crashed(self):
        rc = self.p.poll()
        return rc is not None and rc < 0 and -rc in (signal.SIGSEGV, signal.SIGABRT, signal.SIGBUS, signal.SIGFPE, signal.SIGILL)

    def stop(self):
        if self.alive():
            try:
                os.killpg(self.p.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            self.p.wait(timeout=10)
        self.log.close()

    def text(self):
        with open(self.log_path, errors="replace") as f:
            return f.read()


class Scenario:
    def __init__(self, name, description, server=None, client=None, helpers=(), duration=12, expect=(), optional=(),
                 actions=(), plugins_in_home=False, home_files=None, done=None):
        self.name, self.description = name, description
        self.server = server          # dict: open mode + extra env, or None
        self.client = client          # dict: test name + args, or None
        self.helpers = helpers        # (delay s, ["cmd", ...]) run alongside
        self.duration = duration      # the most it may run
        self.done = done              # regex: stop early once the server log has it (instead of waiting a fixed time)
        self.expect = expect          # regexes that must appear
        self.optional = optional      # regexes that should appear (warn only: network-dependent)
        self.actions = actions        # (at s, "stop-server" | "start-server")
        self.plugins_in_home = plugins_in_home   # copy GainPlugin.vst3 into ~/.vst3 (scanning tests)
        self.home_files = home_files or {}       # relative path -> text


def scenarios():
    S = Scenario
    return [
        # ---- Native, through its own test hooks
        S("remote-strips", "Rack strips and plugin panel over the connection layer, against this engine",
          server={"open": "remote"}, duration=18,
          expect=[r"REMOTE connected 1", r"REMOTE racks 7 same as the engine 1",
                  r"REMOTE changes reached the engine: bypass 1 safe 1 group 2 colour 6 name 'Renamed remotely' slot bypass 1",
                  r"REMOTE and back in the copy: bypass 1 safe 1 group 2 colour 6 name 'Renamed remotely' slot bypass 1"]),
        S("overview", "Channels / Rack views, double-click to open, back again",
          server={"open": "overview"}, duration=14,
          expect=[r"OVERVIEW single click: full view 0 selected 1:0",
                  r"OVERVIEW double click: full view 1 panel shown 1 editor 1 rack lit 1",
                  r"OVERVIEW back: full view 0 editor kept 0 overview lit 1",
                  r"OVERVIEW open by id: full view 1 selected 2:1"]),
        S("add-racks", "Add several racks: names box parsing (blank lines, /st and /m), channel layout, current page, selection",
          server={"open": "addracks"}, duration=10,
          expect=[r"ADDRACKS parse 'Kick\|Rack 9\|Snare:st\|Keys\|A /stage\|B/st' \(expect 'Kick\|Rack 9\|Snare:st\|Keys\|A /stage\|B/st'\)",
                  r"ADDRACKS parse default stereo 'Pad:st\|Bass' \(expect 'Pad:st\|Bass'\)",
                  r"ADDRACKS parse count above lines 'a\|b\|Rack 3\|Rack 4\|Rack 5' \(expect 'a\|b\|Rack 3\|Rack 4\|Rack 5'\)",
                  r"ADDRACKS parse nothing 'Rack 3' \(expect 'Rack 3'\)",
                  r"ADDRACKS parse 40 lines: 32 racks \(expect 32\)", r"ADDRACKS parse long name: 32 characters \(expect 32\)",
                  r"ADDRACKS layout 8 9 11 \(expect 8 9 11\), '3 racks \(2 mono, 1 stereo\) .* channels 9.12, driver 1\. Patch later in Routing\.'",
                  r"ADDRACKS dialog: racks 3 can add 1 \(expect 3, 1\)",
                  r"ADDRACKS renames 'a\|\|b' 'a\|\|' 32 \(expect 'a\|\|b' 'a\|\|' 32\)",
                  r"ADDRACKS name racks: 'Drum,Snare,Tom 2' then 'Solo,Snare,Tom 2' \(expect ",
                  r"ADDRACKS on a page: racks \+3 names 'Kick,Snare,Tom' stereo 010 channels ok 1 all on the page 1 selected first 1 ",
                  r"ADDRACKS on All: on a page 0 stereo 1 channel ok 1 "]),
        S("snapshots", "Snapshot differences and MIDI program changes",
          server={"open": "snapshots"}, duration=10,
          expect=[r"SNAP differences for 2: 3", r"SNAP program 3 ch1 -> current 3 \(expect 3\)",
                  r"SNAP program 1 ch2 ignored -> current 3 \(expect 3\)",
                  r"SNAP first=0, program 11 -> current 10 \(expect 10\)",
                  r"SNAP learn button 1 enabled 1", r"SNAP learning 1 'MIDI Learn: move a control for \"Snapshot 10\"'",
                  r"SNAP note 72 -> current 10 \(expect 10\) trigger 'Note C4 ch 1 \(Test pad\)'"]),
        S("bigblock", "A block larger than the rack buffer does not resize the buffer in the audio callback",
          server={"open": "bigblock"}, duration=8,
          expect=[r"BIGBLOCK buffer kept after 8192-sample block 1, after a small one 1 \(expect 1, 1\)"]),
        S("eventlogview", "Event log view: services and lines read back, the connection, filters, follow and Jump to latest, an older service, export",
          server={"open": "eventlogview"}, duration=12,
          expect=[r"EVENTLOGVIEW services 2, newest is current 1, older has 4 events 1 problems, now has 2 \(expect",
                  r"EVENTLOGVIEW older service lines 4 third 'boom' Problem Plugins, text says ended 1 \(expect",
                  r"EVENTLOGVIEW ids: good 1 path 0 text of a path '' \(expect 1, 0, ''\)",
                  r"EVENTLOGVIEW a line read back from the file: ok 1 'boom' Problem Plugins same time 1 \(expect",
                  r"EVENTLOGVIEW connection: change count went up 1, current lines 4 loaded 1 \(expect 1, 4, 1\)",
                  r"EVENTLOGVIEW panel: rows 4, state '', strip '' \(expect",
                  r"EVENTLOGVIEW filters: problems 1, warnings and problems 2, all 4 \(expect 1, 2, 4\)",
                  r"EVENTLOGVIEW follow: rows 64 at the latest 1 jump shown 0 \(expect",
                  r"EVENTLOGVIEW scrolled up: at the latest 0 jump shown 1 \(expect 0, 1\)",
                  r"EVENTLOGVIEW new line while scrolled up: rows 65 at the latest 0 jump shown 1 \(expect",
                  r"EVENTLOGVIEW jump to latest: at the latest 1 jump shown 0 \(expect 1, 0\)",
                  r"EVENTLOGVIEW old service: loaded 1 has the problem line 1 strip 'Viewing \d\d \w\w\w service, not live' back button 1 \(expect",
                  r"EVENTLOGVIEW back to current: strip '' back button 0 rows 1 \(expect",
                  r"EVENTLOGVIEW export: answered 1 has the problem line 1 dates 1 \(expect"]),
        S("eventlog", "Event log: lines in order with levels, repeats collapsed, 90-day removal, new service, a failed write doesn't stop it",
          server={"open": "eventlog"}, duration=12,
          expect=[r"EVENTLOG 90 days: old file kept 0, recent kept 1 \(expect 0, 1\)",
                  r"EVENTLOG order 'Service started\|first\|second\|third\|Console link lost\|Console link lost x6, \d\d:\d\d:\d\d to \d\d:\d\d:\d\d\|after the repeats'",
                  r"EVENTLOG repeats: one line with a count 1, total lines 7 \(expect 1, 7\)",
                  r"EVENTLOG levels Info Warning Problem \(expect Info Warning Problem\)",
                  r"EVENTLOG file has 'Problem' line 1, dates 1 \(expect 1, 1\)",
                  r"EVENTLOG new service: new file 1, old file says ended 1, list starts over with 2 lines \(expect 1, 1, 2\)",
                  r"EVENTLOG can't write: problem line 1, event kept 1 \(expect 1, 1\)",
                  r"EVENTLOG app log has the failed recall 1 \(expect 1\)"]),
        S("bypassfade", "Bypassing a rack and un-bypassing it moves the output over a few ms, not in one sample (no click)",
          server={"open": "bypassfade"}, duration=12,
          expect=[r"BYPASSFADE block 480: wet [\d.]+ dry [\d.]+ \(expect different: 1\), step on bypass 1 on un-bypass 1 \(expect 1, 1\), ends dry 1 back to wet 1 \(expect 1, 1\)",
                  r"BYPASSFADE block 64: wet [\d.]+ dry [\d.]+ \(expect different: 1\), step on bypass 1 on un-bypass 1 \(expect 1, 1\), ends dry 1 back to wet 1 \(expect 1, 1\)"]),
        S("palette", "16 rack colours: distinct and readable, the old eight keep their place, Automatic stays on the first eight",
          server={"open": "palette"}, duration=6,
          expect=[r"PALETTE count 16 distinct 16 names 1 worst contrast vs ink ok blue 2F8CFF silver CFD6DE auto rack 9 -> 1 rack 3 -> 3 chosen 12 -> 12 strip 0A0C0E meter 040506 layers ordered 1 backdrop 030304 background 060708 panel 0B0D0F raised 13161A"]),
        S("rack-order", "Dragging a rack changes the order of the current page only: the move, All and bad racks do nothing, other pages untouched",
          server={"open": "rackorder"}, duration=6,
          expect=[r"RACKORDER first to last: moved 2,3,4,1, last to first: moved 4,1,2,3, in place: same 1,2,3,4, / same 1,2,3,4, stale id kept: moved 1,9,3,2, unknown rack: same 1,2, gap out of range: same 1,2,",
                  r"RACKORDER on All moved 0, rack out of range 0, on page One moved 1 One ok Two untouched ok ids kept 1 shown 3 \(expect 0, 0, 1, ok, ok, 1, 3\)"]),
        S("tab-names", "Tab in a rack's name editor saves it and opens the next rack (Shift-Tab the previous), the ends and Esc stop, a removed rack closes the editor, Add Rack opens the new rack's name",
          server={"open": "tabnames"}, duration=8,
          expect=[r"TABNAMES names Kick/Snare/Tom editing 0,1,2,1,2,-1 ",
                  r"TABNAMES last rack stops 1 name Last, first rack Shift-Tab stops 1 name Kick 2 ",
                  r"TABNAMES rack removed while editing: editor closed 1 racks 6 ",
                  r"TABNAMES Add Rack opens the new rack 6 of 7 \(expect 6\)"]),
        S("sidechain", "A plugin's side chain input is fed from a driver input channel: on, changed, off, another driver, stereo, saved in the show, latency-aligned",
          server={"open": "sidechain"}, duration=25,
          expect=[r"SIDECHAIN no source: out 0\.100 \(expect 0\.100\), available 1 channels 0 \(expect 1, 0\)",
                  r"SIDECHAIN source input 2: out 0\.400 \(expect 0\.400\), resolved 1 channels 2 ",
                  r"SIDECHAIN source input 3: out 0\.600 \(expect 0\.600\)",
                  r"SIDECHAIN source silent, main 0\.2: out 0\.200 \(expect 0\.200\)",
                  r"SIDECHAIN source on another driver: out 0\.100 \(expect 0\.100\), resolved 0 \(expect 0\)",
                  r"SIDECHAIN cleared: out 0\.100 \(expect 0\.100\), channels 0 \(expect 0\)",
                  r"SIDECHAIN stereo rack: L 0\.600 R 0\.700 \(expect 0\.600, 0\.700\)",
                  r"SIDECHAIN show reloaded: input 2 driver 0 channels 2 \(expect 2, 0, 2\) ''",
                  r"SIDECHAIN old show without it: input -1 channels 0 \(expect -1, 0\)",
                  r"SIDECHAIN latency: rack reports 144 samples, main at 10, reference at 154 \(expect 144, 10, 154\)",
                  r"SIDECHAIN isolated, no source: out 0\.050 \(expect 0\.050\), available 1 channels 0 isolated 1 \(expect 1, 0, 1\)",
                  r"SIDECHAIN isolated, source input 2: out 0\.350 \(expect 0\.350\), resolved 1 channels 2 ",
                  r"SIDECHAIN isolated, cleared: out 0\.050 \(expect 0\.050\), channels 0 \(expect 0\)",
                  r"SIDECHAIN isolated, layout request with the helper down: side chain bus on 1 \(expect 1\)",
                  r"SIDECHAIN isolated, after a crash: restarts 1 out 0\.350 \(expect 1, 0\.350\)",
                  r"SIDECHAIN mono rack, no source: out 0\.200 \(expect 0\.200\)",
                  r"SIDECHAIN same, isolated: out 0\.250 \(expect 0\.250\)",
                  r"SIDECHAIN stereo rack, bus stays on, no source: out 0\.150 \(expect 0\.150\)",
                  r"SIDECHAIN same, isolated: out 0\.350 \(expect 0\.350\)",
                  r"SIDECHAIN bus that stays on, source input 2: out 0\.500 isolated 0\.550 \(expect 0\.500, 0\.550\)"]),
        S("isolate-all", "One switch isolates every plugin; a crashing plugin passes audio through instead of taking the app down",
          server={"open": "isolateall"}, duration=16,
          expect=[r"ISOALL before: isolated 0 of \d+ \(expect 0\), switch 0",
                  r"ISOALL on: all isolated 1 switch 1 \(expect 1, 1\)",
                  r"ISOALL added later: ok 1 isolated 1 \(expect 1, 1\)",
                  r"ISOALL new show: switch 0 \(expect 0\)",
                  r"ISOALL reopened: switch 1 all isolated 1 \(expect 1, 1\)",
                  r"ISOALL mixed reopen: slots (\d+) of \1, slot 0 isolated 0, slot 1 isolated 1, switch 1 \(expect same count, 0, 1, 1\)",
                  r"ISOALL after the crash: app alive 1, plugin restarts [1-9]\d* .*audio kept flowing 1 \(expect 1\)"]),
        S("isolate-watchdog", "A plugin whose helper keeps crashing is bypassed automatically",
          server={"open": "isowatchdog"}, duration=120,
          done=r"ISOWATCH after \d+ crashes",
          expect=[r"ISOWATCH isolated 1 bypassed 0 \(expect 1, 0\)",
                  r"ISOWATCH after one crash: bypassed 0 \(expect 0\)",
                  r"ISOWATCH after [4-9] crashes: bypassed 1 status 'Stopped after repeated crashes.*\(expect bypassed 1\)"]),
        S("reconfig", "Reconfiguring a rack while the audio runs does not hold the audio thread up",
          server={"open": "reconfig", "env": {"LIVERACK_TEST_PREPARE_MS": "150"}}, duration=40,
          expect=[r"RECONFIG 20 changes, 2 driver removals and 2 re-prepares, \d+ blocks ran; longest block \d+ ms, under 100 ms 1 \(expect 1\)"]),
        S("remote-snapshots", "The Snapshots screen over the connection layer",
          server={"open": "remotesnapshots"}, duration=12,
          expect=[r"RSNAP list same 1", r"RSNAP differences for 2: 3 same as the engine 1", r"RSNAP scope of 3 same 1",
                  r"RSNAP duplicate 3 -> 4 sent 1, renumber 10 -> 1 refused 1",
                  r"RSNAP engine now: 1:Walk-in \(remote\) 2:Worship Set 3:Message 4:Message copy 12:Baptism",
                  r"RSNAP 3 bpm 0 \(expect 0\), kick in 3 1 \(expect 1\)"]),
        S("remote-routing", "The Routing matrix over the connection layer",
          server={"open": "remoterouting"}, duration=10,
          expect=[r"RROUTE drivers same as here 1",
                  r"RROUTE rack 1 now in 20 out 21,22 \(expect 20, 21,22\); rack 2 in -1 out -1 \(expect -1 -1\)",
                  r"RROUTE the copy sees rack 1 in 20 out 21,22; rack 2 in -1"]),
        S("latency-groups", "The Routing screen's Latency groups tab: racks into groups, naming the groups, names saved with the show, here and over the network",
          server={"open": "latencygroups"}, duration=10,
          expect=[r"LAT tabs: Patch shown 0 \(expect 0\), links shown 0 \(expect 0\), latency shown 1 \(expect 1\), tab label 'Latency groups'",
                  r"LAT tab label fits: 1 \(expect 1\)",
                  r"LAT nothing in a group: 'No groups in use' \(expect 'No groups in use'\)",
                  r"LAT rack 0 into A: group 1 \(expect 1\), rack 1 0 \(expect 0\), rack 2 3 \(expect 3\)",
                  r"LAT rack 0 clicked on B: group 2 \(expect 2, the row has one lit cell\)",
                  r"LAT bottom line: '.*' \(expect it names B and C: 1\)",
                  r"LAT rack 0 clicked on None: group 0 \(expect 0\), rack 2 still 3 \(expect 3\)",
                  r"LAT a group or rack that doesn't exist changes nothing: rack 0 0 \(expect 0\)",
                  r"LAT editor open for B: 1 \(expect 1\), editing 2 \(expect 2\)",
                  r"LAT editor stops at 12 characters: 12 \(expect 12\)",
                  r"LAT named B: 'Drums' \(expect 'Drums'\), editor closed 1 \(expect 1\), menu text 'Group B - Drums' \(expect 'Group B - Drums'\)",
                  r"LAT Esc cancels: 'Drums' \(expect 'Drums'\), editor closed 1 \(expect 1\)",
                  r"LAT the engine keeps names short and plain: 'A very long' \(expect 'A very long'\)",
                  r"LAT groups 0 and 9 take no name: '' '' \(expect '' ''\)",
                  r"LAT a blank name is no name: '' \(expect ''\), menu text 'Group E' \(expect 'Group E'\)",
                  r"LAT saved with the show: groupName2 'Drums' \(expect 'Drums'\), groupName3 'Keys' \(expect 'Keys'\), groupName5 has 0 \(expect 0\)",
                  r"LAT after save and load: ok 1 names 'Drums' 'Keys' \(expect 'Drums' 'Keys'\), group of rack 2 3 \(expect 3\)",
                  r"LAT an older show without names: ok 1 names '' '' \(expect '' ''\)",
                  r"LAT New show clears the names: '' '' \(expect '' ''\)",
                  r"LAT remote sees names 'Drums' 'Keys' \(expect 'Drums' 'Keys'\), own latency known 1 \(expect 1\)",
                  r"LAT disconnected: read-only, editor open 0 \(expect 0\)",
                  r"LAT over the network: rack 1 in D 4 \(expect 4\), D named 'Vocals' \(expect 'Vocals'\)",
                  r"LAT the copy sees the name 'Vocals' \(expect 'Vocals'\), group 4 \(expect 4\)",
                  r"LAT the engine's groups were not changed by the disconnected grid: rack 1 4 \(expect 4\)"]),
        S("console-links", "The Routing screen's Console links tab: linking racks to console channels, here and over the network",
          server={"open": "consolelinks"}, duration=10,
          expect=[r"LINKS tabs: Patch shown 1 \(expect 1\), links shown 0 \(expect 0\)",
                  r"LINKS after the Console links tab: Patch shown 0 \(expect 0\), links shown 1 \(expect 1\), rows 104 \(expect 104\)",
                  r"LINKS rack names sit over their own columns: 4 of 4 \(expect 4\)",
                  r"LINKS mono rack linked to 5: 5 \(expect 5\)", r"LINKS mono rack clicked on 6: moves to 6 \(expect 6\)",
                  r"LINKS another rack takes 6: it has 6, the first has 0 \(expect 6, 0\)",
                  r"LINKS click on its own cell unlinks: 0 \(expect 0\)",
                  r"LINKS stereo rack, two clicks: L 10 R 11 \(expect 10, 11\)",
                  r"LINKS a third click replaces R: L 10 R 12 \(expect 10, 12\)",
                  r"LINKS the console selects channel 12 \(the right side\): selected rack is the stereo one 1 \(expect 1\)",
                  r"LINKS click on L unlinks it: L 0 R 12 \(expect 0, 12\)",
                  r"LINKS rack turned mono: the console on its old right channel 12 selects it 0 \(expect 0\)",
                  r"LINKS first mix row links as 73: 73 \(expect 73\), label 'MIX 1'",
                  r"LINKS remote grid rows 104 \(expect 104\)",
                  r"LINKS over the network: rack linked to 7 on the server 7 \(expect 7\)",
                  r"LINKS over the network: 7 moved to the other rack 7, the first has 0 \(expect 7, 0\)",
                  r"LINKS the copy sees 7 \(expect 7\)",
                  r"LINKS names: CH 1 'Kick Drum' \(expect 'Kick Drum'\), MIX 1 'Vocal Bus' \(expect 'Vocal Bus'\), CH 2 '' \(expect ''\)",
                  r"LINKS renamed on the console: 'Kick In' \(expect 'Kick In'\), names listed 73 \(expect 73\)",
                  r"LINKS X32 addresses: /ch/01/config/name /bus/01/config/name /mtx/01/config/name \(expect",
                  r"LINKS over the network: CH 1 is named 'Kick In' \(expect 'Kick In'\), MIX 1 'Vocal Bus' \(expect 'Vocal Bus'\)",
                  r"LINKS over the network: console renamed CH 1, the grid shows 'Snare' \(expect 'Snare'\)"]),
        S("remote-devices", "Audio drivers over the connection layer",
          server={"open": "remotedevices"}, duration=12,
          expect=[r"RDEV status same 1", r"RDEV drivers now 2 \(expect 2\), the copy sees 2",
                  r"RDEV after remove: 1 \(expect 1\), the copy sees 1"]),
        S("osc-ping", "LiveRack answers /liverack/ping with /liverack/pong (the Companion module's keep-alive)",
          server={"open": "oscping"}, duration=10,
          expect=[r"OSCPING pongs 1 \(expect 1\)"]),
        S("remote-setup", "Consoles, OSC, web remote and Server settings over the connection layer",
          server={"open": "remotesetup"}, duration=12,
          expect=[r"RSET consoles 2 same 1", r"RSET osc same 1 web same 1", r"RSET server same 1", r"RSET server check \d+ items same 1",
                  r"RSET before the service 4 rows same 1 first 'Audio drivers' last 'Server check'",
                  r"RSET here now: consoles 1 \(expect 1\), follow 0 \(expect 0\), slot 'Renamed slot', osc port 9123 \(expect 9123\)",
                  r"RSET the copy sees: consoles 1, osc 'OSC on port 9123"]),
        S("remote-plugins", "Plugin list, scanning, pages and Hot Plugins over the connection layer",
          server={"open": "remoteplugins"}, duration=12, plugins_in_home=True,
          expect=[r"RPLUG known 6 same as here 1",
                  r"RPLUG here now: Gain still listed 0 \(expect 0\), pages 1 last 'Band' with 2 racks, current page 0, first hot 2:1 \(expect 2:1\)",
                  r"RPLUG scan done by \d+ ms: 'Scan finished. 1 new plugin.' Gain back here 1, in the panel 1"]),
        S("digico-s21", "DiGiCo S21 console link against a fake console (no network)",
          server={"open": "digicos21"}, duration=8,
          expect=[r"S21 on connect it sends 62 messages \(expect 62\), first '/console/resend' \(expect '/console/resend'\), then '/digico/snapshots/fire', names '/channel/1/input/name'\.\.'/channel/60/input/name'",
                  r"S21 name 1 'Kick' \(expect 'Kick'\), names listed 1 \(expect 1\)",
                  r"S21 renamed on the console: 'Kick In' \(expect 'Kick In'\)",
                  r"S21 the first snapshot number is the current one, no recall: recalls 0 \(expect 0\), current 5 \(expect 5\)",
                  r"S21 a second hello: its answer is no recall: recalls 0 \(expect 0\)",
                  r"S21 snapshot 7 on the console: recalled 7 \(expect 7\), recalls 1 \(expect 1\)",
                  r"S21 next on the console: it asks for the number again '/digico/snapshots/fire' \(expect '/digico/snapshots/fire'\)",
                  r"S21 the other next address is ignored: sent 1 \(expect 1\)",
                  r"S21 with the notes' addresses it asks '/channel/1/name' \(expect '/channel/1/name'\)",
                  r"S21 name 2 'Snare' \(expect 'Snare'\), name 3 '' \(expect ''\)",
                  r"S21 previous follows the next setting: sent '/digico/snapshots/fire' \(expect '/digico/snapshots/fire'\)",
                  r"S21 settings over the network: type DiGiCo S21 \(untested\) \(expect 'DiGiCo S21 \(untested\)'\), ports 9000/9001 \(expect 9000/9001\), name '/channel/\{n\}/name', next '/digico/snapshots/fire/next'",
                  r"S21 a server without these settings: ports 8000/8001 \(expect 8000/8001\), name '/channel/\{n\}/input/name' \(expect '/channel/\{n\}/input/name'\), next '/digico/snapshots/next' \(expect '/digico/snapshots/next'\)",
                  r"S21 layout: 60 channels \(expect 60\)"]),
        S("cue-follow", "Following a Yamaha console's CUE (a fake CL5 on the network)",
          server={"open": "cuefollow"}, duration=12,
          helpers=[(0.0, [sys.executable, os.path.join(HERE, "fake_cl5.py")])],
          expect=[r"CUE at 2500 ms: selected rack 2 \(Snare\)", r"CUE at 3500 ms: selected rack 5 \(Pastor Mic\)",
                  r"CUE at 7500 ms: selected rack 5 \(Pastor Mic\)"]),   # CUE with follow off is ignored

        # ---- The server protocol and the iPad page, from outside
        S("protocol", "The /live server protocol from a separate client (Node)",
          server={"open": "demo"}, duration=30,
          helpers=[(7.0, ["node", os.path.join(HERE, "protocol.mjs"), "localhost:8090"])],
          expect=[r'LIVE hello \{"t":"hello","protocol":1', r"LIVE state racks 7", r"LIVE rack 1 bypass after cmd true",
                  r"LIVE view DemoCompressor params 3", r"LIVE rackStep from 0 to 1", r"LIVE deleted true",
                  r"LIVE hot has \[6,1\] true rack 6 group 2", r"LIVE multiCore off true",
                  r"LIVE after storing only rack 2 bypass: 0 differences \(expect 0\)", r"LIVE pong true",
                  r"LIVE second client hello true poll racks 7"],
          optional=[r'LIVE beacon \{"liverack":1']),
        S("ipad-page", "The iPad / web remote page in a headless browser",
          server={"open": "demo"}, duration=70, done=r"WEB errors:",
          helpers=[(7.0, [sys.executable, os.path.join(HERE, "ipad_page.py")])],
          expect=[r"WEB live socket open: True strips: 7", r"WEB bypass via live: True button: BYPASSED",
                  r"WEB tap survives an early state without a view: True", r"WEB sheet still open after the grace period: True",
                  r"WEB view over live: DemoCompressor params 3 plugin window shown: gui show",
                  r"WEB edit: add-plugin buttons 7 drivers in state 1", r"WEB theme matches Theme.h: True", r"WEB errors: \[\]"]),

        # ---- LiveRack Client against a server process
        S("client-basic", "Client: connect, plugin picture and input, edits, every screen, pop-out, server lost and back",
          server={"open": "none", "env": {"LIVERACK_PREVIEW_GENERIC": "1"}},
          client={"test": "basic", "args": ["--client", "127.0.0.1:8090"]},
          duration=42, actions=[(22.0, "stop-server"), (26.0, "start-server")],
          expect=[r"CLIENT connected 1 server '.*' version [0-9.]+ racks 7 families 6 overlay 0",
                  r"CLIENT picture 1 size \d+, \d+ valid 1",
                  r"CLIENT add several: racks \+3 names 'Kick,Pad,Vocal' stereo 010 channels ok 1 selected first 1 ",
                  r"CLIENT after: racks 8 rack0 slots 4 rack1 bypassed 1 bpm 133 snapshot7 1 'From the client' pages 1",
                  r"CLIENT list while picker open: picker 1 families 6 \(expect 6\)",
                  r"CLIENT list after picker closed: families 0 \(expect 0\)",
                  r"CLIENT unknown plugin: slots (\d+) \(expect \1\) families 6 \(expect 6\)",
                  r"CLIENT added plugin '\w+'", r"CLIENT devices 1", r"CLIENT routing 1", r"CLIENT console links: rack 1 linked to 9 \(expect 9\)",
                  r"CLIENT latency groups: rack 1 in group 3 \(expect 3\), group C named 'Strings' \(expect 'Strings'\), menu text 'Group C - Strings' \(expect 'Group C - Strings'\)", r"CLIENT snapshots 1", r"CLIENT plugins 1",
                  r"CLIENT pop outs 1 picture in Rack gone 1", r"CLIENT pop out window .* picture valid 1",
                  r"CLIENT pop outs after closing 0", r"CLIENT server gone: connected 0 overlay 1",
                  r"CLIENT server back: connected 1 overlay 0", r"CLIENT connect screen: listening 1",
                  r"CLIENT snapshot learn: button 1", r"CLIENT snapshot learning 1",
                  r"CLIENT snapshot learned: \d+ mapping\(s\), snapshot 7 trigger 'Note D3 ch 1 \(Test pad\)'",
                  r"CLIENT snapshot note recalled: scene 7 \(expect 7\)"],
          optional=[r"CLIENT connect screen: listening 1 servers \[.+:8090"]),
        S("client-controls", "Client: User Key assignment, MIDI learn and control, shortcuts, rack window, apps, remotes list",
          server={"open": "none", "env": {"LIVERACK_PREVIEW_GENERIC": "1", "LIVERACK_PREVIEW_PRINTCLIENTS": "1"}},
          client={"test": "controls", "args": ["--client", "127.0.0.1:8090"]},
          duration=15,
          expect=[r"CLIENT connected 1 midi 1 key shortcut 0 'F1'",
                  r"CLIENT learned 1 'Note C3 ch 1 \(Test pad\)' -> 'Bypass Kick' rack1 bypassed before 0",
                  r"CLIENT rack1 bypassed after the note 1 key0 label 'Select Snare' apps 1 apps button 1",
                  r"CLIENT after F1 selected 2 \(expect 2\)",
                  r"CLIENT param 0 'Threshold' value 0\.7559",
                  r"CLIENT new snapshots recall rack 0: \[0, 1, 1\]",
                  r"CLIENT rack window 1 dock in it 1 picture 1",
                  r"CLIENT back to one window: dock here 1 rack window 0",
                  r"CLIENT isolate all before: 0 \(expect 0\)", r"CLIENT isolate all after: 1 \(expect 1\)",
                  r"SERVER remotes '.+' key0 type 3 key0 rack 2"]),
        S("client-sidechain", "Client: the side chain row in the plugin panel, and a source set from the Client reaching the server",
          server={"open": "sidechainclient"}, client={"test": "sidechain", "args": ["--client", "127.0.0.1:8090"]}, duration=22,
          expect=[r"CLIENT side chain before: available 1 input -1 resolved 0 row 1 picker 'Off'",
                  r"CLIENT side chain set: available 1 input 3 resolved 1 row 1 picker 'Driver 1 input 4",
                  r"SIDECHAIN server sees the client's source: input 3 driver 0 \(expect 3, 0\)",
                  r"CLIENT side chain cleared: available 1 input -1 resolved 0 row 1 picker 'Off'",
                  r"SIDECHAIN server after the client: input -1 \(expect -1\)"]),
        S("client-eventlog", "Client: the Log view over the network: lines, a new service, an older one, export, server lost and back",
          server={"open": "none", "env": {"LIVERACK_PREVIEW_GENERIC": "1"}},
          client={"test": "eventlog", "args": ["--client", "127.0.0.1:8090"]},
          duration=32, actions=[(14.5, "stop-server"), (19.0, "start-server")],
          expect=[r"CLIENT log view 1",
                  r"CLIENT log loaded 1 lines 1 first 'Service started' services 1 panel rows 1 state '' \(expect 1, 1, 'Service started', 1, 1, ''\)",
                  r"CLIENT new service: services 1 more, newest is current 1, lines in it 1 \(expect 1 more, 1, 1\)",
                  r"CLIENT old service: loaded 1 says ended 1 panel strip 'Viewing \d\d \w\w\w service, not live' \(expect",
                  r"CLIENT export: text has the end line 1 and dates 1 \(expect 1, 1\)",
                  r"CLIENT export current: text has the start line 1 \(expect 1\)",
                  r"CLIENT server gone: connected 0 strip 'Not connected to the server' rows kept 1 \(expect",
                  r"CLIENT server back: connected 1 strip '' rows 1 \(expect"]),
        S("client-click", "Client: pick a server on the connect screen (the 0.28.0 crash)",
          server={"open": "none"}, client={"test": "clickserver", "args": ["--client"]}, duration=11,
          expect=[r"CLIENT clicking '", r"CLIENT after click: view 1 connected 1 racks 7"],
          optional=[r"CLIENT clicking '.*LiveRack 0\."]),   # found by its broadcast, not from the recent list
        S("switch-mode", "Native -> Client -> Native in one window",
          server={"open": "switchmode"}, duration=10,
          expect=[r"NATIVE up \(0\)", r"CLIENT up: connect screen 1 mode client 1", r"NATIVE up \(1\) racks 7"]),
    ]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--app", required=True, help="the Linux test build of LiveRack")
    ap.add_argument("--plugins", required=True, help="build folder of tests/demo-plugins")
    ap.add_argument("--only", default="", help="comma-separated scenario names")
    ap.add_argument("--list", action="store_true")
    args = ap.parse_args()

    app, plugins = os.path.abspath(args.app), os.path.abspath(args.plugins)
    chosen = [s for s in scenarios() if not args.only or s.name in args.only.split(",")]
    if not chosen:
        print(f"No scenario called {args.only!r}; --list shows them")
        return 1
    if args.list:
        for s in chosen:
            print(f"{s.name:18} {s.description}")
        return 0

    os.makedirs(OUT, exist_ok=True)
    gain = next((os.path.join(r, d) for r, ds, _ in os.walk(plugins) for d in ds if d == "GainPlugin.vst3"), None)

    # Two screens: the server (and Native tests) on :99, a Client on :98.
    # LiveRack can't start without one, so wait until both answer.
    displays = [subprocess.Popen(["Xvfb", f":{n}", "-screen", "0", "1440x960x24", "-nolisten", "tcp"],
                                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) for n in (99, 98)]
    try:
        if not wait_for_displays(displays, (99, 98)):
            print("The virtual screens (Xvfb :99 and :98) didn't start. Another one running? Remove /tmp/.X99-lock and /tmp/.X98-lock.")
            return 1

        results = []
        for s in chosen:
            results.append(run_scenario(s, app, plugins, gain))
    finally:
        for d in displays:
            d.terminate()
            try:
                d.wait(timeout=5)
            except subprocess.TimeoutExpired:
                d.kill()

    print()
    failed = [r for r in results if not r[1]]
    for name, ok, notes in results:
        print(f"{'PASS' if ok else 'FAIL'}  {name}" + (f"   ({notes})" if notes else ""))
    print(f"\n{len(results) - len(failed)} of {len(results)} scenarios passed")
    return 1 if failed else 0


def wait_for_displays(procs, numbers, timeout=10.0):
    import socket
    end = time.time() + timeout
    while time.time() < end:
        if any(p.poll() is not None for p in procs):
            return False
        ready = 0
        for n in numbers:
            try:
                with socket.socket(socket.AF_UNIX) as s:
                    s.connect(f"/tmp/.X11-unix/X{n}")
                    ready += 1
            except OSError:
                pass
        if ready == len(numbers):
            return True
        time.sleep(0.2)
    return False


def run_scenario(s, app, plugins, gain):
    print(f"\n=== {s.name}: {s.description}", flush=True)
    homes = [tempfile.mkdtemp(prefix=f"liverack-{s.name}-")]
    for h in homes:
        os.makedirs(os.path.join(h, ".config", "LiveRack"), exist_ok=True)
        for rel, text in s.home_files.items():
            path = os.path.join(h, rel)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "w") as f:
                f.write(text)
        if s.plugins_in_home and gain:
            shutil.copytree(gain, os.path.join(h, ".vst3", "GainPlugin.vst3"))

    base = dict(os.environ, HOME=homes[0], LIVERACK_PREVIEW_PLUGINS=plugins, LIVERACK_TEST_OUT=OUT,
                # Playwright's browsers are in the real home, not the scenario's
                PLAYWRIGHT_BROWSERS_PATH=os.environ.get("PLAYWRIGHT_BROWSERS_PATH",
                                                        os.path.expanduser("~/.cache/ms-playwright")))
    procs, helpers = [], []
    restarts = 0

    def start_server(restart=False):
        nonlocal restarts
        env = dict(base, DISPLAY=":99", LIVERACK_PREVIEW_OPEN=s.server["open"], **s.server.get("env", {}))
        if restart:
            env["LIVERACK_PREVIEW_PLUGINS"] = ""   # a bare server: what comes back after a restart
            restarts += 1
        return Proc("server", [app], env, os.path.join(OUT, f"{s.name}-server{'-' + str(restarts) if restart else ''}.log"))

    server = start_server() if s.server else None
    if server:
        procs.append(server)

    client = None
    if s.client:
        time.sleep(3.0)   # the server first
        chome = tempfile.mkdtemp(prefix=f"liverack-{s.name}-client-")
        os.makedirs(os.path.join(chome, ".config", "LiveRack"), exist_ok=True)
        homes.append(chome)
        env = dict(base, DISPLAY=":98", HOME=chome, LIVERACK_PREVIEW_CLIENT=s.client["test"], LIVERACK_PREVIEW_PLUGINS="")
        env.pop("LIVERACK_PREVIEW_OPEN", None)
        client = Proc("client", [app] + s.client["args"], env, os.path.join(OUT, f"{s.name}-client.log"))
        procs.append(client)

    start = time.time()
    pending_helpers = sorted(s.helpers, key=lambda h: h[0])
    pending_actions = sorted(s.actions, key=lambda a: a[0])
    crashed = []
    while time.time() - start < s.duration:
        t = time.time() - start
        while pending_helpers and pending_helpers[0][0] <= t:
            _, cmd = pending_helpers.pop(0)
            helpers.append(Proc("helper", cmd, base, os.path.join(OUT, f"{s.name}-helper{len(helpers)}.log")))
        while pending_actions and pending_actions[0][0] <= t:
            _, what = pending_actions.pop(0)
            if what == "stop-server" and server:
                server.stop()
            elif what == "start-server":
                server = start_server(restart=True)
                procs.append(server)
        for p in procs:
            if p.crashed() and p not in crashed:
                crashed.append(p)
                print(f"  CRASH: {p.name} ({p.p.returncode})", flush=True)
        if s.done and re.search(s.done, "\n".join(p.text() for p in procs + helpers)):
            break
        time.sleep(0.2)

    for p in procs + helpers:
        if p.crashed() and p not in crashed:
            crashed.append(p)
        p.stop()

    text = "\n".join(p.text() for p in procs + helpers)
    ok = not crashed
    notes = []
    for rx in s.expect:
        found = re.search(rx, text) is not None
        ok = ok and found
        print(f"  {'ok  ' if found else 'MISS'} {rx}")
    for rx in s.optional:
        found = re.search(rx, text) is not None
        if not found:
            notes.append("optional check missed")
        print(f"  {'ok  ' if found else 'warn'} {rx} (optional)")
    if crashed:
        notes.append("crashed: " + ", ".join(p.name for p in crashed))
    if not ok:
        print("  --- last lines of the logs ---")
        for line in text.splitlines()[-40:]:
            print("  | " + line)

    for h in homes:
        shutil.rmtree(h, ignore_errors=True)
    return (s.name, ok, "; ".join(notes))


if __name__ == "__main__":
    sys.exit(main())
