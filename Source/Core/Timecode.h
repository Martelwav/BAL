#pragma once

#include "AudioEngine.h"

namespace bal
{
    struct TimecodeFrame
    {
        int hours = 0, minutes = 0, seconds = 0, frames = 0;
        double fps = 25.0;
        bool dropFrame = false;

        double toSeconds() const
        {
            return hours * 3600.0 + minutes * 60.0 + seconds + frames / juce::jmax (1.0, std::round (fps));
        }

        static TimecodeFrame fromSeconds (double t, double fps);
        juce::String toString() const;
        static bool parse (const juce::String& s, double fps, double& outSeconds);
    };

    //==========================================================================
    /** Décodeur LTC (SMPTE 12M) : biphase mark, auto-détection de la cadence, 24/25/29.97/30 i/s. */
    class LtcDecoder
    {
    public:
        void reset();
        /** Retourne true si au moins une trame complète a été décodée dans ce bloc. */
        bool process (const float* x, int n, double sampleRate);

        TimecodeFrame lastFrame;
        /** Position (en échantillons depuis le début du bloc) de la fin de la dernière trame décodée. */
        int lastFrameEndOffset = 0;

    private:
        void pushBit (int bit, int sampleOffset, double sampleRate);

        juce::uint64 lo = 0, hi = 0;         // registre 80 bits
        int lastSign = 0;
        double samplesSinceEdge = 0, bitPeriod = 0, pendingShort = 0;
        bool halfPending = false;
        bool decodedThisBlock = false;
    };

    /** Encodeur LTC (tests, générateur de timecode). */
    class LtcEncoder
    {
    public:
        void setFrame (const TimecodeFrame& f) { frame = f; }
        /** Génère `n` échantillons ; avance automatiquement de trame en trame. */
        void generate (float* out, int n, double sampleRate, float level = 0.5f);
    private:
        std::array<int, 80> buildBits() const;
        TimecodeFrame frame;
        double phase = 0;   // position dans la trame en bits
        float level_ = 0.5f;
        int bitIndex = 0;
        float current = 1.0f;
        bool midDone = false;
        std::array<int, 80> bits {};
        bool bitsValid = false;
    };

    //==========================================================================
    /** Source de timecode active pour la session : interne, LTC sur une entrée audio, ou MTC. */
    class TimecodeManager : public AudioInputTap,
                            public juce::MidiInputCallback,
                            public juce::ChangeBroadcaster
    {
    public:
        enum class Source { internal = 0, ltc, mtc };

        TimecodeManager();
        ~TimecodeManager() override;

        void setSource (Source s);
        Source getSource() const                    { return source.load(); }

        // LTC
        std::atomic<int> ltcEngineId { 0 }, ltcChannel { 0 };
        // MTC
        void setMtcInput (const juce::String& deviceIdentifier);
        juce::String getMtcInput() const            { return mtcDeviceId; }

        // Horloge interne
        void play();
        void stop();
        void locate (double seconds);
        double internalFps = 25.0;

        /** Délai (en images) pendant lequel on continue en roue libre quand le timecode externe disparaît. */
        std::atomic<int> freewheelFrames { 12 };
        /** Décalage soustrait du timecode reçu (début du spectacle). */
        std::atomic<double> offsetSeconds { 0.0 };

        double getPositionSeconds() const;          // position interpolée, offset appliqué
        bool isRunning() const;
        double getFps() const                       { return fps.load(); }
        /** Roue libre effective : jamais moins que l'écart normal entre deux trames MTC (2 images). */
        double getFreewheelSeconds() const          { return juce::jmax (4, freewheelFrames.load()) / juce::jmax (1.0, fps.load()); }
        juce::String getDisplayString() const;
        bool hasSignal() const;

        // AudioInputTap (thread audio)
        void audioInputReceived (int engineId, const float* const* in, int numIn, int numSamples, double sampleRate) override;
        // MidiInputCallback (thread MIDI)
        void handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage&) override;

        juce::ValueTree toValueTree() const;
        void fromValueTree (const juce::ValueTree& v);

        /** Pour les tests : injection directe d'un message MTC. */
        void injectMidi (const juce::MidiMessage& m) { handleIncomingMidiMessage (nullptr, m); }

    private:
        void externalFrameReceived (double seconds, double frameRate);

        std::atomic<Source> source { Source::internal };
        LtcDecoder ltc;                                 // utilisé par le thread audio seulement
        std::atomic<bool> ltcReset { false };

        // position externe
        std::atomic<double> extSeconds { 0.0 }, extWallMs { -1.0e9 }, fps { 25.0 };
        std::atomic<bool> extRunning { false };
        double lastExtSecondsForMotion = -1.0;

        // interne
        std::atomic<bool> intRunning { false };
        std::atomic<double> intStartSeconds { 0.0 }, intStartWallMs { 0.0 };
        mutable juce::SpinLock intLock;                 // les trois valeurs ci-dessus changent ensemble

        // MTC
        int mtcPieces[8] {};
        int mtcPieceMask = 0;
        juce::String mtcDeviceId;
        std::unique_ptr<juce::MidiInput> mtcInput;
        juce::MidiDeviceListConnection midiWatch;       // interface MTC débranchée puis rebranchée
    };
}
