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
    names.onTextChange = [this] { refresh(); };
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
    countLabel.setText (juce::String (lines) + (lines == 1 ? " line, " : " lines, ") + juce::String ((int) racks.size())
                        + (racks.size() == 1 ? " rack" : " racks"), juce::dontSendNotification);
    countLabel.setColour (juce::Label::textColourId, lines == (int) racks.size() ? Theme::textDim : Theme::text);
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
    cancelButton.setBounds (buttons.removeFromRight (110));
    buttons.removeFromRight (10);
    okButton.setBounds (buttons.removeFromRight (110));
    a.removeFromBottom (10);
    countLabel.setBounds (a.removeFromBottom (24));
    hintLabel.setBounds (a.removeFromBottom (22));
    a.removeFromBottom (8);
    names.setBounds (a);
}
