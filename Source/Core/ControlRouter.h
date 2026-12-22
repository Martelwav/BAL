#pragma once

#include "../BalCommon.h"
#include <mutex>
#include <map>

namespace bal
{
    class Session;

    /** Ce qu'un contrôleur externe (MIDI, OSC, automation) peut piloter. Valeur toujours normalisée 0..1. */
    struct ControlTarget
    {
        enum class Type
        {
            none = 0,
            slotParam, slotBypass, slotMute, slotSolo, slotInGain, slotOutGain, slotMix,
            rackMute, rackInGain, rackOutGain,
            snapshotRecall, snapshotNext, snapshotPrev,
            transportPlay, transportStop,
            cueGo, cueStopAll, padTrigger, cuePlay,
            cuePause,
            panic,
            cueStopList, cueStopPads,
            uiButton            // n'importe quel bouton de l'interface (index = empreinte de son identifiant)
        };

        Type type = Type::none;
        int rackId = 0, slotId = 0, param = 0, index = 0;

        bool isValid() const          { return type != Type::none; }
        bool isTrigger() const        { return type == Type::snapshotRecall || type == Type::snapshotNext || type == Type::snapshotPrev
                                               || type == Type::transportPlay || type == Type::transportStop
                                               || type == Type::cueGo || type == Type::cueStopAll || type == Type::padTrigger || type == Type::cuePlay
                                               || type == Type::cuePause || type == Type::panic
                                               || type == Type::cueStopList || type == Type::cueStopPads || type == Type::uiButton; }
        bool isToggle() const         { return type == Type::slotBypass || type == Type::slotMute || type == Type::slotSolo || type == Type::rackMute; }

        bool operator== (const ControlTarget& o) const
        {
            return type == o.type && rackId == o.rackId && slotId == o.slotId && param == o.param && index == o.index;
        }

        juce::ValueTree toValueTree() const;
        static ControlTarget fromValueTree (const juce::ValueTree& v);

        /** Conversions dB <-> normalisé utilisées pour les gains (-60..+12 dB). */
        static float gainDbToNorm (float db)  { return juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 72.0f); }
        static float normToGainDb (float v)   { return v * 72.0f - 60.0f; }
    };

    struct MidiMapping
    {
        enum class Kind { cc = 0, note, pitchBend };
        int channel = 0;          // 0 = omni
        Kind kind = Kind::cc;
        int number = 0;
        ControlTarget target;
        float minValue = 0.0f, maxValue = 1.0f;
        bool toggle = false;      // bouton : chaque appui inverse l'état

        juce::String describeSource() const;
        juce::ValueTree toValueTree() const;
        static MidiMapping fromValueTree (const juce::ValueTree& v);
    };

    struct OscMapping
    {
        juce::String address;
        ControlTarget target;
        float minValue = 0.0f, maxValue = 1.0f;
        juce::ValueTree toValueTree() const;
        static OscMapping fromValueTree (const juce::ValueTree& v);
    };

    /** Touche du clavier assignée à une commande (learn : appuyer sur une touche). */
    struct KeyMapping
    {
        juce::String key;          // juce::KeyPress::getTextDescription()
        ControlTarget target;
        juce::ValueTree toValueTree() const;
        static KeyMapping fromValueTree (const juce::ValueTree& v);
    };

    //==========================================================================
    /** Entrées MIDI / OSC, mapping, learn, et retour d'état (feedback) vers les surfaces. */
    class ControlRouter : public juce::ChangeBroadcaster,
                          private juce::MidiInputCallback,
                          private juce::OSCReceiver,
                          private juce::OSCReceiver::Listener<juce::OSCReceiver::MessageLoopCallback>,
                          private juce::Timer
    {
    public:
        explicit ControlRouter (Session& s);
        ~ControlRouter() override;

        // MIDI
        void setMidiInputsEnabled (const juce::StringArray& identifiers);
        juce::StringArray getEnabledMidiInputs() const   { return enabledMidiInputs; }
        void setMidiFeedbackOutput (const juce::String& identifier);
        juce::String getMidiFeedbackOutput() const      { return feedbackOutputId; }
        bool programChangeRecallsSnapshot = true;

        // OSC
        bool setOscReceivePort (int port);
        int getOscReceivePort() const                   { return oscPort; }
        void setOscFeedback (const juce::String& host, int port, bool enabled);
        juce::String oscFeedbackHost { "127.0.0.1" };
        int oscFeedbackPort = 9001;
        bool oscFeedbackEnabled = false;

        // Learn
        void startLearn (const ControlTarget& t);
        void cancelLearn();
        bool isLearning() const                         { return learnTarget.isValid(); }
        ControlTarget getLearnTarget() const            { return learnTarget; }
        juce::String lastLearnMessage;

        std::vector<MidiMapping> midiMappings;
        std::vector<OscMapping> oscMappings;
        std::vector<KeyMapping> keyMappings;

        /** Clavier : pendant un learn, la touche est assignée (retourne true). */
        bool learnKey (const juce::KeyPress& k);
        /** Clavier : déclenche la commande assignée à la touche (retourne true si trouvée). */
        bool handleKey (const juce::KeyPress& k);
        juce::String describeKeysFor (const ControlTarget& t) const;

        /** Boutons de l'interface assignés : empreinte -> identifiant lisible (sauvegardé avec la session). */
        std::map<int, juce::String> uiButtonNames;
        /** Appelé (thread message) quand un bouton d'interface assigné est déclenché. */
        std::function<void (int)> onUiButton;
        void removeMappingsFor (const ControlTarget& t);
        void removeMappingsForSlot (int slotId);
        void removeMappingsForRack (int rackId);

        /** Une liste (cues, snapshots) a changé d'ordre : les commandes liées à un de ses éléments le suivent.
            ids = identifiants dans l'ordre, avant et après. Élément supprimé : commande mise de côté, elle
            revient si l'élément revient (annulation). */
        void followObjects (ControlTarget::Type type, const std::vector<int>& before, const std::vector<int>& after);
        /** Après une annulation : commandes des plugins / racks disparus mises de côté, celles des revenus rétablies. */
        void reconcileTargets();

        /** Pour les tests et l'UI : injection directe. */
        void handleMidi (const juce::MidiMessage& m);
        void handleOsc (const juce::OSCMessage& m);

        /** Dernière activité reçue (affichée dans la barre d'état). */
        juce::String lastActivity;

        juce::ValueTree toValueTree() const;
        void fromValueTree (const juce::ValueTree& v);

    private:
        void handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage&) override;
        void oscMessageReceived (const juce::OSCMessage&) override;
        void oscBundleReceived (const juce::OSCBundle&) override;
        void timerCallback() override;
        void applyMapped (const ControlTarget& t, float v, float minV, float maxV, bool toggle, bool pressed);
        bool handleBuiltInOsc (const juce::OSCMessage& m);
        static float oscArgToFloat (const juce::OSCArgument& a);
        void openMidiInputs();
        void midiDevicesChanged();

        // commandes mises de côté avec leur cible supprimée (objectId = cue / snapshot, sinon 0)
        template <typename M> struct Stashed { M mapping; int objectId; };
        std::vector<Stashed<MidiMapping>> stashedMidi;
        std::vector<Stashed<OscMapping>> stashedOsc;
        std::vector<Stashed<KeyMapping>> stashedKeys;
        template <typename Fn> void forEachMappingList (Fn&& fn)
        {
            fn (midiMappings, stashedMidi); fn (oscMappings, stashedOsc); fn (keyMappings, stashedKeys);
        }
        std::map<int, int> lastCcValue;            // canal / numéro -> dernière valeur (détection d'appui)
        bool midiInputsChosen = false;             // faux : toutes les entrées, y compris celles branchées plus tard
        juce::MidiDeviceListConnection midiWatch;

        Session& session;
        juce::StringArray enabledMidiInputs;
        std::vector<std::unique_ptr<juce::MidiInput>> midiInputs;
        juce::String feedbackOutputId;
        std::unique_ptr<juce::MidiOutput> feedbackOutput;
        juce::OSCSender oscSender;
        int oscPort = 9000;
        ControlTarget learnTarget;
        std::map<juce::String, float> feedbackCache;
        std::shared_ptr<int> aliveToken = std::make_shared<int> (0);
    };
}
