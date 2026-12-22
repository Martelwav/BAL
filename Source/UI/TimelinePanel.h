#pragma once

#include "UiCommon.h"

namespace bal::ui
{
    class SnapshotPanel;

    /** Onglets du bas : timeline (automation + cues timecode), mappings MIDI/OSC, journal. */
    class TimelinePanel : public juce::Component
    {
    public:
        TimelinePanel (Session& s, SnapshotPanel& snaps);
        ~TimelinePanel() override;
        void refresh();
        void log (const juce::String& line);
        void resized() override;
        /** Mode LIVE : onglets, lecture de l'automation, suivi, zoom et règle (déplacement) restent disponibles. */
        bool isLiveAllowedAt (juce::Point<int> p) const;

        class Timeline;
        class Mappings;
        class Performance;

    private:
        Session& session;
        juce::TabbedComponent tabs { juce::TabbedButtonBar::TabsAtTop };
        Timeline* timeline = nullptr;
        Mappings* mappings = nullptr;
        Performance* performance = nullptr;
        int perfTick = 0, logLines = 0;
        juce::TextEditor* logView = nullptr;
    };
}
