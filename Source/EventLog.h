#pragma once
#include <juce_core/juce_core.h>

// What happened during a service, in plain words. One text file per service,
// written as events happen (so a crash or power cut keeps it), old files
// removed after 90 days. Never blocks: log() copies a small fixed-size note
// into a queue and a low-priority thread does the text, the repeats and the file.
//
// Call log() from the message thread or a worker, not from the audio callback
// (its producer side takes a spin lock for a few instructions).
class EventLog : private juce::Thread
{
public:
    enum class Level { info, warning, problem };

    struct Line
    {
        juce::Time time;
        Level level = Level::info;
        juce::String category;   // Plugins, Audio, Snapshots, Connections, Show
        juce::String text;
    };

    // The app's log, in the settings folder ("logs")
    static EventLog& get();

    EventLog (const juce::File& folder, int keepDays = 90);
    ~EventLog() override;

    void log (Level, const char* category, const juce::String& text);

    // Closes this service's file and starts a new one
    void startNewService();

    // Waits until everything logged so far is written (tests, shutdown)
    void flush();

    // The latest lines of the current service (at most 500), oldest first
    std::vector<Line> getLines() const;
    // Events thrown away because the queue was full
    int getDroppedCount() const { return dropped.load(); }
    juce::File getCurrentFile() const;

    // Removes service files older than keepDays (not the current one); returns how many
    int removeOldFiles();

    static juce::String levelWord (Level);
    static juce::String format (const Line&);

private:
    struct Note
    {
        juce::int64 millis = 0;
        Level level = Level::info;
        char category[16] {};
        char text[240] {};
        enum class Kind { event, flush, newService } kind = Kind::event;
    };

    bool post (const Note&);
    void run() override;
    void handle (const Note&);
    void flushRepeat();
    void write (const Line&);
    void openService();
    void remember (const Line&);

    static constexpr int queueSize = 256;
    static constexpr int keepInMemory = 500;

    const juce::File folder;
    const int keepDays;

    juce::SpinLock producerLock;
    juce::AbstractFifo fifo { queueSize };
    Note queue[queueSize];
    std::atomic<int> dropped { 0 };
    std::atomic<int> reportedDropped { 0 };
    juce::WaitableEvent wake;
    std::atomic<juce::int64> queued { 0 }, done { 0 };

    // Writer thread only (lines and file are also read under lock)
    mutable juce::CriticalSection linesLock;
    std::vector<Line> lines;
    juce::File file;
    bool writeFailed = false;
    juce::int64 lastCleanup = 0;

    // A run of the same event in a row is one line plus a count
    Line repeatFirst;
    int repeatCount = 0;
    juce::int64 repeatLastMillis = 0;
};
