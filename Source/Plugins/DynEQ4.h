#pragma once

#include "BalProcessor.h"

namespace bal
{
    /** BAL DynEQ4 — EQ dynamique 4 bandes, détection par passe-bande centré sur la bande,
        mode "Above" (agit au-dessus du seuil) ou "Below" (agit en dessous). Zéro latence. */
    class DynEQ4 : public BalProcessor
    {
    public:
        static constexpr int numBands = 4;

        static APVTS::ParameterLayout createLayout()
        {
            APVTS::ParameterLayout layout;
            const float defFreq[numBands] = { 120, 450, 2500, 7000 };
            const int defType[numBands] = { 1, 0, 0, 2 };
            for (int b = 0; b < numBands; ++b)
            {
                const auto p = "d" + juce::String (b + 1);
                const auto n = "D" + juce::String (b + 1) + " ";
                auto grp = makeGroup (p, "Band " + juce::String (b + 1));
                grp->addChild (makeBool   (p + "on", n + "On", b == 1 || b == 2));
                grp->addChild (makeChoice (p + "type", n + "Type", { "Bell", "Low Shelf", "High Shelf" }, defType[b]));
                grp->addChild (makeFloat  (p + "freq", n + "Freq", 20.0f, 20000.0f, defFreq[b], 1000.0f, "Hz"));
                grp->addChild (makeFloat  (p + "q", n + "Q", 0.2f, 12.0f, 1.2f, 1.5f));
                grp->addChild (makeFloat  (p + "gain", n + "Static", -18.0f, 18.0f, 0.0f, 0.0f, "dB", 0.1f));
                grp->addChild (makeFloat  (p + "thresh", n + "Thresh", -60.0f, 0.0f, -24.0f, 0.0f, "dB", 0.1f));
                grp->addChild (makeFloat  (p + "ratio", n + "Ratio", 1.0f, 10.0f, 3.0f, 3.0f, ":1"));
                grp->addChild (makeFloat  (p + "range", n + "Range", -24.0f, 24.0f, -9.0f, 0.0f, "dB", 0.1f));
                grp->addChild (makeChoice (p + "mode", n + "Mode", { "Above", "Below" }, 0));
                grp->addChild (makeFloat  (p + "att", n + "Attack", 0.1f, 100.0f, 5.0f, 10.0f, "ms"));
                grp->addChild (makeFloat  (p + "rel", n + "Release", 10.0f, 1000.0f, 120.0f, 150.0f, "ms"));
                layout.add (std::move (grp));
            }
            auto out = makeGroup ("out", "Output");
            out->addChild (makeFloat ("output", "Output", -24.0f, 24.0f, 0.0f, 0.0f, "dB", 0.1f));
            layout.add (std::move (out));
            return layout;
        }

        DynEQ4() : BalProcessor ("BAL DynEQ4", createLayout())
        {
            for (int b = 0; b < numBands; ++b)
            {
                const auto p = "d" + juce::String (b + 1);
                auto& P = bp[b];
                P.on = raw (p + "on"); P.type = raw (p + "type"); P.freq = raw (p + "freq"); P.q = raw (p + "q");
                P.gain = raw (p + "gain"); P.thresh = raw (p + "thresh"); P.ratio = raw (p + "ratio");
                P.range = raw (p + "range"); P.mode = raw (p + "mode"); P.att = raw (p + "att"); P.rel = raw (p + "rel");
            }
            pOut = raw ("output");
        }

        void prepare (double, int) override
        {
            for (auto& b : bands)
            {
                for (auto& f : b.eq) f.reset();
                for (auto& f : b.det) f.reset();
                b.env.reset();
                b.dynDb = 0.0f;
                b.lastFreq = -1.0f;
            }
        }

        void process (juce::AudioBuffer<float>& buffer, int nCh, int n) override
        {
            const float outG = dbToGain (v (pOut));

            for (int b = 0; b < numBands; ++b)
            {
                auto& band = bands[(size_t) b];
                const auto& P = bp[b];
                if (! vb (P.on)) { band.dynDb = 0; currentDyn[b].store (0.0f); continue; }

                const int type = vi (P.type);
                const float freq = v (P.freq), q = v (P.q), stat = v (P.gain), thresh = v (P.thresh);
                const float ratio = v (P.ratio), range = v (P.range);
                const bool below = vi (P.mode) == 1;
                band.env.set (sampleRate, v (P.att), v (P.rel), false);

                if (freq != band.lastFreq || q != band.lastQ)
                {
                    const auto dc = dsp::makeCoeffs (dsp::FilterType::bandPass, sampleRate, freq, juce::jmax (0.5f, q), 0);
                    for (auto& d : band.det) d.c = dc;
                    band.lastFreq = freq; band.lastQ = q;
                }

                const auto ft = type == 0 ? dsp::FilterType::bell : (type == 1 ? dsp::FilterType::lowShelf : dsp::FilterType::highShelf);
                const float slope = 1.0f - 1.0f / juce::jmax (1.0f, ratio);

                for (int start = 0; start < n; start += subBlock)
                {
                    const int len = juce::jmin (subBlock, n - start);

                    // détection (stéréo liée = max des canaux)
                    float envOut = 0.0f;
                    for (int i = 0; i < len; ++i)
                    {
                        float s = 0.0f;
                        for (int c = 0; c < nCh; ++c)
                            s = juce::jmax (s, std::abs (band.det[(size_t) c].process (buffer.getReadPointer (c)[start + i])));
                        envOut = band.env.process (s);
                    }

                    const float envDb = gainToDb (envOut);
                    float amount = below ? (thresh - envDb) : (envDb - thresh);
                    amount = juce::jlimit (0.0f, std::abs (range), amount * slope);
                    const float dyn = range < 0 ? -amount : amount;
                    band.dynDb = dyn;

                    const float total = stat + dyn;
                    if (std::abs (total - band.lastGain) > 0.01f || band.lastType != type || band.lastEqFreq != freq || band.lastEqQ != q)
                    {
                        const auto c = dsp::makeCoeffs (ft, sampleRate, freq, q, total);
                        for (auto& f : band.eq) f.c = c;
                        band.lastGain = total; band.lastType = type; band.lastEqFreq = freq; band.lastEqQ = q;
                    }

                    for (int c = 0; c < nCh; ++c)
                    {
                        auto* d = buffer.getWritePointer (c, start);
                        for (int i = 0; i < len; ++i) d[i] = band.eq[(size_t) c].process (d[i]);
                    }
                }
                currentDyn[b].store (band.dynDb, std::memory_order_relaxed);
                grMeter.push (juce::jmin (0.0f, band.dynDb));
            }

            if (std::abs (outG - 1.0f) > 1.0e-6f)
                for (int c = 0; c < nCh; ++c) buffer.applyGain (c, 0, n, outG);
        }

        //======================================================================
        int getDisplayHeight() const override { return 190; }
        bool hasAnalyzer() const override { return true; }
        int getEditorRowsPerColumn() const override { return 6; }
        bool showsGainReduction() const override { return true; }

        void paintDisplay (juce::Graphics& g, juce::Rectangle<float> r) override
        {
            draw::grid (g, r, 18.0f);
            drawAnalyzer (g, r);
            auto curve = [&] (bool withDyn)
            {
                juce::Path p;
                for (float x = r.getX(); x <= r.getRight(); x += 2.0f)
                {
                    const double f = draw::xToFreq (x, r);
                    double mag = 1.0;
                    for (int b = 0; b < numBands; ++b)
                    {
                        const auto& P = bp[b];
                        if (! vb (P.on)) continue;
                        const int t = vi (P.type);
                        const auto ft = t == 0 ? dsp::FilterType::bell : (t == 1 ? dsp::FilterType::lowShelf : dsp::FilterType::highShelf);
                        const float gdb = v (P.gain) + (withDyn ? currentDyn[b].load() : 0.0f);
                        mag *= dsp::makeCoeffs (ft, sampleRate, v (P.freq), v (P.q), gdb).magnitude (f, sampleRate);
                    }
                    const float y = juce::jlimit (r.getY(), r.getBottom(), draw::dbToY ((float) (20.0 * std::log10 (mag)), r, 18.0f));
                    if (x == r.getX()) p.startNewSubPath (x, y); else p.lineTo (x, y);
                }
                return p;
            };
            g.setColour (juce::Colours::white.withAlpha (0.35f));
            g.strokePath (curve (false), juce::PathStrokeType (1.2f));
            g.setColour (juce::Colour (0xffffb74d));
            g.strokePath (curve (true), juce::PathStrokeType (2.0f));

            for (int b = 0; b < numBands; ++b)
            {
                const float x = draw::freqToX (v (bp[b].freq), r);
                const float y = draw::dbToY (v (bp[b].gain) + currentDyn[b].load(), r, 18.0f);
                g.setColour (vb (bp[b].on) ? juce::Colour (0xffffb74d) : juce::Colours::grey);
                g.fillEllipse (x - 5, y - 5, 10, 10);
            }
        }

        std::atomic<float> currentDyn[numBands] {};

    private:
        static constexpr int subBlock = 16;

        struct BandParams { std::atomic<float> *on, *type, *freq, *q, *gain, *thresh, *ratio, *range, *mode, *att, *rel; };
        BandParams bp[numBands] {};
        std::atomic<float>* pOut = nullptr;

        struct Band
        {
            std::array<dsp::Biquad, 2> eq, det;
            dsp::EnvelopeFollower env;
            float dynDb = 0, lastFreq = -1, lastQ = -1, lastGain = 1.0e9f, lastEqFreq = -1, lastEqQ = -1;
            int lastType = -1;
        };
        std::array<Band, numBands> bands;
    };
}
