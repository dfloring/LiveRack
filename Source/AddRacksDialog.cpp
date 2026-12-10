#include "AddRacksDialog.h"
#include "Theme.h"

AddRacksDialog::AddRacksDialog (LiveConnection& l) : live (l)
{
    names.setMultiLine (true, false);
    names.setReturnKeyStartsNewLine (true);
    names.setScrollbarsShown (true);
    names.setFont (juce::Font (juce::FontOptions (Theme::fontLarge)));
    names.setColour (juce::TextEditor::backgroundColourId, Theme::well);
    names.setColour (juce::TextEditor::textColourId, Theme::text);
    names.setColour (juce::TextEditor::outlineColourId, Theme::border);
    names.setColour (juce::TextEditor::focusedOutlineColourId, Theme::accent);
    names.onTextChange = [this] { refresh(); };
    names.onCommandReturn = [this] { add(); };
    addAndMakeVisible (names);

    monoButton.setRadioGroupId (1);
    stereoButton.setRadioGroupId (1);
    monoButton.setToggleState (true, juce::dontSendNotification);
    monoButton.onClick = stereoButton.onClick = [this] { refresh(); };
    addAndMakeVisible (monoButton);
    addAndMakeVisible (stereoButton);

    count.setInputRestrictions (3, "0123456789");
    count.setText ("1", false);
    count.setColour (juce::TextEditor::backgroundColourId, Theme::well);
    count.setColour (juce::TextEditor::textColourId, Theme::text);
    count.setColour (juce::TextEditor::outlineColourId, Theme::border);
    count.onTextChange = [this] { refresh(); };
    // The count can't go below the lines in the box
    count.onFocusLost = count.onReturnKey = [this]
    {
        const int lines = juce::jmin (AddRacks::maxRacks, AddRacks::numLines (names.getText()));
        if (count.getText().getIntValue() < juce::jmax (1, lines))
            count.setText (juce::String (juce::jmax (1, lines)), true);
    };
    addAndMakeVisible (count);

    for (auto* lb : { &formatLabel, &countLabel, &summaryLabel, &hintLabel })
    {
        lb->setColour (juce::Label::textColourId, Theme::textDim);
        lb->setFont (juce::Font (juce::FontOptions (Theme::fontBody)));
        addAndMakeVisible (lb);
    }
    summaryLabel.setColour (juce::Label::textColourId, Theme::text);
    hintLabel.setText ("One name per line. Blank line = Rack N. End a line with /st for stereo.", juce::dontSendNotification);

    addButton.onClick = [this] { add(); };
    cancelButton.onClick = [this] { close(); };
    cancelButton.addShortcut (juce::KeyPress (juce::KeyPress::escapeKey));
    addAndMakeVisible (addButton);
    addAndMakeVisible (cancelButton);

    setSize (520, 470);
    refresh();
    names.grabKeyboardFocus();
}

void AddRacksDialog::show (LiveConnection& live, std::function<void (std::vector<AddRacks::NewRack>)> onAdd)
{
    auto content = std::make_unique<AddRacksDialog> (live);
    content->onAdd = std::move (onAdd);

    juce::DialogWindow::LaunchOptions o;
    o.dialogTitle = "Add several racks";
    o.dialogBackgroundColour = Theme::panel;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = true;
    o.resizable = false;
    o.content.setOwned (content.release());
    o.launchAsync();
}

void AddRacksDialog::setNames (const juce::String& t)
{
    names.setText (t, true);
    refresh(); // the text change message comes later
}

void AddRacksDialog::refresh()
{
    const int lines = AddRacks::numLines (names.getText());
    const int asked = count.getText().getIntValue();
    const int wanted = juce::jmax (1, asked, juce::jmin (lines, AddRacks::maxRacks));
    const bool tooMany = asked > AddRacks::maxRacks;

    racks = AddRacks::parse (names.getText(), stereoButton.getToggleState(), juce::jmin (wanted, AddRacks::maxRacks), live.getNumRacks());

    count.setColour (juce::TextEditor::textColourId, tooMany ? Theme::red : Theme::text);
    count.repaint();
    addButton.setEnabled (! tooMany && live.isConnected());

    if (tooMany)
        summaryLabel.setText ("Maximum " + juce::String (AddRacks::maxRacks) + " racks", juce::dontSendNotification);
    else
        summaryLabel.setText (AddRacks::summary (AddRacks::nextFreeChannel (live), racks)
                              + (lines > AddRacks::maxRacks ? " Lines beyond " + juce::String (AddRacks::maxRacks) + " are ignored." : juce::String()),
                              juce::dontSendNotification);
}

void AddRacksDialog::add()
{
    if (! addButton.isEnabled())
        return;
    if (onAdd != nullptr)
        onAdd (racks);
    close();
}

void AddRacksDialog::close()
{
    if (auto* w = findParentComponentOfClass<juce::DialogWindow>())
        w->exitModalState (0);
}

void AddRacksDialog::resized()
{
    auto a = getLocalBounds().reduced (16);
    auto buttons = a.removeFromBottom (44);
    cancelButton.setBounds (buttons.removeFromRight (110));
    buttons.removeFromRight (10);
    addButton.setBounds (buttons.removeFromRight (110));
    a.removeFromBottom (10);
    summaryLabel.setBounds (a.removeFromBottom (44));
    hintLabel.setBounds (a.removeFromBottom (22));
    a.removeFromBottom (6);
    auto row = a.removeFromBottom (32);
    formatLabel.setBounds (row.removeFromLeft (150));
    monoButton.setBounds (row.removeFromLeft (80));
    stereoButton.setBounds (row.removeFromLeft (90));
    row.removeFromLeft (20);
    countLabel.setBounds (row.removeFromLeft (80));
    count.setBounds (row.removeFromLeft (50).reduced (0, 3));
    a.removeFromBottom (8);
    names.setBounds (a);
}
