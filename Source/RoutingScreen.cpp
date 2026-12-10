#include "RoutingScreen.h"
#include "Theme.h"

RoutingScreen::RoutingScreen (LiveConnection& e) : matrix (e), links (e), latency (e)
{
    matrix.onSelectRack = [this] (int r) { if (onSelectRack) onSelectRack (r); };

    latency.onSelectRack = [this] (int r) { if (onSelectRack) onSelectRack (r); };

    for (auto* b : { &patchTab, &linksTab, &latencyTab })
        addAndMakeVisible (b);
    patchTab.onClick = [this] { showTab (0); };
    linksTab.onClick = [this] { showTab (1); };
    latencyTab.onClick = [this] { showTab (2); };

    addChildComponent (matrix);
    addChildComponent (links);
    addChildComponent (latency);
    setSize (1300, 780);
    showTab (lastTab);
}

RoutingScreen::~RoutingScreen() = default;

void RoutingScreen::showTab (int t)
{
    tab = lastTab = t;
    patchTab.setToggleState (t == 0, juce::dontSendNotification);
    linksTab.setToggleState (t == 1, juce::dontSendNotification);
    latencyTab.setToggleState (t == 2, juce::dontSendNotification);
    matrix.setVisible (t == 0);
    links.setVisible (t == 1);
    latency.setVisible (t == 2);
    refresh();
    repaint();
}

void RoutingScreen::refresh()
{
    if (tab == 0) matrix.refresh();
    else if (tab == 1) links.refresh();
    else          latency.refresh();
}

void RoutingScreen::paint (juce::Graphics& g)
{
    g.fillAll (Theme::background);
    // The active tab is underlined
    auto& b = tab == 0 ? patchTab : tab == 1 ? linksTab : latencyTab;
    g.setColour (Theme::accent);
    g.fillRect (b.getX(), b.getBottom() + 2, b.getWidth(), 3);
}

void RoutingScreen::resized()
{
    auto area = getLocalBounds();
    auto bar = area.removeFromTop (48).reduced (16, 2);
    patchTab.setBounds (bar.removeFromLeft (130));
    bar.removeFromLeft (4);
    linksTab.setBounds (bar.removeFromLeft (150));
    bar.removeFromLeft (4);
    // The label is never cut short: the tab is as wide as its text needs, at least 150
    const int latencyW = juce::jmax (150, juce::GlyphArrangement::getStringWidthInt (juce::FontOptions (Theme::fontBody), latencyTab.getButtonText()) + 40);
    latencyTab.setBounds (bar.removeFromLeft (latencyW));
    area.removeFromTop (4);
    matrix.setBounds (area);
    links.setBounds (area);
    latency.setBounds (area);
}
