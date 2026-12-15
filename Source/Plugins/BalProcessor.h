#pragma once

#include "DspCommon.h"

namespace bal
{
    using APVTS = juce::AudioProcessorValueTreeState;

    /** Classe de base des plugins internes BAL : mono ou stéréo automatique,
        état APVTS, meters, et un affichage personnalisable pour l'éditeur. */
    class BalProcessor : public juce::AudioProcessor
    {
    public:
        BalProcessor (const juce::String& pluginName, APVTS::ParameterLayout layout)
            : AudioProcessor (BusesProperties()
                                .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                                .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
              name (pluginName),
              apvts (*this, nullptr, "PARAMS", std::move (layout))
        {
        }

        //======================================================================
        const juce::String getName() const override              { return name; }
        bool acceptsMidi() const override                        { return false; }
        bool producesMidi() const override                       { return false; }
        double getTailLengthSeconds() const override             { return 0.0; }
        int getNumPrograms() override                            { return 1; }
        int getCurrentProgram() override                         { return 0; }
        void setCurrentProgram (int) override                    {}
        const juce::String getProgramName (int) override         { return "Default"; }
        void changeProgramName (int, const juce::String&) override {}
        bool hasEditor() const override                          { return true; }
        juce::AudioProcessorEditor* createEditor() override;

        bool isBusesLayoutSupported (const BusesLayout& layouts) const override
        {
            const auto in  = layouts.getMainInputChannelSet();
            const auto out = layouts.getMainOutputChannelSet();
            if (in != out) return false;
            return in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo();
        }

        void getStateInformation (juce::MemoryBlock& dest) override
        {
            if (auto xml = apvts.copyState().createXml())
                copyXmlToBinary (*xml, dest);
        }

        void setStateInformation (const void* data, int size) override
        {
            if (auto xml = getXmlFromBinary (data, size))
                if (xml->hasTagName (apvts.state.getType()))
                {
                    apvts.replaceState (juce::ValueTree::fromXml (*xml));
                    analyzerOn.store ((bool) apvts.state.getProperty ("rta", analyzerOn.load()));
                }
        }

        void prepareToPlay (double sr, int block) override
        {
            sampleRate = sr;
            blockSize = block;
            prepare (sr, block);
        }

        void releaseResources() override {}

        void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
        {
            juce::ScopedNoDenormals noDenormals;
            const int nCh = juce::jmin (2, buffer.getNumChannels());
            const int n = buffer.getNumSamples();
            for (int c = 0; c < nCh; ++c) inMeter.push (buffer.getReadPointer (c), n);
            process (buffer, nCh, n);
            for (int c = 0; c < nCh; ++c) outMeter.push (buffer.getReadPointer (c), n);
            if (analyzerOn.load (std::memory_order_relaxed)) pushAnalyzer (buffer, nCh, n);
        }

        //======================================================================
        /** À implémenter par chaque plugin. */
        virtual void prepare (double sr, int block) = 0;
        virtual void process (juce::AudioBuffer<float>& buffer, int numChannels, int numSamples) = 0;

        /** Affichage optionnel au-dessus des potards de l'éditeur. */
        virtual int  getDisplayHeight() const                               { return 0; }
        virtual void paintDisplay (juce::Graphics&, juce::Rectangle<float>) {}
        virtual void displayMouse (const juce::MouseEvent&, juce::Rectangle<float>, bool /*isDown*/) {}
        virtual void displayDoubleClick (const juce::MouseEvent&, juce::Rectangle<float>) {}
        virtual bool showsGainReduction() const                             { return false; }
        /** Nombre max de colonnes de contrôles par groupe dans l'éditeur. */
        virtual int  getEditorRowsPerColumn() const                         { return 6; }

        //======================================================================
        /** Analyseur de spectre (RTA) : copie le signal de sortie vers l'interface, sans toucher
            au chemin audio (aucune latence ajoutée). Décochable ; coupé = aucun calcul. */
        virtual bool hasAnalyzer() const { return false; }
        bool isAnalyzerOn() const { return analyzerOn.load(); }
        void setAnalyzerOn (bool b)
        {
            analyzerOn.store (b);
            apvts.state.setProperty ("rta", b, nullptr);
        }
        /** Dessine le spectre (thread message). dbTop / dbBottom : échelle de l'affichage. */
        void drawAnalyzer (juce::Graphics& g, juce::Rectangle<float> r)
        {
            if (! analyzerOn.load()) return;
            // récupère les derniers échantillons
            const int wr = rtaWrite.load (std::memory_order_acquire);
            for (int i = 0; i < fftSize; ++i) fftData[(size_t) i] = rtaRing[(size_t) ((wr - fftSize + i) & (rtaRingSize - 1))];
            window.multiplyWithWindowingTable (fftData.data(), (size_t) fftSize);
            std::fill (fftData.begin() + fftSize, fftData.end(), 0.0f);
            fft.performFrequencyOnlyForwardTransform (fftData.data());
            const double sr = juce::jmax (8000.0, sampleRate);
            juce::Path p;
            bool started = false;
            for (float x = r.getX(); x <= r.getRight(); x += 2.0f)
            {
                const double f = 20.0 * std::pow (1000.0, (double) ((x - r.getX()) / r.getWidth()));
                const double bin = f / sr * fftSize;
                const int b0 = juce::jlimit (1, fftSize / 2 - 2, (int) bin);
                // largeur d'analyse proportionnelle à la fréquence (≈ 1/6 d'octave) : courbe lisible
                const int b1 = juce::jlimit (b0, fftSize / 2 - 1, (int) (bin * 1.12) + 1);
                float m = 0.0f;
                for (int b = b0; b <= b1; ++b) m = juce::jmax (m, fftData[(size_t) b]);
                const float db = juce::Decibels::gainToDecibels (m * 4.0f / (float) fftSize, -100.0f) + 3.0f * (float) std::log2 (f / 1000.0); // pente +3 dB/oct (rose)
                const int idx = (int) ((x - r.getX()) / 2.0f);
                if (idx >= (int) rtaSmooth.size()) rtaSmooth.resize ((size_t) idx + 1, -100.0f);
                auto& sm = rtaSmooth[(size_t) idx];
                sm = db > sm ? db : sm * 0.85f + db * 0.15f;     // montée rapide, descente douce
                const float y = juce::jmap (juce::jlimit (-90.0f, 0.0f, sm), -90.0f, 0.0f, r.getBottom(), r.getY());
                if (! started) { p.startNewSubPath (x, r.getBottom()); started = true; }
                p.lineTo (x, y);
            }
            p.lineTo (r.getRight(), r.getBottom());
            p.closeSubPath();
            g.setGradientFill (juce::ColourGradient (juce::Colour (0x553fd8f2), 0, r.getY(), juce::Colour (0x10b45cff), 0, r.getBottom(), false));
            g.fillPath (p);
            g.setColour (juce::Colour (0x803fd8f2));
            g.strokePath (p, juce::PathStrokeType (1.0f));
        }

        float param (const char* id) const
        {
            auto* p = apvts.getRawParameterValue (id);
            jassert (p != nullptr);
            return p != nullptr ? p->load (std::memory_order_relaxed) : 0.0f;
        }

        int iparam (const char* id) const { return juce::roundToInt (param (id)); }

        /** Pointeur brut mis en cache (à appeler dans le constructeur, jamais dans le thread audio). */
        std::atomic<float>* raw (const juce::String& id)
        {
            auto* p = apvts.getRawParameterValue (id);
            jassert (p != nullptr);
            return p;
        }

        static float v (const std::atomic<float>* p) noexcept  { return p->load (std::memory_order_relaxed); }
        static int   vi (const std::atomic<float>* p) noexcept { return juce::roundToInt (p->load (std::memory_order_relaxed)); }
        static bool  vb (const std::atomic<float>* p) noexcept { return p->load (std::memory_order_relaxed) > 0.5f; }

        void setParamFromUi (const juce::String& id, float plainValue)
        {
            if (auto* p = apvts.getParameter (id))
                p->setValueNotifyingHost (p->convertTo0to1 (plainValue));
        }

        const juce::String name;
        APVTS apvts;
        PeakMeter inMeter, outMeter;
        dsp::GrMeter grMeter;
        double sampleRate = 48000.0;
        int blockSize = 512;

        //======================================================================
        // Aides à la création de paramètres
        static std::unique_ptr<juce::AudioParameterFloat> makeFloat (const juce::String& id, const juce::String& nm,
                                                                     float lo, float hi, float def, float skewCentre = 0.0f,
                                                                     const juce::String& unit = {}, float step = 0.0f)
        {
            juce::NormalisableRange<float> r (lo, hi, step);
            if (skewCentre > lo && skewCentre < hi)
                r.setSkewForCentre (skewCentre);
            auto toText = [unit] (float v, int)
            {
                const float a = std::abs (v);
                juce::String s;
                if (unit == "Hz" && a >= 1000.0f) return juce::String (v / 1000.0f, a >= 10000.0f ? 1 : 2) + " kHz";
                if (a >= 100.0f)     s = juce::String (juce::roundToInt (v));
                else if (a >= 10.0f) s = juce::String (v, 1);
                else                 s = juce::String (v, 2);
                return unit.isEmpty() ? s : s + " " + unit;
            };
            auto fromText = [] (const juce::String& t)
            {
                const auto x = t.trim();
                const float v = x.getFloatValue();
                return x.containsIgnoreCase ("k") ? v * 1000.0f : v;
            };
            return std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { id, 1 }, nm, r, def,
                                                                juce::AudioParameterFloatAttributes().withLabel (unit)
                                                                    .withStringFromValueFunction (toText)
                                                                    .withValueFromStringFunction (fromText));
        }

        static std::unique_ptr<juce::AudioParameterChoice> makeChoice (const juce::String& id, const juce::String& nm,
                                                                       const juce::StringArray& choices, int def)
        {
            return std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id, 1 }, nm, choices, def);
        }

        static std::unique_ptr<juce::AudioParameterBool> makeBool (const juce::String& id, const juce::String& nm, bool def)
        {
            return std::make_unique<juce::AudioParameterBool> (juce::ParameterID { id, 1 }, nm, def);
        }

        static std::unique_ptr<juce::AudioProcessorParameterGroup> makeGroup (const juce::String& id, const juce::String& nm)
        {
            return std::make_unique<juce::AudioProcessorParameterGroup> (id, nm, "|");
        }

    private:
        void pushAnalyzer (const juce::AudioBuffer<float>& b, int nCh, int n) noexcept
        {
            int w = rtaWrite.load (std::memory_order_relaxed);
            const float k = nCh > 1 ? 0.5f : 1.0f;
            for (int i = 0; i < n; ++i)
            {
                float s = b.getSample (0, i);
                if (nCh > 1) s += b.getSample (1, i);
                rtaRing[(size_t) (w & (rtaRingSize - 1))] = s * k;
                ++w;
            }
            rtaWrite.store (w, std::memory_order_release);
        }

        static constexpr int fftOrder = 12, fftSize = 1 << fftOrder, rtaRingSize = 8192;
        std::atomic<bool> analyzerOn { false };
        std::array<float, rtaRingSize> rtaRing {};
        std::atomic<int> rtaWrite { 0 };
        juce::dsp::FFT fft { fftOrder };
        juce::dsp::WindowingFunction<float> window { (size_t) fftSize, juce::dsp::WindowingFunction<float>::hann };
        std::vector<float> fftData = std::vector<float> ((size_t) fftSize * 2, 0.0f);
        std::vector<float> rtaSmooth;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BalProcessor)
    };

    //==========================================================================
    // Outils de dessin partagés par les affichages
    namespace draw
    {
        inline float freqToX (double f, juce::Rectangle<float> r, double lo = 20.0, double hi = 20000.0)
        {
            return r.getX() + (float) (std::log (f / lo) / std::log (hi / lo)) * r.getWidth();
        }

        inline double xToFreq (float x, juce::Rectangle<float> r, double lo = 20.0, double hi = 20000.0)
        {
            return lo * std::pow (hi / lo, (double) ((x - r.getX()) / r.getWidth()));
        }

        inline float dbToY (float db, juce::Rectangle<float> r, float range)
        {
            return r.getCentreY() - db / range * r.getHeight() * 0.5f;
        }

        inline void grid (juce::Graphics& g, juce::Rectangle<float> r, float dbRange)
        {
            g.setGradientFill (juce::ColourGradient (juce::Colour (0xff10141b), 0, r.getY(), juce::Colour (0xff0b0e13), 0, r.getBottom(), false));
            g.fillRoundedRectangle (r, 6.0f);
            g.setColour (juce::Colour (0x303fd8f2));
            g.drawRoundedRectangle (r, 6.0f, 1.0f);
            g.setColour (juce::Colours::white.withAlpha (0.06f));
            for (double f : { 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0 })
            {
                const float x = freqToX (f, r);
                g.drawVerticalLine ((int) x, r.getY(), r.getBottom());
            }
            for (float db = -dbRange; db <= dbRange; db += dbRange / 2.0f)
                g.drawHorizontalLine ((int) dbToY (db, r, dbRange), r.getX(), r.getRight());
            g.setColour (juce::Colours::white.withAlpha (0.35f));
            g.setFont (10.0f);
            for (auto [f, t] : { std::pair<double, const char*> { 100.0, "100" }, { 1000.0, "1k" }, { 10000.0, "10k" } })
                g.drawText (t, juce::Rectangle<float> (freqToX (f, r) + 2, r.getBottom() - 13, 30, 12), juce::Justification::left);
        }
    }
}
