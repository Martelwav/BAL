#pragma once

#include "PluginSlot.h"
#include "Rcu.h"

namespace bal
{
    /** Entrées venant d'autres moteurs audio (via un pont d'horloge), pour un bloc. */
    struct RemoteInputs
    {
        static constexpr int maxSources = 8;
        int count = 0;
        int engineIds[maxSources] {};
        const float* const* channels[maxSources] {};
        int numChannels[maxSources] {};
        int latency[maxSources] {};
    };

    /** Une chaîne de plugins en série, alimentée par des entrées du moteur audio
        et envoyée vers des sorties. Mono, stéréo ou multicanal (jusqu'à 8). */
    class Rack
    {
    public:
        explicit Rack (int id = 0);
        ~Rack();

        int getId() const                         { return id; }
        juce::String name { "Rack" };
        std::atomic<int> engineId { 0 };
        /** Moteur qui fournit les entrées physiques (0 = le moteur du rack). Si c'est un autre moteur,
            le signal passe par un pont d'horloge (synchronisation automatique des deux périphériques). */
        std::atomic<int> inputEngineId { 0 };
        bool hadSeparateInputEngine = false;   // session ancienne : entrées venant d'un autre moteur (ramenées)
        int getInputEngineId() const              { const int e = inputEngineId.load(); return e == 0 ? engineId.load() : e; }
        /** Compensation de latence (désactivée par défaut) : aligne les branches parallèles
            et le signal sec des réglages dry/wet sur la latence des plugins. */
        std::atomic<bool> delayCompensation { false };
        /** Latence du pont d'horloge si les entrées viennent d'un autre moteur (échantillons). */
        std::atomic<int> bridgeLatency { 0 };

        int getNumChannels() const                { return numChannels.load(); }
        /** Change la largeur du rack (thread message) : les plugins sont rechargés. */
        void setNumChannels (int n, PluginManager& pm);

        /** Entrée physique (index de canal du device) pour chaque canal du rack, -1 = aucune. */
        std::array<std::atomic<int>, maxRackChannels> inputMap, outputMap;
        /** Sorties supplémentaires de chaque canal (masque de 64 sorties) : un canal peut alimenter
            plusieurs sorties à la fois (ex. voix mono -> façade G + D + retour). */
        std::array<std::atomic<juce::uint64>, maxRackChannels> extraOutputs;
        /** Toutes les sorties d'un canal (principale + supplémentaires). */
        juce::uint64 getOutputMask (int c) const
        {
            const int p = outputMap[(size_t) c].load();
            return extraOutputs[(size_t) c].load() | (p >= 0 && p < 64 ? (juce::uint64) 1 << p : 0);
        }
        void setOutputMask (int c, juce::uint64 mask)
        {
            int first = -1;
            for (int b = 0; b < 64; ++b) if (mask & ((juce::uint64) 1 << b)) { first = b; break; }
            outputMap[(size_t) c].store (first);
            extraOutputs[(size_t) c].store (first >= 0 ? mask & ~((juce::uint64) 1 << first) : 0);
        }

        std::atomic<float> inGainDb { 0.0f }, outGainDb { 0.0f };
        std::atomic<bool> mute { false };
        /** Charge temps réel de la chaîne : temps de traitement / durée du bloc (0..1, lissé). */
        std::atomic<float> cpuLoad { 0.0f };
        PeakMeter inMeters[maxRackChannels], outMeters[maxRackChannels];

        //======================================================================
        void prepare (double sampleRate, int blockSize);
        double getSampleRate() const              { return sampleRate; }
        int getBlockSize() const                  { return blockSize; }

        /** Thread audio : lit les entrées du device et ajoute le résultat aux sorties. */
        void process (const float* const* in, int numIn, float* const* out, int numOut, int numSamples,
                      const RemoteInputs* remote = nullptr);

        /** Libère les anciennes versions de la chaîne (thread message, appelé régulièrement). */
        void collectGarbage()                     { slots.collect(); }

        /** Groupe parallèle d'un slot : plage [first, last] des slots consécutifs avec une branche. */
        static constexpr int maxLanes = 4, maxGroups = 4, maxDelay = 16384;

        //======================================================================
        // Gestion de la chaîne (thread message)
        std::vector<std::shared_ptr<PluginSlot>> getSlots() const;
        std::shared_ptr<PluginSlot> getSlot (int index) const;
        std::shared_ptr<PluginSlot> findSlotById (int slotId) const;
        int indexOfSlot (int slotId) const;
        int getNumSlots() const;
        void insertSlot (int index, std::shared_ptr<PluginSlot> slot);
        std::shared_ptr<PluginSlot> removeSlot (int index);
        void moveSlot (int from, int to);
        /** Remplace un slot (ex. rechargement) sans interruption de la chaîne. */
        void replaceSlot (int index, std::shared_ptr<PluginSlot> slot);

        /** Patch libre de la sortie de la chaîne (mêmes conventions que PluginSlot::sources ; tout à 0 =
            sortie du dernier élément). */
        std::array<std::atomic<int>, PluginSlot::maxSources> outSources {};
        bool hasCustomRouting() const;
        juce::String outSourcesToString() const;
        void outSourcesFromString (const juce::String& s);
        /** Prépare les tampons du patch libre (thread message, à appeler avant d'activer un patch). */
        void ensureRoutingBuffers();
        static constexpr int maxRoutedElements = 24;

        /** Latence de la chaîne (branches parallèles : la plus longue). */
        int getTotalLatencySamples() const;

        /** PANIC (thread message) : rack suspendu un instant, queues de réverb / delay de tous les plugins vidées. */
        void panic();

        /** Suspend le traitement (signal sec) pendant une opération lourde. */
        struct ScopedSuspend
        {
            explicit ScopedSuspend (Rack& r);
            ~ScopedSuspend();
            Rack& rack;
        };

        juce::ValueTree toValueTree (bool includePluginState) const;
        static std::shared_ptr<Rack> fromValueTree (const juce::ValueTree& v, PluginManager& pm,
                                                    double sr, int block, juce::StringArray& errors);

    private:
        void processChunk (const float* const* in, int numIn, float* const* out, int numOut, int n, const RemoteInputs* remote);
        void runSlot (PluginSlot& s, juce::AudioBuffer<float>& buf, int R, int n, bool soloActive, double blockSeconds, bool pdc);

        struct DelayLine
        {
            juce::AudioBuffer<float> data;
            int writePos = 0;
            void prepare (int channels) { data.setSize (channels, maxDelay); data.clear(); writePos = 0; }
            void process (juce::AudioBuffer<float>& buf, int R, int n, int delay) noexcept
            {
                delay = juce::jlimit (0, maxDelay - 1 - n, delay);
                for (int c = 0; c < R; ++c)
                {
                    auto* d = data.getWritePointer (c);
                    auto* x = buf.getWritePointer (c);
                    int w = writePos;
                    for (int i = 0; i < n; ++i)
                    {
                        d[w] = x[i];
                        int rpos = w - delay; if (rpos < 0) rpos += maxDelay;
                        x[i] = d[rpos];
                        if (++w == maxDelay) w = 0;
                    }
                }
                writePos = (writePos + n) % maxDelay;
            }
        };

        const int id;
        std::atomic<int> numChannels { 2 };
        double sampleRate = 48000.0;
        std::atomic<int> blockSize { 512 };
        juce::AudioBuffer<float> buffer, groupIn, laneBuf, laneSum, rackIn;
        std::vector<juce::AudioBuffer<float>> elemOut;     // patch libre : sortie de chaque élément
        std::atomic<bool> routingReady { false };
        void processGroup (const std::vector<std::shared_ptr<PluginSlot>>& sl, size_t i, size_t j, juce::AudioBuffer<float>& buf,
                           int R, int n, bool soloActive, double blockSeconds, bool pdc, int group);
        std::array<std::array<DelayLine, maxLanes>, maxGroups> laneDelays;
        juce::SmoothedValue<float> inGain { 1.0f }, outGain { 1.0f };

        RcuList<PluginSlot> slots;
        std::atomic<int> suspendCount { 0 };
        std::atomic<bool> prepared { false };
    };
}
