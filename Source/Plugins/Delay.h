#pragma once

#include "BalProcessor.h"

namespace bal
{
    /** BAL Delay — délai stéréo sans latence : temps (ms), réaction (feedback) avec amortissement des
        aigus dans la boucle, ping-pong (les répétitions passent d'un côté à l'autre), coupe-bas / haut
        sur le signal retardé, mélange dry / wet et sortie. */
    class Delay : public BalProcessor
    {
    public:
        static APVTS::ParameterLayout createLayout()
        {
            APVTS::ParameterLayout l;
            auto g = makeGroup ("time", "Time");
            g->addChild (makeFloat ("time", "Time", 1.0f, 2000.0f, 350.0f, 300.0f, "ms", 0.1f));
            g->addChild (makeFloat ("feedback", "Feedback", 0.0f, 95.0f, 30.0f, 0.0f, "%"));
            g->addChild (makeFloat ("pingpong", "Ping-Pong", 0.0f, 100.0f, 0.0f, 0.0f, "%"));
            l.add (std::move (g));
            auto t = makeGroup ("tone", "Tone");
            t->addChild (makeFloat ("damp", "HF Damping", 1000.0f, 20000.0f, 6000.0f, 4000.0f, "Hz"));
            t->addChild (makeFloat ("lowcut", "Low Cut", 20.0f, 1000.0f, 120.0f, 200.0f, "Hz"));
            t->addChild (makeFloat ("highcut", "High Cut", 1000.0f, 20000.0f, 12000.0f, 6000.0f, "Hz"));
            l.add (std::move (t));
            auto o = makeGroup ("out", "Output");
            o->addChild (makeFloat ("mix", "Dry / Wet", 0.0f, 100.0f, 30.0f, 0.0f, "%"));
            o->addChild (makeFloat ("output", "Output", -24.0f, 12.0f, 0.0f, 0.0f, "dB", 0.1f));
            l.add (std::move (o));
            return l;
        }

        Delay() : BalProcessor ("BAL Delay", createLayout())
        {
            pTime = raw ("time"); pFb = raw ("feedback"); pPing = raw ("pingpong"); pDamp = raw ("damp");
            pLow = raw ("lowcut"); pHigh = raw ("highcut"); pMix = raw ("mix"); pOut = raw ("output");
        }

        double getTailLengthSeconds() const override { return 2.0 + v (pTime) * 0.001 * 8.0; }

        /** PANIC : mémoires vidées, la queue s'arrête net. */
        void reset() override { if (sampleRate > 0.0) prepare (sampleRate, blockSize); }

        void prepare (double sr, int) override
        {
            // 2 s de mémoire (temps max 2000 ms) : puissance de 2 au-dessus
            const int size = juce::nextPowerOfTwo ((int) (2.05 * sr) + 8);
            for (auto& b : buf) b.assign ((size_t) size, 0.0f);
            mask = size - 1;
            pos = 0;
            for (auto& f : lowF) f.reset();
            for (auto& f : highF) f.reset();
            for (auto& d : dampState) d = 0.0f;
            lastLow = lastHigh = -1.0f;
            curMix = v (pMix) * 0.01f;
            curOut = dbToGain (v (pOut));
            curTime = v (pTime) * 0.001f * (float) sr;
        }

        void process (juce::AudioBuffer<float>& buf2, int nCh, int n) override
        {
            if (buf[0].empty()) return;
            const double sr = sampleRate;
            const float fsr = (float) sr;
            const float targetTime = juce::jlimit (1.0f, (float) mask - 4.0f, v (pTime) * 0.001f * fsr);
            const float fb = juce::jmin (0.95f, v (pFb) * 0.01f);
            const float ping = v (pPing) * 0.01f;
            const float dampA = 1.0f - std::exp (-2.0f * juce::MathConstants<float>::pi * juce::jmin (v (pDamp), 0.45f * fsr) / fsr);
            const float targetMix = v (pMix) * 0.01f, targetOut = dbToGain (v (pOut));

            if (v (pLow) != lastLow)
            {
                lastLow = v (pLow);
                const auto c = dsp::makeCoeffs (dsp::FilterType::lowCut, sr, lastLow, 0.707, 0);
                for (auto& f : lowF) f.c = c;
            }
            if (v (pHigh) != lastHigh)
            {
                lastHigh = v (pHigh);
                const auto c = dsp::makeCoeffs (dsp::FilterType::highCut, sr, juce::jmin ((double) lastHigh, sr * 0.45), 0.707, 0);
                for (auto& f : highF) f.c = c;
            }

            float* L = buf2.getWritePointer (0);
            float* R = nCh > 1 ? buf2.getWritePointer (1) : nullptr;
            const float mixStep = (targetMix - curMix) / (float) juce::jmax (1, n);
            const float outStep = (targetOut - curOut) / (float) juce::jmax (1, n);
            const float timeStep = (targetTime - curTime) / (float) juce::jmax (1, n);

            for (int s = 0; s < n; ++s)
            {
                curTime += timeStep;
                const float xl = L[s], xr = R != nullptr ? R[s] : xl;
                // lecture à la position fractionnaire (interpolation linéaire)
                const float rp = (float) pos - curTime;
                const int i0 = (int) std::floor (rp);
                const float fr = rp - (float) i0;
                const int a0 = i0 & mask, a1 = (i0 + 1) & mask;
                float dl = buf[0][(size_t) a0] + fr * (buf[0][(size_t) a1] - buf[0][(size_t) a0]);
                float dr = buf[1][(size_t) a0] + fr * (buf[1][(size_t) a1] - buf[1][(size_t) a0]);

                // amortissement des aigus dans la boucle (une pôle par canal)
                dampState[0] += dampA * (dl - dampState[0]);
                dampState[1] += dampA * (dr - dampState[1]);
                const float fl = dampState[0] * fb, fr2 = dampState[1] * fb;

                // ping-pong : la répétition gauche alimente la droite, et inversement
                const float inL = (1.0f - ping) * (xl + fl) + ping * (xl + fr2);
                const float inR = (1.0f - ping) * (xr + fr2) + ping * (xr + fl);
                buf[0][(size_t) pos] = inL;
                buf[1][(size_t) pos] = inR;
                pos = (pos + 1) & mask;

                float wl = lowF[0].process (highF[0].process (dl));
                float wr = lowF[1].process (highF[1].process (dr));

                curMix += mixStep; curOut += outStep;
                const float dryG = juce::jmin (1.0f, 2.0f * (1.0f - curMix));
                const float wetG = juce::jmin (1.0f, 2.0f * curMix);
                if (R != nullptr)
                {
                    L[s] = (xl * dryG + wl * wetG) * curOut;
                    R[s] = (xr * dryG + wr * wetG) * curOut;
                }
                else
                    L[s] = (xl * dryG + 0.5f * (wl + wr) * wetG) * curOut;
            }
            curMix = targetMix; curOut = targetOut; curTime = targetTime;
            for (auto& d : dampState) if (! std::isfinite (d)) d = 0.0f;
        }

    private:
        std::atomic<float> *pTime, *pFb, *pPing, *pDamp, *pLow, *pHigh, *pMix, *pOut;
        std::array<std::vector<float>, 2> buf;
        int mask = 0, pos = 0;
        std::array<float, 2> dampState { 0.0f, 0.0f };
        std::array<dsp::Biquad, 2> lowF, highF;
        float lastLow = -1, lastHigh = -1, curMix = 0.3f, curOut = 1.0f, curTime = 0.0f;
    };
}
