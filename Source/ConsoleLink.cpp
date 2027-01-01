#include "ConsoleLink.h"
#include "EventLog.h"
#include "SocketUtil.h"

//==============================================================================
// Yamaha RCP: plain text lines over TCP 49280. Runs on its own thread and
// hands every received line to the message thread through post().
class ConsoleLink::RcpThread : public juce::Thread
{
public:
    RcpThread (ConsoleLink& o, juce::String h, juce::String list, juce::StringArray nameRequests)
        : juce::Thread ("Yamaha RCP"), owner (o), host (std::move (h)), sceneList (std::move (list)), names (std::move (nameRequests)) {}

    ~RcpThread() override { stopThread (4000); }

    void run() override
    {
        while (! threadShouldExit())
        {
            juce::StreamingSocket socket;

            if (! socket.connect (host, 49280, 2000))
            {
                owner.post ("#disconnected");
                wait (3000);
                continue;
            }

            SocketUtil::keepInThisProcess (socket);
            owner.post ("#connected");
            send (socket, "sscurrent_ex " + sceneList); // ask for the current scene
            for (auto& q : names)                       // and for every channel's name
                send (socket, q);
            auto lastSend = juce::Time::getMillisecondCounter();

            juce::String pending;
            char buffer[2048];

            while (! threadShouldExit())
            {
                const int ready = socket.waitUntilReady (true, 500);

                if (ready < 0)
                    break;

                // Poll now and then so a dead connection is noticed
                if (juce::Time::getMillisecondCounter() - lastSend > 20000)
                {
                    send (socket, "sscurrent_ex " + sceneList);
                    lastSend = juce::Time::getMillisecondCounter();
                }

                if (ready == 0)
                    continue;

                const int n = socket.read (buffer, (int) sizeof (buffer), false);

                if (n <= 0)
                    break; // console closed the connection

                pending += juce::String::fromUTF8 (buffer, n);

                for (int nl = pending.indexOfChar ('\n'); nl >= 0; nl = pending.indexOfChar ('\n'))
                {
                    owner.post (pending.substring (0, nl).trim());
                    pending = pending.substring (nl + 1);
                }
            }

            owner.post ("#disconnected");

            if (! threadShouldExit())
                wait (2000);
        }
    }

private:
    static void send (juce::StreamingSocket& s, const juce::String& line)
    {
        const auto text = line + "\n";
        s.write (text.toRawUTF8(), (int) text.getNumBytesAsUTF8());
    }

    ConsoleLink& owner;
    juce::String host, sceneList;
    juce::StringArray names;
};

//==============================================================================
ConsoleLink::ConsoleLink()  { startTimer (50); }
ConsoleLink::~ConsoleLink() { stopTimer(); stop(); }

juce::String ConsoleLink::x32FollowName (int mode)
{
    switch (mode)
    {
        case 1:  return "Snippets";
        case 2:  return "Cues";
        default: break;
    }
    return "Scenes";
}

void ConsoleLink::startLearning()
{
    learning = true;
    learnStartedMs = juce::Time::getMillisecondCounter();
    addLog ("Learning: recall a " + x32FollowName (settings.x32Follow).toLowerCase().dropLastCharacters (1)
            + " on the X32 now (30 s)...");
}

juce::String ConsoleLink::typeName (Type t)
{
    switch (t)
    {
        case Type::yamahaRcp:    return "Yamaha CL/QL";
        case Type::yamahaDm7:    return "Yamaha DM7";
        case Type::behringerX32: return "Behringer X32";
        case Type::digicoS21:    return "DiGiCo S21 (untested)";
        case Type::off:          break;
    }
    return "Off";
}

void ConsoleLink::setSettings (const Settings& s)
{
    stop();
    settings = s;
    if (settings.slots.empty())
        settings.slots = defaultSlots (settings.type);
    start();
}

void ConsoleLink::start()
{
    connected = false;
    x32Primed = false;
    currentScene = -1;
    channelNames.clear();   // another console may have other names

    const auto host = settings.address.trim();

    if (settings.type == Type::off || host.isEmpty())
        return;

    if (isYamaha (settings.type))
    {
        addLog ("Connecting to Yamaha console at " + host + ":49280, scene list " + rcpSceneList());
        juce::StringArray questions;
        for (int p = 1; p <= layoutFor (settings.type).total(); ++p)
            questions.add (rcpNameRequest (settings.type, p));
        rcp = std::make_unique<RcpThread> (*this, host, rcpSceneList(), questions);
        rcp->startThread();
    }
    else if (settings.type == Type::behringerX32)
    {
        // One socket for both directions: the X32 replies to the port we send from
        oscSocket = std::make_unique<juce::DatagramSocket> (false);

        if (! oscSocket->bindToPort (0))
        {
            addLog ("Couldn't open a UDP port");
            oscSocket.reset();
            return;
        }

        SocketUtil::keepInThisProcess (*oscSocket);

        oscReceiver.addListener (this);
        oscReceiver.connectToSocket (*oscSocket);
        oscSender.connectToSocket (*oscSocket, host, 10023);

        addLog ("Talking to X32 at " + host + ":10023");
        sendOsc ("/xremote");
        sendOsc ("/-show/prepos/current");
        sendOsc ("/-stat/selidx");
        requestNames();
    }
    else if (settings.type == Type::digicoS21)
    {
        // The console sends to the port set in its OSC Control; we send to its receive port
        oscSocket = std::make_unique<juce::DatagramSocket> (false);

        if (! oscSocket->bindToPort (settings.digicoListenPort))
        {
            addLog ("Couldn't open UDP port " + juce::String (settings.digicoListenPort) + " (is it in use?)");
            oscSocket.reset();
            return;
        }

        SocketUtil::keepInThisProcess (*oscSocket);

        oscReceiver.addListener (this);
        oscReceiver.connectToSocket (*oscSocket);
        oscSender.connectToSocket (*oscSocket, host, settings.digicoSendPort);

        addLog ("DiGiCo S21 (untested): sending to " + host + ":" + juce::String (settings.digicoSendPort)
                + ", listening on " + juce::String (settings.digicoListenPort));
        digicoHello();
    }
}

//==============================================================================
// Channel names. Yamaha: "get MIXER:Current/InCh/Label/Name <ch> 0" answers
// 'OK get MIXER:Current/InCh/Label/Name <ch> 0 "Kick"', and the console sends
// the same as a NOTIFY set when someone renames a channel. X32: /ch/01/config/name
// answers with a string and, with /xremote running, is pushed when it changes.
// (The DM7 paths are assumed to match the CL/QL ones: not yet seen on a DM7.)
juce::String ConsoleLink::rcpNameRequest (Type t, int position)
{
    const auto l = layoutFor (t);
    if (position < 1 || position > l.total() || ! isYamaha (t))
        return {};
    const char* group = position <= l.inputs ? "InCh" : position <= l.inputs + l.mixes ? "Mix" : "Mtx";
    const int index = position <= l.inputs ? position : position <= l.inputs + l.mixes ? position - l.inputs : position - l.inputs - l.mixes;
    return juce::String ("get MIXER:Current/") + group + "/Label/Name " + juce::String (index - 1) + " 0";
}

juce::String ConsoleLink::x32NameAddress (int position)
{
    const auto l = layoutFor (Type::behringerX32);
    if (position < 1 || position > l.total())
        return {};
    const char* group = position <= l.inputs ? "ch" : position <= l.inputs + l.mixes ? "bus" : "mtx";
    const int index = position <= l.inputs ? position : position <= l.inputs + l.mixes ? position - l.inputs : position - l.inputs - l.mixes;
    return "/" + juce::String (group) + "/" + juce::String (index).paddedLeft ('0', 2) + "/config/name";
}

// The position in the Layout list for "MIXER:Current/<group>/Label/Name" and a 0-based index, 0 = not a name
int ConsoleLink::positionForRcpName (const juce::String& path, int index) const
{
    const auto l = layoutFor (settings.type);
    if (index < 0)
        return 0;
    if (path.equalsIgnoreCase ("MIXER:Current/InCh/Label/Name"))  return index < l.inputs   ? index + 1 : 0;
    if (path.equalsIgnoreCase ("MIXER:Current/Mix/Label/Name"))   return index < l.mixes    ? l.inputs + index + 1 : 0;
    if (path.equalsIgnoreCase ("MIXER:Current/Mtx/Label/Name"))   return index < l.matrixes ? l.inputs + l.mixes + index + 1 : 0;
    return 0;
}

void ConsoleLink::requestNames()
{
    for (int p = 1; p <= layoutFor (settings.type).total(); ++p)
        sendOsc (settings.type == Type::digicoS21 ? digicoNameAddress (settings.digicoNameAddress, p) : x32NameAddress (p));
}

// A message with no arguments asks the S21 for the value; "resend" makes it push everything
void ConsoleLink::digicoHello()
{
    x32Primed = false;     // the answer to every hello is the current snapshot, not a recall
    sendOsc ("/console/resend");
    sendOsc (settings.digicoSnapshotAddress);
    requestNames();
}

juce::String ConsoleLink::digicoNameAddress (const juce::String& pattern, int position)
{
    if (position < 1 || position > layoutFor (Type::digicoS21).total())
        return {};
    return pattern.replace ("{n}", juce::String (position));
}

void ConsoleLink::setChannelName (int position, const juce::String& name)
{
    const auto clean = name.trim();
    if (position < 1 || position > layoutFor (settings.type).total() || channelNames[position] == clean)
        return;
    if (clean.isEmpty())
        channelNames.erase (position);
    else
        channelNames[position] = clean;
}

juce::String ConsoleLink::getChannelName (int position) const
{
    const auto it = channelNames.find (position);
    return it != channelNames.end() ? it->second : juce::String();
}

juce::StringArray ConsoleLink::getChannelNames() const
{
    juce::StringArray names;
    if (! channelNames.empty())
        for (int p = 1; p <= channelNames.rbegin()->first; ++p)
            names.add (getChannelName (p));
    return names;
}

void ConsoleLink::stop()
{
    rcp.reset();

    oscReceiver.removeListener (this);
    oscReceiver.disconnect();
    oscSender.disconnect();
    oscSocket.reset();

    connected = false;
}

juce::String ConsoleLink::getStatusText() const
{
    if (settings.type == Type::off)
        return "Console link off";

    juce::String s = typeName (settings.type) + " " + settings.address.trim()
                   + (connected ? ": connected" : ": not connected");

    if (currentScene >= 0)
        s << ", scene " << currentScene;

    return s;
}

//==============================================================================
void ConsoleLink::post (const juce::String& line)
{
    const juce::ScopedLock sl (queueLock);
    incoming.add (line);
}

void ConsoleLink::timerCallback()
{
    juce::StringArray lines;

    {
        const juce::ScopedLock sl (queueLock);
        lines.swapWith (incoming);
    }

    for (auto& line : lines)
        if (line.isNotEmpty() && ! line.startsWithChar ('#'))
            lastActivityMs = juce::Time::getMillisecondCounter();

    for (auto& line : lines)
    {
        if (line == "#connected")
        {
            connected = true;
            addLog ("Connected");
            EventLog::get().log (EventLog::Level::info, "Connections", getDisplayName() + " connected");
        }
        else if (line == "#disconnected")
        {
            if (connected)
            {
                addLog ("Disconnected, retrying");
                EventLog::get().log (EventLog::Level::warning, "Connections", getDisplayName() + " lost, retrying");
            }
            connected = false;
        }
        else if (line.isNotEmpty())
        {
            handleRcpLine (line);
        }
    }

    if (learning && juce::Time::getMillisecondCounter() - learnStartedMs > 30000)
    {
        learning = false;
        addLog ("Learning timed out: no recall message seen. Check the log for what the X32 sent.");
    }

    if (settings.type == Type::digicoS21 && oscSocket != nullptr)
    {
        if (++ticks % 100 == 0)
            sendOsc ("/console/ping");   // any answer counts as alive

        const bool was = connected;
        connected = lastOscReceivedMs != 0
                 && juce::Time::getMillisecondCounter() - lastOscReceivedMs < 15000;
        if (connected != was)
            EventLog::get().log (connected ? EventLog::Level::info : EventLog::Level::warning, "Connections",
                                 getDisplayName() + (connected ? " connected" : " lost, retrying"));
        if (connected && ! was)
            digicoHello();
    }

    if (settings.type == Type::behringerX32 && oscSocket != nullptr)
    {
        // The X32 stops sending updates unless /xremote is renewed within 10 s
        if (++ticks % 160 == 0)
            sendOsc ("/xremote");

        const bool was = connected;
        connected = lastOscReceivedMs != 0
                 && juce::Time::getMillisecondCounter() - lastOscReceivedMs < 15000;
        if (connected != was)
            EventLog::get().log (connected ? EventLog::Level::info : EventLog::Level::warning, "Connections",
                                 getDisplayName() + (connected ? " connected" : " lost, retrying"));
        if (connected && ! was)
            requestNames();   // the console came back: it may have been renamed meanwhile
    }
}

//==============================================================================
void ConsoleLink::handleRcpLine (const juce::String& line)
{
    addLog (line);

    juce::StringArray t;
    t.addTokens (line, " ", "\"");

    // NOTIFY sscurrent_ex MIXER:Lib/Scene 12   (a recall happened)
    // OK sscurrent_ex MIXER:Lib/Scene 12 ...   (answer to our query)
    // DM7: NOTIFY sscurrent_ex scene_a 4.00    (point scenes: 4.10 -> 4)
    if (t.size() >= 4 && t[2].equalsIgnoreCase (rcpSceneList())
        && (t[1] == "sscurrent_ex" || t[1] == "ssrecall_ex"))
    {
        const auto number = t[3].unquoted();
        if (! number.containsOnly ("0123456789.") || number.isEmpty())
            return;

        const int scene = number.getIntValue();

        if (t[0] == "NOTIFY")
            sceneChanged (scene, number);
        else if (t[0] == "OK")
            currentScene = scene;
        return;
    }

    // OK get MIXER:Current/InCh/Label/Name 0 0 "Kick"   (answer to our question)
    // NOTIFY set MIXER:Current/InCh/Label/Name 0 0 "Kick"   (renamed on the console)
    if (t.size() >= 6 && (t[0] == "OK" || t[0] == "NOTIFY") && (t[1] == "get" || t[1] == "set"))
    {
        const int position = positionForRcpName (t[2], t[3].getIntValue());
        if (position > 0)
        {
            setChannelName (position, t[5].unquoted());
            return;
        }
    }

    // Yamaha consoles don't report SEL presses over RCP, but they do report CUE:
    // NOTIFY set MIXER:Current/Cue/InCh/On 3 0 1   (input channel 4 cued on)
    if (t.size() >= 6 && t[0] == "NOTIFY" && t[1] == "set" && t[2].equalsIgnoreCase ("MIXER:Current/Cue/InCh/On")
        && t[5].unquoted().getIntValue() == 1)
    {
        const int channel = t[3].getIntValue() + 1;
        addLog ("Channel " + juce::String (channel) + " cued on the console");
        channelSelected (channel);
    }
}

juce::String ConsoleLink::rcpSceneList() const
{
    if (settings.type == Type::yamahaDm7)
        return settings.dm7Side == 1 ? "scene_b" : "scene_a";
    return "MIXER:Lib/Scene";
}

void ConsoleLink::sendOsc (const juce::String& address)
{
   #if LIVERACK_PREVIEW_HOOKS
    testSent.add (address);
   #endif
    if (oscSocket == nullptr)
        return;

    // An address typed into the S21's settings may not be valid OSC: the pattern constructor throws
    try { oscSender.send (juce::OSCMessage (juce::OSCAddressPattern (address))); }
    catch (const juce::OSCFormatError&) { addLog ("Not a valid OSC address: " + address); }
}

void ConsoleLink::oscMessageReceived (const juce::OSCMessage& m)
{
    lastOscReceivedMs = juce::Time::getMillisecondCounter();
    lastActivityMs = lastOscReceivedMs;
    const auto address = m.getAddressPattern().toString();

    juce::String text = address;
    for (auto& arg : m)
    {
        text << " ";
        if (arg.isInt32())        text << arg.getInt32();
        else if (arg.isFloat32()) text << arg.getFloat32();
        else if (arg.isString())  text << arg.getString();
        else                      text << "?";
    }
    addLog (text);

    if (settings.type == Type::digicoS21)
    {
        handleDigico (m, address);
        return;
    }

    // /ch/01/config/name "Kick"  (also /bus/NN and /mtx/NN)
    if (m.size() == 1 && m[0].isString() && address.endsWith ("/config/name"))
    {
        for (int p = 1; p <= layoutFor (Type::behringerX32).total(); ++p)
            if (x32NameAddress (p) == address)
            {
                setChannelName (p, m[0].getString());
                break;
            }
        return;
    }

    if (m.size() == 0 || ! m[0].isInt32())
        return;

    const int value = m[0].getInt32();
    const int mode = juce::jlimit (0, 2, settings.x32Follow);

    // Learning: the first show-related message with a number becomes the trigger
    if (learning)
    {
        const auto lower = address.toLowerCase();
        if (lower.startsWith ("/-show") || lower.startsWith ("/-action") || lower.contains ("scene")
            || lower.contains ("snip") || lower.contains ("cue") || lower.contains ("load"))
        {
            settings.x32Trigger[mode] = address;
            learning = false;
            x32Primed = true;
            addLog ("Learned: " + x32FollowName (mode) + " are announced as " + address);
            sceneChanged (value);
            return;
        }
    }

    if (address == "/-show/prepos/current" && ! x32Primed)
    {
        x32Primed = true;     // answer to our own query on connect
        currentScene = value;
        return;
    }

    if (address == settings.x32Trigger[mode])
    {
        sceneChanged (value);
    }
    else if (address == "/-stat/selidx")
    {
        // 0-31 are input channels 1-32; the rest are aux, FX, buses etc.
        if (value >= 0 && value < 32 && onChannelSelected != nullptr)
            channelSelected (value + 1);
    }
}

// S21: a name arrives as a string on the channel's name address, the snapshot
// number as an int on the snapshot address. Next / previous (if the console
// sends them) don't carry a number, so ask for it again.
void ConsoleLink::handleDigico (const juce::OSCMessage& m, const juce::String& address)
{
    if (m.size() == 1 && m[0].isString())
    {
        for (int p = 1; p <= layoutFor (Type::digicoS21).total(); ++p)
            if (digicoNameAddress (settings.digicoNameAddress, p) == address)
            {
                setChannelName (p, m[0].getString());
                return;
            }
        return;
    }

    if (address == settings.digicoSnapshotAddress && m.size() >= 1 && m[0].isInt32())
    {
        const int value = m[0].getInt32();
        if (! x32Primed)
        {
            x32Primed = true;      // the answer to our own question on connect: no recall
            currentScene = value;
            return;
        }
        sceneChanged (value);
        return;
    }

    if (address == settings.digicoNextAddress
        || address == settings.digicoNextAddress.replace ("next", "previous"))
        sendOsc (settings.digicoSnapshotAddress);
}

void ConsoleLink::sceneChanged (int scene, const juce::String& exactText)
{
    const auto now = juce::Time::getMillisecondCounter();
    const auto exact = exactText.isNotEmpty() ? exactText : juce::String (scene);

    // A recall can be reported twice (recall started + current changed)
    if (scene == currentScene && exact == lastSceneText && now - lastSceneEventMs < 1000)
        return;

    currentScene = scene;
    lastSceneText = exact;
    lastSceneEventMs = now;
    addLog ("Scene " + exact + " recalled on the console");

    if (onSceneRecalled != nullptr)
        onSceneRecalled (scene, exact);
}

void ConsoleLink::addLog (const juce::String& s)
{
    log.add (juce::Time::getCurrentTime().toString (false, true, true, true) + "  " + s);

    if (log.size() > 400)
        log.removeRange (0, log.size() - 400);

    ++logCounter;
}

//==============================================================================
static int leadingNumber (const juce::File& f)
{
    const auto digits = f.getFileNameWithoutExtension().initialSectionContainingOnly ("0123456789");
    return digits.isEmpty() ? -1 : digits.getIntValue();
}

juce::File ConsoleLink::fileForScene (int scene) const
{
    if (! settings.sceneFolder.isDirectory())
        return {};

    for (auto& f : settings.sceneFolder.findChildFiles (juce::File::findFiles, false, "*.liverack"))
        if (leadingNumber (f) == scene)
            return f;

    return {};
}

juce::File ConsoleLink::newFileForScene (int scene) const
{
    auto existing = fileForScene (scene);
    if (existing.existsAsFile())
        return existing;

    return settings.sceneFolder.getChildFile (juce::String (scene).paddedLeft ('0', 3) + ".liverack");
}

void ConsoleLink::saveSettingsTo (const juce::File& file) const
{
    juce::XmlElement xml ("CONSOLELINK");
    xml.setAttribute ("type", (int) settings.type);
    xml.setAttribute ("address", settings.address);
    xml.setAttribute ("sceneFolder", settings.sceneFolder.getFullPathName());
    xml.setAttribute ("recallScenes", settings.recallScenes);
    xml.setAttribute ("followSelection", settings.followSelection);
    xml.setAttribute ("x32Follow", settings.x32Follow);
    xml.setAttribute ("dm7Side", settings.dm7Side);
    xml.setAttribute ("digicoSendPort", settings.digicoSendPort);
    xml.setAttribute ("digicoListenPort", settings.digicoListenPort);
    xml.setAttribute ("digicoNameAddress", settings.digicoNameAddress);
    xml.setAttribute ("digicoSnapshotAddress", settings.digicoSnapshotAddress);
    xml.setAttribute ("digicoNextAddress", settings.digicoNextAddress);
    xml.setAttribute ("name", settings.name);
    for (auto& c : settings.slots)
    {
        auto* e = xml.createNewChildElement ("SLOT");
        e->setAttribute ("slot", c.slot);
        e->setAttribute ("card", c.card);
        e->setAttribute ("driver", c.driver);
        e->setAttribute ("first", c.firstChannel);
        e->setAttribute ("count", c.numChannels);
    }
    for (int i = 0; i < 3; ++i)
        xml.setAttribute ("x32Trigger" + juce::String (i), settings.x32Trigger[i]);
    xml.writeTo (file);
}

void ConsoleLink::loadSettingsFrom (const juce::File& file)
{
    auto xml = juce::parseXML (file);
    if (xml == nullptr)
        return;

    Settings s;
    s.type            = (Type) juce::jlimit (0, 4, xml->getIntAttribute ("type", 0));
    s.dm7Side         = juce::jlimit (0, 1, xml->getIntAttribute ("dm7Side", 0));
    s.digicoSendPort   = juce::jlimit (1, 65535, xml->getIntAttribute ("digicoSendPort", s.digicoSendPort));
    s.digicoListenPort = juce::jlimit (1, 65535, xml->getIntAttribute ("digicoListenPort", s.digicoListenPort));
    s.digicoNameAddress     = xml->getStringAttribute ("digicoNameAddress", s.digicoNameAddress);
    s.digicoSnapshotAddress = xml->getStringAttribute ("digicoSnapshotAddress", s.digicoSnapshotAddress);
    s.digicoNextAddress     = xml->getStringAttribute ("digicoNextAddress", s.digicoNextAddress);
    s.address         = xml->getStringAttribute ("address");
    s.recallScenes    = xml->getBoolAttribute ("recallScenes", true);
    s.followSelection = xml->getBoolAttribute ("followSelection", true);
    s.x32Follow       = juce::jlimit (0, 2, xml->getIntAttribute ("x32Follow", 0));
    for (int i = 0; i < 3; ++i)
        s.x32Trigger[i] = xml->getStringAttribute ("x32Trigger" + juce::String (i), s.x32Trigger[i]);

    s.name = xml->getStringAttribute ("name");
    for (auto* e : xml->getChildWithTagNameIterator ("SLOT"))
    {
        CardSlot c;
        c.slot = e->getStringAttribute ("slot");
        c.card = juce::jlimit (0, numCardTypes - 1, e->getIntAttribute ("card", 0));
        c.driver = juce::jmax (0, e->getIntAttribute ("driver", 0));
        c.firstChannel = juce::jmax (1, e->getIntAttribute ("first", 1));
        c.numChannels = juce::jmax (0, e->getIntAttribute ("count", 0));
        s.slots.push_back (c);
    }
    if (s.slots.empty())
        s.slots = defaultSlots (s.type);

    const auto folder = xml->getStringAttribute ("sceneFolder");
    if (juce::File::isAbsolutePath (folder))
        s.sceneFolder = juce::File (folder);

    setSettings (s);
}

//==============================================================================
void ConsoleLink::channelSelected (int channel)
{
    lastSelectedChannel = channel;
    if (onChannelSelected != nullptr)
        onChannelSelected (channel);
}

juce::String ConsoleLink::getDisplayName() const
{
    if (settings.name.isNotEmpty())
        return settings.name;
    return settings.type == Type::off ? juce::String ("Console") : typeName (settings.type);
}

juce::String ConsoleLink::cardTypeName (int t)
{
    static const char* names[numCardTypes] = { "Empty", "Dante", "Waves SoundGrid", "Stage box", "Other" };
    return names[juce::jlimit (0, numCardTypes - 1, t)];
}

std::vector<ConsoleLink::CardSlot> ConsoleLink::defaultSlots (Type t)
{
    if (t == Type::yamahaRcp)
        return { { "Built-in Dante", 1, 0, 1, 64 }, { "MY Slot 1", 0, 0, 1, 0 },
                 { "MY Slot 2", 0, 0, 1, 0 }, { "MY Slot 3", 0, 0, 1, 0 } };

    if (t == Type::yamahaDm7)
        return { { "Built-in Dante", 1, 0, 1, 64 }, { "PY Slot 1", 0, 0, 1, 0 }, { "PY Slot 2", 0, 0, 1, 0 } };

    if (t == Type::behringerX32)
        return { { "Card slot", 2, 0, 1, 32 }, { "AES50 A", 3, 0, 1, 0 }, { "AES50 B", 0, 0, 1, 0 } };

    return { { "Slot 1", 0, 0, 1, 0 } };
}

//==============================================================================
juce::var ConsoleLink::settingsToVar (const Settings& s)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("type", (int) s.type);
    o->setProperty ("address", s.address);
    o->setProperty ("sceneFolder", s.sceneFolder.getFullPathName());
    o->setProperty ("recallScenes", s.recallScenes);
    o->setProperty ("followSelection", s.followSelection);
    o->setProperty ("x32Follow", s.x32Follow);
    o->setProperty ("dm7Side", s.dm7Side);
    o->setProperty ("digicoSendPort", s.digicoSendPort);
    o->setProperty ("digicoListenPort", s.digicoListenPort);
    o->setProperty ("digicoNameAddress", s.digicoNameAddress);
    o->setProperty ("digicoSnapshotAddress", s.digicoSnapshotAddress);
    o->setProperty ("digicoNextAddress", s.digicoNextAddress);
    o->setProperty ("name", s.name);
    juce::Array<juce::var> triggers;
    for (auto& t : s.x32Trigger)
        triggers.add (t);
    o->setProperty ("x32Trigger", triggers);
    juce::Array<juce::var> slots;
    for (auto& c : s.slots)
    {
        auto* e = new juce::DynamicObject();
        e->setProperty ("slot", c.slot);
        e->setProperty ("card", c.card);
        e->setProperty ("driver", c.driver);
        e->setProperty ("first", c.firstChannel);
        e->setProperty ("count", c.numChannels);
        slots.add (juce::var (e));
    }
    o->setProperty ("slots", slots);
    return juce::var (o);
}

ConsoleLink::Settings ConsoleLink::settingsFromVar (const juce::var& v)
{
    Settings s;
    s.type            = (Type) juce::jlimit (0, 4, (int) v["type"]);
    s.address         = v["address"].toString();
    s.recallScenes    = v.hasProperty ("recallScenes") ? (bool) v["recallScenes"] : true;
    s.followSelection = v.hasProperty ("followSelection") ? (bool) v["followSelection"] : true;
    s.x32Follow       = juce::jlimit (0, 2, (int) v["x32Follow"]);
    s.dm7Side         = juce::jlimit (0, 1, (int) v["dm7Side"]);
    // Older servers don't send these: keep the defaults
    if (v.hasProperty ("digicoSendPort"))   s.digicoSendPort   = juce::jlimit (1, 65535, (int) v["digicoSendPort"]);
    if (v.hasProperty ("digicoListenPort")) s.digicoListenPort = juce::jlimit (1, 65535, (int) v["digicoListenPort"]);
    if (v["digicoNameAddress"].toString().isNotEmpty())     s.digicoNameAddress     = v["digicoNameAddress"].toString();
    if (v["digicoSnapshotAddress"].toString().isNotEmpty()) s.digicoSnapshotAddress = v["digicoSnapshotAddress"].toString();
    if (v["digicoNextAddress"].toString().isNotEmpty())     s.digicoNextAddress     = v["digicoNextAddress"].toString();
    s.name            = v["name"].toString();
    if (auto* t = v["x32Trigger"].getArray())
        for (int i = 0; i < juce::jmin (3, t->size()); ++i)
            if (t->getReference (i).toString().isNotEmpty())
                s.x32Trigger[i] = t->getReference (i).toString();
    if (auto* slots = v["slots"].getArray())
        for (auto& e : *slots)
        {
            CardSlot c;
            c.slot = e["slot"].toString();
            c.card = juce::jlimit (0, numCardTypes - 1, (int) e["card"]);
            c.driver = juce::jmax (0, (int) e["driver"]);
            c.firstChannel = juce::jmax (1, (int) e["first"]);
            c.numChannels = juce::jmax (0, (int) e["count"]);
            s.slots.push_back (c);
        }
    const auto folder = v["sceneFolder"].toString();
    if (juce::File::isAbsolutePath (folder))
        s.sceneFolder = juce::File (folder);
    return s;
}
