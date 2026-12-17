#pragma once

#include "BalProcessor.h"

namespace bal
{
    /** BAL DeFeed — réducteur de larsen / résonances, 100 Hz à 16 kHz (algorithme original).

        Deux moteurs complémentaires (mode « Hybride » par défaut) :
          - NOTCHES (graves / médiums, sous la fréquence de bascule) : un détecteur haute résolution
            (FFT 4096 pts ≈ 11,7 Hz par case, analyse en parallèle du signal, donc SANS latence)
            repère les sinusoïdes entretenues ; jusqu'à 24 filtres coupe-bande étroits se placent exactement
            sur leur fréquence (fréquence instantanée par vocodeur de phase). Deux étages :
              * provisoire : un pic qui monte à pente constante (croissance exponentielle = larsen naissant)
                reçoit tout de suite un filtre léger, relâché dès que la montée cesse ;
              * verrouillé : fréquence figée ~200 ms, sans harmoniques (une note jouée en a, un larsen non)
                = larsen confirmé : le filtre reste en place pendant « Maintien » (défaut 30 s, 300 = toujours)
                et se creuse par pas de 3 dB tant que le larsen insiste, jusqu'à « Max Reduction ».
            Aucune latence ajoutée, très peu de coloration hors des larsens (banc d'essai : Tests/DeFeedBench.h).
          - SPECTRAL (aigus, au-dessus de la bascule) : traitement STFT décrit ci-dessous.
        Mode « Notches » : uniquement les filtres, latence nulle sur toute la bande.

        STFT courte (128 pts @ 48 kHz, hop 1/4, latence ≈ 2,7 ms déclarée à l'hôte).
        Pour chaque case fréquentielle, on mesure :
          - la stabilité de phase : un larsen est une sinusoïde entretenue dont l'avance de phase
            inter-trame est constante (dérivée seconde de la phase ≈ 0), contrairement à la voix ;
          - l'émergence par rapport à l'enveloppe spectrale locale ;
          - la persistance dans le temps (constantes Réaction / Récupération).
        Le gain de chaque case est réduit proportionnellement au score, avec débordement sur les cases
        voisines (lobe de la fenêtre). Le mode Listen fait entendre uniquement ce qui est retiré. */
    class DeFeed : public BalProcessor
    {
    public:
        static constexpr int maxN = 1024;

        static APVTS::ParameterLayout createLayout()
        {
            APVTS::ParameterLayout l;
            auto g = makeGroup ("main", "DeFeed");
            g->addChild (makeFloat ("amount", "Amount", 0.0f, 100.0f, 70.0f, 0.0f, "%"));
            g->addChild (makeFloat ("sens", "Sensitivity", 0.0f, 100.0f, 70.0f, 0.0f, "%"));
            g->addChild (makeFloat ("maxred", "Max Reduction", 3.0f, 40.0f, 30.0f, 0.0f, "dB", 0.5f));
            g->addChild (makeFloat ("react", "Reaction", 5.0f, 500.0f, 12.0f, 60.0f, "ms"));
            g->addChild (makeFloat ("recovery", "Recovery", 50.0f, 3000.0f, 600.0f, 500.0f, "ms"));
            g->addChild (makeFloat ("hold", "Hold", 0.0f, 300.0f, 30.0f, 20.0f, "s"));
            l.add (std::move (g));
            auto f = makeGroup ("focus", "Focus");
            f->addChild (makeFloat ("lo", "Low Limit", 60.0f, 5000.0f, 100.0f, 500.0f, "Hz"));
            f->addChild (makeFloat ("hi", "High Limit", 1000.0f, 20000.0f, 16000.0f, 6000.0f, "Hz"));
            f->addChild (makeBool  ("listen", "Listen Removed", false));
            f->addChild (makeChoice ("mode", "Mode", { "Hybride", "Notches (0 latence)", "Spectral" }, 0));
            f->addChild (makeFloat ("xover", "Crossover", 500.0f, 6000.0f, 2000.0f, 2000.0f, "Hz"));
            l.add (std::move (f));
            return l;
        }

        DeFeed() : BalProcessor ("BAL DeFeed", createLayout())
        {
            pAmount = raw ("amount"); pSens = raw ("sens"); pMax = raw ("maxred"); pReact = raw ("react");
            pRec = raw ("recovery"); pLo = raw ("lo"); pHi = raw ("hi"); pListen = raw ("listen");
            pMode = raw ("mode"); pXover = raw ("xover"); pHold = raw ("hold");
            for (auto& r : reductionView) r.store (0.0f);
        }

        static int fftSizeFor (double sr)
        {
            if (sr > 140000.0) return 512;
            if (sr > 70000.0)  return 256;
            return 128;
        }

        void prepare (double sr, int) override
        {
            N = fftSizeFor (sr);
            hop = N / 4;
            order = juce::roundToInt (std::log2 ((double) N));
            fft = std::make_unique<juce::dsp::FFT> (order);
            window.assign ((size_t) N, 0.0f);
            for (int i = 0; i < N; ++i)
                window[(size_t) i] = std::sqrt (0.5f - 0.5f * std::cos (2.0f * juce::MathConstants<float>::pi * (float) i / (float) N));
            for (auto& ch : chans)
            {
                ch.inFrame.assign ((size_t) N, 0.0f);
                ch.outAcc.assign ((size_t) N, 0.0f);
                ch.spec.assign ((size_t) N * 2, 0.0f);
                ch.prevPhase.assign ((size_t) N / 2 + 1, 0.0f);
                ch.prevDphi.assign ((size_t) N / 2 + 1, 0.0f);
                ch.stab.assign ((size_t) N / 2 + 1, 0.0f);
                ch.magDb.assign ((size_t) N / 2 + 1, -120.0f);
            }
            pers.assign ((size_t) N / 2 + 1, 0.0f);
            gains.assign ((size_t) N / 2 + 1, 1.0f);
            red.assign ((size_t) N / 2 + 1, 0.0f);
            pos = 0;
            // détecteur haute résolution (chemin d'analyse uniquement)
            detN = sr > 70000.0 ? 8192 : 4096;
            detHop = detN / 16;          // analyse toutes les ~5 ms : réaction de 12 ms réellement tenue
            detFft = std::make_unique<juce::dsp::FFT> (juce::roundToInt (std::log2 ((double) detN)));
            detWin.assign ((size_t) detN, 0.0f);
            for (int i = 0; i < detN; ++i) detWin[(size_t) i] = 0.5f - 0.5f * std::cos (2.0f * juce::MathConstants<float>::pi * (float) i / (float) detN);
            detRing.assign ((size_t) detN, 0.0f);
            detSpec.assign ((size_t) detN * 2, 0.0f);
            detPrevPhase.assign ((size_t) detN / 2 + 1, 0.0f);
            detPrevDphi.assign ((size_t) detN / 2 + 1, 0.0f);
            detStab.assign ((size_t) detN / 2 + 1, 0.0f);
            detMag.assign ((size_t) detN / 2 + 1, -120.0f);
            detPers.assign ((size_t) detN / 2 + 1, 0.0f);
            detPersLong.assign ((size_t) detN / 2 + 1, 0.0f);
            detIfHist.assign ((size_t) (detN / 2 + 1) * ifHistLen, 0.0f);
            detMagHist.assign ((size_t) (detN / 2 + 1) * ifHistLen, -120.0f);
            risingUntil.assign ((size_t) detN / 2 + 1, 0);
            ifHistPos = 0;
            detPos = 0; detCount = 0;
            for (auto& nt : notches) nt = Notch();
            lastMode = -1;
            updateLatency();
        }

        void updateLatency()
        {
            const int m = vi (pMode);
            if (m != lastMode) { lastMode = m; setLatencySamples (m == 1 ? 0 : N); }
        }

        void process (juce::AudioBuffer<float>& buf, int nCh, int n) override
        {
            if (fft == nullptr) return;
            updateLatency();
            const int mode = lastMode;

            // 1) détecteur haute résolution (analyse du signal d'entrée, en parallèle)
            if (mode != 2)
                for (int i = 0; i < n; ++i)
                {
                    float x = buf.getSample (0, i);
                    if (nCh > 1) x = 0.5f * (x + buf.getSample (1, i));
                    detRing[(size_t) detPos] = x;
                    if (++detPos == detN) detPos = 0;
                    if (++detCount == detHop) { detCount = 0; detectFrame (mode); }
                }

            // 2) filtres coupe-bande (aucune latence) : coefficients mis à jour par paquets de 32 éch.
            if (mode != 2)
            {
                const double blockRate = sampleRate / 32.0;
                const float aAtt = (float) (1.0 - std::exp (-1.0 / (juce::jmax (5.0f, v (pReact)) * 0.001 * blockRate)));
                const float aRel = (float) (1.0 - std::exp (-1.0 / (juce::jmax (20.0f, v (pRec)) * 0.001 * blockRate)));
                const bool listen = vb (pListen);
                for (int start = 0; start < n; start += 32)
                {
                    const int len = juce::jmin (32, n - start);
                    for (auto& nt : notches)
                    {
                        if (! nt.active) continue;
                        nt.gainDb += (nt.targetDb < nt.gainDb ? aAtt : aRel) * (nt.targetDb - nt.gainDb);
                        if (nt.targetDb == 0.0f && nt.gainDb > -0.05f) { nt.active = false; nt.gainDb = 0.0f; continue; }
                        if (std::abs (nt.gainDb - nt.coefDb) > 0.05f || nt.coefFreq != nt.freq)
                        {
                            nt.c = dsp::makeCoeffs (dsp::FilterType::bell, sampleRate, nt.freq, nt.q, nt.gainDb);
                            nt.coefDb = nt.gainDb; nt.coefFreq = nt.freq;
                            for (auto& b : nt.bq) b.c = nt.c;
                        }
                    }
                    for (int c = 0; c < nCh; ++c)
                    {
                        float* d = buf.getWritePointer (c, start);
                        float dryCopy[32];
                        if (listen) std::memcpy (dryCopy, d, sizeof (float) * (size_t) len);
                        for (auto& nt : notches)
                            if (nt.active) nt.bq[(size_t) c].processBlock (d, len);
                        if (listen) for (int i = 0; i < len; ++i) d[i] = dryCopy[i] - d[i];   // ce qui est retiré
                    }
                }
                if (mode == 1) return;   // notches seuls : aucune latence
            }

            for (int i = 0; i < n; ++i)
            {
                for (int c = 0; c < nCh; ++c)
                {
                    auto& ch = chans[(size_t) c];
                    auto* d = buf.getWritePointer (c);
                    ch.inFrame[(size_t) (N - hop + pos)] = d[i];
                    d[i] = ch.outAcc[(size_t) pos];
                }
                if (++pos == hop)
                {
                    pos = 0;
                    processFrame (nCh);
                }
            }
        }

        int getDisplayHeight() const override { return 160; }

        void paintDisplay (juce::Graphics& g, juce::Rectangle<float> r) override
        {
            draw::grid (g, r, 40.0f);
            const int bins = viewBins.load();
            if (bins < 4) return;
            juce::Path p;
            p.startNewSubPath (r.getX(), r.getY());
            const double sr = sampleRate;
            for (int k = 1; k < bins; ++k)
            {
                const double f = k * sr / (2.0 * (bins - 1));
                if (f < 20.0 || f > 20000.0) continue;
                const float x = draw::freqToX (f, r);
                const float y = r.getY() + reductionView[(size_t) k].load (std::memory_order_relaxed) / 40.0f * r.getHeight();
                p.lineTo (x, y);
            }
            p.lineTo (r.getRight(), r.getY());
            p.closeSubPath();
            g.setColour (juce::Colour (0xffef5350).withAlpha (0.5f));
            g.fillPath (p);
            // filtres coupe-bande actifs
            for (auto& nt : notchView)
            {
                const float f = nt.freq.load (std::memory_order_relaxed), db = nt.db.load (std::memory_order_relaxed);
                if (f <= 0.0f || db > -0.3f) continue;
                const float x = draw::freqToX (f, r);
                const float y = r.getY() + juce::jlimit (0.0f, 1.0f, -db / 40.0f) * r.getHeight();
                g.setColour (juce::Colour (0xffb45cff).withAlpha (0.35f));
                g.fillRect (x - 1.5f, r.getY(), 3.0f, y - r.getY());
                g.setColour (juce::Colour (0xffd9a8ff));
                g.fillEllipse (x - 4.0f, y - 4.0f, 8.0f, 8.0f);
                g.setFont (9.5f);
                g.drawText (f >= 1000.0f ? juce::String (f / 1000.0f, 2) + "k" : juce::String (juce::roundToInt (f)),
                            juce::Rectangle<float> (x - 24.0f, y + 4.0f, 48.0f, 12.0f), juce::Justification::centred);
            }
            if (lastMode != 2)
            {
                const float xo = draw::freqToX (lastMode == 0 ? v (pXover) : 20000.0, r);
                g.setColour (juce::Colours::white.withAlpha (0.15f));
                g.drawVerticalLine ((int) xo, r.getY(), r.getBottom());
            }
            g.setColour (juce::Colours::white.withAlpha (0.6f));
            g.setFont (11.0f);
            g.drawText ((lastMode == 1 ? BAL_TR ("Notches  |  latence 0 ms") : lastMode == 0 ? BAL_TR ("Notches + spectral  |  latence ") + juce::String (N * 1000.0 / sampleRate, 1) + " ms"
                                                                         : BAL_TR ("Spectral  |  latence ") + juce::String (N * 1000.0 / sampleRate, 1) + " ms"),
                        r.reduced (6).removeFromTop (14), juce::Justification::topRight);
        }

        std::array<std::atomic<float>, maxN / 2 + 1> reductionView;
        std::atomic<int> viewBins { 0 };
        int getDisplayHeightOverride() const { return 160; }

        static constexpr int maxNotches = 24;
        struct NotchView { std::atomic<float> freq { 0.0f }, db { 0.0f }; };
        std::array<NotchView, maxNotches> notchView;

    private:
        struct Notch
        {
            bool active = false;
            float freq = 1000.0f, q = 18.0f, gainDb = 0.0f, targetDb = 0.0f, coefDb = 1.0f, coefFreq = 0.0f;
            float fixedDb = 0.0f;          // profondeur verrouillée (le larsen revient sinon dès qu'on relâche)
            int lastSeen = 0, holdUntil = 0, lastDeepen = 0;
            bool latched = false;          // larsen confirmé (fréquence figée ~200 ms) : filtre maintenu
            float transientDb = 0.0f;      // filtre provisoire (montée suspecte), relâché aussitôt
            dsp::BiquadCoeffs c;
            std::array<dsp::Biquad, 2> bq;
        };

        /** Analyse haute résolution : repère les sinusoïdes entretenues et pilote les coupe-bandes. */
        void detectFrame (int mode)
        {
            ++frameCounter;
            const int K = detN / 2;
            const double binHz = sampleRate / detN;
            const float amount = v (pAmount) * 0.01f, sens = v (pSens) * 0.01f, maxRed = v (pMax);
            const float hiHz = mode == 0 ? juce::jmin (v (pHi), v (pXover)) : v (pHi);
            const int kLo = juce::jmax (2, (int) (v (pLo) / binHz)), kHi = juce::jmin (K - 3, (int) (hiHz / binHz) + 1);
            const float stabThresh = 0.90f - 0.25f * sens;
            const float promThresh = 20.0f - 12.0f * sens;
            const float levelFloor = -70.0f + 15.0f * (1.0f - sens);
            const double frameRate = sampleRate / detHop;
            const float aAtt = (float) (1.0 - std::exp (-1.0 / (juce::jmax (5.0f, v (pReact)) * 0.001 * frameRate)));
            const float aRel = (float) (1.0 - std::exp (-1.0 / (juce::jmax (20.0f, v (pRec)) * 0.001 * frameRate)));
            const float norm = 4.0f / (float) detN;
            const float tolHz = 1.0f - 0.4f * sens;      // écart-type toléré de la fréquence (Hz)

            for (int i = 0; i < detN; ++i) detSpec[(size_t) i] = detRing[(size_t) ((detPos + i) % detN)] * detWin[(size_t) i];
            std::fill (detSpec.begin() + detN, detSpec.end(), 0.0f);
            detFft->performRealOnlyForwardTransform (detSpec.data(), true);

            std::vector<float>& mag = detMag;
            for (int k = 1; k < K; ++k)
            {
                const float re = detSpec[(size_t) (2 * k)], im = detSpec[(size_t) (2 * k + 1)];
                const float m = std::sqrt (re * re + im * im);
                const float ph = std::atan2 (im, re);
                const float expected = juce::MathConstants<float>::twoPi * (float) k * (float) detHop / (float) detN;
                const float dphi = princarg (ph - detPrevPhase[(size_t) k] - expected);
                const float ddphi = princarg (dphi - detPrevDphi[(size_t) k]);
                detPrevPhase[(size_t) k] = ph;
                detPrevDphi[(size_t) k] = dphi;
                detStab[(size_t) k] = 0.6f * detStab[(size_t) k] + 0.4f * (1.0f - std::abs (ddphi) / juce::MathConstants<float>::pi);
                mag[(size_t) k] = 20.0f * std::log10 (m * norm + 1.0e-9f);
                // stabilité de la fréquence instantanée sur ~80 ms : un larsen ne bouge pas d'un hertz,
                // une voix (vibrato), un instrument joué ou du bruit, si
                detIfHist[(size_t) k * ifHistLen + (size_t) ifHistPos] = (float) ((k + dphi * detN / (juce::MathConstants<float>::twoPi * detHop)) * binHz);
                detMagHist[(size_t) k * ifHistLen + (size_t) ifHistPos] = mag[(size_t) k];
            }

            // score par case, puis persistance
            for (int k = 1; k < K; ++k)
            {
                float score = 0.0f, scoreLong = 0.0f;
                if (k >= kLo && k <= kHi && mag[(size_t) k] > levelFloor
                    && mag[(size_t) k] >= mag[(size_t) (k - 1)] && mag[(size_t) k] >= mag[(size_t) (k + 1)])
                {
                    double sum = 0; int cnt = 0;
                    const int w = juce::jmax (6, k / 10);    // fenêtre ~ proportionnelle à la fréquence
                    for (int j = k - w; j <= k + w; ++j)
                        if (j >= 1 && j < K && std::abs (j - k) > 2) { sum += mag[(size_t) j]; ++cnt; }
                    const float prom = mag[(size_t) k] - (cnt ? (float) (sum / cnt) : mag[(size_t) k]);
                    const float st = juce::jmax (detStab[(size_t) k], juce::jmax (detStab[(size_t) (k - 1)], detStab[(size_t) (k + 1)]));
                    const float phaseScore = juce::jlimit (0.0f, 1.0f, (st - stabThresh) / juce::jmax (0.02f, 1.0f - stabThresh));
                    // Un larsen naissant MONTE (croissance exponentielle) à fréquence fixe : on le juge sur ~50 ms.
                    // Un son déjà installé est jugé sur ~210 ms : une voix avec vibrato ou un instrument joué
                    // bouge forcément sur cette durée, un larsen non.
                    const float* hst = detIfHist.data() + (size_t) k * ifHistLen;
                    const float* mh = detMagHist.data() + (size_t) k * ifHistLen;
                    auto sdOver = [&] (int count)
                    {
                        float mean = 0.0f;
                        for (int j = 0; j < count; ++j) mean += hst[(ifHistPos - j + ifHistLen) % ifHistLen];
                        mean /= (float) count;
                        float var = 0.0f;
                        for (int j = 0; j < count; ++j) { const float d = hst[(ifHistPos - j + ifHistLen) % ifHistLen] - mean; var += d * d; }
                        return std::sqrt (var / (float) count);
                    };
                    // Signature d'un larsen : il MONTE à pente constante (croissance exponentielle = droite en dB),
                    // longtemps. Une note jouée « monte » aussi pendant que la fenêtre d'analyse se remplit, mais en
                    // ralentissant (rapide puis plat) : on compare la pente des deux moitiés des ~45 dernières ms.
                    {
                        auto at = [&] (int back) { return mh[(ifHistPos - back + ifHistLen) % ifHistLen]; };
                        const float s2 = at (0) - at (4), s1 = at (4) - at (8);
                        bool mono = true;
                        for (int j = 0; j < 8; ++j) if (at (j) - at (j + 1) < 0.05f) { mono = false; break; }
                        if (mono && s1 > 0.8f && s2 > 0.8f && s2 > 0.75f * s1)
                            risingUntil[(size_t) k] = frameCounter + 60;   // ~320 ms de « fenêtre courte »
                    }
                    const bool rising = frameCounter < risingUntil[(size_t) k];
                    const float sdLong = sdOver (ifHistLen);
                    const float sd = rising ? sdOver (shortLen) : sdLong;
                    const float steady = juce::jlimit (0.0f, 1.0f, 1.0f - (sd - 0.3f * tolHz) / tolHz);
                    const float steadyLong = juce::jlimit (0.0f, 1.0f, 1.0f - (sdLong - 0.3f * tolHz) / tolHz);
                    const float sc = juce::jmin (phaseScore, steady);
                    const float pc = juce::jlimit (0.0f, 1.0f, (prom - promThresh) / 6.0f);
                    score = sc * pc;
                    scoreLong = juce::jmin (phaseScore, steadyLong) * pc;
                }
                auto& pv = detPers[(size_t) k];
                pv += (score > pv ? aAtt : aRel) * (score - pv);
                auto& pl = detPersLong[(size_t) k];
                pl += (scoreLong > pl ? aAtt : aRel) * (scoreLong - pl);
            }

            ifHistPos = (ifHistPos + 1) % ifHistLen;

            // Deux étages :
            //  - provisoire : une montée suspecte reçoit tout de suite un filtre léger, relâché dès qu'elle cesse
            //    (rapide, sans conséquence sur une note jouée) ;
            //  - verrouillé : fréquence figée ~200 ms = larsen confirmé (jamais une voix ni un instrument joué) :
            //    le filtre reste en place pendant le Maintien et se creuse par pas de 3 dB tant que ça insiste.
            const int holdFrames = (int) (v (pHold) * frameRate);
            const bool forever = v (pHold) >= 299.0f;
            const int deepenEvery = juce::jmax (1, (int) (0.035 * frameRate));     // un pas toutes les ~35 ms
            for (auto& nt : notches)
                if (nt.active) nt.transientDb = 0.0f;
            for (int k = kLo; k <= kHi; ++k)
            {
                const float pv = detPers[(size_t) k], pl = detPersLong[(size_t) k];
                if ((pv < 0.3f && pl < 0.3f) || pv < detPers[(size_t) (k - 1)] || pv < detPers[(size_t) (k + 1)]) continue;
                const float f = (float) ((k + detPrevDphi[(size_t) k] * detN / (juce::MathConstants<float>::twoPi * detHop)) * binHz);
                // Une note jouée a des partenaires harmoniques (2f, 3f, ou c'est elle-même un harmonique de f/2, f/3) ;
                // un larsen est une sinusoïde seule. Un pic « harmonique » ne se verrouille pas.
                auto peakAt = [&] (double bin) -> float
                {
                    const int c = (int) std::lround (bin);
                    if (c < 2 || c >= K - 2) return -200.0f;
                    float m = -200.0f;
                    for (int j = c - 2; j <= c + 2; ++j) m = juce::jmax (m, mag[(size_t) j]);
                    return m;
                };
                const double kf = f / binHz;
                const float here = mag[(size_t) k];
                // (un larsen qui monte régulièrement reste un larsen, même s'il sature et crée ses propres harmoniques)
                const bool harmonicRaw = peakAt (kf * 2.0) > here - 24.0f || peakAt (kf * 3.0) > here - 24.0f
                                   || (kf / 2.0 > kLo && peakAt (kf / 2.0) > here - 12.0f && detPersLong[(size_t) std::lround (kf / 2.0)] > 0.2f);
                const bool harmonic = harmonicRaw && frameCounter >= risingUntil[(size_t) k];
                const bool confirmed = pl > 0.5f && ! harmonic;
                const float firstDepth = -juce::jmin (maxRed, juce::jmax (6.0f, 9.0f * amount));
                Notch* slot = nullptr;
                for (auto& nt : notches)
                    if (nt.active && std::abs (std::log2 (nt.freq / f)) < 1.0f / 18.0f) { slot = &nt; break; }
                if (slot == nullptr)
                    for (auto& nt : notches) if (! nt.active) { slot = &nt; break; }
                if (slot == nullptr)   // tous occupés : on remplace un provisoire, sinon le moins profond / le plus ancien
                {
                    for (auto& nt : notches)
                        if (slot == nullptr || (! nt.latched && slot->latched)
                            || (nt.latched == slot->latched && (nt.fixedDb > slot->fixedDb || (nt.fixedDb == slot->fixedDb && nt.lastSeen < slot->lastSeen))))
                            slot = &nt;
                    if (slot->latched && (! confirmed || slot->fixedDb < firstDepth)) continue;
                    slot->active = false;
                }
                if (! slot->active)
                {
                    *slot = Notch(); slot->active = true; slot->freq = f;
                    for (auto& b : slot->bq) b.reset();
                    slot->lastDeepen = frameCounter;
                }
                else slot->freq = 0.85f * slot->freq + 0.15f * f;
                slot->q = juce::jlimit (6.0f, 30.0f, 10.0f + 8.0f * sens);
                slot->lastSeen = frameCounter;
                if (confirmed)
                {
                    if (! slot->latched) { slot->latched = true; slot->fixedDb = juce::jmin (firstDepth, slot->gainDb); slot->lastDeepen = frameCounter; }
                    else if (frameCounter - slot->lastDeepen >= deepenEvery && slot->gainDb <= slot->fixedDb + 1.5f)
                    {
                        slot->fixedDb = juce::jmax (-maxRed, slot->fixedDb - 3.0f);   // il insiste : on creuse
                        slot->lastDeepen = frameCounter;
                    }
                    slot->holdUntil = frameCounter + holdFrames;
                }
                else
                    if (pv > 0.45f && ! harmonic)   // provisoire : léger, encore plus léger sur un pic qui a des harmoniques
                        slot->transientDb = juce::jmin (slot->transientDb, -juce::jmin (harmonicRaw && here < -18.0f ? 3.0f : 6.0f, maxRed) * amount);
            }
            for (auto& nt : notches)
            {
                if (! nt.active) continue;
                const bool held = nt.latched && (forever || frameCounter < nt.holdUntil);
                if (nt.latched && ! held) nt.latched = false;   // maintien écoulé : il se relâche (Récupération)
                nt.targetDb = amount <= 0.0f ? 0.0f : juce::jmin (held ? nt.fixedDb : 0.0f, nt.transientDb);
            }
            for (int i = 0; i < maxNotches; ++i)
            {
                notchView[(size_t) i].freq.store (notches[(size_t) i].active ? notches[(size_t) i].freq : 0.0f, std::memory_order_relaxed);
                notchView[(size_t) i].db.store (notches[(size_t) i].gainDb, std::memory_order_relaxed);
            }
        }

        static float princarg (float x) noexcept
        {
            constexpr float tp = juce::MathConstants<float>::twoPi;
            return x - tp * std::floor ((x + juce::MathConstants<float>::pi) / tp);
        }

        void processFrame (int nCh)
        {
            const int K = N / 2;
            const float amount = v (pAmount) * 0.01f, sens = v (pSens) * 0.01f, maxRed = v (pMax);
            const float stabThresh = 0.92f - 0.30f * sens;       // 0.92 .. 0.62
            const float promThresh = 18.0f - 12.0f * sens;       // 18 .. 6 dB
            const float levelFloor = -75.0f + 15.0f * (1.0f - sens);
            const double frameRate = sampleRate / hop;
            const float aAtt = (float) (1.0 - std::exp (-1.0 / (v (pReact) * 0.001 * frameRate)));
            const float aRel = (float) (1.0 - std::exp (-1.0 / (v (pRec) * 0.001 * frameRate)));
            const double binHz = sampleRate / N;
            const float loHz = lastMode == 0 ? juce::jmax (v (pLo), v (pXover)) : v (pLo);
            const int kLo = juce::jmax (1, (int) (loHz / binHz));
            const int kHi = juce::jmin (K - 1, (int) (v (pHi) / binHz) + 1);
            const bool listen = vb (pListen) && lastMode == 2;   // en hybride, l'écoute passe par les notches
            const float norm = 4.0f / (float) N;

            // 1) analyse de chaque canal
            std::fill (red.begin(), red.end(), 0.0f);
            for (int c = 0; c < nCh; ++c)
            {
                auto& ch = chans[(size_t) c];
                for (int i = 0; i < N; ++i) ch.spec[(size_t) i] = ch.inFrame[(size_t) i] * window[(size_t) i];
                std::fill (ch.spec.begin() + N, ch.spec.end(), 0.0f);
                fft->performRealOnlyForwardTransform (ch.spec.data(), true);

                for (int k = 1; k < K; ++k)
                {
                    const float re = ch.spec[(size_t) (2 * k)], im = ch.spec[(size_t) (2 * k + 1)];
                    const float mag = std::sqrt (re * re + im * im);
                    const float ph = std::atan2 (im, re);
                    const float expected = juce::MathConstants<float>::twoPi * (float) k * (float) hop / (float) N;
                    const float dphi = princarg (ph - ch.prevPhase[(size_t) k] - expected);
                    const float ddphi = princarg (dphi - ch.prevDphi[(size_t) k]);
                    ch.prevPhase[(size_t) k] = ph;
                    ch.prevDphi[(size_t) k] = dphi;
                    ch.stab[(size_t) k] = 0.7f * ch.stab[(size_t) k] + 0.3f * (1.0f - std::abs (ddphi) / juce::MathConstants<float>::pi);
                    ch.magDb[(size_t) k] = 20.0f * std::log10 (mag * norm + 1.0e-9f);
                }

                for (int k = kLo; k <= kHi; ++k)
                {
                    double sum = 0; int cnt = 0;
                    for (int j = k - 5; j <= k + 5; ++j)
                        if (j >= 1 && j < K && std::abs (j - k) > 1) { sum += ch.magDb[(size_t) j]; ++cnt; }
                    const float prom = ch.magDb[(size_t) k] - (cnt ? (float) (sum / cnt) : ch.magDb[(size_t) k]);
                    if (ch.magDb[(size_t) k] < levelFloor) continue;
                    const float s = juce::jlimit (0.0f, 1.0f, (ch.stab[(size_t) k] - stabThresh) / juce::jmax (0.02f, 1.0f - stabThresh));
                    const float p = juce::jlimit (0.0f, 1.0f, (prom - promThresh) / 6.0f);
                    red[(size_t) k] = juce::jmax (red[(size_t) k], s * p);
                }
            }

            // 2) persistance temporelle + étalement sur les cases voisines
            for (int k = 1; k < K; ++k)
            {
                float target = (k >= kLo && k <= kHi) ? red[(size_t) k] : 0.0f;
                auto& pv = pers[(size_t) k];
                pv += (target > pv ? aAtt : aRel) * (target - pv);
            }
            for (int k = 1; k < K; ++k)
            {
                float r = pers[(size_t) k];
                r = juce::jmax (r, 0.6f * pers[(size_t) (k - 1)]);
                if (k + 1 < K) r = juce::jmax (r, 0.6f * pers[(size_t) (k + 1)]);
                const float redDb = maxRed * amount * r;
                const float gn = dbToGain (-redDb);
                gains[(size_t) k] = listen ? 1.0f - gn : gn;
                reductionView[(size_t) k].store (redDb, std::memory_order_relaxed);
            }
            gains[0] = listen ? 0.0f : 1.0f;
            gains[(size_t) K] = listen ? 0.0f : 1.0f;
            viewBins.store (K + 1);

            // 3) synthèse
            for (int c = 0; c < nCh; ++c)
            {
                auto& ch = chans[(size_t) c];
                for (int k = 0; k <= K; ++k)
                {
                    ch.spec[(size_t) (2 * k)]     *= gains[(size_t) k];
                    ch.spec[(size_t) (2 * k + 1)] *= gains[(size_t) k];
                }
                fft->performRealOnlyInverseTransform (ch.spec.data());

                std::memmove (ch.outAcc.data(), ch.outAcc.data() + hop, sizeof (float) * (size_t) (N - hop));
                std::fill (ch.outAcc.begin() + (N - hop), ch.outAcc.end(), 0.0f);
                for (int i = 0; i < N; ++i)
                    ch.outAcc[(size_t) i] += ch.spec[(size_t) i] * window[(size_t) i] * 0.5f; // Hann² hop N/4 -> somme = 2

                std::memmove (ch.inFrame.data(), ch.inFrame.data() + hop, sizeof (float) * (size_t) (N - hop));
            }
        }

        struct Chan
        {
            std::vector<float> inFrame, outAcc, spec, prevPhase, prevDphi, stab, magDb;
        };

        std::array<Chan, 2> chans;
        std::unique_ptr<juce::dsp::FFT> fft;
        std::vector<float> window, pers, gains, red;
        int N = 256, hop = 64, order = 8, pos = 0;
        std::atomic<float> *pAmount, *pSens, *pMax, *pReact, *pRec, *pLo, *pHi, *pListen, *pMode, *pXover, *pHold;
        std::unique_ptr<juce::dsp::FFT> detFft;
        std::vector<float> detWin, detRing, detSpec, detPrevPhase, detPrevDphi, detStab, detMag, detPers, detIfHist;
        static constexpr int ifHistLen = 40, shortLen = 6;
        std::vector<float> detMagHist, detPersLong;
        std::vector<int> risingUntil;
        int ifHistPos = 0;
        int detN = 4096, detHop = 1024, detPos = 0, detCount = 0, frameCounter = 0, lastMode = -1;
        std::array<Notch, maxNotches> notches;
    };
}
