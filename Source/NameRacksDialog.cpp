#include "NameRacksDialog.h"
#include "AddRacks.h"
#include "Theme.h"

NameRacksDialog::NameRacksDialog (LiveConnection& l) : live (l), racks (l.getVisibleRacks())
{
    juce::StringArray current;
    for (int r : racks)
        current.add (live.getRackConfig (r).name);

    names.setMultiLine (true, false);
    names.setReturnKeyStartsNewLine (true);
    names.setScrollbarsShown (true);
    names.setFont (juce::Font (juce::FontOptions (Theme::fontLarge)));
    names.setColour (juce::TextEditor::backgroundColourId, Theme::well);
    names.setColour (juce::TextEditor::textColourId, Theme::text);
    names.setColour (juce::TextEditor::outlineColourId, Theme::border);
    names.setColour (juce::TextEditor::focusedOutlineColourId, Theme::accent);
    names.setText (current.joinIntoString ("\n"), false);
    names.onTextChange = [this] { fillNote = {}; refresh(); };
    addAndMakeVisible (names);

    for (auto* lb : { &hintLabel, &countLabel })
    {
        lb->setColour (juce::Label::textColourId, Theme::textDim);
        lb->setFont (juce::Font (juce::FontOptions (Theme::fontBody)));
        addAndMakeVisible (lb);
    }
    hintLabel.setText ("One name per line, in strip order. Blank line = keep the name.", juce::dontSendNotification);

    okButton.onClick = [this] { apply(); };
    cancelButton.onClick = [this] { close(); };
    cancelButton.addShortcut (juce::KeyPress (juce::KeyPress::escapeKey));
    consoleButton.setTooltip ("Fill in names from the console's channels, for racks linked to one and still called Rack. Names you set are kept. Nothing changes until OK.");
    consoleButton.onClick = [this] { fillFromConsole(); };
    addAndMakeVisible (consoleButton);
    addAndMakeVisible (okButton);
    addAndMakeVisible (cancelButton);

    setSize (460, 470);
    refresh();
    names.grabKeyboardFocus();
}

void NameRacksDialog::show (LiveConnection& live)
{
    if (! live.isConnected() || live.getVisibleRacks().empty())
        return;

    juce::DialogWindow::LaunchOptions o;
    o.dialogTitle = "Name racks";
    o.dialogBackgroundColour = Theme::panel;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = true;
    o.resizable = false;
    o.content.setOwned (new NameRacksDialog (live));
    o.launchAsync();
}

void NameRacksDialog::setNames (const juce::String& t)
{
    names.setText (t, false);
    refresh();
}

void NameRacksDialog::refresh()
{
    const int lines = AddRacks::numLines (names.getText());
    if (fillNote.isNotEmpty())
    {
        countLabel.setText (fillNote, juce::dontSendNotification);
        countLabel.setColour (juce::Label::textColourId, Theme::text);
        return;
    }
    countLabel.setText (juce::String (lines) + (lines == 1 ? " line, " : " lines, ") + juce::String ((int) racks.size())
                        + (racks.size() == 1 ? " rack" : " racks"), juce::dontSendNotification);
    countLabel.setColour (juce::Label::textColourId, lines == (int) racks.size() ? Theme::textDim : Theme::text);
}

void NameRacksDialog::fillFromConsole()
{
    int filled = 0, kept = 0, already = 0;
    const auto lines = AddRacks::fillFromConsole (live, racks, names.getText(), filled, kept, already);
    names.setText (lines.joinIntoString ("\n"), false);
    refresh();
    fillNote = filled == 0 && kept == 0 ? (already > 0 ? "Names already match the console."
                                                                              : "No console names for these racks. Link racks in Routing > Console links.")
                                        : juce::String (filled) + " filled from the console" + (kept > 0 ? ", " + juce::String (kept) + " kept as you named them" : juce::String())
                                          + ". Press OK to apply.";
    refresh();
}

void NameRacksDialog::apply()
{
    const auto newNames = AddRacks::renames (names.getText(), (int) racks.size());
    for (int i = 0; i < (int) racks.size(); ++i)
        if (newNames[i].isNotEmpty())
            live.setRackName (racks[(size_t) i], newNames[i]);
    close();
}

void NameRacksDialog::close()
{
    if (auto* w = findParentComponentOfClass<juce::DialogWindow>())
        w->exitModalState (0);
}

void NameRacksDialog::resized()
{
    auto a = getLocalBounds().reduced (16);
    auto buttons = a.removeFromBottom (44);
    consoleButton.setBounds (buttons.removeFromLeft (130));
    cancelButton.setBounds (buttons.removeFromRight (110));
    buttons.removeFromRight (10);
    okButton.setBounds (buttons.removeFromRight (110));
    a.removeFromBottom (10);
    countLabel.setBounds (a.removeFromBottom (24));
    hintLabel.setBounds (a.removeFromBottom (22));
    a.removeFromBottom (8);
    names.setBounds (a);
}
