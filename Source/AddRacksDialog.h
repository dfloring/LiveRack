#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "AddRacks.h"
#include "LiveConnection.h"

// "Add several racks...": a names box (one rack per line), a default format,
// a count and a live summary of where the racks land. Used by Native and Client.
class AddRacksDialog : public juce::Component
{
public:
    explicit AddRacksDialog (LiveConnection&);

    // Opens it in front of everything; onAdd gets the racks to create
    static void show (LiveConnection&, std::function<void (std::vector<AddRacks::NewRack>)> onAdd);

    // For the tests: type into the box and press Add
    void setNames (const juce::String&);
    std::vector<AddRacks::NewRack> currentRacks() const { return racks; }
    bool canAdd() const { return addButton.isEnabled(); }
    void add();

    void resized() override;

    std::function<void (std::vector<AddRacks::NewRack>)> onAdd;

private:
    struct Box : juce::TextEditor
    {
        std::function<void()> onCommandReturn;
        bool keyPressed (const juce::KeyPress& k) override
        {
            if (k.getKeyCode() == juce::KeyPress::returnKey && k.getModifiers().isCommandDown() && onCommandReturn != nullptr)
            {
                onCommandReturn();
                return true;
            }
            return juce::TextEditor::keyPressed (k);
        }
    };

    void refresh();
    void close();

    LiveConnection& live;
    Box names;
    juce::ToggleButton monoButton { "Mono" }, stereoButton { "Stereo" };
    juce::Label formatLabel { {}, "Format for new racks:" }, countLabel { {}, "How many:" };
    juce::TextEditor count;
    juce::Label summaryLabel, hintLabel;
    juce::TextButton addButton { "Add" }, cancelButton { "Cancel" };
    std::vector<AddRacks::NewRack> racks;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AddRacksDialog)
};
