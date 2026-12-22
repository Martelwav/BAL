#pragma once

#include "ControlRouter.h"

namespace bal
{
    class Session;

    struct AutomationPoint { double time; float value; };

    /** Courbe d'automation d'une cible, en secondes de timeline (timecode - offset). */
    struct AutomationLane
    {
        int id = nextObjectId();
        ControlTarget target;
        std::vector<AutomationPoint> points;   // triés par temps
        bool enabled = true;

        float valueAt (double t) const;
        void addPoint (double t, float v);     // insère ou remplace (à 5 ms près)
        void removePointNear (double t, double tolerance);
        juce::ValueTree toValueTree() const;
        static AutomationLane fromValueTree (const juce::ValueTree& v);
    };

    /** Déclenchement d'un snapshot à un instant timecode. */
    struct Cue
    {
        int id = nextObjectId();
        double time = 0.0;
        int snapshotId = 0;
        juce::String name;
        bool enabled = true;
        juce::ValueTree toValueTree() const;
        static Cue fromValueTree (const juce::ValueTree& v);
    };

    /** Lecture (et enregistrement) des automations et des cues, cadencée à 200 Hz sur son propre thread. */
    class AutomationPlayer : private juce::HighResolutionTimer
    {
    public:
        explicit AutomationPlayer (Session& s);
        ~AutomationPlayer() override;

        // Accès aux données (thread message), protégé par le verrou
        juce::CriticalSection lock;
        std::vector<AutomationLane> lanes;
        std::vector<Cue> cues;

        std::atomic<bool> playbackEnabled { true };
        std::atomic<bool> recordArmed { false };
        /** Enregistre un mouvement à une position timeline donnée (mouvements faits dans les éditeurs). */
        void targetChangedAt (const ControlTarget& t, float value, double timelineSeconds);

        /** Appelé par la session quand une cible change (UI / contrôleur) : enregistrement si armé. */
        void targetChanged (const ControlTarget& t, float value);

        AutomationLane* findLane (const ControlTarget& t);
        void sortCues();
        void removeTargetsForSlot (int slotId);
        void removeTargetsForRack (int rackId);

        juce::ValueTree toValueTree() const;
        void fromValueTree (const juce::ValueTree& v);

        /** Pour les tests : exécute une passe de lecture à la position donnée. */
        void tickAt (double position, bool running);

    private:
        void hiResTimerCallback() override;

        Session& session;
        double lastPosition = 0.0;
        bool havePosition = false;
        bool wasRunning = false;
        std::map<int, float> lastApplied;
        std::map<int, double> lastRecordTime;
    };
}
