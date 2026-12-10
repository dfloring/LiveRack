#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "LiveConnection.h"

// "Name racks...": the visible racks' names, one per line in strip order, to
// rename in one pass. OK renames in order. Used by Native and Client.
class NameRacksDialog : public juce::Component
{
public:
    explicit NameRacksDialog (LiveConnection&);

    // Opens it in front of everything (nothing if there are no racks)
    static void show (LiveConnection&);

    // For the tests: type into the box and press OK
    void setNames (const juce::String&);
    void apply();

    void resized() override;

private:
    void refresh();
    void close();

    LiveConnection& live;
    std::vector<int> racks;   // the visible racks, in strip order, when it opened
    juce::TextEditor names;
    juce::Label hintLabel, countLabel;
    juce::TextButton okButton { "OK" }, cancelButton { "Cancel" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NameRacksDialog)
};
