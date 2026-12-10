#include "LatencyGrid.h"
#include "ConsoleLinksGrid.h"
#include "RackStripsView.h"
#include "Theme.h"

namespace
{
    constexpr int pad = 16, labelW = 230, rowH = 34, headerH = 58, footerH = 30, latW = 84, barH = 44;
    constexpr int numCols = 9;   // None, A..H

    int columnX (int cellW, int col) { return pad + labelW + col * cellW; }
}

//==============================================================================
// The column headers: the group's colour and letter, its name under it
class LatencyGrid::Header : public juce::Component, public juce::TooltipClient
{
public:
    explicit Header (LatencyGrid& o) : owner (o) {}

    void paint (juce::Graphics& g) override
    {
        const int w = owner.cellWidth();
        for (int col = 0; col < numCols; ++col)
        {
            const auto cell = juce::Rectangle<int> (columnX (w, col), 0, w, headerH).reduced (2, 0);
            if (col == 0)
            {
                g.setColour (Theme::textDim);
                g.setFont (juce::FontOptions (Theme::fontCaption, juce::Font::bold));
                g.drawText ("None", cell, juce::Justification::centred);
                continue;
            }

            const auto colour = Theme::groupColour (col);
            g.setColour (colour);
            g.fillRoundedRectangle (cell.toFloat(), 4.0f);
            g.setColour (Theme::inkOnLit);
            g.setFont (juce::FontOptions (Theme::fontHeading, juce::Font::bold));
            g.drawText (RackConfig::groupName (col), cell.withHeight (30), juce::Justification::centred);
            g.setFont (juce::FontOptions (Theme::fontCaption));
            // Plain text, cut short with an ellipsis; the tooltip has all of it
            g.drawText (owner.engine.getLatencyGroupName (col), cell.withTrimmedTop (30).reduced (1, 0),
                        juce::Justification::centred, true);
        }
    }

    void mouseUp (const juce::MouseEvent& ev) override
    {
        if (! ev.mouseWasClicked() || ! owner.editable())
            return;
        const int col = (ev.x - pad - labelW) / owner.cellWidth();
        if (ev.x >= pad + labelW && col >= 1 && col < numCols)
            owner.beginRename (col);
    }

    juce::String getTooltip() override
    {
        const int col = (getMouseXYRelative().x - pad - labelW) / owner.cellWidth();
        if (getMouseXYRelative().x < pad + labelW || col < 0 || col >= numCols)
            return {};
        if (col == 0)
            return "No group (lowest latency)";
        const auto name = owner.engine.getLatencyGroupName (col);
        return name.isEmpty() ? "Group " + RackConfig::groupName (col) + ": click to name it" : name;
    }

private:
    LatencyGrid& owner;
};

//==============================================================================
class LatencyGrid::Rows : public juce::Component
{
public:
    explicit Rows (LatencyGrid& o) : owner (o) {}

    std::vector<int> racks;

    void rebuild()
    {
        racks = owner.shownRacks();
        setSize (pad + labelW + numCols * owner.cellWidth() + latW + pad, juce::jmax (1, (int) racks.size()) * rowH);
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        auto& e = owner.engine;
        const int w = owner.cellWidth();

        for (int i = 0; i < (int) racks.size(); ++i)
        {
            const int r = racks[(size_t) i];
            const auto cfg = e.getRackConfig (r);
            const int y = i * rowH;
            const bool sel = r == owner.selectedRack;

            if (sel)
            {
                g.setColour (Theme::accentDeep);
                g.fillRect (0, y, getWidth(), rowH);
            }

            g.setColour (RackStripsView::colourFor (e, r));
            g.fillRect (pad, y + 5, 4, rowH - 10);

            g.setColour (sel ? juce::Colours::white : Theme::text);
            g.setFont (juce::FontOptions (Theme::fontSmall, juce::Font::bold));
            g.drawText (cfg.name, pad + 12, y, labelW - 12 - 56, rowH, juce::Justification::centredLeft, true);
            if (cfg.consoleChannel > 0)
            {
                g.setColour (Theme::textDim);
                g.setFont (juce::FontOptions (Theme::fontCaption));
                g.drawText ("CH " + juce::String (cfg.consoleChannel), pad + labelW - 56, y, 52, rowH, juce::Justification::centredRight);
            }

            for (int col = 0; col < numCols; ++col)
            {
                const auto cell = juce::Rectangle<int> (columnX (w, col), y, w, rowH).reduced (2);
                const bool on = cfg.latencyGroup == col;
                g.setColour (on ? (col == 0 ? Theme::textDim : Theme::groupColour (col)) : Theme::panel);
                g.fillRoundedRectangle (cell.toFloat(), 3.0f);
            }

            g.setColour (Theme::textDim);
            g.setFont (juce::FontOptions (Theme::fontCaption));
            g.drawText (juce::String (e.getRackOwnLatencyMs (r), 1) + " ms", columnX (w, numCols) + 4, y, latW - 8, rowH,
                        juce::Justification::centredRight);
        }
    }

    void mouseUp (const juce::MouseEvent& ev) override
    {
        if (! ev.mouseWasClicked())
            return;

        const int i = ev.y / rowH, w = owner.cellWidth();
        if (! juce::isPositiveAndBelow (i, (int) racks.size()))
            return;
        const int r = racks[(size_t) i];

        if (ev.x < pad + labelW)
        {
            if (owner.onSelectRack != nullptr) owner.onSelectRack (r);
            owner.setSelectedRack (r);
            return;
        }

        const int col = (ev.x - pad - labelW) / w;
        if (col >= 0 && col < numCols && owner.editable())
            owner.assign (r, col);
    }

private:
    LatencyGrid& owner;
};

//==============================================================================
LatencyGrid::LatencyGrid (LiveConnection& e) : engine (e)
{
    header = std::make_unique<Header> (*this);
    rows = std::make_unique<Rows> (*this);

    addAndMakeVisible (allRacksButton);
    allRacksButton.setClickingTogglesState (true);
    allRacksButton.onClick = [this] { ConsoleLinksGrid::allRacksFilter = allRacksButton.getToggleState(); refresh(); };

    help.setColour (juce::Label::textColourId, Theme::textDim);
    help.setFont (juce::FontOptions (Theme::fontBody));
    addAndMakeVisible (help);

    addAndMakeVisible (*header);

    viewport.setViewedComponent (rows.get(), false);
    viewport.setScrollBarsShown (true, false);
    addAndMakeVisible (viewport);

    nameEditor.setMultiLine (false);
    nameEditor.setInputRestrictions (RackEngine::maxGroupNameLength);
    nameEditor.setColour (juce::TextEditor::backgroundColourId, Theme::raised);
    nameEditor.setColour (juce::TextEditor::textColourId, Theme::text);
    nameEditor.setColour (juce::TextEditor::outlineColourId, Theme::accent);
    nameEditor.onReturnKey = [this] { commitRename(); };
    nameEditor.onEscapeKey = [this] { cancelRename(); };
    nameEditor.onFocusLost = [this] { commitRename(); };   // tap away accepts
    addChildComponent (nameEditor);

    startTimerHz (4);
    setSize (1300, 720);
    refresh();
}

LatencyGrid::~LatencyGrid() { stopTimer(); }

bool LatencyGrid::editable() const
{
    return engine.isConnected();
}

int LatencyGrid::cellWidth() const
{
    // Bigger cells for a finger
    return juce::Desktop::getInstance().getMainMouseSource().isTouch() ? 44 : 32;
}

std::vector<int> LatencyGrid::shownRacks() const
{
    std::vector<int> racks;
    if (ConsoleLinksGrid::allRacksFilter)
        for (int r = 0; r < engine.getNumRacks(); ++r)
            racks.push_back (r);
    else
        racks = engine.getVisibleRacks();
    return racks;
}

void LatencyGrid::setSelectedRack (int rack)
{
    if (rack != selectedRack)
    {
        selectedRack = rack;
        rows->repaint();
    }
}

void LatencyGrid::assign (int rack, int group)
{
    if (! editable() || ! juce::isPositiveAndBelow (rack, engine.getNumRacks()) || ! juce::isPositiveAndBelow (group, 9))
        return;
    if (engine.getRackConfig (rack).latencyGroup != group)
        engine.setRackLatencyGroup (rack, group);
    refresh();
}

void LatencyGrid::beginRename (int group)
{
    if (! editable() || ! juce::isPositiveAndBelow (group - 1, 8))
        return;

    editing = group;
    const int w = cellWidth();
    nameEditor.setBounds (juce::Rectangle<int> (columnX (w, group) - 20, header->getY() + 30, w + 40, 26));
    nameEditor.setText (engine.getLatencyGroupName (group), false);
    nameEditor.setVisible (true);
    nameEditor.toFront (true);
    nameEditor.grabKeyboardFocus();
    nameEditor.selectAll();
}

void LatencyGrid::commitRename()
{
    if (editing == 0)
        return;
    const int group = editing;
    editing = 0;   // first, so hiding the editor (it loses focus) can't commit twice
    if (editable())
        engine.setLatencyGroupName (group, nameEditor.getText());
    nameEditor.setVisible (false);
    refresh();
}

void LatencyGrid::cancelRename()
{
    editing = 0;
    nameEditor.setVisible (false);
}

juce::String LatencyGrid::footerText() const
{
    juce::String s;
    bool used[9] {};
    for (int r = 0; r < engine.getNumRacks(); ++r)
        used[juce::jlimit (0, 8, engine.getRackConfig (r).latencyGroup)] = true;
    for (int g = 1; g <= 8; ++g)
        if (used[g])
            s << (s.isEmpty() ? "" : "     ") << RackConfig::groupName (g) << " " << juce::String (engine.getGroupLatencyMs (g), 1) << " ms";
    return s.isEmpty() ? "No groups in use" : s;
}

juce::String LatencyGrid::signature() const
{
    juce::String s;
    s << engine.getNumRacks() << (engine.isConnected() ? "c" : "d") << (ConsoleLinksGrid::allRacksFilter ? 1 : 0) << "|";
    for (int r = 0; r < engine.getNumRacks(); ++r)
    {
        const auto cfg = engine.getRackConfig (r);
        s << cfg.name << ":" << cfg.latencyGroup << ":" << cfg.consoleChannel << ":" << engine.getRackOwnLatencyMs (r) << ",";
    }
    for (int g = 1; g <= 8; ++g)
        s << engine.getLatencyGroupName (g) << "|";
    for (int v : engine.getVisibleRacks())
        s << v << ".";
    return s << footerText();
}

void LatencyGrid::refresh()
{
    // The name editor never outlives the connection: the edit is dropped
    if (editing != 0 && ! editable())
        cancelRename();

    message = {};
    if (engine.getNumRacks() == 0)
        message = "No racks yet. Add a rack from the top bar.";
    else if (! engine.isConnected())
        message = "Not connected to the server. Groups can't be changed until it is back.";

    allRacksButton.setToggleState (ConsoleLinksGrid::allRacksFilter, juce::dontSendNotification);
    help.setColour (juce::Label::textColourId, engine.getNumRacks() > 0 && message.isNotEmpty() ? Theme::amber : Theme::textDim);
    help.setText (message.isNotEmpty() ? message
                                       : "Click a cell to put a rack in a group. Click a group's letter to name it.",
                  juce::dontSendNotification);

    const bool any = engine.getNumRacks() > 0;
    header->setVisible (any);
    viewport.setVisible (any);
    allRacksButton.setVisible (any);

    rows->rebuild();
    resized();
    header->repaint();
    repaint();
    lastSignature = signature();
}

void LatencyGrid::timerCallback()
{
    if (signature() != lastSignature)
        refresh();
}

void LatencyGrid::paint (juce::Graphics& g)
{
    g.fillAll (Theme::background);

    if (engine.getNumRacks() == 0)
        return;

    const auto area = getLocalBounds().withTrimmedTop (barH).withTrimmedBottom (footerH);
    if (area.getHeight() > headerH)
    {
        g.setColour (Theme::textDim);
        g.setFont (juce::FontOptions (Theme::fontCaption));
        g.drawText ("plugin latency", columnX (cellWidth(), numCols) + 4, barH + 8, latW - 8, headerH - 8,
                    juce::Justification::centredRight);
    }

    // The resulting delay of each group in use
    g.setColour (Theme::textDim);
    g.setFont (juce::FontOptions (Theme::fontSmall, juce::Font::bold));
    g.drawText (footerText(), pad + 12, getHeight() - footerH, getWidth() - 2 * pad, footerH, juce::Justification::centredLeft, true);
}

void LatencyGrid::resized()
{
    auto area = getLocalBounds();
    auto bar = area.removeFromTop (barH).reduced (pad, 4);
    allRacksButton.setBounds (bar.removeFromRight (110));
    help.setBounds (bar);

    area.removeFromBottom (footerH);
    header->setBounds (area.removeFromTop (headerH));
    viewport.setBounds (area);
}
