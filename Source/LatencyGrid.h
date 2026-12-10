#pragma once
#include "LiveConnection.h"

// The Latency groups tab: racks down the side, columns None and A-H.
// Click a cell to put that rack in that group (the rest of its row clears);
// click a group's header to name it (up to 12 characters, one set per show).
// Works on any LiveConnection, so Native and Client are the same.
class LatencyGrid : public juce::Component,
                    private juce::Timer
{
public:
    explicit LatencyGrid (LiveConnection&);
    ~LatencyGrid() override;

    std::function<void (int rack)> onSelectRack;

    void setSelectedRack (int rack);
    void refresh();

    // What a click on a cell does (also used by the tests)
    void assign (int rack, int group);

    // Naming: open the editor over a group's header, and what Return does
    void beginRename (int group);
    void commitRename();
    void cancelRename();
    void setNameForTest (const juce::String& t) { nameEditor.setText (t, false); commitRename(); }   // typing a name and pressing Return

    void paint (juce::Graphics&) override;
    void resized() override;

#if LIVERACK_PREVIEW_HOOKS
    friend struct PreviewHooks;
   #endif
private:
    class Rows;
    class Header;
    void timerCallback() override;
    juce::String signature() const;
    int cellWidth() const;
    std::vector<int> shownRacks() const;
    juce::String footerText() const;
    bool editable() const;

    LiveConnection& engine;
    int selectedRack = -1;
    int editing = 0;            // the group whose name is being edited, 0 = none
    juce::String lastSignature;
    juce::String message;       // shown instead of the grid, if any

    juce::TextButton allRacksButton { "All racks" };
    juce::Label help;
    juce::TextEditor nameEditor;
    std::unique_ptr<Header> header;
    std::unique_ptr<Rows> rows;
    juce::Viewport viewport;
};
