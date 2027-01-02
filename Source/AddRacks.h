#pragma once
#include <juce_core/juce_core.h>

// "Add several racks": the names box turned into racks, and where they land.
// One place, so the dialog's summary and the real add can't disagree.
namespace AddRacks
{
    constexpr int maxRacks = 32;
    constexpr int maxNameLength = 32; // same as the rack name editor

    struct NewRack { juce::String name; bool stereo = false; };

    inline int numLines (const juce::String& text)
    {
        auto lines = juce::StringArray::fromLines (text);
        while (lines.size() > 0 && lines[lines.size() - 1].trim().isEmpty())
            lines.remove (lines.size() - 1);
        return lines.size();
    }

    // One rack per line. A blank line in the middle is "Rack N" (numbered after the
    // racks that exist); trailing blank lines are ignored. A line ending in " /st" or
    // " /m" sets that rack's format and the marker is dropped. "count" raises the
    // number of racks above the lines, and lines past maxRacks are ignored.
    inline std::vector<NewRack> parse (const juce::String& text, bool defaultStereo, int count, int existingRacks)
    {
        auto lines = juce::StringArray::fromLines (text);
        lines.removeRange (numLines (text), lines.size() - numLines (text));

        std::vector<NewRack> out;
        const int n = juce::jmin (maxRacks, juce::jmax (count, lines.size()));
        for (int i = 0; i < n; ++i)
        {
            NewRack r;
            r.stereo = defaultStereo;
            auto name = i < lines.size() ? lines[i].trim() : juce::String();
            if (name.endsWith (" /st") || name == "/st")  { r.stereo = true;  name = name.dropLastCharacters (3).trim(); }
            else if (name.endsWith (" /m") || name == "/m") { r.stereo = false; name = name.dropLastCharacters (2).trim(); }
            r.name = name.isEmpty() ? "Rack " + juce::String (existingRacks + i + 1) : name.substring (0, maxNameLength);
            out.push_back (r);
        }
        return out;
    }

    // "Name racks...": line i is the new name of rack i. A blank line, or no line, leaves
    // that name unchanged (an empty string here). Lines past the racks are ignored.
    inline juce::StringArray renames (const juce::String& text, int numRacks)
    {
        auto lines = juce::StringArray::fromLines (text);
        juce::StringArray out;
        for (int i = 0; i < numRacks; ++i)
            out.add (i < lines.size() ? lines[i].trim().substring (0, maxNameLength) : juce::String());
        return out;
    }

    // "Rack" or "Rack 7": a name nobody chose
    inline bool isDefaultName (const juce::String& n)
    {
        const auto t = n.trim();
        return t == "Rack" || (t.startsWith ("Rack ") && t.substring (5).containsOnly ("0123456789"));
    }

    // "Name racks... > From console": the box's lines with the console's channel names filled in
    // for linked racks. Only a line still showing its rack's current name, and only when that
    // name is a default ("Rack 3") or the console's own, is replaced; a name the user set or
    // typed stays. Nothing is applied until OK. Works on RackEngine-like reads through
    // LiveConnection, so Native and Client behave the same.
    template <typename Source>
    juce::StringArray fillFromConsole (Source& s, const std::vector<int>& racks, const juce::String& boxText, int& filled, int& kept, int& already)
    {
        auto lines = juce::StringArray::fromLines (boxText);
        while (lines.size() < (int) racks.size())
            lines.add ({});
        filled = kept = already = 0;
        for (int i = 0; i < (int) racks.size(); ++i)
        {
            const auto cfg = s.getRackConfig (racks[(size_t) i]);
            if (cfg.consoleChannel < 1 || cfg.console < 0 || cfg.console >= s.getNumConsoles())
                continue;
            const auto names = s.getConsole (cfg.console).channelNames;
            const auto wanted = juce::isPositiveAndBelow (cfg.consoleChannel - 1, names.size())
                                    ? names[cfg.consoleChannel - 1].trim().substring (0, maxNameLength) : juce::String();
            if (wanted.isEmpty())
                continue;
            if (lines[i].trim() == wanted)
            {
                ++already;
                continue;
            }
            if (lines[i].trim() == cfg.name.trim() && isDefaultName (cfg.name))
            {
                lines.set (i, wanted);
                ++filled;
            }
            else
                ++kept;
        }
        return lines;
    }

    // First free channel on driver 1: after the last channel any rack there uses.
    // Works on RackEngine and LiveConnection (both have these two reads).
    template <typename Source>
    int nextFreeChannel (Source& s)
    {
        int next = 0;
        for (int i = 0; i < s.getNumRacks(); ++i)
        {
            const auto c = s.getRackConfig (i);
            if (c.driver == 0)
                for (int ch = 0; ch < c.numChannels(); ++ch)
                    next = juce::jmax (next, c.input[ch] + 1);
        }
        return next;
    }

    // First channel of each new rack: mono takes one, stereo two, in order
    inline std::vector<int> firstChannels (int next, const std::vector<NewRack>& racks)
    {
        std::vector<int> out;
        for (auto& r : racks)
        {
            out.push_back (next);
            next += r.stereo ? 2 : 1;
        }
        return out;
    }

    inline juce::String summary (int next, const std::vector<NewRack>& racks)
    {
        int stereo = 0;
        for (auto& r : racks) stereo += r.stereo ? 1 : 0;
        int channels = 0;
        for (auto& r : racks) channels += r.stereo ? 2 : 1;
        const int mono = (int) racks.size() - stereo;
        return juce::String ((int) racks.size()) + (racks.size() == 1 ? " rack (" : " racks (") + juce::String (mono) + " mono, "
             + juce::String (stereo) + " stereo) " + juce::String::fromUTF8 ("\xe2\x86\x92") + " channels " + juce::String (next + 1)
             + (channels > 1 ? juce::String::fromUTF8 ("\xe2\x80\x93") + juce::String (next + channels) : juce::String())
             + ", driver 1. Patch later in Routing.";
    }
}
