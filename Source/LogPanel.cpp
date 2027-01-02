#include "LogPanel.h"
#include "Theme.h"

static constexpr int barHeight = 44, filterHeight = 36, stripHeight = 30;

LogPanel::LogPanel (LiveConnection& c) : live (c)
{
    list.setRowHeight (rowHeight);
    list.setColour (juce::ListBox::backgroundColourId, Theme::panel);
    list.setColour (juce::ListBox::outlineColourId, Theme::border);
    list.setOutlineThickness (1);
    addAndMakeVisible (list);

    int group = 71;
    for (auto* b : { &allButton, &warningsButton, &problemsButton })
    {
        b->setClickingTogglesState (true);
        b->setRadioGroupId (group);
        addAndMakeVisible (b);
    }
    allButton.setToggleState (true, juce::dontSendNotification);

    allButton.onClick      = [this] { filter = Filter::all;      following = true; update (true); };
    warningsButton.onClick = [this] { filter = Filter::warnings; following = true; update (true); };
    problemsButton.onClick = [this] { filter = Filter::problems; following = true; update (true); };

    for (auto* b : { &servicesButton, &newServiceButton, &saveButton, &copyButton, &jumpButton, &currentButton })
        addAndMakeVisible (b);

    servicesButton.onClick   = [this] { chooseServices(); };
    newServiceButton.onClick = [this] { askNewService(); };
    saveButton.onClick       = [this] { save(); };
    copyButton.onClick       = [this] { copy(); };
    jumpButton.onClick       = [this] { following = true; scrollToLatest(); jumpButton.setVisible (false); };
    currentButton.onClick    = [this] { showService ({}); };
    servicesButton.setTooltip ("Older services, newest first");
    newServiceButton.setTooltip ("Closes this service's log and starts a new one");
    saveButton.setTooltip ("Save this service's log as a text file on this computer");
    copyButton.setTooltip ("Copy this service's log as text");

    stateLabel.setJustificationType (juce::Justification::centred);
    stateLabel.setColour (juce::Label::textColourId, Theme::textDim);
    stateLabel.setFont (juce::FontOptions (Theme::fontMedium));
    stateLabel.setInterceptsMouseClicks (false, false);
    addAndMakeVisible (stateLabel);

    live.watchEventLog (true);
    setSize (1240, 860);
    update (true);
    startTimerHz (5);
}

LogPanel::~LogPanel()
{
    live.watchEventLog (false);
}

bool LogPanel::viewingOld() const
{
    return serviceId.isNotEmpty();
}

const EventLog::ServiceInfo* LogPanel::serviceInfo() const
{
    for (auto& s : services)
        if (serviceId.isEmpty() ? s.current : s.id == serviceId)
            return &s;
    return nullptr;
}

juce::String LogPanel::stripText() const
{
    juce::StringArray parts;
    if (! live.isConnected())
        parts.add ("Not connected to the server");
    if (viewingOld())
    {
        const auto* info = serviceInfo();
        parts.add ("Viewing " + (info != nullptr ? info->start.formatted ("%d %b") + " " : juce::String()) + "service, not live");
    }
    return parts.joinIntoString ("  |  ");
}

juce::String LogPanel::stateText() const
{
    if (! loaded)
        return "Loading log...";
    if (lines.empty())
        return "Nothing has happened yet this service.";
    if (shown.empty())
        return "Nothing at this level.";
    return {};
}

int LogPanel::getNumRows()
{
    return (int) shown.size();
}

void LogPanel::paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool)
{
    if (! juce::isPositiveAndBelow (row, (int) shown.size()))
        return;

    const auto& l = lines[(size_t) shown[(size_t) row]];
    const auto colour = l.level == EventLog::Level::problem ? Theme::red
                      : l.level == EventLog::Level::warning ? Theme::amber : Theme::textDim;
    const float alpha = live.isConnected() ? 1.0f : 0.5f;   // the last list received, greyed

    auto r = juce::Rectangle<int> (0, 0, width, height).reduced (12, 0);
    g.setFont (juce::FontOptions (Theme::fontBody));
    g.setColour (Theme::textDim.withMultipliedAlpha (alpha));
    g.drawText (l.time.formatted ("%H:%M:%S"), r.removeFromLeft (70), juce::Justification::centredLeft);
    g.setFont (juce::FontOptions (Theme::fontBody, juce::Font::bold));
    g.setColour (colour.withMultipliedAlpha (alpha));
    g.drawText (EventLog::levelWord (l.level), r.removeFromLeft (76), juce::Justification::centredLeft);
    g.setFont (juce::FontOptions (Theme::fontBody));
    g.setColour (Theme::text.withMultipliedAlpha (alpha));
    g.drawText (l.text, r, juce::Justification::centredLeft, true);

    g.setColour (Theme::border);
    g.fillRect (0, height - 1, width, 1);
}

void LogPanel::paint (juce::Graphics& g)
{
    g.fillAll (Theme::panel);

    auto bar = getLocalBounds().removeFromTop (barHeight).reduced (12, 0);
    bar.setRight (juce::jmax (bar.getX(), servicesButton.getX() - 12));
    g.setColour (Theme::text);
    g.setFont (juce::FontOptions (Theme::fontHeading, juce::Font::bold));

    const auto* info = serviceInfo();
    auto title = juce::String ("Log");
    if (info != nullptr)
        title = "Service " + info->start.formatted ("%d %b %Y, %H:%M");
    g.drawText (title, bar, juce::Justification::centredLeft, true);

    const auto strip = stripText();
    if (strip.isNotEmpty())
    {
        auto r = juce::Rectangle<int> (0, barHeight + filterHeight, getWidth(), stripHeight);
        g.setColour (Theme::amber.withAlpha (0.16f));
        g.fillRect (r);
        g.setColour (Theme::amber);
        g.setFont (juce::FontOptions (Theme::fontBody, juce::Font::bold));
        g.drawText (strip, r.reduced (12, 0), juce::Justification::centredLeft, true);
    }
}

void LogPanel::resized()
{
    auto area = getLocalBounds();

    auto bar = area.removeFromTop (barHeight).reduced (12, 6);
    copyButton.setBounds (bar.removeFromRight (70));
    bar.removeFromRight (8);
    saveButton.setBounds (bar.removeFromRight (140));
    bar.removeFromRight (8);
    newServiceButton.setBounds (bar.removeFromRight (140));
    bar.removeFromRight (8);
    servicesButton.setBounds (bar.removeFromRight (100));

    auto filters = area.removeFromTop (filterHeight).reduced (12, 4);
    allButton.setBounds (filters.removeFromLeft (60));
    filters.removeFromLeft (8);
    warningsButton.setBounds (filters.removeFromLeft (170));
    filters.removeFromLeft (8);
    problemsButton.setBounds (filters.removeFromLeft (120));

    const bool strip = stripText().isNotEmpty();
    auto stripArea = strip ? area.removeFromTop (stripHeight) : juce::Rectangle<int>();
    currentButton.setVisible (viewingOld());
    currentButton.setBounds (stripArea.reduced (12, 3).removeFromRight (190));

    list.setBounds (area.reduced (12, 6));
    stateLabel.setBounds (list.getBounds());
    jumpButton.setBounds (juce::Rectangle<int> (150, 32).withCentre ({ list.getBounds().getCentreX(), list.getBottom() - 30 }));
    repaint();
}

bool LogPanel::isAtBottom() const
{
    auto* vp = list.getViewport();
    return vp == nullptr || vp->getViewPositionY() + vp->getViewHeight() >= (int) shown.size() * rowHeight - 2;
}

void LogPanel::scrollToLatest()
{
    if (! shown.empty())
        list.scrollToEnsureRowIsOnscreen ((int) shown.size() - 1);
}

void LogPanel::showService (const juce::String& id)
{
    serviceId = id;
    lines.clear();
    shown.clear();
    loaded = false;
    following = true;
    update (true);
}

void LogPanel::update (bool force)
{
    const bool connected = live.isConnected();
    const int count = live.getEventLogChangeCount();

    if (force || ! loaded || count != builtFor || connected != wasConnected)
    {
        const bool wasAtBottom = isAtBottom();
        wasConnected = connected;
        builtFor = count;
        services = live.getEventLogServices();

        // The connection keeps what it last had when the link drops: that stays on screen, greyed
        const auto log = live.getEventLog (serviceId);
        loaded = log.loaded;
        lines = log.lines;

        shown.clear();
        for (int i = 0; i < (int) lines.size(); ++i)
            if (filter == Filter::all
                || (filter == Filter::warnings && lines[(size_t) i].level != EventLog::Level::info)
                || (filter == Filter::problems && lines[(size_t) i].level == EventLog::Level::problem))
                shown.push_back (i);

        following = following && (force || wasAtBottom);
        list.updateContent();
        if (following)
            scrollToLatest();

        stateLabel.setText (stateText(), juce::dontSendNotification);
        resized();
    }

    jumpButton.setVisible (! shown.empty() && ! isAtBottom());
    if (isAtBottom())
        following = true;
}

void LogPanel::timerCallback()
{
    update (false);
}

void LogPanel::chooseServices()
{
    services = live.getEventLogServices();
    juce::PopupMenu menu;
    int n = 1;
    for (auto& s : services)
    {
        auto text = s.start.formatted ("%d %b %Y, %H:%M");
        if (s.current)
            text << "  (now)";
        if (s.problems > 0)
            text << "  -  " << s.problems << (s.problems == 1 ? " problem" : " problems");
        menu.addItem (n++, text, true, s.current ? serviceId.isEmpty() : s.id == serviceId);
    }

    if (services.empty())
        menu.addItem (1, "No services yet", false);

    juce::Component::SafePointer<LogPanel> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (servicesButton),
        [safe, menuServices = services] (int result)
        {
            if (safe == nullptr || ! juce::isPositiveAndBelow (result - 1, (int) menuServices.size()))
                return;
            const auto& s = menuServices[(size_t) result - 1];
            safe->showService (s.current ? juce::String() : s.id);
        });
}

void LogPanel::askNewService()
{
    juce::Component::SafePointer<LogPanel> safe (this);
    juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Start a new service log?",
        "The log of this service is closed and a new, empty one starts. Nothing is deleted.", "Start new service", "Cancel", nullptr,
        juce::ModalCallbackFunction::create ([safe] (int r)
        {
            if (safe != nullptr && r == 1)
            {
                safe->live.startNewService();
                safe->showService ({});
            }
        }));
}

void LogPanel::save()
{
    const auto* info = serviceInfo();
    const auto name = "LiveRack service " + (info != nullptr ? info->start : juce::Time::getCurrentTime()).formatted ("%Y-%m-%d") + ".txt";

    juce::Component::SafePointer<LogPanel> safe (this);
    live.exportEventLog (serviceId, [safe, name] (const juce::String& text)
    {
        if (safe == nullptr)
            return;

        // The text is saved on this computer: the Client's, not the server's
        const auto start = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile (name);
        safe->chooser = std::make_unique<juce::FileChooser> ("Save the log", start, "*.txt");
        safe->chooser->launchAsync (juce::FileBrowserComponent::saveMode
                                      | juce::FileBrowserComponent::canSelectFiles
                                      | juce::FileBrowserComponent::warnAboutOverwriting,
            [text] (const juce::FileChooser& fc)
            {
                const auto f = fc.getResult();
                if (f != juce::File() && ! f.replaceWithText (text))
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Couldn't save the log",
                                                            "The file " + f.getFullPathName() + " couldn't be written.");
            });
    });
}

void LogPanel::copy()
{
    live.exportEventLog (serviceId, [] (const juce::String& text) { juce::SystemClipboard::copyTextToClipboard (text); });
}
