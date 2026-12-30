# Changelog

What changed in each version, in plain words. The section for a version
becomes its release notes. New work goes under **Unreleased** as it's merged;
the release step renames that to the version.

Versions marked *beta* are for testing on the rig; a beta becomes **stable**
once it has proven itself (Actions > Promote to stable). Services run stable.

## Unreleased

- Console links: new **DiGiCo S21 (untested)** console type, over OSC (UDP). LiveRack shows the console's input channel names (1-60), keeps them up to date when you rename one, and follows the console's snapshot number like the other consoles follow scenes. On the console, set up Extensions > OSC Control (the controller's IP is the computer running LiveRack); the ports are 8000 (console listens) and 8001 (LiveRack listens) unless you change them in the link's settings. **This has not been tried on a real S21**: it was written from DiGiCo's OSC list and a user's notes, which disagree on two addresses (channel name, next snapshot), so both are choices in the settings (DiGiCo's list is the default). The console log shows everything it sends. Only inputs for now, and no fader or mute (the CL and X32 links don't have them either) (#96).
- iPad: the page's colours are back in step with the app. The text, red, rack strip body, meter background and the dark text on lit buttons now use the app's exact values, kept in one marked block at the top of the page, and the test checks them against `Theme.h` so they can't drift again. Rack colours were already right (the app sends them) (#22).
- iPad: tapping a plugin no longer sometimes opens nothing. If the server answered before it had applied the tap, the page took the plugin for gone and closed the sliders as they opened; now it waits a second before giving up on a plugin (#90).
- Naming racks is faster (#49, first part): while you type a rack's name, **Tab** saves it and opens the next rack's name, **Shift-Tab** the previous one, and the strips scroll to it. Return saves and stops, Esc cancels that one name, and Tab on the last rack just saves. After **Add Rack** the new rack opens straight in the name editor, so you can type a name and Tab on. Names are limited to 32 characters. Works on LiveRack Client too; the iPad page is unchanged. The names box in "Add several racks" is from #51. New: a **Name racks...** button at the right of the page tabs opens the shown racks' names, one per line in strip order; edit them and press OK to rename them in one pass (a blank line keeps that name, extra lines are ignored). Handy after "Save as" from an old show. Disabled when the page has no racks.
- Look: the backgrounds are about two steps darker again (screens, rack strips, meters, menus and the iPad page), so the vivid rack colours stand out more. The colours themselves, the 16-colour choice and the text colours are unchanged. The iPad page now uses exactly the same greys and blue as the app (#54).
- Side chain source, in the plugin panel (#55): a plugin with a side chain input (like InPhase Live) gets a "Side chain" row under the plugin tabs. Pick one of the rack's driver inputs from the menu, or Off. It shows on LiveRack Client and on the iPad too (a button under the plugin's title), and it is saved with the show as before. Plugin tabs get an "SC" mark: amber until a source is set. Changing the source from Off to an input, or back, briefly interrupts that rack's audio. There is no level meter for the reference yet. Also fixed: if a plugin's helper process didn't answer a layout change, the side chain could be left switched off while a source was set.
- Racks can be dragged to a new place: on the Channels view, grab a rack by its name bar and drag it sideways; a blue bar shows where it will land, and the view scrolls when you reach the edge. Only the current page's order changes; other pages, routing and console channels stay as they are. On **All** dragging is off (hover the name bar for the hint: pick a page first). Works on LiveRack Client too (#50).
- Add several racks at once: the small arrow next to Add Rack (or right-click the "+ Add Rack" strip) opens a box where you type one rack per line. A blank line gives "Rack N", and ending a line with `/st` makes that rack stereo (`/m` mono); the Mono / Stereo switch sets the rest. A summary shows which channels they take, and they all join the page you are on. Native and Client (#51).
- The guide now says that changing the buffer size, rate or device gives a short gap in that driver's audio (the device is closed and reopened, and the plugins are set up again), so do it outside a service. I looked for a way to hide it and found none that is safe: nothing can play while the device is closed (#58).
- Bypassing or un-bypassing a rack no longer clicks: the sound now moves between the plugins and the plain input over 5 ms instead of switching in one sample. A plugin that was off now also starts from silence in its delay, not old audio. Found by reading the code: the switch was instant, which a steady tone shows as a click. If you still hear a drop, it is probably the audio device, which the Server check points at (#59).
- How LiveRack is tested changed (nothing in the app): the `ipad-page` and `isolate-watchdog` tests sometimes failed on a slow CI machine because they waited a fixed time. They now wait for what they need, and stop as soon as they have it (#86).
- Routing has a third tab, **Latency groups**: racks down the side, columns None and A to H. Click a cell to put a rack in that group (the rest of its row clears), and each group in use shows the delay it is aligned to. Click a group's letter to name it (up to 12 characters, for example "Drums"): the names are saved with the show and appear in the group menu on the rack strip ("Group B - Drums"), on Native and LiveRack Client. The strip's group menu has a new "Edit all groups..." that opens this tab. The "All racks" choice is now shared by Console links and Latency groups (#48).

## 0.32.0 (2026-12-08)
- Console links: each channel row now shows the name the console gives it ("1  Kick", "MIX 1  Vocal Bus"), on Native and LiveRack Client. LiveRack asks a Yamaha or X32 console for the names when it connects, and the grid follows when you rename a channel on the console. A channel with no name shows just its number. DM7 names use the same request as the CL/QL and haven't been seen on a real DM7 yet (#53).
- Console links: each rack's name now sits over its own column. In 0.31.0 every name was one column too far to the left, so the first hung over empty space and the last column had none (#70).
- The Companion module is now version 0.1.1. The one in 0.31.0 still said 0.1.0, so Companion refused to import it over the old one (#73). The release steps now bump it whenever the module changes.
- Behind the scenes (nothing to see yet): side chain input for plugins like Waves InPhase Live. The engine can feed a plugin's side chain from one input channel of the rack's audio device, and this also works for plugins running in their own process, including after the plugin's helper restarts. A plugin with no source set gets silence, not input 1. The screen to pick the source, and the Client, come next (#55).
- How LiveRack is tested changed (nothing in the app): the `reconfig` test sometimes crashed the test server (#67).

## 0.31.0 (2026-11-21)

- The Routing screen now has tabs: **Patch** (the routing matrix, as before) and **Console links**. Console links is a grid with the console's channels down the side (inputs, mixes and matrixes, scrolling) and your racks across the top: click a cell to link that rack to that console channel, so selecting the channel on the console selects the rack. No typing. A stereo rack takes two channels (first click is L, second is R); one channel links to one rack. Works the same on LiveRack Client. The old Console channel box in the rack dialog still works. Console channel names and the Latency tab come later (#53).
- Look (for you to judge in a beta): darker backgrounds everywhere, more vivid rack colours, and 16 rack colours to pick from instead of 8 (Orange, Lime, Sky, Indigo, Magenta, Rose, Mint, Silver are new). A show keeps the same colour per rack, and "Automatic" still cycles through the first eight. The iPad page uses the same greys (#54).
- LiveRack Client: if the plugin list from the server arrived while the "add plugin" picker was open (a scan finishing on the server), the picker could be reading a list that was just thrown away, which can crash the Client. The new list now waits until the picker closes (#62).
- The Companion module no longer drops to "No reply from LiveRack" after about 12 seconds: LiveRack now answers the module's ping, and the module stays connected to an older LiveRack that stays quiet. The module help says to use the Native or Server computer's address, not Client (#60).
- How LiveRack is built changed (nothing in the app): every night main is built from scratch and the automated tests run; if it fails, a "Nightly check failed" issue is opened (#3).
- The release page now lists only the downloads (Mac, Windows and the Companion module) instead of about thirty files, and the release job no longer fails on an empty test log (#47).
- On the Snapshots screen, a new **MIDI Learn** button: press it, hit a note on your controller, and that note recalls the picked snapshot. No User Key needed. The learned note shows next to the snapshot in the list. In LiveRack Client the note is learned on that computer (#52).

## 0.30.0 (2026-11-20)

- A plugin running in its own process that keeps crashing or stops responding (three times in a minute) is now switched to bypass, so the rack shows it as bypassed with the reason, instead of looking switched on while the audio passes through (#7).
- New: show menu > Run all plugins in their own process (experimental). One step to isolate every plugin in the show, including ones you add later, so a crashing plugin can't take LiveRack down. Saved in the show and off unless you turn it on. LiveRack Client has the same menu item, ticked when the server has it on (#25, #33).
- Fixed: with that switch on, a plugin that couldn't move to a helper disappeared when the show was reopened or LiveRack restarted after a crash. It now comes back where it was (#32).
- Isolated plugins now receive MIDI. On Mac their panel shows a live picture of the plugin's window that you can use, and your LiveRack keys (tap tempo, User Keys) still work with it focused. On Windows the panel keeps the Show Plugin Window button (#8, #9).
- New: a pre-service checklist (docs/PRE-SERVICE.md) and a "Before the service" block at the top of Server check that ticks what LiveRack can know: audio drivers, console link, remotes and Server check. It says "All clear" or how many things to look at (#2).
- Fixed: changing a rack's device, buffer size or format no longer makes the audio wait while plugins are re-prepared, which could cause clicks and dropouts mid-show (#26).
- Fixed: the audio no longer resizes a rack's buffer while running, which could cause a click if the device sent a larger block than expected (#27).
- Fixed: on LiveRack Client, the Plugins list could stay out of date after a quick scan (#17).
- Screens now take their colours and text sizes from one shared theme, so they look more consistent. A few colours that were slightly off (the amber in the parameter list and gain-reduction meters, a blue in the parameter list) now match the rest, and text sizes were evened out (#19, #20).
- Behind the scenes (nothing in the app): automated tests run on every change, new versions come out as betas first, work is tracked as GitHub issues, and the reconfigure test covers more (#34).

## 0.29.0 (2026-11-14)

- LiveRack Client has its own MIDI controllers and keyboard shortcuts: add a controller in the Client's Devices and MIDI Learn User Keys or plugin parameters (right-click a plugin > MIDI Learn a parameter).
- User Keys can be assigned from the Client; each computer keeps its own key shortcuts (F1 to F8 to start with).
- Client: the server's apps (QRec...) open live with the Apps button; Rack Window; the plugin menu's snapshot items.
- The server's status bar lists who's connected (Clients by name).
- The Client explains why it can't connect (macOS Local Network permission, a firewall, a wrong port).
- Server check (Windows): whether Windows Firewall lets LiveRack in, with a fix.

## 0.28.1 (2026-11-14)

- Fixed: the Client crashed when you picked a server from the list.
- The connecting screen says why it can't connect.

## 0.28.0 (2026-11-14)

- **LiveRack Client:** the screens on another computer, the audio on the server. Logo menu > Use this computer as a Client. Plugin windows as live pictures you can use, several Clients at once, reconnects by itself.

## 0.27.1 (2026-11-14)

- The overview button is labelled **Channels**.

## 0.27.0 (2026-11-14)

- Plugin scanning, pages and Hot Plugins work over the network (on the way to the Client).

## 0.26.0 (2026-11-14)

- Consoles, OSC, the web remote and Server settings work over the network.

## 0.25.0 (2026-11-13)

- Audio driver settings work over the network.

## 0.24.0 (2026-11-13)

- The Routing matrix works over the network.

## 0.23.0 (2026-11-13)

- The Snapshots screen works over the network.
- Yamaha consoles: Follow CUE selects the rack for the cued channel.

## 0.22.0 (2026-11-13)

- Channels (all racks) and Rack (one rack's plugins, full window) views; double-click a plugin to open it.
- Plugin lists scroll on long racks.
- The iPad page reloads itself after an update.

## 0.21.0 (2026-11-12)

- The rack strips and plugin panel read the show through a connection layer (no visible change).

## 0.20.0 (2026-11-11)

- Server apps on the iPad remote (Windows), pinch to zoom, Open Recent, point console scenes (4.10).

## 0.19.0 (2026-11-11)

- Network choice for the remotes, port 8090, per-plugin timing, Server check, start other apps with LiveRack.

## 0.18.0 (2026-11-11)

- Snapshots screen, store options, MIDI program changes, OSC recall by name.

Earlier versions: see the [releases](https://github.com/dfloring/LiveRack/releases).
