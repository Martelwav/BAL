#pragma once

#include "../Core/PluginRunner.h"
#include "SandboxProtocol.h"
#include "IpcSemaphore.h"
#include <mutex>
#include <map>
#include <condition_variable>

namespace bal
{
    /** Process worker lancé depuis l'exécutable BAL, avec requêtes/réponses synchrones. */
    class SandboxProcess : public juce::ChildProcessCoordinator
    {
    public:
        SandboxProcess() = default;
        ~SandboxProcess() override;

        bool launch();
       #if BAL_TESTS
        static inline juce::File testExecutable;   // tests : process enfant = l'application installée, pas les tests
       #endif
        /** Bloquant (jamais depuis le thread audio). Retourne un ValueTree invalide en cas d'échec. */
        juce::ValueTree request (juce::ValueTree msg, int timeoutMs);
        bool send (const juce::ValueTree& msg);
        void abortAll();

        std::atomic<bool> connectionLost { false };
        std::function<void (const juce::ValueTree&)> onUnsolicited;

    private:
        void handleMessageFromWorker (const juce::MemoryBlock&) override;
        void handleConnectionLost() override;

        struct Pending { juce::ValueTree reply; bool done = false; };
        std::mutex mutex;
        std::condition_variable cv;
        std::map<int, std::shared_ptr<Pending>> pending;
        std::atomic<int> nextRid { 1 };
        bool aborted = false;
    };

    //==========================================================================
    /** Plugin exécuté dans un process séparé. Si le plugin plante ou se bloque, le slot passe
        automatiquement en sec (strap), puis le process est relancé et l'état du plugin restauré. */
    class SandboxRunner : public PluginRunner, private juce::Timer
    {
    public:
        SandboxRunner (const juce::PluginDescription& desc, int requestedChannels);
        ~SandboxRunner() override;

        /** Lance le process et charge le plugin (thread message, bloquant). */
        bool start (double sampleRate, int blockSize, juce::String& error);

        juce::String getName() const override              { return pluginName; }
        bool isSandboxed() const override                  { return true; }
        int getNumInputs() const override                  { return numIn.load(); }
        int getNumOutputs() const override                 { return numOut.load(); }
        int getLatencySamples() const override             { return shared != nullptr ? shared->latency.load() : 0; }

        void prepare (double sampleRate, int maxBlockSize) override;
        void flushTails() override                          { prepare (sampleRate, blockSize); }   // le worker refait prepareToPlay
        bool process (float* const* data, int numChannels, int numSamples, juce::MidiBuffer& midi) override;

        int getNumParameters() const override;
        juce::String getParameterName (int index) const override;
        float getParameterValue (int index) const override;
        juce::String getParameterText (int index) const override;
        void setParameterValue (int index, float normalised) override;
        int getLastTouchedParameter (uint32_t& counter) const override;

        juce::MemoryBlock getState() override;
        void setState (const juce::MemoryBlock& state) override;

        void showEditor (bool shouldShow) override;
        void setEditorLocked (bool locked) override;
        bool isEditorShowing() const override               { return editorFlags->showing.load(); }

        RunnerStatus getStatus() const override             { return status.load(); }
        int getCrashCount() const override                  { return crashCount.load(); }
        int getTimeoutCount() const override                { return timeoutCount.load(); }
        juce::String getStatusText() const override;

        /** Pour les tests : tue brutalement le process (simulation de crash). */
        void killForTesting();

        /** Fraction de la durée d'un bloc accordée au worker avant de passer en sec. */
        static inline std::atomic<float> budgetFraction { 0.6f };
        /** Au-delà, un worker qui ne rend pas un bloc est considéré bloqué : il est tué et relancé. */
        static inline std::atomic<double> hangTimeoutMs { 500.0 };

    private:
        void timerCallback() override;
        bool launchAndLoad (juce::String& error);
        void restartAsync();
        std::shared_ptr<SandboxProcess> getProcess() const;

        const juce::PluginDescription description;
        const int requestedChannels;
        double sampleRate = 48000.0;
        int blockSize = 512;

        juce::File shmFile;
        std::unique_ptr<juce::MemoryMappedFile> mapped;
        sandbox::SharedBlock* shared = nullptr;
        IpcSemaphore semaphore;
        juce::String semName;

        mutable juce::CriticalSection processLock;
        std::shared_ptr<SandboxProcess> process_;

        juce::SpinLock audioLock;
        juce::SpinLock paramProducerLock;
        std::atomic<juce::uint32> lastSeq { 0 };
        int consecutiveTimeouts = 0;
        std::atomic<double> pendingSinceMs { 0.0 };

        std::atomic<RunnerStatus> status { RunnerStatus::loading };
        std::atomic<int> crashCount { 0 }, timeoutCount { 0 }, numIn { 2 }, numOut { 2 };
        std::atomic<bool> hung { false };
        struct EditorFlags
        {
            std::atomic<bool> showing { false }, wanted { false }, locked { false };
            juce::CriticalSection lock;
            juce::String placement;   // position / épinglage de la fenêtre (dans le process sandbox)
        };
    public:
        void setWindowPlacement (const juce::String& p) override { const juce::ScopedLock sl (editorFlags->lock); editorFlags->placement = p; }
        juce::String getWindowPlacement() const override       { const juce::ScopedLock sl (editorFlags->lock); return editorFlags->placement; }
    private:
        std::shared_ptr<EditorFlags> editorFlags = std::make_shared<EditorFlags>();
        std::atomic<double> lastOkTime { 0.0 };

        juce::String pluginName;
        mutable juce::CriticalSection infoLock;
        juce::StringArray paramNames;

        /** Dernier état connu du plugin, partagé avec les tâches de rafraîchissement asynchrones. */
        struct StateBox { juce::CriticalSection lock; juce::MemoryBlock data; };
        std::shared_ptr<StateBox> stateBox = std::make_shared<StateBox>();
        std::atomic<juce::uint32> configGeneration { 0 };   // change à chaque prepare() / setState()
        juce::Array<double> crashTimes;
        int ticksSinceStateRefresh = 0;

        class RestartThread;
        std::unique_ptr<RestartThread> restartThread;
        std::shared_ptr<int> aliveToken = std::make_shared<int> (0);
    };
}
