#include "IsolatedPlugin.h"
#include "Theme.h"
#include "PluginViewCapture.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <cstring>

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
#endif

std::function<void (const juce::String&)> IsolatedPlugin::onEvent;
std::function<bool (const juce::KeyPress&)> IsolatedPlugin::isAppShortcut;

//==============================================================================
// The audio hand-off area, mapped by both processes
struct IsolatedPluginShared
{
    static constexpr int maxChannels = 8, maxBlock = 8192;
    static constexpr int maxMidiEvents = 512, maxMidiEventBytes = 16;

    struct MidiEvent
    {
        juce::int32 samplePosition = 0;
        juce::uint8 size = 0;
        juce::uint8 data[maxMidiEventBytes];
    };

    std::atomic<juce::uint32> request { 0 }, done { 0 }; // block counters
    juce::int32 numSamples = 0, numChannels = 0, bypassed = 0, playing = 0;
    double bpm = 120.0, ppq = 0.0;
    juce::int64 timeSamples = 0;
    float audio[maxChannels][maxBlock];

    // Midi in and out for the block just handed off, same way as the audio
    juce::int32 midiInCount = 0, midiOutCount = 0;
    MidiEvent midiIn[maxMidiEvents];
    MidiEvent midiOut[maxMidiEvents];
};

using Shared = IsolatedPluginShared;

namespace
{
    enum Message
    {
        msgLoad = 1, msgLayout, msgPrepare, msgRelease, msgGetState, msgSetState,
        msgSetParam, msgShowEditor, msgCrash,
        msgViewOpen, msgViewInput, msgViewClose, msgViewFrameAck,
        msgReply = 100, evParams, evLatency, evState, evEditorClosed,
        evViewFrame, evViewMessage, evViewEnded
    };

    juce::MemoryBlock pack (int type, int id, const juce::MemoryBlock& payload)
    {
        juce::MemoryOutputStream o;
        o.writeInt (type);
        o.writeInt (id);
        o.write (payload.getData(), payload.getSize());
        return o.getMemoryBlock();
    }

    bool unpack (const juce::MemoryBlock& mb, int& type, int& id, juce::MemoryBlock& payload)
    {
        if (mb.getSize() < 8)
            return false;

        juce::MemoryInputStream in (mb, false);
        type = in.readInt();
        id = in.readInt();
        payload.setSize (0);
        payload.append (juce::addBytesToPointer (mb.getData(), 8), mb.getSize() - 8);
        return true;
    }

    juce::AudioChannelSet setFor (int n) { return n == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo(); }

    // Midi across the shared block, the same way the audio crosses it
    void midiToShared (const juce::MidiBuffer& buffer, Shared::MidiEvent* dest, juce::int32& count, int maxEvents)
    {
        count = 0;
        for (const auto meta : buffer)
        {
            if (count >= maxEvents)
                break;
            if (meta.numBytes > (int) Shared::maxMidiEventBytes)
                continue; // a cut-short SysEx would be worse than none

            auto& ev = dest[count];
            ev.samplePosition = meta.samplePosition;
            ev.size = (juce::uint8) meta.numBytes;
            std::memcpy (ev.data, meta.data, (size_t) ev.size);
            ++count;
        }
    }

    void sharedToMidi (const Shared::MidiEvent* src, juce::int32 count, juce::MidiBuffer& dest)
    {
        dest.clear();
        for (juce::int32 i = 0; i < count; ++i)
        {
            const auto& ev = src[i];
            if (ev.size > 0)
                dest.addEvent (ev.data, (int) ev.size, (int) ev.samplePosition);
        }
    }
}

void Isolation::requestLayout (juce::AudioPluginInstance& plugin, int ins, int outs, bool sidechain)
{
    if (auto* isolated = dynamic_cast<IsolatedPlugin*> (&plugin))
    {
        isolated->requestLayout (ins, outs, sidechain);
        return;
    }

    auto tryLayout = [&plugin] (const juce::AudioChannelSet& in, const juce::AudioChannelSet& out, const juce::AudioChannelSet& sc)
    {
        auto layout = plugin.getBusesLayout();
        if (! layout.inputBuses.isEmpty())  layout.inputBuses.getReference (0)  = in;
        if (! layout.outputBuses.isEmpty()) layout.outputBuses.getReference (0) = out;
        for (int i = 1; i < layout.inputBuses.size(); ++i)
            layout.inputBuses.getReference (i) = i == 1 ? sc : juce::AudioChannelSet::disabled(); // only the first extra input is a side chain

        if (! plugin.checkBusesLayoutSupported (layout))
            return false;

        return plugin.setBusesLayout (layout);
    };

    // The side chain gets what the plugin asks for (its default), else mono, else stereo; if it
    // refuses all of them the plugin runs without one. A plugin whose side chain can't be switched
    // off keeps it on without a source (the rack feeds it silence) rather than stay in a layout it refuses
    const bool hasBus = plugin.getBusCount (true) > 1;
    juce::Array<juce::AudioChannelSet> scs;
    auto addOn = [&]
    {
        scs.add (plugin.getBus (true, 1)->getDefaultLayout());
        scs.add (juce::AudioChannelSet::mono());
        scs.add (juce::AudioChannelSet::stereo());
    };
    if (sidechain && hasBus) addOn();
    scs.add (juce::AudioChannelSet::disabled());
    if (! sidechain && hasBus) addOn();

    for (auto& sc : scs)
    {
        if (tryLayout (setFor (ins), setFor (outs), sc))                 return;
        if (ins != outs && tryLayout (setFor (ins), setFor (ins), sc))   return; // can't split here: stays as it was
        if (tryLayout (setFor (ins), setFor (ins), sc))                  return;
    }

    tryLayout (juce::AudioChannelSet::stereo(), juce::AudioChannelSet::stereo(), juce::AudioChannelSet::disabled());
}

//==============================================================================
//==============================================================================
// LiveRack side

class IsolatedPlugin::Link final : public juce::ChildProcessCoordinator
{
public:
    explicit Link (IsolatedPlugin& o) : owner (o) {}
    void handleMessageFromWorker (const juce::MemoryBlock& mb) override { owner.messageFromHelper (mb); }
    void handleConnectionLost() override                                { owner.connectionLost(); }
    IsolatedPlugin& owner;
};

class IsolatedPlugin::Param final : public juce::AudioPluginInstance::HostedParameter
{
public:
    Param (IsolatedPlugin& o, int i) : owner (o), index (i) {}

    float getValue() const override                    { return value.load(); }
    void setValue (float v) override                   { value = v; owner.sendParam (index, v); }
    float getDefaultValue() const override             { return defaultValue; }
    juce::String getName (int max) const override      { return name.substring (0, max); }
    juce::String getLabel() const override             { return label; }
    int getNumSteps() const override                   { return steps; }
    bool isDiscrete() const override                   { return discrete; }
    bool isBoolean() const override                    { return boolean; }
    juce::String getParameterID() const override       { return paramId; }
    float getValueForText (const juce::String& t) const override { return t.getFloatValue(); }

    juce::String getText (float v, int max) const override
    {
        const juce::SpinLock::ScopedLockType sl (textLock);
        if (std::abs (v - textValue) < 1.0e-4f)
            return text.substring (0, max);
        return juce::String (v, 2);
    }

    void setFromHelper (float v, const juce::String& t)
    {
        {
            const juce::SpinLock::ScopedLockType sl (textLock);
            text = t;
            textValue = v;
        }

        if (std::abs (value.exchange (v) - v) > 1.0e-7f)
            sendValueChangedMessageToListeners (v);
    }

    IsolatedPlugin& owner;
    const int index;
    juce::String paramId, name, label;
    float defaultValue = 0.0f;
    int steps = 0x7fffffff;
    bool discrete = false, boolean = false;

private:
    std::atomic<float> value { 0.0f };
    juce::SpinLock textLock;
    juce::String text;
    float textValue = -1.0f;
};

// Shown in the LiveRack panel in place of the plugin's own window: a live
// picture of it, the same way the web remote and LiveRack Client show a
// plugin's window (captured in the helper, played back here).
class IsolatedPlugin::Placeholder final : public juce::AudioProcessorEditor,
                                          private juce::Timer
{
public:
    explicit Placeholder (IsolatedPlugin& o) : juce::AudioProcessorEditor (o), owner (o)
    {
        if (auto* d = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
            captureScale = (float) juce::jlimit (1.0, 2.0, d->scale);

        setResizable (true, false);
        setWantsKeyboardFocus (true);
        setMouseClickGrabsKeyboardFocus (true);
        addAndMakeVisible (button);
        button.onClick = [this] { owner.showHelperWindow (true); };
        setSize (560, 360);
        openCapture();
        startTimerHz (30);
    }

    ~Placeholder() override
    {
        if (capture != nullptr)
            capture->stop();
        owner.showHelperWindow (false);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Theme::panel);

        const auto area = pictureArea();
        if (picture.isValid() && ! area.isEmpty())
        {
            g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
            g.drawImage (picture, area);
        }

        if (message.isNotEmpty())
        {
            auto box = getLocalBounds().withTrimmedBottom (36).withSizeKeepingCentre (juce::jmin (getWidth() - 20, 460), 86).toFloat();
            g.setColour (Theme::raised.withAlpha (0.95f));
            g.fillRoundedRectangle (box, 8.0f);
            g.setColour (juce::Colours::lightgrey);
            g.setFont (juce::FontOptions (Theme::fontMedium));
            g.drawFittedText (message, box.reduced (14.0f, 10.0f).toNearestInt(), juce::Justification::centred, 3);
        }

        g.setColour (owner.isRunning() ? juce::Colour (0xff6fcf97) : juce::Colour (0xffeb5757));
        g.setFont (juce::FontOptions (Theme::fontSmall));
        g.drawText (owner.getStatusText(), 10, getHeight() - 24, getWidth() - 210, 20, juce::Justification::centredLeft);
    }

    void resized() override { button.setBounds (getWidth() - 194, getHeight() - 32, 184, 24); }

    void mouseMove (const juce::MouseEvent& e) override
    {
        lastMouse = e.getPosition();
        if (capture != nullptr && pictureArea().contains (e.position))
            pendingMove = pointerEvent ("move", e);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        lastMouse = e.getPosition();
        grabKeyboardFocus();
        if (capture == nullptr)
            return;
        buttonDown = e.mods.isPopupMenu() ? "r" : "l";
        auto ev = pointerEvent ("down", e);
        ev.getDynamicObject()->setProperty ("b", buttonDown);
        ev.getDynamicObject()->setProperty ("n", juce::jlimit (1, 3, e.getNumberOfClicks()));
        pendingMove = juce::var();
        capture->input (ev);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        lastMouse = e.getPosition();
        if (capture != nullptr)
            pendingMove = pointerEvent ("move", e);
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        lastMouse = e.getPosition();
        if (capture == nullptr)
            return;
        if (! pendingMove.isVoid())
        {
            capture->input (pendingMove);
            pendingMove = juce::var();
        }
        auto ev = pointerEvent ("up", e);
        ev.getDynamicObject()->setProperty ("b", buttonDown);
        ev.getDynamicObject()->setProperty ("n", juce::jlimit (1, 3, e.getNumberOfClicks()));
        capture->input (ev);
    }

    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
    {
        if (capture == nullptr)
            return;
        auto ev = pointerEvent ("wheel", e);
        ev.getDynamicObject()->setProperty ("dx", wheel.deltaX * 200.0f);
        ev.getDynamicObject()->setProperty ("dy", wheel.deltaY * 200.0f);
        capture->input (ev);
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (capture == nullptr)
            return false;

        const auto mods = key.getModifiers();
        if (mods.isCommandDown() || key == juce::KeyPress::escapeKey)
            return false; // LiveRack's own shortcuts

        // Keys the user set for LiveRack (tap tempo, User Keys) win over the plugin
        if (isAppShortcut != nullptr && isAppShortcut (key))
            return false;

        auto* o = new juce::DynamicObject();
        o->setProperty ("mods", modsOf (mods));
        const int code = key.getKeyCode();
        juce::String name;
        if      (code == juce::KeyPress::returnKey)    name = "Enter";
        else if (code == juce::KeyPress::backspaceKey) name = "Backspace";
        else if (code == juce::KeyPress::deleteKey)    name = "Backspace";
        else if (code == juce::KeyPress::tabKey)       name = "Tab";
        else if (code == juce::KeyPress::leftKey)      name = "ArrowLeft";
        else if (code == juce::KeyPress::rightKey)     name = "ArrowRight";
        else if (code == juce::KeyPress::upKey)        name = "ArrowUp";
        else if (code == juce::KeyPress::downKey)      name = "ArrowDown";

        if (name.isNotEmpty())
        {
            o->setProperty ("t", "key");
            o->setProperty ("k", name);
        }
        else if (key.getTextCharacter() >= ' ')
        {
            o->setProperty ("t", "text");
            o->setProperty ("s", juce::String::charToString (key.getTextCharacter()));
        }
        else
        {
            return false;
        }

        capture->input (juce::var (o));
        return true;
    }

private:
    void openCapture()
    {
        failedToStart = false;
        if (! PluginViewCapture::isSupported() || ! PluginViewCapture::canCaptureCovered())
        {
            message = "This plugin's window can't be shown in the panel on this system. "
                      "Use Show Plugin Window below to open it on its own.";
            return;
        }

        juce::String error;
        restartsAtOpen = owner.getRestartCount();
        capture = owner.openRemoteView (captureScale, 0.85f, error, false);
        failedToStart = capture == nullptr;
        message = capture == nullptr ? error : juce::String();
        lastTryMs = juce::Time::getMillisecondCounter();
    }

    void timerCallback() override
    {
        if (capture == nullptr)
        {
            // Try again only if the view never started (the plugin was
            // restarting) or the plugin's helper has restarted since. After an
            // error or a window the user closed, leave it: every try builds the
            // plugin's window in the helper again
            const auto now = juce::Time::getMillisecondCounter();
            const bool helperRestarted = owner.getRestartCount() != restartsAtOpen;
            if (owner.isRunning() && (failedToStart || helperRestarted) && now - lastTryMs > 1000)
                openCapture();
            repaint();
            return;
        }

        bool updated = false;
        juce::MemoryBlock jpeg;
        while (capture->takeFrame (jpeg))
        {
            if (auto image = juce::ImageFileFormat::loadFrom (jpeg.getData(), jpeg.getSize()); image.isValid())
            {
                picture = image;
                const juce::Point<int> size (juce::roundToInt ((float) image.getWidth() / captureScale),
                                             juce::roundToInt ((float) image.getHeight() / captureScale));
                if (size != naturalSize)
                {
                    naturalSize = size;
                    // Opens at the plugin's own size, once; after that the panel decides
                    if (! sizedOnce && naturalSize.x > 0 && naturalSize.y > 0)
                    {
                        sizedOnce = true;
                        setSize (naturalSize.x, naturalSize.y + 32);
                    }
                }
                message.clear();
                updated = true;
            }
        }

        juce::String json;
        while (capture->takeMessage (json))
        {
            const auto t = juce::JSON::parse (json)["t"].toString();
            if (t == "error" || t == "closed")
                message = juce::JSON::parse (json)["msg"].toString();
        }

        if (capture->hasEnded())
        {
            capture.reset();
            picture = {};
            if (message.isEmpty())
                message = "The plugin's window closed.";
            lastTryMs = juce::Time::getMillisecondCounter();
            updated = true;
        }

        if (updated)
            repaint();
    }

    juce::Rectangle<float> pictureArea() const
    {
        if (naturalSize.x <= 0 || naturalSize.y <= 0)
            return {};

        const auto b = getLocalBounds().withTrimmedBottom (32).toFloat();
        const float s = juce::jmin (1.0f, b.getWidth() / (float) naturalSize.x, b.getHeight() / (float) naturalSize.y);
        const float w = (float) naturalSize.x * s, h = (float) naturalSize.y * s;
        return { b.getX() + (b.getWidth() - w) / 2.0f, b.getY() + (b.getHeight() - h) / 2.0f, w, h };
    }

    juce::var pointerEvent (const juce::String& type, const juce::MouseEvent& e) const
    {
        const auto area = pictureArea();
        auto* o = new juce::DynamicObject();
        o->setProperty ("t", type);
        o->setProperty ("x", area.isEmpty() ? 0.0 : juce::jlimit (0.0, 1.0, (double) ((e.position.x - area.getX()) / area.getWidth())));
        o->setProperty ("y", area.isEmpty() ? 0.0 : juce::jlimit (0.0, 1.0, (double) ((e.position.y - area.getY()) / area.getHeight())));
        o->setProperty ("mods", modsOf (e.mods));
        return juce::var (o);
    }

    static juce::String modsOf (juce::ModifierKeys k)
    {
        juce::String s;
        if (k.isShiftDown())   s << "s";
        if (k.isAltDown())     s << "a";
        if (k.isCtrlDown())    s << "c";
        if (k.isCommandDown() && ! k.isCtrlDown()) s << "m";
        return s;
    }

    IsolatedPlugin& owner;
    std::shared_ptr<PluginViewCapture> capture;
    juce::Image picture;
    juce::Point<int> naturalSize;
    juce::String message;
    juce::TextButton button { "Show Plugin Window" };
    juce::Point<int> lastMouse;
    juce::String buttonDown { "l" };
    juce::var pendingMove;
    float captureScale = 1.0f;
    juce::uint32 lastTryMs = 0;
    int restartsAtOpen = 0;
    bool failedToStart = false;
    bool sizedOnce = false;
};

// The plugin's window on the web remote. The helper owns the window, so it
// captures it and plays the remote's taps back into it; this end passes the
// frames and events across.
class IsolatedPlugin::RemoteView final : public PluginViewCapture
{
public:
    explicit RemoteView (IsolatedPlugin& o) : owner (o), token (o.lifeToken) {}

    // Message thread
    void input (const juce::var& event) override
    {
        if (token->load() && ! ended.load())
        {
            juce::MemoryOutputStream o;
            o.writeString (juce::JSON::toString (event, true));
            owner.send (msgViewInput, o.getMemoryBlock());
        }
    }

    void stop() override
    {
        if (! stopped.exchange (true) && token->load())
            owner.detachView (this);
    }

    // Any thread
    bool takeFrame (juce::MemoryBlock& jpeg) override
    {
        const juce::ScopedLock sl (frameLock);
        if (! fresh)
            return false;
        jpeg = frame;
        fresh = false;
        return true;
    }

    // Connection thread
    void setFrame (const juce::MemoryBlock& jpeg)
    {
        const juce::ScopedLock sl (frameLock);
        frame = jpeg;
        fresh = true;
    }

    void messageFromHelper (const juce::String& json)
    {
        const auto v = juce::JSON::parse (json);
        postMessage (v);
        const auto t = v["t"].toString();
        if (t == "error" || t == "closed")
            ended = true;
    }

    void endedByHelper()                    { ended = true; }
    void error (const juce::String& message) { postError (message); }

private:
    IsolatedPlugin& owner;
    std::shared_ptr<std::atomic<bool>> token;
    std::atomic<bool> stopped { false };
    juce::CriticalSection frameLock;
    juce::MemoryBlock frame;
    bool fresh = false;
};

std::vector<std::shared_ptr<IsolatedPlugin::RemoteView>> IsolatedPlugin::liveViews()
{
    std::vector<std::shared_ptr<RemoteView>> list;
    const juce::ScopedLock sl (viewLock);
    for (auto& w : views)
        if (auto v = w.lock())
            list.push_back (v);
    return list;
}

std::shared_ptr<PluginViewCapture> IsolatedPlugin::openRemoteView (float scale, float quality, juce::String& error, bool raiseWindow)
{
    if (gaveUp)
    {
        error = "This plugin stopped after repeated crashes.";
        return nullptr;
    }

    if (restarting || ! alive)
    {
        error = "The plugin is restarting. Try again in a moment.";
        return nullptr;
    }

    auto view = std::make_shared<RemoteView> (*this);
    bool first;
    {
        const juce::ScopedLock sl (viewLock);
        views.erase (std::remove_if (views.begin(), views.end(), [] (auto& w) { return w.expired(); }), views.end());
        first = views.empty();
        views.push_back (view);
        if (! first && lastViewFrame.getSize() > 0)
            view->setFrame (lastViewFrame); // the picture only changes when the plugin does
    }

    // One capture in the helper serves every device showing the plugin
    if (first)
    {
        {
            const juce::ScopedLock sl (viewLock);
            lastViewFrame.reset();
        }
        juce::MemoryOutputStream o;
        o.writeFloat (scale);
        o.writeFloat (quality);
        o.writeBool (raiseWindow);
        send (msgViewOpen, o.getMemoryBlock());
    }

    return view;
}

void IsolatedPlugin::detachView (RemoteView* view)
{
    bool none;
    {
        const juce::ScopedLock sl (viewLock);
        views.erase (std::remove_if (views.begin(), views.end(), [view] (auto& w)
        {
            auto v = w.lock();
            return v == nullptr || v.get() == view;
        }), views.end());
        none = views.empty();
    }

    if (none)
        send (msgViewClose, {});
}

// The helper is going away: devices showing it are told why
void IsolatedPlugin::endViews (const juce::String& why)
{
    auto list = liveViews();
    {
        const juce::ScopedLock sl (viewLock);
        views.clear();
    }
    for (auto& v : list)
        v->windowClosed (why);
}

//==============================================================================
IsolatedPlugin::IsolatedPlugin (const juce::PluginDescription& d)
    : juce::AudioPluginInstance (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                                  .withOutput ("Output", juce::AudioChannelSet::stereo(), true)
                                                  .withInput ("Sidechain", juce::AudioChannelSet::stereo(), false)),
      description (d)
{
}

IsolatedPlugin::~IsolatedPlugin()
{
    stopTimer();
    lifeToken->store (false);
    endViews ("The plugin was removed.");

    if (restartThread.joinable())
    {
        alive = false;
        replyEvent.signal(); // ends a request the restart is waiting on
        restartThread.join();
    }

    stop();
}

std::unique_ptr<IsolatedPlugin> IsolatedPlugin::create (const juce::PluginDescription& desc, double sampleRate,
                                                        int blockSize, juce::String& error)
{
    std::unique_ptr<IsolatedPlugin> p (new IsolatedPlugin (desc));
    p->preparedRate = sampleRate;
    p->preparedBlock = blockSize;

    if (! p->start (error))
        return nullptr;

    p->startTimer (500);
    return p;
}

bool IsolatedPlugin::start (juce::String& error)
{
    juce::MemoryBlock reply;
    if (! launch (error, reply))
        return false;

    applyLoadReply (reply);
    return true;
}

bool IsolatedPlugin::launch (juce::String& error, juce::MemoryBlock& reply)
{
    std::unique_ptr<juce::MemoryMappedFile> newMapping;
    Shared* newShared = nullptr;

    {
        const juce::File shm ("/dev/shm");
        const auto dir = shm.isDirectory() ? shm : juce::File::getSpecialLocation (juce::File::tempDirectory);
        sharedFile = dir.getChildFile ("liverack-" + juce::String::toHexString (juce::Random::getSystemRandom().nextInt64()) + ".audio");

        {
            juce::FileOutputStream out (sharedFile);
            juce::HeapBlock<char> zeros (sizeof (Shared), true);

            if (! out.openedOk() || ! out.write (zeros.get(), sizeof (Shared)))
            {
                error = "Couldn't create the shared audio buffer";
                return false;
            }
        }

        newMapping = std::make_unique<juce::MemoryMappedFile> (sharedFile, juce::MemoryMappedFile::readWrite, false);

        if (newMapping->getData() == nullptr || newMapping->getSize() < sizeof (Shared))
        {
            sharedFile.deleteFile();
            error = "Couldn't map the shared audio buffer";
            return false;
        }

        newShared = new (newMapping->getData()) Shared();
    }

    stale = false;
    stallStartMs = 0;

    pipeName = "liverack" + juce::String::toHexString (juce::Random::getSystemRandom().nextInt64());
    auto newPipe = std::make_unique<juce::NamedPipe>();

    if (! newPipe->createNewPipe (pipeName, false))
    {
        error = "Couldn't create the audio wake-up pipe";
        return false;
    }

    char b = 0;
    newPipe->read (&b, 1, 0); // opens our reading end

    link = std::make_unique<Link> (*this);

    if (! link->launchWorkerProcess (juce::File::getSpecialLocation (juce::File::currentExecutableFile),
                                     Isolation::workerUID, 0, 0))
    {
        link.reset();
        error = "Couldn't start the helper process";
        return false;
    }

    {
        const juce::SpinLock::ScopedLockType sl (audioLock);
        pipe = std::move (newPipe);
        mapping = std::move (newMapping);
        shared = newShared;
    }

    alive = true;

    juce::MemoryOutputStream o;
    o.writeString (description.createXml()->toString());
    o.writeDouble (preparedRate > 0.0 ? preparedRate : 48000.0);
    o.writeInt (preparedBlock > 0 ? preparedBlock : 512);
    o.writeString (sharedFile.getFullPathName());
    o.writeString (pipeName);

    if (! request (msgLoad, o.getMemoryBlock(), reply, 180000))
    {
        stop();
        error = "The helper process didn't load " + description.name;
        return false;
    }

    juce::MemoryInputStream in (reply, false);

    if (! in.readBool())
    {
        error = in.readString();
        stop();
        return false;
    }

    return true;
}

void IsolatedPlugin::applyLoadReply (const juce::MemoryBlock& reply)
{
    juce::MemoryInputStream in (reply, false);
    in.readBool();
    in.readString(); // error text (empty)
    const int ins = in.readInt(), outs = in.readInt();
    pluginAcceptsMidi = in.readBool();
    pluginProducesMidi = in.readBool();
    pluginHasSidechain = in.readBool();
    setLatencySamples (in.readInt());
    const int numParams = in.readInt();
    const bool firstLoad = params.isEmpty();

    for (int i = 0; i < numParams; ++i)
    {
        const auto id = in.readString(), name = in.readString(), label = in.readString();
        const float def = in.readFloat();
        const int steps = in.readInt();
        const bool discrete = in.readBool(), boolean = in.readBool();
        const float value = in.readFloat();
        const auto text = in.readString();

        if (firstLoad)
        {
            auto p = std::make_unique<Param> (*this, i);
            p->paramId = id; p->name = name; p->label = label;
            p->defaultValue = def; p->steps = steps; p->discrete = discrete; p->boolean = boolean;
            params.add (p.get());
            addHostedParameter (std::move (p));
        }

        if (auto* p = params[i])
            p->setFromHelper (value, text);
    }

    if (firstLoad)
    {
        wantedIns = juce::jlimit (1, 2, ins);
        wantedOuts = juce::jlimit (1, 2, outs);
        setHostLayout (wantedIns, wantedOuts, 0);
    }
}

void IsolatedPlugin::stop()
{
    expectingLoss = true;
    alive = false;
    helperPrepared = false;
    replyEvent.signal();
    link.reset(); // kills the helper

    {
        const juce::SpinLock::ScopedLockType sl (audioLock);
        pipe.reset();
        shared = nullptr;
        mapping.reset();
    }

    sharedFile.deleteFile();
    expectingLoss = false;
}

void IsolatedPlugin::restart (const juce::String& reason)
{
    if (gaveUp || restarting)
        return;

    endViews ("The plugin " + reason + " and is being restarted. Try again in a moment.");

    stop();

    const auto now = juce::Time::getMillisecondCounter();
    for (int i = restartTimes.size(); --i >= 0;)
        if (now - restartTimes[i] > 60000)
            restartTimes.remove (i);

    if (restartTimes.size() >= 3)
    {
        gaveUp = true;
        if (onEvent != nullptr)
            onEvent (description.name + " " + reason + " repeatedly and is stopped: audio passes through it unprocessed");
        if (onStopped != nullptr)
            onStopped();
        return;
    }

    restartTimes.add (now);
    ++restarts;

    if (restartThread.joinable())
        restartThread.join();

    // What the new helper is set up with. Anything that changes meanwhile is
    // caught up with when the restart finishes.
    juce::MemoryBlock state;
    {
        const juce::ScopedLock sl (stateLock);
        state = lastState;
        usedStateGeneration = hasState ? stateGeneration : -1;
    }
    usedIns = wantedIns; usedOuts = wantedOuts; usedSidechain = wantedSidechain;
    usedPrepared = wantPrepared; usedRate = preparedRate; usedBlock = preparedBlock;
    restarting = true;

    auto token = lifeToken;
    restartThread = std::thread ([this, token, reason, state]
    {
        restartThreadId = std::this_thread::get_id();
        juce::String error;
        restartLoadReply.reset();
        restartStateReply.reset();
        restartLatency = -1;

        bool ok = launch (error, restartLoadReply);

        if (ok)
        {
            juce::MemoryOutputStream layout;
            layout.writeInt (usedIns);
            layout.writeInt (usedOuts);
            layout.writeBool (usedSidechain);
            juce::MemoryBlock reply;
            request (msgLayout, layout.getMemoryBlock(), reply, 10000);

            if (usedStateGeneration >= 0)
                request (msgSetState, state, restartStateReply, 20000);

            if (usedPrepared)
            {
                juce::MemoryOutputStream prep;
                prep.writeDouble (usedRate);
                prep.writeInt (usedBlock);
                if (request (msgPrepare, prep.getMemoryBlock(), reply, 30000))
                {
                    juce::MemoryInputStream in (reply, false);
                    restartLatency = in.readInt();
                    helperPrepared = true; // audio goes to the new helper from here
                }
            }

            ok = alive.load(); // it may have crashed again while loading
        }

        juce::MessageManager::callAsync ([this, token, ok, error, reason]
        {
            if (token->load())
                finishRestart (ok, error, reason);
        });
    });
}

void IsolatedPlugin::finishRestart (bool ok, const juce::String& error, const juce::String& reason)
{
    if (restartThread.joinable())
        restartThread.join();

    restarting = false;

    auto tell = [this] (const juce::String& text)
    {
        if (onEvent != nullptr)
            onEvent (description.name + " " + text);
    };

    if (! ok)
    {
        stop();
        gaveUp = true;
        tell (reason + " and couldn't be restarted" + (error.isNotEmpty() ? " (" + error + ")" : juce::String())
              + ": audio passes through it unprocessed");
        if (onStopped != nullptr)
            onStopped();
        return;
    }

    // The latest each parameter was set to, including while the helper was loading
    valuesBeforeRestart.clear();
    for (auto* prm : params)
        valuesBeforeRestart.push_back (prm->getValue());

    applyLoadReply (restartLoadReply);

    if (! restartStateReply.isEmpty())
    {
        juce::MemoryInputStream in (restartStateReply, false);
        applyParamChanges (in);
    }

    if (restartLatency >= 0)
        setLatencySamples (restartLatency);

    // Parameter changes the helper hadn't reported back as settings yet
    for (int i = 0; i < params.size() && i < (int) valuesBeforeRestart.size(); ++i)
        if (std::abs (params[i]->getValue() - valuesBeforeRestart[(size_t) i]) > 1.0e-6f)
            params[i]->setValueNotifyingHost (valuesBeforeRestart[(size_t) i]);

    // Catch up with anything that changed while the helper was loading
    if (wantedIns != usedIns || wantedOuts != usedOuts || wantedSidechain != usedSidechain)
        requestLayout (wantedIns, wantedOuts, wantedSidechain);

    {
        bool newer;
        juce::MemoryBlock state;
        {
            const juce::ScopedLock sl (stateLock);
            newer = hasState && stateGeneration != usedStateGeneration;
            state = lastState;
        }
        if (newer)
            setStateInformation (state.getData(), (int) state.getSize());
    }

    if (wantPrepared && (! usedPrepared || preparedRate != usedRate || preparedBlock != usedBlock))
        prepareToPlay (preparedRate, preparedBlock);
    else if (! wantPrepared && usedPrepared)
        releaseResources();

    if (wantWindow)
        showHelperWindow (true);

    tell (reason + " and was restarted with its settings");
}

juce::String IsolatedPlugin::getStatusText() const
{
    if (gaveUp)       return "Stopped after repeated crashes. Audio passes through unprocessed.";
    if (restarting || ! alive) return "Restarting...";
    const auto timing = ", hand-off " + juce::String (avgRoundTripUs.load() / 1000.0, 2) + " ms (longest "
                      + juce::String (maxRoundTripUs.load() / 1000.0, 1) + ")";
    if (restarts > 0) return "Running, restarted " + juce::String (restarts) + (restarts == 1 ? " time" : " times") + timing;
    return "Running" + timing;
}

//==============================================================================
// While a restart is under way only the restart itself talks to the helper:
// anyone else gets an immediate "no" instead of waiting for the plugin to load
bool IsolatedPlugin::mayRequest() const
{
    return ! restarting.load() || std::this_thread::get_id() == restartThreadId;
}

bool IsolatedPlugin::request (int type, const juce::MemoryBlock& payload, juce::MemoryBlock& reply, int timeoutMs)
{
    if (! mayRequest())
        return false;

    const juce::ScopedLock oneAtATime (requestLock);

    if (! alive || link == nullptr)
        return false;

    int id;
    {
        const juce::ScopedLock sl (replyLock);
        id = waitingId = ++nextRequestId;
        gotReply = false;
    }

    replyEvent.reset();

    if (! link->sendMessageToWorker (pack (type, id, payload)))
        return false;

    const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;

    while (alive)
    {
        replyEvent.wait (50);

        const juce::ScopedLock sl (replyLock);
        if (gotReply)
        {
            reply = replyData;
            waitingId = 0;
            return true;
        }

        const auto now = juce::Time::getMillisecondCounter();
        const auto stalled = stallStartMs.load();

        // Don't hold LiveRack up for a helper whose audio has already stopped answering
        if (now > end || (stalled != 0 && now - stalled > 3000))
            break;
    }

    const juce::ScopedLock sl (replyLock);
    waitingId = 0;
    return false;
}

void IsolatedPlugin::send (int type, const juce::MemoryBlock& payload)
{
    if (! restarting && alive && link != nullptr)
        link->sendMessageToWorker (pack (type, 0, payload));
}

void IsolatedPlugin::sendParam (int index, float value)
{
    juce::MemoryOutputStream o;
    o.writeInt (index);
    o.writeFloat (value);
    send (msgSetParam, o.getMemoryBlock());
}

void IsolatedPlugin::messageFromHelper (const juce::MemoryBlock& mb)
{
    int type = 0, id = 0;
    juce::MemoryBlock payload;

    if (! unpack (mb, type, id, payload))
        return;

    if (type == msgReply)
    {
        const juce::ScopedLock sl (replyLock);
        if (id == waitingId)
        {
            replyData = payload;
            gotReply = true;
            replyEvent.signal();
        }
        return;
    }

    // Plugin window frames go straight to the web remote, not via the message thread
    if (type == evViewFrame)
    {
        {
            const juce::ScopedLock sl (viewLock);
            lastViewFrame = payload;
        }
        for (auto& v : liveViews())
            v->setFrame (payload);
        send (msgViewFrameAck, {}); // ready for the next one
        return;
    }

    if (type == evViewMessage)
    {
        juce::MemoryInputStream in (payload, false);
        const auto json = in.readString();
        for (auto& v : liveViews())
            v->messageFromHelper (json);
        return;
    }

    if (type == evViewEnded)
    {
        for (auto& v : liveViews())
            v->endedByHelper();
        const juce::ScopedLock sl (viewLock);
        views.clear();
        return;
    }

    auto token = lifeToken;
    juce::MessageManager::callAsync ([this, token, type, payload]
    {
        if (token->load())
            handleEvent (type, payload);
    });
}

void IsolatedPlugin::connectionLost()
{
    if (expectingLoss)
        return;

    alive = false;
    replyEvent.signal();

    auto token = lifeToken;
    juce::MessageManager::callAsync ([this, token]
    {
        if (token->load() && ! alive)
            restart ("crashed");
    });
}

void IsolatedPlugin::handleEvent (int type, const juce::MemoryBlock& payload)
{
    juce::MemoryInputStream in (payload, false);

    if (type == evParams)
    {
        applyParamChanges (in);
    }
    else if (type == evLatency)
    {
        setLatencySamples (in.readInt());
    }
    else if (type == evState)
    {
        const juce::ScopedLock sl (stateLock);
        lastState = payload;
        hasState = true;
    }
    else if (type == evEditorClosed)
    {
        wantWindow = false;
    }
}

void IsolatedPlugin::timerCallback()
{
    const auto since = stallStartMs.load();

    if (! restarting && alive && since != 0 && juce::Time::getMillisecondCounter() - since > 3000)
        restart ("stopped responding");
}

//==============================================================================
void IsolatedPlugin::setHostLayout (int ins, int outs, int sidechainChannels)
{
    BusesLayout l;
    l.inputBuses.add (setFor (ins));
    l.inputBuses.add (sidechainChannels == 0 ? juce::AudioChannelSet::disabled() : setFor (sidechainChannels));
    l.outputBuses.add (setFor (outs));
    setBusesLayout (l);
}

void IsolatedPlugin::requestLayout (int ins, int outs, bool sidechain)
{
    wantedIns = juce::jlimit (1, 2, ins);
    wantedOuts = juce::jlimit (1, 2, outs);
    wantedSidechain = sidechain;

    juce::MemoryOutputStream o;
    o.writeInt (wantedIns);
    o.writeInt (wantedOuts);
    o.writeBool (wantedSidechain);

    juce::MemoryBlock reply;
    // If the helper doesn't answer, keep the side chain bus on when it's wanted, so the host
    // layout matches the one the helper gets when it is restarted
    int gotIns = wantedIns, gotOuts = wantedOuts, gotSc = wantedSidechain ? 2 : 0;

    if (request (msgLayout, o.getMemoryBlock(), reply, 10000))
    {
        juce::MemoryInputStream in (reply, false);
        gotIns = juce::jlimit (1, 2, in.readInt());
        gotOuts = juce::jlimit (1, 2, in.readInt());
        gotSc = juce::jlimit (0, 2, in.readInt());
    }

    setHostLayout (gotIns, gotOuts, gotSc);
}

bool IsolatedPlugin::isBusesLayoutSupported (const BusesLayout& l) const
{
    auto ok = [] (const juce::AudioChannelSet& s) { return s == juce::AudioChannelSet::mono() || s == juce::AudioChannelSet::stereo(); };
    return ok (l.getMainInputChannelSet()) && ok (l.getMainOutputChannelSet())
           && (l.inputBuses.size() < 2 || l.inputBuses[1].isDisabled() || ok (l.inputBuses[1]));
}

void IsolatedPlugin::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    preparedRate = sampleRate;
    preparedBlock = samplesPerBlock;
    wantPrepared = true;
    waitMs = juce::jlimit (10, 100, (int) (4000.0 * samplesPerBlock / juce::jmax (1.0, sampleRate)) + 5);

    juce::MemoryOutputStream o;
    o.writeDouble (sampleRate);
    o.writeInt (samplesPerBlock);

    juce::MemoryBlock reply;
    if (request (msgPrepare, o.getMemoryBlock(), reply, 30000))
    {
        juce::MemoryInputStream in (reply, false);
        setLatencySamples (in.readInt());
        helperPrepared = true;
    }
}

void IsolatedPlugin::releaseResources()
{
    wantPrepared = false;
    helperPrepared = false;
    juce::MemoryBlock reply;
    request (msgRelease, {}, reply, 5000);
}

void IsolatedPlugin::getStateInformation (juce::MemoryBlock& dest)
{
    juce::MemoryBlock reply;
    const bool fresh = request (msgGetState, {}, reply, 6000);

    const juce::ScopedLock sl (stateLock);
    if (fresh)
    {
        lastState = reply;
        hasState = true;
    }

    dest = lastState;
}

void IsolatedPlugin::setStateInformation (const void* data, int size)
{
    juce::MemoryBlock state (data, (size_t) juce::jmax (0, size));
    {
        const juce::ScopedLock sl (stateLock);
        lastState = state;
        hasState = true;
        ++stateGeneration;
    }
    juce::MemoryBlock reply;

    // The reply carries the parameter values the settings brought with them
    if (request (msgSetState, state, reply, 8000))
    {
        juce::MemoryInputStream in (reply, false);
        applyParamChanges (in);
    }
}

void IsolatedPlugin::applyParamChanges (juce::InputStream& in)
{
    const int count = in.readInt();
    for (int i = 0; i < count; ++i)
    {
        const int index = in.readInt();
        const float value = in.readFloat();
        const auto text = in.readString();
        if (auto* p = params[index])
            p->setFromHelper (value, text);
    }
}

juce::AudioProcessorEditor* IsolatedPlugin::createEditor() { return new Placeholder (*this); }

void IsolatedPlugin::showHelperWindow (bool shouldShow)
{
    wantWindow = shouldShow;
    juce::MemoryOutputStream o;
    o.writeBool (shouldShow);
    send (msgShowEditor, o.getMemoryBlock());
}

void IsolatedPlugin::crashHelper() { send (msgCrash, {}); }

//==============================================================================
void IsolatedPlugin::processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer& m)         { handOff (b, m, false); }
void IsolatedPlugin::processBlockBypassed (juce::AudioBuffer<float>& b, juce::MidiBuffer& m) { handOff (b, m, true); }

void IsolatedPlugin::handOff (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi, bool bypassed)
{
    const int n = buffer.getNumSamples();
    const int chans = juce::jmin (buffer.getNumChannels(), (int) Shared::maxChannels);

    // What comes out while the helper isn't there: the input, unprocessed
    // (including the midi, which just carries on to whatever is next)
    auto dry = [&]
    {
        ++blocksMissed;
        const int ins = getMainBusNumInputChannels();
        for (int c = juce::jmax (1, ins); c < buffer.getNumChannels(); ++c)
            buffer.copyFrom (c, 0, buffer, 0, 0, n);
    };

    const juce::SpinLock::ScopedTryLockType lock (audioLock);

    if (! lock.isLocked() || ! alive.load() || ! helperPrepared.load() || pipe == nullptr
        || shared == nullptr || n > Shared::maxBlock || n <= 0)
    {
        dry();
        return;
    }

    char wake = 1;

    if (stale)
    {
        // The helper is still busy with an earlier block
        if (shared->done.load() != shared->request.load())
        {
            dry();
            return;
        }

        while (pipe->read (&wake, 1, 0) > 0) {}
        stale = false;
        stallStartMs = 0;
    }

    shared->numSamples = n;
    shared->numChannels = chans;
    shared->bypassed = bypassed ? 1 : 0;

    if (auto* ph = getPlayHead())
    {
        if (auto pos = ph->getPosition())
        {
            shared->bpm = pos->getBpm().orFallback (120.0);
            shared->ppq = pos->getPpqPosition().orFallback (0.0);
            shared->timeSamples = pos->getTimeInSamples().orFallback (0);
            shared->playing = pos->getIsPlaying() ? 1 : 0;
        }
    }

    for (int c = 0; c < chans; ++c)
        juce::FloatVectorOperations::copy (shared->audio[c], buffer.getReadPointer (c), n);

    midiToShared (midi, shared->midiIn, shared->midiInCount, Shared::maxMidiEvents);

    const auto wanted = shared->request.fetch_add (1) + 1;
    wake = 1;
    pipe->write (&wake, 1, 5);

    const auto sentAt = juce::Time::getMillisecondCounterHiRes();
    const auto deadline = sentAt + waitMs;

    while (shared->done.load() != wanted)
    {
        const auto left = deadline - juce::Time::getMillisecondCounterHiRes();

        if (left <= 0.0 || ! alive.load())
        {
            stale = true;
            juce::uint32 none = 0;
            stallStartMs.compare_exchange_strong (none, juce::jmax ((juce::uint32) 1, juce::Time::getMillisecondCounter()));
            dry();
            return;
        }

        pipe->read (&wake, 1, juce::jmax (1, (int) std::ceil (left)));
    }

    for (int c = 0; c < chans; ++c)
        buffer.copyFrom (c, 0, shared->audio[c], n);

    sharedToMidi (shared->midiOut, shared->midiOutCount, midi);

    ++blocksDone;
    const int us = (int) ((juce::Time::getMillisecondCounterHiRes() - sentAt) * 1000.0);
    avgRoundTripUs = (avgRoundTripUs.load() * 31 + us) / 32;
    if (us > maxRoundTripUs.load())
        maxRoundTripUs = us;
}

//==============================================================================
//==============================================================================
// Helper process side
namespace
{
class HelperProcess final : public Isolation::Worker,
                            private juce::ChildProcessWorker,
                            private juce::Timer,
                            private juce::Thread,
                            private juce::AudioPlayHead
{
public:
    HelperProcess() : juce::Thread ("LiveRack plugin audio")
    {
       #if JUCE_WINDOWS
        // A crash ends the helper at once, so LiveRack notices straight away,
        // instead of Windows holding it open to collect a crash report
        SetErrorMode (GetErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
       #endif
        formatManager.addDefaultFormats();
    }

    ~HelperProcess() override
    {
        stopTimer();
        viewPump.stopTimer();
        view.reset();
        stopAudioThread();
        window.reset();
        plugin.reset();
    }

    using juce::ChildProcessWorker::initialiseFromCommandLine;

private:
    //==========================================================================
    void handleMessageFromCoordinator (const juce::MemoryBlock& mb) override
    {
        juce::MessageManager::callAsync ([this, mb] { handle (mb); });
    }

    void handleConnectionLost() override { juce::JUCEApplicationBase::quit(); }

    void reply (int id, const juce::MemoryBlock& payload) { sendMessageToCoordinator (pack (msgReply, id, payload)); }
    void event (int type, const juce::MemoryBlock& payload) { sendMessageToCoordinator (pack (type, 0, payload)); }

    void handle (const juce::MemoryBlock& mb)
    {
        int type = 0, id = 0;
        juce::MemoryBlock payload;
        if (! unpack (mb, type, id, payload))
            return;

        juce::MemoryInputStream in (payload, false);
        juce::MemoryOutputStream out;

        switch (type)
        {
            case msgLoad:       load (in, out); reply (id, out.getMemoryBlock()); break;

            case msgLayout:
            {
                const int ins = in.readInt(), outs = in.readInt();
                const bool sidechain = in.readBool();
                if (plugin != nullptr)
                {
                    const juce::ScopedLock sl (processLock);
                    Isolation::requestLayout (*plugin, ins, outs, sidechain);
                    out.writeInt (plugin->getMainBusNumInputChannels());
                    out.writeInt (plugin->getMainBusNumOutputChannels());
                    const bool scOn = plugin->getBusCount (true) > 1 && plugin->getBus (true, 1)->isEnabled();
                    out.writeInt (scOn ? plugin->getBus (true, 1)->getNumberOfChannels() : 0);
                }
                reply (id, out.getMemoryBlock());
                break;
            }

            case msgPrepare:
            {
                const double rate = in.readDouble();
                const int block = in.readInt();
                if (plugin != nullptr)
                {
                    const juce::ScopedLock sl (processLock);
                    if (prepared)
                        plugin->releaseResources();
                    plugin->setRateAndBufferSizeDetails (rate, block);
                    plugin->prepareToPlay (rate, block);
                    sampleRate = rate;
                    prepared = true;
                    lastLatency = plugin->getLatencySamples();
                }
                out.writeInt (lastLatency);
                reply (id, out.getMemoryBlock());
                break;
            }

            case msgRelease:
                if (plugin != nullptr)
                {
                    const juce::ScopedLock sl (processLock);
                    if (prepared)
                        plugin->releaseResources();
                    prepared = false;
                }
                reply (id, {});
                break;

            case msgGetState:
            {
                juce::MemoryBlock state;
                if (plugin != nullptr)
                    plugin->getStateInformation (state);
                reply (id, state);
                break;
            }

            case msgSetState:
                if (plugin != nullptr)
                {
                    plugin->setStateInformation (payload.getData(), (int) payload.getSize());
                    writeParamChanges (out);
                }
                reply (id, out.getMemoryBlock());
                break;

            case msgSetParam:
            {
                const int index = in.readInt();
                const float value = in.readFloat();
                if (plugin != nullptr)
                    if (auto* p = plugin->getParameters()[index])
                    {
                        p->setValueNotifyingHost (value);
                        if (juce::isPositiveAndBelow (index, (int) sent.size()))
                            sent[(size_t) index] = p->getValue();
                        sentTextFor (index, *p);
                    }
                break;
            }

            case msgShowEditor: showWindow (in.readBool()); break;

            case msgViewOpen:
            {
                const float scale = in.readFloat();
                const float quality = in.readFloat();
                const bool raise = in.readBool();
                openView (scale, quality, raise);
                break;
            }

            case msgViewInput:
                if (view != nullptr)
                    view->input (juce::JSON::parse (in.readString()));
                break;

            case msgViewClose:    closeView(); break;
            case msgViewFrameAck: frameSentMs = 0; break;

            case msgCrash:
            {
                volatile int* nowhere = nullptr;
                *nowhere = 1;
                break;
            }

            default: break;
        }
    }

    void load (juce::InputStream& in, juce::OutputStream& out)
    {
        juce::PluginDescription desc;
        juce::String error;

        if (auto xml = juce::parseXML (in.readString()))
            desc.loadFromXml (*xml);

        const double rate = in.readDouble();
        const int block = in.readInt();
        const juce::File sharedFile (in.readString());
        const auto pipeName = in.readString();

        mapping = std::make_unique<juce::MemoryMappedFile> (sharedFile, juce::MemoryMappedFile::readWrite, false);

        if (mapping->getData() == nullptr || mapping->getSize() < sizeof (Shared))
            error = "Couldn't map the shared audio buffer";
        else if (! pipe.openExisting (pipeName))
            error = "Couldn't open the audio wake-up pipe";
        else
        {
           #if LIVERACK_PREVIEW_HOOKS
            // Test builds: pretend to be a plugin that takes a while to load
            if (const int ms = juce::SystemStats::getEnvironmentVariable ("LIVERACK_TEST_SLOW_LOAD", "0").getIntValue(); ms > 0)
                juce::Thread::sleep (ms);
           #endif
            plugin = formatManager.createPluginInstance (desc, rate, block, error);
        }

        if (plugin == nullptr)
        {
            out.writeBool (false);
            out.writeString (error.isNotEmpty() ? error : "Couldn't load " + desc.name);
            return;
        }

        shared = static_cast<Shared*> (mapping->getData());
        sampleRate = rate;
        plugin->setPlayHead (this);
        lastLatency = plugin->getLatencySamples();

        out.writeBool (true);
        out.writeString ({});
        out.writeInt (plugin->getMainBusNumInputChannels());
        out.writeInt (plugin->getMainBusNumOutputChannels());
        out.writeBool (plugin->acceptsMidi());
        out.writeBool (plugin->producesMidi());
        out.writeBool (plugin->getBusCount (true) > 1);
        out.writeInt (lastLatency);

        const auto& ps = plugin->getParameters();
        out.writeInt (ps.size());
        sent.assign ((size_t) ps.size(), 0.0f);

        for (int i = 0; i < ps.size(); ++i)
        {
            auto* p = ps[i];
            auto* hosted = dynamic_cast<juce::AudioPluginInstance::HostedParameter*> (p);
            out.writeString (hosted != nullptr ? hosted->getParameterID() : juce::String (i));
            out.writeString (p->getName (128));
            out.writeString (p->getLabel());
            out.writeFloat (p->getDefaultValue());
            out.writeInt (p->getNumSteps());
            out.writeBool (p->isDiscrete());
            out.writeBool (p->isBoolean());
            sent[(size_t) i] = p->getValue();
            out.writeFloat (sent[(size_t) i]);
            out.writeString (p->getCurrentValueAsText());
        }

        char b = 0;
        pipe.read (&b, 1, 0); // opens our reading end

        if (! startRealtimeThread (juce::Thread::RealtimeOptions().withPriority (9)
                                       .withApproximateAudioProcessingTime (block, rate)))
            startThread (juce::Thread::Priority::highest);

        startTimerHz (15);
    }

    //==========================================================================
    // Parameter changes made in the plugin's window go back to LiveRack, and so
    // do the plugin's settings once they've been still for a moment (they are
    // what a restarted helper gets back).
    void timerCallback() override
    {
        if (plugin == nullptr)
            return;

        juce::MemoryOutputStream o;
        const auto now = juce::Time::getMillisecondCounter();

        if (writeParamChanges (o) > 0)
        {
            event (evParams, o.getMemoryBlock());
            stateDirtySince = now;
        }

        if (stateDirtySince != 0 && now - stateDirtySince > 1000)
            pushState();

        if (const int latency = plugin->getLatencySamples(); latency != lastLatency)
        {
            lastLatency = latency;
            juce::MemoryOutputStream o;
            o.writeInt (latency);
            event (evLatency, o.getMemoryBlock());
        }
    }

    // count, then index / value / text for each parameter that changed
    int writeParamChanges (juce::OutputStream& out)
    {
        const auto& ps = plugin->getParameters();
        juce::MemoryOutputStream changes;
        int count = 0;

        for (int i = 0; i < ps.size() && i < (int) sent.size(); ++i)
        {
            const float v = ps[i]->getValue();
            if (std::abs (v - sent[(size_t) i]) > 1.0e-6f)
            {
                sent[(size_t) i] = v;
                changes.writeInt (i);
                changes.writeFloat (v);
                changes.writeString (ps[i]->getCurrentValueAsText());
                ++count;
            }
        }

        out.writeInt (count);
        out.write (changes.getData(), changes.getDataSize());
        return count;
    }

    void sentTextFor (int index, juce::AudioProcessorParameter& p)
    {
        juce::MemoryOutputStream o;
        o.writeInt (1);
        o.writeInt (index);
        o.writeFloat (p.getValue());
        o.writeString (p.getCurrentValueAsText());
        event (evParams, o.getMemoryBlock());
        stateDirtySince = juce::Time::getMillisecondCounter();
    }

    void pushState()
    {
        stateDirtySince = 0;
        juce::MemoryBlock state;
        plugin->getStateInformation (state);
        event (evState, state);
    }

    //==========================================================================
    struct Window final : public juce::DocumentWindow
    {
        Window (const juce::String& name, HelperProcess& o)
            : juce::DocumentWindow (name, Theme::panel, juce::DocumentWindow::closeButton), owner (o)
        {
            setUsingNativeTitleBar (true);
        }

        void closeButtonPressed() override { owner.windowClosedByUser(); }
        HelperProcess& owner;
    };

    // LiveRack asks for the window (its panel shows the plugin, or "Show Plugin
    // Window"); the web remote and LiveRack's own panel also need it while
    // either is showing a live picture of the plugin
    void showWindow (bool shouldShow)
    {
        wantedByLiveRack = shouldShow;
        updateWindow();

        if (shouldShow && window != nullptr)
        {
            juce::Process::makeForegroundProcess();
            window->toFront (true);
        }
    }

    void updateWindow()
    {
        const bool wanted = plugin != nullptr && (wantedByLiveRack || view != nullptr || viewOpening);

        if (! wanted)
        {
            if (window != nullptr)
            {
                windowPos = window->getPosition();
                window.reset();
                pushState();
            }
            return;
        }

        if (window == nullptr)
        {
            auto* editor = plugin->hasEditor() ? plugin->createEditorIfNeeded() : nullptr;
           #if LIVERACK_PREVIEW_HOOKS
            // Previews: JUCE-drawn editors, so window capture can be tested
            if (juce::SystemStats::getEnvironmentVariable ("LIVERACK_PREVIEW_GENERIC", {}).isNotEmpty())
                editor = new juce::GenericAudioProcessorEditor (*plugin);
           #endif
            if (editor == nullptr)
                return;

            window = std::make_unique<Window> (plugin->getName(), *this);
            window->setContentOwned (editor, true);
            window->setResizable (editor->isResizable(), false);

            if (windowPos.x == -1)
                window->centreWithSize (window->getWidth(), window->getHeight());
            else
                window->setTopLeftPosition (windowPos);

            window->setVisible (true);
        }

        // Only float over everything when the user deliberately asked to see
        // the real window; a picture taken just for a panel shouldn't intrude
        window->setAlwaysOnTop (wantedByLiveRack);
    }

    void windowClosedByUser()
    {
        if (view != nullptr)
        {
            view->windowClosed ("The plugin window was closed on the LiveRack computer.");
            pumpView(); // passes the message on and ends the view
        }

        showWindow (false);
        event (evEditorClosed, {});
    }

    //==========================================================================
    // The plugin's window on the web remote: captured here, where the window is
    void openView (float scale, float quality, bool raiseWindow)
    {
        if (view != nullptr)
            return; // already showing: another device joins it

        if (plugin == nullptr)
            return viewError ("The plugin isn't loaded.");

        viewOpening = true;
        updateWindow();
        viewOpening = false;

        if (window == nullptr)
            return viewError ("This plugin has no window.");

        PluginViewCapture::Options options;
        options.scale = scale;
        options.quality = quality;
        options.raiseWindow = raiseWindow;
        juce::String error;

        if (auto capture = PluginViewCapture::create (*window, options, error))
        {
            view = std::move (capture);
            frameSentMs = 0;
            viewPump.startTimerHz (60);
        }
        else
        {
            updateWindow();
            viewError (error.isNotEmpty() ? error : "Couldn't show the plugin window.");
        }
    }

    void viewError (const juce::String& message)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("t", "error");
        o->setProperty ("msg", message);
        juce::MemoryOutputStream out;
        out.writeString (juce::JSON::toString (juce::var (o), true));
        event (evViewMessage, out.getMemoryBlock());
        event (evViewEnded, {});
    }

    void closeView()
    {
        viewPump.stopTimer();
        if (view != nullptr)
        {
            view->stop();
            view.reset();
        }
        updateWindow();
    }

    void pumpView()
    {
        if (view == nullptr)
            return;

        juce::String json;
        while (view->takeMessage (json))
        {
            juce::MemoryOutputStream o;
            o.writeString (json);
            event (evViewMessage, o.getMemoryBlock());
        }

        if (view->hasEnded())
        {
            event (evViewEnded, {});
            closeView();
            return;
        }

        // One frame on its way at a time; LiveRack says when it's arrived
        const auto now = juce::Time::getMillisecondCounter();
        if (frameSentMs != 0 && now - frameSentMs < 1000)
            return;

        juce::MemoryBlock jpeg;
        if (view->takeFrame (jpeg))
        {
            frameSentMs = juce::jmax ((juce::uint32) 1, now);
            event (evViewFrame, jpeg);
        }
    }

    //==========================================================================
    // The audio thread: waits for LiveRack to hand over a block
    void run() override
    {
        auto handled = shared->done.load();

        while (! threadShouldExit())
        {
            char wake = 0;
            pipe.read (&wake, 1, 100);

            const auto wanted = shared->request.load();
            if (wanted == handled)
                continue;

            {
                const juce::ScopedLock sl (processLock);
                if (plugin != nullptr && prepared)
                    processOne();
                else
                    shared->midiOutCount = 0; // or the host replays the last block's MIDI
            }

            handled = wanted;
            shared->done.store (wanted);
            wake = 1;
            pipe.write (&wake, 1, 20);
        }
    }

    void processOne()
    {
        const int n = juce::jlimit (0, (int) Shared::maxBlock, (int) shared->numSamples);
        const int given = juce::jlimit (0, (int) Shared::maxChannels, (int) shared->numChannels);
        const int chans = juce::jlimit (1, (int) Shared::maxChannels,
                                        juce::jmax (plugin->getTotalNumInputChannels(), plugin->getTotalNumOutputChannels()));
        float* channels[Shared::maxChannels];

        for (int c = 0; c < chans; ++c)
        {
            channels[c] = shared->audio[c];
            if (c >= given)
                juce::FloatVectorOperations::clear (channels[c], n);
        }

        juce::AudioBuffer<float> buffer (channels, chans, n);
        juce::MidiBuffer midi;
        sharedToMidi (shared->midiIn, shared->midiInCount, midi);
        const juce::ScopedNoDenormals noDenormals;
        const bool bypass = shared->bypassed != 0;

        // The rack's bypass decides, as it does for plugins inside LiveRack
        if (auto* bp = plugin->getBypassParameter())
        {
            if ((bp->getValue() >= 0.5f) != bypass)
                bp->setValue (bypass ? 1.0f : 0.0f);

            plugin->processBlock (buffer, midi);
        }
        else if (bypass)
        {
            plugin->processBlockBypassed (buffer, midi);
        }
        else
        {
            plugin->processBlock (buffer, midi);
        }

        midiToShared (midi, shared->midiOut, shared->midiOutCount, Shared::maxMidiEvents);
    }

    void stopAudioThread()
    {
        signalThreadShouldExit();
        stopThread (2000);
    }

    juce::Optional<juce::AudioPlayHead::PositionInfo> getPosition() const override
    {
        juce::AudioPlayHead::PositionInfo info;

        if (shared != nullptr)
        {
            info.setBpm (shared->bpm);
            info.setPpqPosition (shared->ppq);
            info.setTimeInSamples (shared->timeSamples);
            info.setTimeInSeconds ((double) shared->timeSamples / juce::jmax (1.0, sampleRate));
            info.setIsPlaying (shared->playing != 0);
            info.setTimeSignature (juce::AudioPlayHead::TimeSignature { 4, 4 });
        }

        return info;
    }

    juce::AudioPluginFormatManager formatManager;
    std::unique_ptr<juce::AudioPluginInstance> plugin;
    std::unique_ptr<juce::MemoryMappedFile> mapping;
    Shared* shared = nullptr;
    juce::NamedPipe pipe;
    juce::CriticalSection processLock;
    bool prepared = false;
    double sampleRate = 48000.0;
    int lastLatency = 0;
    std::vector<float> sent;
    juce::uint32 stateDirtySince = 0;
    std::unique_ptr<Window> window;
    juce::Point<int> windowPos { -1, -1 };
    bool wantedByLiveRack = false, viewOpening = false;

    std::shared_ptr<PluginViewCapture> view;
    juce::uint32 frameSentMs = 0;
    juce::TimedCallback viewPump { [this] { pumpView(); } };
};
}

std::unique_ptr<Isolation::Worker> Isolation::startWorkerIfRequested (const juce::String& commandLine)
{
    auto helper = std::make_unique<HelperProcess>();

    if (helper->initialiseFromCommandLine (commandLine, Isolation::workerUID))
        return helper;

    return nullptr;
}
