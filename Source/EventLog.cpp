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

juce::String EventLog::getCurrentId() const
{
    return getCurrentFile().getFileNameWithoutExtension();
}

bool EventLog::isServiceId (const juce::String& id)
{
    return id.startsWith ("service-") && id.length() < 40 && id.containsOnly ("service-0123456789");
}

juce::File EventLog::fileFor (const juce::String& id) const
{
    return isServiceId (id) ? folder.getChildFile (id + ".txt") : juce::File();
}

bool EventLog::parseLine (const juce::String& text, Line& l)
{
    // As format() writes it: "2026-01-11 09:30:00  Problem  Plugins      the sentence"
    if (text.length() < 43)
        return false;

    const int year = text.substring (0, 4).getIntValue(), month = text.substring (5, 7).getIntValue(), day = text.substring (8, 10).getIntValue();
    if (year < 2000 || month < 1 || month > 12 || day < 1 || day > 31)
        return false;

    l.time = juce::Time (year, month - 1, day, text.substring (11, 13).getIntValue(), text.substring (14, 16).getIntValue(),
                         text.substring (17, 19).getIntValue(), 0, true);
    const auto word = text.substring (21, 28).trim();
    l.level = word == "Problem" ? Level::problem : word == "Warning" ? Level::warning : Level::info;
    l.category = text.substring (30, 41).trim();
    l.text = text.substring (43);
    return true;
}

std::vector<EventLog::ServiceInfo> EventLog::listServices()
{
    {
        const juce::ScopedLock sl (linesLock);
        if (servicesCacheChanges == changes.load())
            return servicesCache;
    }

    const auto changesNow = changes.load();
    const auto currentId = getCurrentId();
    std::vector<ServiceInfo> list;

    for (auto& f : folder.findChildFiles (juce::File::findFiles, false, "service-*.txt"))
    {
        const auto id = f.getFileNameWithoutExtension();
        if (! isServiceId (id))
            continue;

        ServiceInfo info;
        if (id != currentId)
        {
            const juce::ScopedLock sl (linesLock);
            const auto known = oldServices.find (id);
            if (known != oldServices.end())
                info = known->second;
        }

        if (info.id.isEmpty())
        {
            info.id = id;
            // "service-2026-01-11-093000": the service's start
            info.start = juce::Time (id.substring (8, 12).getIntValue(), id.substring (13, 15).getIntValue() - 1, id.substring (16, 18).getIntValue(),
                                     id.substring (19, 21).getIntValue(), id.substring (21, 23).getIntValue(), id.substring (23, 25).getIntValue(), 0, true);
            if (id != currentId)
            {
                for (auto& text : juce::StringArray::fromLines (f.loadFileAsString()))
                {
                    Line l;
                    if (parseLine (text, l))
                    {
                        ++info.events;
                        if (l.level == Level::problem)
                            ++info.problems;
                    }
                }
                const juce::ScopedLock sl (linesLock);
                oldServices[id] = info;
            }
        }

        info.current = id == currentId;
        if (info.current)
        {
            const juce::ScopedLock sl (linesLock);
            info.events = currentEvents;
            info.problems = currentProblems;
        }
        list.push_back (info);
    }

    // The current one may have no file when it can't be written
    if (std::none_of (list.begin(), list.end(), [] (const ServiceInfo& i) { return i.current; }) && currentId.isNotEmpty())
    {
        const juce::ScopedLock sl (linesLock);
        list.push_back ({ currentId, juce::Time::getCurrentTime(), currentEvents, currentProblems, true });
    }

    std::sort (list.begin(), list.end(), [] (const ServiceInfo& a, const ServiceInfo& b) { return a.id > b.id; });

    const juce::ScopedLock sl (linesLock);
    servicesCache = list;
    servicesCacheChanges = changesNow;
    return list;
}

std::vector<EventLog::Line> EventLog::getLines (const juce::String& serviceId) const
{
    if (serviceId.isEmpty() || serviceId == getCurrentId())
        return getLines();

    std::vector<Line> result;
    const auto f = fileFor (serviceId);
    if (f.existsAsFile())
        for (auto& text : juce::StringArray::fromLines (f.loadFileAsString()))
        {
            Line l;
            if (parseLine (text, l))
                result.push_back (l);
        }

    constexpr int most = 2000;
    if ((int) result.size() > most)
        result.erase (result.begin(), result.end() - most);
    return result;
}

juce::String EventLog::getText (const juce::String& serviceId) const
{
    const bool current = serviceId.isEmpty() || serviceId == getCurrentId();
    const auto f = current ? getCurrentFile() : fileFor (serviceId);
    if (f.existsAsFile())
        return f.loadFileAsString();

    // Can't be written to disk: what's in memory
    juce::String text;
    if (current)
        for (auto& l : getLines())
            text << format (l) << "\n";
    return text;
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
    currentEvents = currentProblems = 0;
    ++changes;
    writeFailed = false;
    file = folder.getChildFile ("service-" + juce::Time::getCurrentTime().formatted ("%Y-%m-%d-%H%M%S") + ".txt");
    for (int n = 2; file.exists(); ++n)   // two services in the same second
        file = folder.getChildFile ("service-" + juce::Time::getCurrentTime().formatted ("%Y-%m-%d-%H%M%S") + "-" + juce::String (n) + ".txt");
}

void EventLog::remember (const Line& l)
{
    const juce::ScopedLock sl (linesLock);
    lines.push_back (l);
    ++currentEvents;
    if (l.level == Level::problem)
        ++currentProblems;
    ++changes;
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
