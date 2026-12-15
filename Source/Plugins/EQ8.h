#pragma once

#include "BalProcessor.h"

namespace bal
{
    /** BAL EQ8 — égaliseur paramétrique 8 bandes, phase minimale, zéro latence.
        Les coefficients sont lissés par sous-blocs de 32 échantillons (pas de zipper en automation). */
    class EQ8 : public BalProcessor
    {
    public:
        static constexpr int numBands = 8;
        static inline const juce::StringArray typeNames { "Bell", "Low Shelf", "High Shelf", "Low Cut", "High Cut", "Notch", "Band Pass" };

        static dsp::FilterType toFilterType (int t)
        {
            static const dsp::FilterType map[] = { dsp::FilterType::bell, dsp::FilterType::lowShelf, dsp::FilterType::highShelf,
                                                   dsp::FilterType::lowCut, dsp::FilterType::highCut, dsp::FilterType::notch,
                                                   dsp::FilterType::bandPass };
            return map[juce::jlimit (0, 6, t)];
        }

        static APVTS::ParameterLayout createLayout()
        {
            APVTS::ParameterLayout layout;
            const int   defType[numBands] = { 3, 1, 0, 0, 0, 0, 2, 4 };
            const float defFreq[numBands] = { 40, 100, 250, 600, 1500, 3500, 8000, 18000 };
            const bool  defOn[numBands]   = { false, true, true, true, true, true, true, false };

            for (int b = 0; b < numBands; ++b)
            {
                const auto p = "b" + juce::String (b + 1);
                auto grp = makeGroup (p, "Band " + juce::String (b + 1));
                grp->addChild (makeBool   (p + "on",   "B" + juce::String (b + 1) + " On", defOn[b]));
                grp->addChild (makeChoice (p + "type", "B" + juce::String (b + 1) + " Type", typeNames, defType[b]));
                grp->addChild (makeFloat  (p + "freq", "B" + juce::String (b + 1) + " Freq", 20.0f, 20000.0f, defFreq[b], 1000.0f, "Hz"));
                grp->addChild (makeFloat  (p + "gain", "B" + juce::String (b + 1) + " Gain", -24.0f, 24.0f, 0.0f, 0.0f, "dB", 0.1f));
                grp->addChild (makeFloat  (p + "q",    "B" + juce::String (b + 1) + " Q", 0.1f, 18.0f, 0.707f, 1.0f));
                grp->addChild (makeChoice (p + "slope","B" + juce::String (b + 1) + " Slope", { "12 dB", "24 dB", "36 dB", "48 dB" }, 1));
                layout.add (std::move (grp));
            }
            auto out = makeGroup ("out", "Output");
            out->addChild (makeFloat ("output", "Output", -24.0f, 24.0f, 0.0f, 0.0f, "dB", 0.1f));
            layout.add (std::move (out));
            return layout;
        }

        EQ8() : BalProcessor ("BAL EQ8", createLayout())
        {
            for (int b = 0; b < numBands; ++b)
            {
                const auto p = "b" + juce::String (b + 1);
                bp[b] = { raw (p + "on"), raw (p + "type"), raw (p + "freq"), raw (p + "gain"), raw (p + "q"), raw (p + "slope") };
            }
            pOut = raw ("output");
        }

        struct BandParams { std::atomic<float> *on, *type, *freq, *gain, *q, *slope; };
        BandParams bp[numBands];
        std::atomic<float>* pOut = nullptr;

        struct BandTarget { bool on; int type; float freq, gain, q; int slope; };

        BandTarget readBand (int b) const
        {
            const auto& p = bp[b];
            return { vb (p.on), vi (p.type), v (p.freq), v (p.gain), v (p.q), vi (p.slope) };
        }

        void prepare (double sr, int) override
        {
            for (auto& b : bands)
            {
                b.initialised = false;
                for (auto& ch : b.filters) ch.reset();
            }
            juce::ignoreUnused (sr);
            outGain.reset (sr, 0.02);
        }

        void process (juce::AudioBuffer<float>& buffer, int nCh, int n) override
        {
            BandTarget targets[numBands];
            for (int b = 0; b < numBands; ++b) targets[b] = readBand (b);
            outGain.setTargetValue (dbToGain (v (pOut)));

            for (int start = 0; start < n; start += subBlock)
            {
                const int len = juce::jmin (subBlock, n - start);

                for (int b = 0; b < numBands; ++b)
                {
                    auto& band = bands[(size_t) b];
                    const auto& t = targets[b];
                    band.active = t.on;
                    if (! t.on) continue;
                    band.update (t, sampleRate);
                    for (int c = 0; c < nCh; ++c)
                    {
                        auto* d = buffer.getWritePointer (c, start);
                        auto& f = band.filters[(size_t) c];
                        for (int i = 0; i < len; ++i) d[i] = f.process (d[i]);
                    }
                }
            }

            for (int b = 0; b < numBands; ++b)
                if (! bands[(size_t) b].active)
                    for (auto& f : bands[(size_t) b].filters) f.reset();

            if (outGain.isSmoothing() || std::abs (outGain.getTargetValue() - 1.0f) > 1.0e-6f)
            {
                for (int i = 0; i < n; ++i)
                {
                    const float g = outGain.getNextValue();
                    for (int c = 0; c < nCh; ++c) buffer.getWritePointer (c)[i] *= g;
                }
            }
        }

        /** Réponse totale (dB) calculée à partir des paramètres (thread UI). */
        double responseDb (double f) const
        {
            double mag = 1.0;
            for (int b = 0; b < numBands; ++b)
            {
                const auto t = readBand (b);
                if (! t.on) continue;
                mag *= Band::magnitudeFor (t, f, sampleRate);
            }
            return 20.0 * std::log10 (juce::jmax (1.0e-9, mag)) + v (pOut);
        }

        //======================================================================
        int getDisplayHeight() const override { return 210; }
        bool hasAnalyzer() const override { return true; }
        int getEditorRowsPerColumn() const override { return 6; }

        void paintDisplay (juce::Graphics& g, juce::Rectangle<float> r) override
        {
            draw::grid (g, r, 24.0f);
            drawAnalyzer (g, r);
            juce::Path p;
            for (float x = r.getX(); x <= r.getRight(); x += 2.0f)
            {
                const float y = juce::jlimit (r.getY(), r.getBottom(), draw::dbToY ((float) responseDb (draw::xToFreq (x, r)), r, 24.0f));
                if (x == r.getX()) p.startNewSubPath (x, y); else p.lineTo (x, y);
            }
            {
                juce::Path fill (p);
                fill.lineTo (r.getRight(), r.getCentreY()); fill.lineTo (r.getX(), r.getCentreY()); fill.closeSubPath();
                g.setColour (juce::Colour (0x22f2b53a));
                g.fillPath (fill);
            }
            g.setColour (juce::Colour (0x40f2b53a));
            g.strokePath (p, juce::PathStrokeType (6.0f));
            g.setColour (juce::Colour (0xfff2c45a));
            g.strokePath (p, juce::PathStrokeType (2.0f));

            for (int b = 0; b < numBands; ++b)
            {
                const auto t = readBand (b);
                const float x = draw::freqToX (t.freq, r);
                const bool gainType = (t.type <= 2);
                const float y = draw::dbToY (gainType ? t.gain : 0.0f, r, 24.0f);
                const auto bc = t.on ? bandColour (b) : juce::Colours::grey.withAlpha (0.4f);
                g.setColour (bc.withAlpha (0.25f));
                g.fillEllipse (x - 10, y - 10, 20, 20);
                g.setColour (bc);
                g.fillEllipse (x - 6, y - 6, 12, 12);
                g.setColour (juce::Colours::black);
                g.setFont (9.0f);
                g.drawText (juce::String (b + 1), juce::Rectangle<float> (x - 6, y - 6, 12, 12), juce::Justification::centred);
            }
        }

        static juce::Colour bandColour (int b)
        {
            return juce::Colour::fromHSV ((float) b / numBands, 0.6f, 0.95f, 1.0f);
        }

        void displayMouse (const juce::MouseEvent& e, juce::Rectangle<float> r, bool isDown) override
        {
            if (isDown)
            {
                dragBand = -1;
                float best = 15.0f;
                for (int b = 0; b < numBands; ++b)
                {
                    const auto t = readBand (b);
                    const float x = draw::freqToX (t.freq, r);
                    const float y = draw::dbToY (t.type <= 2 ? t.gain : 0.0f, r, 24.0f);
                    const float d = e.position.getDistanceFrom ({ x, y });
                    if (d < best) { best = d; dragBand = b; }
                }
                return;
            }
            if (dragBand < 0) return;
            const auto p = "b" + juce::String (dragBand + 1);
            setParamFromUi (p + "freq", (float) juce::jlimit (20.0, 20000.0, draw::xToFreq (e.position.x, r)));
            const auto t = readBand (dragBand);
            if (t.type <= 2)
            {
                const float db = (r.getCentreY() - e.position.y) / (r.getHeight() * 0.5f) * 24.0f;
                setParamFromUi (p + "gain", juce::jlimit (-24.0f, 24.0f, db));
            }
        }

        void displayDoubleClick (const juce::MouseEvent& e, juce::Rectangle<float> r) override
        {
            for (int b = 0; b < numBands; ++b)
            {
                const auto t = readBand (b);
                if (! t.on)
                {
                    const auto p = "b" + juce::String (b + 1);
                    setParamFromUi (p + "on", 1.0f);
                    setParamFromUi (p + "type", 0.0f);
                    setParamFromUi (p + "freq", (float) draw::xToFreq (e.position.x, r));
                    setParamFromUi (p + "gain", juce::jlimit (-24.0f, 24.0f, (r.getCentreY() - e.position.y) / (r.getHeight() * 0.5f) * 24.0f));
                    return;
                }
            }
        }

    private:
        static constexpr int subBlock = 32;

        struct Band
        {
            std::array<dsp::CascadeFilter, 2> filters;
            float curFreq = 1000, curGain = 0, curQ = 0.7f;
            int curType = -1, curSlope = -1;
            bool initialised = false, active = false;

            static double magnitudeFor (const BandTarget& t, double f, double sr)
            {
                const auto ft = toFilterType (t.type);
                if (ft == dsp::FilterType::lowCut || ft == dsp::FilterType::highCut)
                {
                    dsp::CascadeFilter cf;
                    cf.set (ft == dsp::FilterType::lowCut, sr, t.freq, t.slope);
                    return cf.magnitude (f, sr);
                }
                return dsp::makeCoeffs (ft, sr, t.freq, t.q, t.gain).magnitude (f, sr);
            }

            void update (const BandTarget& t, double sr)
            {
                const float a = initialised ? 0.25f : 1.0f; // lissage exponentiel par sous-bloc
                const bool typeChanged = (t.type != curType || t.slope != curSlope);
                if (typeChanged || ! initialised)
                {
                    curFreq = t.freq; curGain = t.gain; curQ = t.q;
                }
                else
                {
                    curFreq = std::exp (std::log (curFreq) + a * (std::log (t.freq) - std::log (curFreq)));
                    curGain += a * (t.gain - curGain);
                    curQ    += a * (t.q - curQ);
                }

                const bool changed = typeChanged || ! initialised
                                     || std::abs (curFreq - lastFreq) > 0.01f || std::abs (curGain - lastGain) > 0.001f
                                     || std::abs (curQ - lastQ) > 0.0005f;
                if (! changed) return;

                const auto ft = toFilterType (t.type);
                for (auto& cf : filters)
                {
                    if (ft == dsp::FilterType::lowCut || ft == dsp::FilterType::highCut)
                        cf.set (ft == dsp::FilterType::lowCut, sr, curFreq, t.slope);
                    else
                    {
                        cf.numStages = 1;
                        cf.stages[0].c = dsp::makeCoeffs (ft, sr, curFreq, curQ, curGain);
                    }
                    if (typeChanged && initialised) cf.reset();
                }
                curType = t.type; curSlope = t.slope;
                lastFreq = curFreq; lastGain = curGain; lastQ = curQ;
                initialised = true;
            }

            float lastFreq = 0, lastGain = 0, lastQ = 0;
        };

        std::array<Band, numBands> bands;
        juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative> outGain { 1.0f };
        int dragBand = -1;
    };
}
