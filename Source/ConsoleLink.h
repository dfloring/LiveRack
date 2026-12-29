#pragma once
#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>
#include <juce_osc/juce_osc.h>
#include <map>

// Listens to a mixing console on the network and reports scene recalls and
// channel selection, so LiveRack can follow the console (like Waves ProLink).
//
//  - Yamaha CL/QL: Yamaha Remote Control Protocol, TCP port 49280.
//    Scene recalls arrive as "NOTIFY sscurrent_ex MIXER:Lib/Scene <n>".
//  - Yamaha DM7: the same protocol, but the scene lists are "scene_a" and
//    "scene_b" (B is the second side in Split mode), and scene numbers have
//    two decimals ("4.00"). A point scene like 4.10 recalls the snapshot
//    linked to it (Snapshots screen), otherwise snapshot 4.
//  - Behringer X32: OSC on UDP port 10023, kept alive with /xremote.
//    Scene: /-show/prepos/current, selected channel: /-stat/selidx.
//  - DiGiCo S21: OSC over UDP (ports set in the console's Extensions > OSC
//    Control). UNTESTED on a real S21. Channel names and the snapshot number;
//    the addresses are settings because DiGiCo's list and a user's notes
//    disagree on two of them (docs/DECISIONS.md).
//
// Everything received is kept in a log, so unknown messages (for example how
// a CL reports channel selection) can be discovered on a real console.
class ConsoleLink : private juce::Timer,
                    private juce::OSCReceiver::Listener<juce::OSCReceiver::MessageLoopCallback>
{
public:
    enum class Type { off = 0, yamahaRcp, behringerX32, yamahaDm7, digicoS21 };

    struct CardSlot
    {
        juce::String slot;       // "MY Slot 1", "Card", "AES50 A"
        int card = 0;            // see cardTypeName
        int driver = 0;          // LiveRack audio driver it arrives on
        int firstChannel = 1;    // first driver channel (1-based)
        int numChannels = 64;
    };

    struct Settings
    {
        Type type = Type::off;
        juce::String address;
        juce::File sceneFolder;
        bool recallScenes = true;
        bool followSelection = true;

        // X32: which kind of recall to follow, and the OSC address that
        // announces it (learned from the console with "Learn")
        int x32Follow = 0; // 0 = scenes, 1 = snippets, 2 = cues
        juce::String x32Trigger[3] { "/-show/prepos/current", "/-show/prepos/current", "/-show/prepos/current" };

        int dm7Side = 0; // DM7: 0 = scene list A, 1 = scene list B (Split mode)

        // DiGiCo S21: the console's OSC receive port, the port it sends to
        // (set the controller's IP and this port on the console), and the
        // addresses. "{n}" is the channel number (inputs 1-60).
        int digicoSendPort = 8000;
        int digicoListenPort = 8001;
        juce::String digicoNameAddress { "/channel/{n}/input/name" };
        juce::String digicoSnapshotAddress { "/digico/snapshots/fire" };   // the console reports the snapshot number here
        juce::String digicoNextAddress { "/digico/snapshots/next" };       // "previous" is this with "next" swapped

        juce::String name;            // label shown in LiveRack, e.g. "FOH CL5"
        std::vector<CardSlot> slots;  // what's in the console's card slots
    };

    // A console card slot and the audio driver channels it feeds (for labels)
    static constexpr int numCardTypes = 5;
    static juce::String cardTypeName (int);    // Empty, Dante, Waves SoundGrid, Stage box, Other
    static std::vector<CardSlot> defaultSlots (Type);

    static juce::String x32FollowName (int mode);

    // The channels a console has, as the Console links grid lists them:
    // inputs, then mixes (buses), then matrixes. A link stores the position in
    // that list (inputs first, so input numbers are the console's own).
    // Counts are for the biggest model (CL5, X32); DM7 is a guess. Only inputs
    // are reported by the console today, so only they follow.
    struct Layout { int inputs = 0, mixes = 0, matrixes = 0; int total() const { return inputs + mixes + matrixes; } };
    static Layout layoutFor (Type t)
    {
        switch (t)
        {
            case Type::yamahaRcp:    return { 72, 24, 8 };
            case Type::yamahaDm7:    return { 72, 24, 8 };
            case Type::behringerX32: return { 32, 16, 6 };
            case Type::digicoS21:    return { 60, 0, 0 };
            case Type::off:          break;
        }
        return {};
    }

    // The names the console gives its channels, by position in the Layout list
    // (1-based: inputs, then mixes, then matrixes). Empty = none known.
    // Asked for on connect and kept up to date when the console renames one.
    juce::String getChannelName (int position) const;
    juce::StringArray getChannelNames() const;   // index 0 is position 1, trailing empties cut
    // The question that asks the console for one position's name ("" if none)
    static juce::String rcpNameRequest (Type, int position);
    static juce::String x32NameAddress (int position);
    static juce::String digicoNameAddress (const juce::String& pattern, int position);   // "" if not an S21 input

    // X32: listen for the next recall-type message and use its address
    void startLearning();
    bool isLearning() const { return learning; }

    ConsoleLink();
    ~ConsoleLink() override;

    void setSettings (const Settings&); // reconnects
    const Settings& getSettings() const { return settings; }

    bool isConnected() const    { return connected; }
    int  getCurrentScene() const { return currentScene; } // -1 = unknown
    juce::String getStatusText() const;
    juce::String getDisplayName() const;           // name, or the console type
    juce::uint32 getLastActivityMs() const { return lastActivityMs; }
    int getLastSelectedChannel() const { return lastSelectedChannel; }

    juce::StringArray getLog() const { return log; }
    int getLogCounter() const        { return logCounter; }

    // Called on the message thread
    // scene: the whole number; exact: as the console has it ("4.10", "12")
    std::function<void (int scene, const juce::String& exact)> onSceneRecalled;
    juce::String getLastSceneText() const { return lastSceneText; }
    std::function<void (int channel)> onChannelSelected; // 1-based input channel

    // Scene snapshot files: any "*.liverack" in the scene folder whose name
    // starts with the scene number, e.g. "12.liverack" or "012 Verse.liverack"
    juce::File fileForScene (int scene) const;
    juce::File newFileForScene (int scene) const;

    void saveSettingsTo (const juce::File&) const;
    void loadSettingsFrom (const juce::File&);

    static juce::String typeName (Type);
    static bool isYamaha (Type t) { return t == Type::yamahaRcp || t == Type::yamahaDm7; }

    // Settings as data (the network protocol)
    static juce::var settingsToVar (const Settings&);
    static Settings settingsFromVar (const juce::var&);
    juce::String rcpSceneList() const; // "MIXER:Lib/Scene", "scene_a" or "scene_b"

private:
    class RcpThread;

    void start();
    void stop();
    void timerCallback() override;
    void oscMessageReceived (const juce::OSCMessage&) override;
    void handleRcpLine (const juce::String&);
    void sendOsc (const juce::String& address);
    void handleDigico (const juce::OSCMessage&, const juce::String& address);
    void digicoHello();
    void sceneChanged (int scene, const juce::String& exact = {});
    juce::String lastSceneText;
    void addLog (const juce::String&);
    void post (const juce::String&); // from the network thread

    Settings settings;

    std::unique_ptr<RcpThread> rcp;
    std::unique_ptr<juce::DatagramSocket> oscSocket;
    juce::OSCReceiver oscReceiver;
    juce::OSCSender oscSender;

    juce::CriticalSection queueLock;
    juce::StringArray incoming;

    bool connected = false;
    bool x32Primed = false;      // also used by the S21's snapshot query
    bool learning = false;
    juce::uint32 learnStartedMs = 0;
    int currentScene = -1;
    int lastSelectedChannel = 0;
    juce::uint32 lastActivityMs = 0;
    void channelSelected (int channel);
    void setChannelName (int position, const juce::String&);
    void requestNames();
    int positionForRcpName (const juce::String& path, int index) const;
    std::map<int, juce::String> channelNames;
   #if LIVERACK_PREVIEW_HOOKS
    friend struct PreviewHooks;
   #endif
    juce::uint32 lastSceneEventMs = 0, lastOscReceivedMs = 0;
    int ticks = 0;

    juce::StringArray log;
    int logCounter = 0;
   #if LIVERACK_PREVIEW_HOOKS
    juce::StringArray testSent;   // what the link would have sent (tests only)
   #endif
};
