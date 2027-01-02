#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "LiveConnection.h"

// The event log: what happened during a service, one line each, with the
// filters, the list of services, and saving or copying the text. Here or on a
// server (it reads everything through the LiveConnection).
class LogPanel : public juce::Component,
                 private juce::ListBoxModel,
                 private juce::Timer
{
public:
    explicit LogPanel (LiveConnection&);
    ~LogPanel() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
   #if LIVERACK_PREVIEW_HOOKS
    friend struct PreviewHooks;
    friend struct ClientPreview;
   #endif

    enum class Filter { all, warnings, problems };
    static constexpr int rowHeight = 32;

    int getNumRows() override;
    void paintListBoxItem (int row, juce::Graphics&, int width, int height, bool selected) override;
    void timerCallback() override;

    void update (bool force);
    void showService (const juce::String& serviceId);   // empty = the current one
    bool isAtBottom() const;
    void scrollToLatest();
    bool viewingOld() const;
    const EventLog::ServiceInfo* serviceInfo() const;
    juce::String stripText() const;
    juce::String stateText() const;
    void chooseServices();
    void askNewService();
    void save();
    void copy();

    LiveConnection& live;
    juce::String serviceId;             // empty = the current service
    Filter filter = Filter::all;
    std::vector<EventLog::Line> lines;
    std::vector<int> shown;             // indexes into lines that pass the filter
    std::vector<EventLog::ServiceInfo> services;
    bool loaded = false, following = true, wasConnected = true;
    int builtFor = -1;                  // the change count the list was built from

    juce::ListBox list { {}, this };
    juce::TextButton allButton { "All" }, warningsButton { "Warnings and problems" }, problemsButton { "Problems only" },
                     servicesButton { "Services..." }, newServiceButton { "Start new service" },
                     saveButton { "Save as text file" }, copyButton { "Copy" },
                     jumpButton { "Jump to latest" }, currentButton { "Back to current service" };
    juce::Label stateLabel;
    std::unique_ptr<juce::FileChooser> chooser;
};
