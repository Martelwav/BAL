#pragma once

#include "BalProcessor.h"

namespace bal
{
    /** BAL MultiComp — compresseur 4 bandes, crossovers Linkwitz-Riley 24 dB/oct
        avec compensation passe-tout (somme à plat quand rien ne compresse). Zéro latence. */
    class MultiComp : public BalProcessor
    {
    public:
        static constexpr int numBands = 4;

        static APVTS::ParameterLayout createLayout()
        {
            APVTS::ParameterLayout l;
            auto x = makeGroup ("xo", "Crossovers");
            x->addChild (makeFloat ("xo1", "Low / Low-Mid", 40.0f, 1000.0f, 150.0f, 200.0f, "Hz"));
            x->addChild (makeFloat ("xo2", "Low-Mid / Hi-Mid", 200.0f, 6000.0f, 1000.0f, 1200.0f, "Hz"));
            x->addChild (makeFloat ("xo3", "Hi-Mid / High", 1000.0f, 16000.0f, 5000.0f, 5000.0f, "Hz"));
            x->addChild (makeFloat ("output", "Output", -24.0f, 24.0f, 0.0f, 0.0f, "dB", 0.1f));
            x->addChild (makeFloat ("mix", "Mix", 0.0f, 100.0f, 100.0f, 0.0f, "%"));
            l.add (std::move (x));
            const char* names[] = { "Low", "Low-Mid", "Hi-Mid", "High" };
            for (int b = 0; b < numBands; ++b)
            {
                const auto p = "m" + juce::String (b + 1);
                const auto nm = juce::String (names[b]) + " ";
                auto g = makeGroup (p, names[b]);
                g->addChild (makeFloat (p + "thresh", nm + "Thresh", -60.0f, 0.0f, -20.0f, 0.0f, "dB", 0.1f));
                g->addChild (makeFloat (p + "ratio", nm + "Ratio", 1.0f, 20.0f, 3.0f, 4.0f, ":1"));
                g->addChild (makeFloat (p + "att", nm + "Attack", 0.1f, 200.0f, b == 0 ? 20.0f : 8.0f, 10.0f, "ms"));
                g->addChild (makeFloat (p + "rel", nm + "Release", 10.0f, 2000.0f, b == 0 ? 250.0f : 120.0f, 150.0f, "ms"));
                g->addChild (makeFloat (p + "gain", nm + "Gain", -12.0f, 12.0f, 0.0f, 0.0f, "dB", 0.1f));
                g->addChild (makeBool  (p + "solo", nm + "Solo", false));
                g->addChild (makeBool  (p + "byp", nm + "Bypass", false));
                l.add (std::move (g));
            }
            return l;
        }

        MultiComp() : BalProcessor ("BAL MultiComp", createLayout())
        {
            pXo[0] = raw ("xo1"); pXo[1] = raw ("xo2"); pXo[2] = raw ("xo3");
            pOut = raw ("output"); pMix = raw ("mix");
            for (int b = 0; b < numBands; ++b)
            {
                const auto p = "m" + juce::String (b + 1);
                bp[b] = { raw (p + "thresh"), raw (p + "ratio"), raw (p + "att"), raw (p + "rel"), raw (p + "gain"), raw (p + "solo"), raw (p + "byp") };
            }
        }

        bool showsGainReduction() const override { return true; }
        int getDisplayHeight() const override { return 110; }
        int getEditorRowsPerColumn() const override { return 7; }

        void prepare (double, int) override
        {
            for (auto& ch : chans) ch.reset();
            for (auto& s : smooth) s.reset();
            lastXo = { -1, -1, -1 };
        }

        void process (juce::AudioBuffer<float>& buf, int nCh, int n) override
        {
            // crossovers ordonnés
            float f1 = v (pXo[0]);
            float f2 = juce::jmax (v (pXo[1]), f1 * 1.25f);
            float f3 = juce::jmax (v (pXo[2]), f2 * 1.25f);
            f3 = juce::jmin (f3, (float) sampleRate * 0.45f);
            if (f1 != lastXo[0] || f2 != lastXo[1] || f3 != lastXo[2])
            {
                for (auto& ch : chans) ch.set (sampleRate, f1, f2, f3);
                lastXo = { f1, f2, f3 };
            }

            float thresh[numBands], ratio[numBands], gain[numBands];
            bool solo[numBands], byp[numBands], anySolo = false;
            for (int b = 0; b < numBands; ++b)
            {
                thresh[b] = v (bp[b].thresh); ratio[b] = v (bp[b].ratio); gain[b] = dbToGain (v (bp[b].gain));
                solo[b] = vb (bp[b].solo); byp[b] = vb (bp[b].byp); anySolo |= solo[b];
                smooth[(size_t) b].set (sampleRate, v (bp[b].att), v (bp[b].rel));
            }
            const float outG = dbToGain (v (pOut)), mix = v (pMix) * 0.01f;
            float minGr[numBands] = { 0, 0, 0, 0 };

            for (int i = 0; i < n; ++i)
            {
                float bands[2][numBands];
                float det[numBands] = { 0, 0, 0, 0 };
                for (int c = 0; c < nCh; ++c)
                {
                    chans[(size_t) c].split (buf.getReadPointer (c)[i], bands[c]);
                    for (int b = 0; b < numBands; ++b) det[b] = juce::jmax (det[b], std::abs (bands[c][b]));
                }
                float g[numBands];
                for (int b = 0; b < numBands; ++b)
                {
                    const float gr = byp[b] ? smooth[(size_t) b].process (0.0f)
                                            : smooth[(size_t) b].process (dsp::compressorGainDb (gainToDb (det[b]), thresh[b], ratio[b], 6.0f));
                    minGr[b] = juce::jmin (minGr[b], gr);
                    g[b] = dbToGain (gr) * gain[b];
                    if (anySolo && ! solo[b]) g[b] = 0.0f;
                }
                for (int c = 0; c < nCh; ++c)
                {
                    float y = 0.0f, dry = 0.0f;
                    for (int b = 0; b < numBands; ++b) { y += bands[c][b] * g[b]; dry += bands[c][b]; }
                    buf.getWritePointer (c)[i] = (dry * (1.0f - mix) + y * mix) * outG;
                }
            }
            float worst = 0.0f;
            for (int b = 0; b < numBands; ++b) { bandGr[b].store (minGr[b]); worst = juce::jmin (worst, minGr[b]); }
            grMeter.push (worst);
        }

        void paintDisplay (juce::Graphics& g, juce::Rectangle<float> r) override
        {
            g.setColour (juce::Colour (0xff15181d));
            g.fillRoundedRectangle (r, 4.0f);
            const char* names[] = { "LOW", "LO-MID", "HI-MID", "HIGH" };
            auto area = r.reduced (8);
            const float w = area.getWidth() / numBands;
            for (int b = 0; b < numBands; ++b)
            {
                auto col = area.withX (area.getX() + w * b).withWidth (w).reduced (6, 0);
                displayGr[b] = juce::jmin (bandGr[b].load(), displayGr[b] * 0.85f);
                const float h = juce::jlimit (0.0f, 1.0f, -displayGr[b] / 24.0f) * (col.getHeight() - 16);
                g.setColour (juce::Colours::white.withAlpha (0.06f));
                g.fillRect (col.withTrimmedBottom (16));
                g.setColour (juce::Colour (0xffef5350));
                g.fillRect (col.withTrimmedBottom (16).withHeight (h));
                g.setColour (juce::Colours::white.withAlpha (0.7f));
                g.setFont (10.0f);
                g.drawText (juce::String (names[b]) + "  " + juce::String (displayGr[b], 1), col.removeFromBottom (14), juce::Justification::centred);
            }
        }

        std::atomic<float> bandGr[numBands] {};

    private:
        struct Channel
        {
            dsp::LR4 x1, x2, x3;
            dsp::LR4AllPass apLow2, apLow3, apB2_3;

            void set (double sr, float f1, float f2, float f3)
            {
                x1.set (sr, f1); x2.set (sr, f2); x3.set (sr, f3);
                apLow2.set (sr, f2); apLow3.set (sr, f3); apB2_3.set (sr, f3);
            }
            void reset() { x1.reset(); x2.reset(); x3.reset(); apLow2.reset(); apLow3.reset(); apB2_3.reset(); }

            inline void split (float x, float* out) noexcept
            {
                float lo, rest, b2, rest2, b3, b4;
                x1.split (x, lo, rest);
                x2.split (rest, b2, rest2);
                x3.split (rest2, b3, b4);
                out[0] = apLow3.process (apLow2.process (lo));
                out[1] = apB2_3.process (b2);
                out[2] = b3;
                out[3] = b4;
            }
        };

        std::array<Channel, 2> chans;
        std::array<dsp::GainSmoother, numBands> smooth;
        std::array<float, 3> lastXo { -1, -1, -1 };
        struct BandParams { std::atomic<float> *thresh, *ratio, *att, *rel, *gain, *solo, *byp; };
        BandParams bp[numBands] {};
        std::atomic<float>* pXo[3] {};
        std::atomic<float> *pOut = nullptr, *pMix = nullptr;
        float displayGr[numBands] { 0, 0, 0, 0 };
    };
}
