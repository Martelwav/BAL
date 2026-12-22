#pragma once

#include "PluginRunner.h"

namespace bal
{
    class PluginManager;

    /** Un emplacement de la chaîne : 1 plugin (ou 2 instances en dual-mono), avec
        gain d'entrée/sortie, mix, bypass, mute, solo (isolement), routing in/out et meters. */
    class PluginSlot
    {
    public:
        static constexpr int sumOfAll = -2;   // valeur de inMap : somme mono de tous les canaux du rack
        static constexpr int none = -1;

        enum class RoutingMode { automatic = 0, custom };
        enum class ChannelMode { automatic = 0, forceStereo, dualMono };

        /** Prévenu (thread message) juste avant que les instances du plugin soient détruites : tout éditeur
            affiché dans BAL doit être retiré à ce moment-là. */
        struct Listener
        {
            virtual ~Listener() = default;
            virtual void pluginAboutToUnload (PluginSlot&) = 0;
        };
        juce::ListenerList<Listener> listeners;

        explicit PluginSlot (int id = 0);
        ~PluginSlot();

        /** Crée les runners pour la largeur de rack donnée (thread message, bloquant). */
        bool load (PluginManager& pm, const juce::PluginDescription& desc, bool sandboxed,
                   int rackChannels, double sampleRate, int blockSize, juce::String& error);

        /** Recharge le plugin (ex. changement de mode sandbox / canaux) en conservant son état. */
        bool reload (PluginManager& pm, int rackChannels, double sampleRate, int blockSize, juce::String& error);

        void prepare (double sampleRate, int blockSize, int rackChannels);

        /** Thread audio. Retourne false si le plugin a été strappé sur ce bloc. */
        void process (juce::AudioBuffer<float>& rack, int numRackChannels, int numSamples, bool soloActive, bool compensateDry = false);

        //======================================================================
        int getId() const                                  { return id; }
        juce::String getName() const;
        const juce::PluginDescription& getDescription() const { return description; }
        bool isLoaded() const                               { return ! runners.empty(); }
        bool isSandboxed() const                            { return sandboxed; }
        bool isDualMono() const                             { return runners.size() > 1; }
        int getLatencySamples() const;
        int getNumPluginInputs() const;
        int getNumPluginOutputs() const;
        PluginRunner* getRunner (int i = 0) const           { return i < (int) runners.size() ? runners[(size_t) i].get() : nullptr; }
        RunnerStatus getStatus() const;
        juce::String getStatusText() const;
        bool wasStrappedRecently()                          { return strapped.exchange (false); }
        /** Le plugin a sorti un signal invalide (NaN / infini) : court-circuité jusqu'à resetRunners(). */
        bool needsReset() const                             { return invalidOutput.load(); }
        /** Thread message, rack suspendu : remet les instances à zéro après un signal invalide. */
        void resetRunners();

        // Paramètres (appliqués à toutes les instances en dual-mono)
        int getNumParameters() const;
        juce::String getParameterName (int i) const;
        float getParameterValue (int i) const;
        juce::String getParameterText (int i) const;
        void setParameterValue (int i, float v);

        void showEditor (bool show);
        bool isEditorShowing() const;

        /** Dual-mono : recopie vers la 2e instance les paramètres modifiés dans l'éditeur de la 1re (thread message). */
        void syncDualMono();

        //======================================================================
        std::atomic<bool> bypass { false }, mute { false }, solo { false };
        /** Branche parallèle : 0 = en série, 1..4 = branche A..D d'un groupe parallèle. */
        std::atomic<int> lane { 0 };
        /** Patch libre (vue câblage) : d'où vient l'entrée de ce plugin (ou de son groupe parallèle).
            0 = case vide ; -1 = entrée du rack ; > 0 = sortie du plugin (ou du groupe) qui a cet identifiant.
            Toutes les cases vides = comportement normal (sortie de l'élément précédent). Plusieurs sources = somme. */
        static constexpr int maxSources = 4;
        std::array<std::atomic<int>, maxSources> sources {};
        bool hasCustomSources() const   { for (auto& x : sources) if (x.load (std::memory_order_relaxed) != 0) return true; return false; }
        juce::String sourcesToString() const;
        void sourcesFromString (const juce::String& s);
        std::atomic<float> inGainDb { 0.0f }, outGainDb { 0.0f }, mix { 1.0f };
        ChannelMode channelMode = ChannelMode::automatic;
        RoutingMode routingMode = RoutingMode::automatic;
        juce::String userLabel;

        /** Routing par instance : entrée i du plugin <- canal du rack (ou none / sumOfAll),
            sortie j du plugin -> masque de canaux du rack. */
        struct Routing
        {
            std::array<int, maxPluginChannels> inMap;
            std::array<juce::uint32, maxPluginChannels> outMask;
            Routing() { inMap.fill (none); outMask.fill (0); }
        };
        std::vector<Routing> routing;          // une entrée par runner
        juce::SpinLock routingLock;            // protège la modification du routing personnalisé

        void computeAutoRouting (int rackChannels);
        void setCustomRouting (const std::vector<Routing>& r);

        PeakMeter inMeter, outMeter;

        /** Charge temps réel du slot (0..1, lissée). Pour un plugin en sandbox : temps d'aller-retour. */
        std::atomic<float> cpuLoad { 0.0f };
        void pushCpu (float load) noexcept
        {
            const float old = cpuLoad.load (std::memory_order_relaxed);
            cpuLoad.store (load > old ? 0.5f * (old + load) : 0.97f * old + 0.03f * load, std::memory_order_relaxed);
        }

        //======================================================================
        juce::ValueTree toValueTree (bool includePluginState) const;
        /** Applique les réglages (pas le plugin) d'un ValueTree. */
        void applySettings (const juce::ValueTree& v);
        void applyPluginState (const juce::ValueTree& v);
        /** Rétablit le routage entrées / sorties du plugin (annulation). */
        void applyRouting (const juce::ValueTree& v, int rackChannels);
        static std::shared_ptr<PluginSlot> fromValueTree (const juce::ValueTree& v, PluginManager& pm,
                                                          int rackChannels, double sr, int block, juce::String& error);

    private:
        const int id;
        juce::PluginDescription description;
        bool sandboxed = false;
        std::vector<std::unique_ptr<PluginRunner>> runners;
        juce::CriticalSection runnersLock;     // liste des instances : thread message / automation (jamais l'audio)
        juce::ValueTree missing;               // plugin introuvable : son état d'origine, réécrit tel quel à l'enregistrement
        std::atomic<bool> invalidOutput { false };
        juce::AudioBuffer<float> scratch, dry, acc, dryDelay;
        int dryDelayPos = 0;
        std::array<int, maxRackChannels> accCount {};
        juce::MidiBuffer midi;
        juce::SmoothedValue<float> inGain { 1.0f }, outGain { 1.0f }, mixSmooth { 1.0f };
        std::atomic<bool> strapped { false };
        std::vector<float> dualMonoCache;
        double sampleRate = 48000.0;
        int maxBlock = 512;
    };
}
