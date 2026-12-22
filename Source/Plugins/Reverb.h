#pragma once

#include "BalProcessor.h"

namespace bal
{
    /** BAL Reverb — réverbe algorithmique à réseau de retards bouclés (FDN 8 lignes, matrice de
        Householder), diffusion d'entrée par passe-tout, premières réflexions, amortissement des aigus
        dans la boucle et modulation lente des lignes (comme les grandes réverbes de studio).
        Latence nulle. Presets inspirés des classiques : Hall, Plate, Room, Gated, Vocal, Drum. */
    class Reverb : public BalProcessor, private juce::Timer
    {
    public:
        enum Preset { hall = 0, plate, room, gated, vocal, drum, numPresets };

        static juce::StringArray presetNames()
        {
            return { "Hall", "Plate", "Room", "Gated Reverb", "Vocal Reverb", "Drum Reverb" };
        }

        struct PresetValues
        {
            float predelay, size, decay, damping, lowcut, highcut, diffusion, early, mod, width, gate, mix;
        };

        /** Valeurs des presets, à l'oreille des classiques :
            Hall : grande salle type 480L (pré-délai ~20 ms, 2,6 s, aigus amortis, peu de réflexions).
            Plate : plaque type EMT 140 (aucune réflexion, très dense et brillante, ~1,9 s).
            Room : pièce courte, réflexions marquées.
            Gated : réverbe dense coupée net (années 80, type RMX16 « Nonlin »), ~320 ms.
            Vocal : plaque/salle douce, pré-délai 70 ms pour garder l'intelligibilité, grave coupé.
            Drum : ambiance courte et brillante, grave coupé pour ne pas baver. */
        static PresetValues presetValues (int p)
        {
            switch (p)
            {
                case plate: return { 4.0f,  55.0f, 1.9f,  9000.0f, 120.0f, 15000.0f, 90.0f,  0.0f, 25.0f, 100.0f,   0.0f, 25.0f };
                case room:  return { 6.0f,  35.0f, 0.75f, 7000.0f, 100.0f, 12000.0f, 60.0f, 60.0f, 15.0f,  90.0f,   0.0f, 22.0f };
                case gated: return { 0.0f,  45.0f, 3.5f,  8000.0f, 150.0f, 12000.0f, 85.0f, 40.0f, 10.0f, 100.0f, 320.0f, 30.0f };
                case vocal: return { 70.0f, 65.0f, 1.5f,  7500.0f, 220.0f, 11000.0f, 85.0f, 10.0f, 35.0f, 100.0f,   0.0f, 20.0f };
                case drum:  return { 8.0f,  40.0f, 1.1f,  9500.0f, 150.0f, 14000.0f, 80.0f, 45.0f, 10.0f, 100.0f,   0.0f, 25.0f };
                case hall:
                default:    return { 22.0f, 100.0f, 2.6f, 6500.0f,  80.0f, 12000.0f, 75.0f, 35.0f, 30.0f, 100.0f,   0.0f, 25.0f };
            }
        }

        static APVTS::ParameterLayout createLayout()
        {
            const auto d = presetValues (hall);
            APVTS::ParameterLayout l;
            auto g = makeGroup ("space", "Space");
            g->addChild (makeChoice ("preset", "Preset", presetNames(), hall));
            g->addChild (makeFloat ("predelay", "Pre-Delay", 0.0f, 250.0f, d.predelay, 40.0f, "ms", 0.1f));
            g->addChild (makeFloat ("size", "Size", 10.0f, 200.0f, d.size, 70.0f, "%"));
            g->addChild (makeFloat ("decay", "Decay", 0.1f, 12.0f, d.decay, 2.0f, "s", 0.01f));
            g->addChild (makeFloat ("early", "Early Reflections", 0.0f, 100.0f, d.early, 0.0f, "%"));
            g->addChild (makeFloat ("diffusion", "Diffusion", 0.0f, 100.0f, d.diffusion, 0.0f, "%"));
            l.add (std::move (g));
            auto t = makeGroup ("tone", "Tone");
            t->addChild (makeFloat ("damping", "HF Damping", 1000.0f, 20000.0f, d.damping, 6000.0f, "Hz"));
            t->addChild (makeFloat ("lowcut", "Low Cut", 20.0f, 1000.0f, d.lowcut, 150.0f, "Hz"));
            t->addChild (makeFloat ("highcut", "High Cut", 1000.0f, 20000.0f, d.highcut, 8000.0f, "Hz"));
            t->addChild (makeFloat ("mod", "Modulation", 0.0f, 100.0f, d.mod, 0.0f, "%"));
            t->addChild (makeFloat ("gate", "Gate", 0.0f, 1000.0f, d.gate, 300.0f, "ms", 1.0f));
            l.add (std::move (t));
            auto o = makeGroup ("out", "Output");
            o->addChild (makeFloat ("width", "Width", 0.0f, 150.0f, d.width, 0.0f, "%"));
            o->addChild (makeFloat ("mix", "Dry / Wet", 0.0f, 100.0f, d.mix, 0.0f, "%"));
            o->addChild (makeFloat ("output", "Output", -24.0f, 12.0f, 0.0f, 0.0f, "dB", 0.1f));
            l.add (std::move (o));
            return l;
        }

        Reverb() : BalProcessor ("BAL Reverb", createLayout())
        {
            pPreset = raw ("preset"); pPre = raw ("predelay"); pSize = raw ("size"); pDecay = raw ("decay");
            pEarly = raw ("early"); pDiff = raw ("diffusion"); pDamp = raw ("damping"); pLow = raw ("lowcut");
            pHigh = raw ("highcut"); pMod = raw ("mod"); pGate = raw ("gate"); pWidth = raw ("width");
            pMix = raw ("mix"); pOut = raw ("output");
            lastPreset = vi (pPreset);
            startTimerHz (10);
        }

        ~Reverb() override { stopTimer(); }

        double getTailLengthSeconds() const override
        {
            return (double) v (pDecay) + (double) v (pPre) * 0.001 + 0.2;
        }

        /** Applique les réglages d'un preset (thread message). */
        void applyPreset (int p)
        {
            const auto x = presetValues (p);
            setParamFromUi ("predelay", x.predelay); setParamFromUi ("size", x.size);
            setParamFromUi ("decay", x.decay);       setParamFromUi ("damping", x.damping);
            setParamFromUi ("lowcut", x.lowcut);     setParamFromUi ("highcut", x.highcut);
            setParamFromUi ("diffusion", x.diffusion); setParamFromUi ("early", x.early);
            setParamFromUi ("mod", x.mod);           setParamFromUi ("width", x.width);
            setParamFromUi ("gate", x.gate);         setParamFromUi ("mix", x.mix);
            lastPreset = p;
        }

        void setStateInformation (const void* data, int size) override
        {
            BalProcessor::setStateInformation (data, size);
            lastPreset = vi (pPreset);   // un réglage sauvegardé n'est pas écrasé par son preset
        }

        /** PANIC : mémoires vidées, la queue s'arrête net. */
        void reset() override { if (sampleRate > 0.0) prepare (sampleRate, blockSize); }

        void prepare (double sr, int) override
        {
            const auto pow2 = [] (double samples) { return juce::nextPowerOfTwo ((int) std::ceil (samples) + 4); };
            inBuf.assign (2, std::vector<float> ((size_t) pow2 (0.42 * sr), 0.0f));
            inMask = (int) inBuf[0].size() - 1;
            inPos = 0;
            for (auto& line : lines)
                line.init (pow2 (maxLineMs * 0.001 * sr * 1.1));
            for (int c = 0; c < 2; ++c)
                for (int k = 0; k < numAp; ++k)
                    ap[c][k].init (pow2 (apMs[k] * 0.001 * 2.0 * sr * 1.2));
            for (int i = 0; i < numLines; ++i)
            {
                const double w = 2.0 * dsp::pi * (0.31 + 0.137 * i) / sr;
                rotC[i] = (float) std::cos (w); rotS[i] = (float) std::sin (w);
                lfoX[i] = (float) std::cos (i * 0.785); lfoY[i] = (float) std::sin (i * 0.785);
                lp[i] = 0.0f;
                curLen[i] = (float) (lineMs[i] * 0.001 * sr) * v (pSize) * 0.01f;
            }
            for (auto& f : lowF) f.reset();
            for (auto& f : highF) f.reset();
            lastLow = lastHigh = -1.0f;
            curMix = v (pMix) * 0.01f;
            curOut = dbToGain (v (pOut));
            gateHold = 0; gateGain = 1.0f;
        }

        void process (juce::AudioBuffer<float>& buf, int nCh, int n) override
        {
            if (inBuf.empty()) return;
            const double sr = sampleRate;
            const float fsr = (float) sr;

            // --- paramètres (une fois par bloc)
            const float size = v (pSize) * 0.01f;
            const float decay = juce::jmax (0.05f, v (pDecay));
            const float preS = v (pPre) * 0.001f * fsr;
            const float early = v (pEarly) * 0.01f;
            const float diff = 0.25f + 0.5f * v (pDiff) * 0.01f;       // coef. des passe-tout
            const float dampA = 1.0f - std::exp (-2.0f * juce::MathConstants<float>::pi * juce::jmin (v (pDamp), 0.45f * fsr) / fsr);
            const float modDepth = v (pMod) * 0.01f * 0.0009f * fsr;
            const float width = v (pWidth) * 0.01f;
            const float gateMs = v (pGate);
            const int gateSamples = (int) (gateMs * 0.001f * fsr);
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

            float gFb[numLines];
            float targetLen[numLines];
            for (int i = 0; i < numLines; ++i)
            {
                targetLen[i] = juce::jlimit (8.0f, (float) lines[(size_t) i].mask - modDepth - 4.0f, (float) (lineMs[i] * 0.001 * sr) * size);
                gFb[i] = std::pow (10.0f, -3.0f * targetLen[i] / (decay * 1.15f * fsr));   // 1,15 : compense l'amortissement dans la boucle (mesuré)
            }
            float apLen[numAp];
            for (int k = 0; k < numAp; ++k)
                apLen[k] = juce::jlimit (1.0f, (float) ap[0][k].mask - 2.0f, (float) (apMs[k] * 0.001 * sr) * juce::jmax (0.5f, size));

            // réflexions : instants relatifs à la taille, gains décroissants
            const float erScale = juce::jmax (0.35f, size) * 0.001f * fsr;

            float* L = buf.getWritePointer (0);
            float* R = nCh > 1 ? buf.getWritePointer (1) : nullptr;
            const float mixStep = (targetMix - curMix) / (float) juce::jmax (1, n);
            const float outStep = (targetOut - curOut) / (float) juce::jmax (1, n);
            const float lenCoef = 0.0015f;   // glissement doux des longueurs quand on change la taille

            for (int s = 0; s < n; ++s)
            {
                const float xl = L[s];
                const float xr = R != nullptr ? R[s] : xl;

                inBuf[0][(size_t) inPos] = xl;
                inBuf[1][(size_t) inPos] = xr;

                // pré-délai + premières réflexions
                const float dl = readIn (0, preS), dr = readIn (1, preS);
                float erL = 0.0f, erR = 0.0f;
                if (early > 0.0f)
                {
                    for (int k = 0; k < numEr; ++k)
                    {
                        erL += erGain[k] * readIn (k & 1, preS + erMsL[k] * erScale);
                        erR += erGain[k] * readIn ((k + 1) & 1, preS + erMsR[k] * erScale);
                    }
                    erL *= early * 0.5f; erR *= early * 0.5f;
                }
                inPos = (inPos + 1) & inMask;

                // porte (gated reverb) : ouverte par l'attaque du signal (retardé comme la réverbe)
                if (gateSamples > 0)
                {
                    if (std::abs (dl) + std::abs (dr) > gateThreshold) gateHold = gateSamples;
                    if (gateHold > 0) { --gateHold; gateGain += (1.0f - gateGain) * 0.05f; }
                    else              gateGain *= gateRelease;
                }
                else gateGain = 1.0f;

                // diffusion d'entrée
                float a = dl + erL * 0.5f, b = dr + erR * 0.5f;
                for (int k = 0; k < numAp; ++k)
                {
                    a = ap[0][k].process (a, apLen[k], diff);
                    b = ap[1][k].process (b, apLen[k] * 1.07f, diff);
                }

                // réseau de retards bouclés
                float o[numLines], f[numLines], sum = 0.0f;
                for (int i = 0; i < numLines; ++i)
                {
                    // LFO par rotation (sans sinus par échantillon)
                    const float nx = lfoX[i] * rotC[i] - lfoY[i] * rotS[i];
                    lfoY[i] = lfoX[i] * rotS[i] + lfoY[i] * rotC[i];
                    lfoX[i] = nx;
                    curLen[i] += (targetLen[i] - curLen[i]) * lenCoef;
                    o[i] = lines[(size_t) i].read (curLen[i] + modDepth * (1.0f + lfoY[i]));
                    lp[i] += dampA * (o[i] - lp[i]);
                    f[i] = lp[i] * gFb[i];
                    sum += f[i];
                }
                sum *= 2.0f / (float) numLines;
                for (int i = 0; i < numLines; ++i)
                    lines[(size_t) i].write (f[i] - sum + ((i & 1) ? b : a) * 0.5f);

                float wl = 0.0f, wr = 0.0f;
                for (int i = 0; i < numLines; ++i) { wl += o[i] * outSignL[i]; wr += o[i] * outSignR[i]; }
                wl = wl * 0.7f + erL;
                wr = wr * 0.7f + erR;

                wl = highF[0].process (lowF[0].process (wl)) * gateGain;
                wr = highF[1].process (lowF[1].process (wr)) * gateGain;

                const float m = 0.5f * (wl + wr), sd = 0.5f * (wl - wr) * width;
                wl = m + sd; wr = m - sd;

                // mélange : le direct reste plein jusqu'à 50 %, l'effet monte jusqu'à 50 %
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
            curMix = targetMix; curOut = targetOut;
            for (int i = 0; i < numLines; ++i)   // garde les LFO sur le cercle unité
            {
                const float r = 1.5f - 0.5f * (lfoX[i] * lfoX[i] + lfoY[i] * lfoY[i]);
                lfoX[i] *= r; lfoY[i] *= r;
            }
            for (int i = 0; i < numLines; ++i)
                if (! std::isfinite (lp[i])) lp[i] = 0.0f;   // sécurité
        }

    private:
        void timerCallback() override
        {
            const int p = vi (pPreset);
            if (p != lastPreset) applyPreset (p);
        }

        float readIn (int c, float delay) const noexcept
        {
            const float pos = (float) inPos - delay;
            const int i0 = (int) std::floor (pos);
            const float fr = pos - (float) i0;
            const auto& b = inBuf[(size_t) c];
            const float s0 = b[(size_t) (i0 & inMask)], s1 = b[(size_t) ((i0 + 1) & inMask)];
            return s0 + fr * (s1 - s0);
        }

        struct Line
        {
            std::vector<float> buf;
            int mask = 0, pos = 0;
            void init (int size) { buf.assign ((size_t) size, 0.0f); mask = size - 1; pos = 0; }
            float read (float delay) const noexcept
            {
                const float p = (float) pos - delay;
                const int i0 = (int) std::floor (p);
                const float fr = p - (float) i0;
                const float s0 = buf[(size_t) (i0 & mask)], s1 = buf[(size_t) ((i0 + 1) & mask)];
                return s0 + fr * (s1 - s0);
            }
            void write (float x) noexcept { buf[(size_t) pos] = x; pos = (pos + 1) & mask; }
        };

        struct Allpass
        {
            Line d;
            int mask = 0;
            void init (int size) { d.init (size); mask = size - 1; }
            float process (float x, float len, float g) noexcept
            {
                const float y = d.read (len);
                const float w = x + g * y;
                d.write (w);
                return y - g * w;
            }
        };

        static constexpr int numLines = 8, numAp = 4, numEr = 8;
        static constexpr double maxLineMs = 74.0 * 2.0;   // taille 200 %
        static constexpr double lineMs[numLines] { 29.7, 37.1, 41.1, 43.7, 53.1, 59.3, 67.9, 73.1 };
        static constexpr double apMs[numAp] { 4.7, 3.6, 12.7, 9.3 };
        static constexpr float erMsL[numEr] { 7.1f, 11.3f, 17.9f, 23.3f, 29.1f, 37.7f, 43.1f, 51.7f };
        static constexpr float erMsR[numEr] { 8.3f, 13.1f, 16.1f, 25.9f, 31.3f, 35.9f, 47.3f, 55.1f };
        static constexpr float erGain[numEr] { 0.84f, -0.71f, 0.62f, -0.55f, 0.47f, -0.40f, 0.33f, -0.28f };
        static constexpr float outSignL[numLines] { 1, 1, -1, -1, 1, -1, 1, -1 };
        static constexpr float outSignR[numLines] { 1, -1, 1, -1, -1, 1, 1, -1 };
        static constexpr float gateThreshold = 0.03f;     // ≈ -30 dBFS
        static constexpr float gateRelease = 0.9965f;     // ≈ 6 ms à 48 kHz

        std::atomic<float> *pPreset, *pPre, *pSize, *pDecay, *pEarly, *pDiff, *pDamp, *pLow, *pHigh,
                           *pMod, *pGate, *pWidth, *pMix, *pOut;
        int lastPreset = 0;

        std::vector<std::vector<float>> inBuf;
        int inMask = 0, inPos = 0;
        std::array<Line, numLines> lines;
        Allpass ap[2][numAp];
        float lp[numLines] {}, curLen[numLines] {}, lfoX[numLines] {}, lfoY[numLines] {}, rotC[numLines] {}, rotS[numLines] {};
        std::array<dsp::Biquad, 2> lowF, highF;
        float lastLow = -1, lastHigh = -1, curMix = 0.25f, curOut = 1.0f, gateGain = 1.0f;
        int gateHold = 0;
    };
}
