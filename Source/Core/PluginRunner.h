#pragma once

#include "../BalCommon.h"

namespace bal
{
    enum class RunnerStatus { ok, loading, crashed, restarting, failed };

    /** Interface commune à un plugin exécuté dans le process principal ou dans une sandbox. */
    class PluginRunner
    {
    public:
        virtual ~PluginRunner() = default;

        virtual juce::String getName() const = 0;
        virtual bool isSandboxed() const = 0;
        virtual int getNumInputs() const = 0;
        virtual int getNumOutputs() const = 0;
        virtual int getLatencySamples() const = 0;

        /** Thread message. */
        virtual void prepare (double sampleRate, int maxBlockSize) = 0;
        /** PANIC (thread message, rack suspendu) : vide les queues de réverb / delay du plugin. */
        virtual void flushTails() {}

        /** Thread audio. `data` contient max(in, out) canaux traités en place.
            Retourne false si le plugin n'a pas pu traiter (crash, dépassement de délai) :
            l'appelant laisse alors passer le signal sec (strap automatique). */
        virtual bool process (float* const* data, int numChannels, int numSamples, juce::MidiBuffer& midi) = 0;

        // Paramètres (valeurs normalisées 0..1). setParameterValue est appelable depuis n'importe quel thread.
        virtual int getNumParameters() const = 0;
        virtual juce::String getParameterName (int index) const = 0;
        virtual float getParameterValue (int index) const = 0;
        virtual juce::String getParameterText (int index) const = 0;
        /** Texte d'une valeur quelconque (pour la timeline d'automation). */
        virtual juce::String getParameterTextFor (int index, float normalised) const { juce::ignoreUnused (index); return juce::String (juce::roundToInt (normalised * 100.0f)) + " %"; }

        /** Mouvements faits par l'utilisateur dans l'éditeur d'un plugin (file sans verrou, lue par l'automation). */
        struct UserParamEvent { const PluginRunner* runner; int index; float value; double timeMs; };
        static juce::AbstractFifo& userEventFifo()            { static juce::AbstractFifo f (2048); return f; }
        static std::array<UserParamEvent, 2048>& userEvents() { static std::array<UserParamEvent, 2048> e {}; return e; }
        static void pushUserEvent (const PluginRunner* r, int index, float value)
        {
            const auto w = userEventFifo().write (1);
            if (w.blockSize1 > 0) userEvents()[(size_t) w.startIndex1] = { r, index, value, juce::Time::getMillisecondCounterHiRes() };
        }
        virtual void setParameterValue (int index, float normalised) = 0;
        /** Dernier paramètre touché dans l'interface du plugin (pour le MIDI learn). */
        virtual int getLastTouchedParameter (uint32_t& changeCounter) const = 0;

        /** Thread message. */
        virtual juce::MemoryBlock getState() = 0;
        virtual void setState (const juce::MemoryBlock& state) = 0;

        virtual void showEditor (bool shouldShow) = 0;
        virtual bool isEditorShowing() const = 0;
        /** Mode LIVE : verrouille l'éditeur (les plugins en sandbox ont leur fenêtre dans un autre process). */
        virtual void setEditorLocked (bool) {}
        /** Fenêtre de l'éditeur : position et épinglage (« pinned,x,y »), gardés avec la session. Thread message. */
        virtual void setWindowPlacement (const juce::String& p) { placement = p; }
        virtual juce::String getWindowPlacement() const         { return placement; }
        /** Processeur local (pour intégrer son éditeur dans la vue rack) ; nullptr en sandbox. */
        virtual juce::AudioProcessor* getLocalProcessor()  { return nullptr; }

        virtual RunnerStatus getStatus() const = 0;
        virtual int getCrashCount() const { return 0; }
        virtual int getTimeoutCount() const { return 0; }
        virtual juce::String getStatusText() const { return {}; }
    protected:
        juce::String placement;
    };

    //==========================================================================
    /** Fenêtre flottante contenant l'éditeur d'un plugin. */
    class PluginWindow : public juce::DocumentWindow
    {
    public:
        PluginWindow (const juce::String& title, juce::AudioProcessor& p, std::function<void()> onClose,
                      const juce::String& placement = {}, std::function<void (const juce::String&)> onPlacementChanged = {});
        ~PluginWindow() override;
        void closeButtonPressed() override;
        /** Passe la fenêtre devant BAL (et devant les autres applications). */
        void bringToFront();
        /** Option globale : les fenêtres de plugins restent au-dessus de BAL. */
        static inline std::atomic<bool> keepOnTop { false };
        /** Mode LIVE : l'éditeur reste visible mais ne réagit plus (voile + message). */
        static inline std::atomic<bool> editLocked { false };

        /** Épinglée : position verrouillée (la fenêtre revient à sa place si on la déplace) et toujours visible,
            au-dessus des autres fenêtres, même quand BAL est réduit. */
        void setPinned (bool shouldPin);
        bool isPinned() const { return pinned; }
        juce::String getPlacement() const;
        void moved() override;
        static constexpr int pinBarHeight = 26;

    private:
        class PinBar;
        class Content;
        bool pinned = false;
        juce::Point<int> pinnedPos;
        std::function<void (const juce::String&)> placementChanged;
        void reportPlacement();
        class LockOverlay;
        std::unique_ptr<LockOverlay> lockOverlay;
        juce::AudioProcessor* processor = nullptr;
        void retryRealEditor (int attemptsLeft);
        std::function<void()> closeCallback;
        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginWindow)
    };

    /** Configure les bus du processeur pour `requestedChannels` canaux si possible,
        sinon garde la configuration par défaut. Appelé avant prepareToPlay. */
    void negotiateLayout (juce::AudioProcessor& p, int requestedChannels);

    /** Instancie un plugin (interne BAL ou tiers) — utilisé par l'hôte et par la sandbox. */
    std::unique_ptr<juce::AudioProcessor> instantiatePlugin (juce::AudioPluginFormatManager& fm,
                                                             const juce::PluginDescription& desc,
                                                             double sampleRate, int blockSize,
                                                             juce::String& error);

    //==========================================================================
    /** Plugin exécuté directement dans le process BAL (latence minimale, pas de protection crash). */
    class InProcessRunner : public PluginRunner,
                            private juce::AudioProcessorListener
    {
    public:
        InProcessRunner (std::unique_ptr<juce::AudioProcessor> processor, int requestedChannels);
        ~InProcessRunner() override;

        juce::String getName() const override              { return proc->getName(); }
        bool isSandboxed() const override                  { return false; }
        int getNumInputs() const override                  { return proc->getTotalNumInputChannels(); }
        int getNumOutputs() const override                 { return proc->getTotalNumOutputChannels(); }
        int getLatencySamples() const override             { return proc->getLatencySamples(); }

        void prepare (double sampleRate, int maxBlockSize) override;
        void flushTails() override                          { const juce::ScopedLock sl (proc->getCallbackLock()); proc->reset(); }
        bool process (float* const* data, int numChannels, int numSamples, juce::MidiBuffer& midi) override;

        int getNumParameters() const override;
        juce::String getParameterName (int index) const override;
        float getParameterValue (int index) const override;
        juce::String getParameterText (int index) const override;
        juce::String getParameterTextFor (int index, float normalised) const override;
        void setParameterValue (int index, float normalised) override;
        int getLastTouchedParameter (uint32_t& counter) const override;

        juce::MemoryBlock getState() override;
        void setState (const juce::MemoryBlock& state) override;

        void showEditor (bool shouldShow) override;
        bool isEditorShowing() const override               { return window != nullptr; }
        RunnerStatus getStatus() const override             { return RunnerStatus::ok; }

        juce::AudioProcessor& getProcessor()                { return *proc; }
        juce::AudioProcessor* getLocalProcessor() override  { return proc.get(); }

    private:
        void audioProcessorParameterChanged (juce::AudioProcessor*, int index, float) override;
        void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails&) override {}
        void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int index) override;

        std::unique_ptr<juce::AudioProcessor> proc;
        std::unique_ptr<PluginWindow> window;
        juce::AudioBuffer<float> scratch;
        std::atomic<int> lastTouched { -1 };
        std::atomic<uint32_t> touchCounter { 0 };
        bool prepared = false;
        std::shared_ptr<int> aliveToken = std::make_shared<int> (0);
        static thread_local bool settingFromHost;
    };
}
