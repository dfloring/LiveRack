#include "EventLog.h"
#include "RackEngine.h"

static constexpr juce::int64 repeatWindowMs = 2000;
static constexpr juce::int64 oneDayMs = 24LL * 60 * 60 * 1000;

EventLog& EventLog::get()
{
    static EventLog instance (RackEngine::getSettingsDir().getChildFile ("logs"));
    return instance;
}

EventLog::EventLog (const juce::File& f, int days) : juce::Thread ("Event log"), folder (f), keepDays (days)
{
    folder.createDirectory();
    removeOldFiles();
    lastCleanup = juce::Time::currentTimeMillis();
    openService();
    startThread (juce::Thread::Priority::low);
}

EventLog::~EventLog()
{
    flush();
    stopThread (2000);
}

juce::String EventLog::levelWord (Level l)
{
    return l == Level::problem ? "Problem" : l == Level::warning ? "Warning" : "Info";
}

juce::String EventLog::format (const Line& l)
{
    return l.time.formatted ("%Y-%m-%d %H:%M:%S") + "  " + levelWord (l.level).paddedRight (' ', 7) + "  "
         + l.category.paddedRight (' ', 11) + "  " + l.text;
}

void EventLog::log (Level level, const char* category, const juce::String& text)
{
    Note n;
    n.millis = juce::Time::currentTimeMillis();
    n.level = level;
    juce::String (category).copyToUTF8 (n.category, sizeof (n.category));
    text.copyToUTF8 (n.text, sizeof (n.text));   // cut if longer

    if (! post (n))
        ++dropped;
}

bool EventLog::post (const Note& n)
{
    {
        const juce::SpinLock::ScopedLockType sl (producerLock);
        int start1, size1, start2, size2;
        fifo.prepareToWrite (1, start1, size1, start2, size2);
        if (size1 + size2 == 0)
            return false;
        queue[size1 > 0 ? start1 : start2] = n;
        fifo.finishedWrite (1);
        ++queued;
    }
    wake.signal();
    return true;
}

void EventLog::startNewService()
{
    Note n;
    n.kind = Note::Kind::newService;
    post (n);
}

void EventLog::flush()
{
    Note n;
    n.kind = Note::Kind::flush;
    for (int i = 0; i < 100 && ! post (n); ++i)
        juce::Thread::sleep (5);

    const auto target = queued.load();
    for (int i = 0; i < 400 && done.load() < target; ++i)
        juce::Thread::sleep (5);
}

std::vector<EventLog::Line> EventLog::getLines() const
{
    const juce::ScopedLock sl (linesLock);
    return lines;
}

juce::File EventLog::getCurrentFile() const
{
    const juce::ScopedLock sl (linesLock);
    return file;
}

int EventLog::removeOldFiles()
{
    int removed = 0;
    const auto cutoff = juce::Time::getCurrentTime() - juce::RelativeTime::days ((double) keepDays);

    for (auto& f : folder.findChildFiles (juce::File::findFiles, false, "service-*.txt"))
        if (f != getCurrentFile() && f.getLastModificationTime() < cutoff && f.deleteFile())
            ++removed;

    return removed;
}

void EventLog::openService()
{
    const juce::ScopedLock sl (linesLock);
    lines.clear();
    writeFailed = false;
    file = folder.getChildFile ("service-" + juce::Time::getCurrentTime().formatted ("%Y-%m-%d-%H%M%S") + ".txt");
    for (int n = 2; file.exists(); ++n)   // two services in the same second
        file = folder.getChildFile ("service-" + juce::Time::getCurrentTime().formatted ("%Y-%m-%d-%H%M%S") + "-" + juce::String (n) + ".txt");
}

void EventLog::remember (const Line& l)
{
    const juce::ScopedLock sl (linesLock);
    lines.push_back (l);
    if ((int) lines.size() > keepInMemory)
        lines.erase (lines.begin());
}

void EventLog::write (const Line& l)
{
    remember (l);

    if (! file.appendText (format (l) + "\n") && ! writeFailed)
    {
        // The show carries on; the screen shows that the file isn't being kept
        writeFailed = true;
        Line problem { juce::Time::getCurrentTime(), Level::problem, "Show", "The event log can't be saved to disk. Recent events are kept in memory only." };
        remember (problem);
    }
}

void EventLog::flushRepeat()
{
    if (repeatCount > 0)
    {
        Line l = repeatFirst;
        l.time = juce::Time (repeatLastMillis);
        l.text = repeatFirst.text + " x" + juce::String (repeatCount + 1) + ", "
               + repeatFirst.time.formatted ("%H:%M:%S") + " to " + l.time.formatted ("%H:%M:%S");
        write (l);
    }
    repeatCount = 0;
    repeatFirst = {};
}

void EventLog::handle (const Note& n)
{
    if (n.kind == Note::Kind::flush)
    {
        flushRepeat();
        return;
    }

    if (n.kind == Note::Kind::newService)
    {
        flushRepeat();
        write ({ juce::Time::getCurrentTime(), Level::info, "Show", "Service ended" });
        openService();
        write ({ juce::Time::getCurrentTime(), Level::info, "Show", "Service started" });
        return;
    }

    Line l { juce::Time (n.millis), n.level, n.category, juce::String::fromUTF8 (n.text) };

    if (repeatFirst.text == l.text && repeatFirst.category == l.category
        && repeatFirst.level == l.level && n.millis - repeatLastMillis <= repeatWindowMs)
    {
        ++repeatCount;
        repeatLastMillis = n.millis;
        return;
    }

    flushRepeat();
    repeatFirst = l;
    repeatLastMillis = n.millis;
    write (l);
}

void EventLog::run()
{
    write ({ juce::Time::getCurrentTime(), Level::info, "Show", "Service started" });

    while (! threadShouldExit())
    {
        wake.wait (1000);

        int start1, size1, start2, size2;
        for (;;)
        {
            fifo.prepareToRead (1, start1, size1, start2, size2);
            if (size1 + size2 == 0)
                break;
            const Note n = queue[size1 > 0 ? start1 : start2];
            fifo.finishedRead (1);
            handle (n);
            ++done;
        }

        // A run of repeats ends when nothing new has come for a moment
        if (repeatCount > 0 && juce::Time::currentTimeMillis() - repeatLastMillis > repeatWindowMs)
            flushRepeat();

        const int lost = dropped.load();
        if (lost > reportedDropped.load())
        {
            reportedDropped = lost;
            write ({ juce::Time::getCurrentTime(), Level::warning, "Show", "Some events were not recorded (the log was too busy)." });
        }

        if (juce::Time::currentTimeMillis() - lastCleanup > oneDayMs)
        {
            lastCleanup = juce::Time::currentTimeMillis();
            removeOldFiles();
        }
    }

    flushRepeat();
}
