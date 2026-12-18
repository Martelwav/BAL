#pragma once

#include "BalProcessor.h"

namespace bal
{
    /** BAL DeFeed — suppresseur de larsen, 100 Hz à 16 kHz (algorithme original).

        Deux moteurs complémentaires (mode « Hybride » par défaut) :
          - NOTCHES (toute la bande, AUCUNE latence) : un détecteur (FFT 2048 pts @ 48 kHz, une analyse toutes
            les 2,7 ms, en parallèle du signal) repère les départs de larsen : sinusoïde seule, fréquence fixe,
            niveau qui MONTE en ligne droite (en dB) ; ou sifflement installé ; jamais un pic qui a un partenaire
            harmonique exact (note de musique). Jusqu'à 48 filtres coupe-bande à largeur constante (une coupure
            profonde reste étroite) se placent aussitôt, puis la boucle est surveillée : si le larsen ne retombe
            pas, le filtre se creuse (larsen pile au centre) ou s'élargit (résonance large, le larsen glisse au
            bord du filtre — typique d'un micro près de l'enceinte). Les filtres avérés restent en place pendant
            « Hold » (60 s par défaut, 300 = toujours) ; une détection brève ne laisse un filtre que 2 s.
          - SPECTRAL (aigus, au-dessus de la bascule) : STFT très courte (64 pts @ 48 kHz, latence 1,33 ms à
            toutes les fréquences d'échantillonnage) qui coupe vite et large, mais seulement là où le détecteur
            fin a vu un larsen (ou sur un sifflement franc) : la musique n'est pas touchée.
        Mode « Notches » : uniquement les filtres, latence nulle.
        Banc d'essai en boucle fermée (salles, enceinte proche, ordinateur portable) : Tests/DeFeedBench.h.

        STFT : pour chaque case, stabilité de phase (dérivée seconde ≈ 0), émergence locale et persistance
        (Réaction / Récupération). Le mode Listen fait entendre uniquement ce qui est retiré. */
    class DeFeed : public BalProcessor
    {
    public:
        static constexpr int maxN = 1024;

        static APVTS::ParameterLayout createLayout()
        {
            APVTS::ParameterLayout l;
            auto g = makeGroup ("main", "DeFeed");
            g->addChild (makeBool  ("kill", "KILL THEM ALL", false));
            g->addChild (makeFloat ("amount", "Amount", 0.0f, 100.0f, 70.0f, 0.0f, "%"));
            g->addChild (makeFloat ("sens", "Sensitivity", 0.0f, 100.0f, 70.0f, 0.0f, "%"));
            g->addChild (makeFloat ("maxred", "Max Reduction", 3.0f, 40.0f, 30.0f, 0.0f, "dB", 0.5f));
            g->addChild (makeFloat ("react", "Reaction", 5.0f, 500.0f, 12.0f, 60.0f, "ms"));
            g->addChild (makeFloat ("recovery", "Recovery", 50.0f, 3000.0f, 600.0f, 500.0f, "ms"));
            g->addChild (makeFloat ("hold", "Hold", 0.0f, 300.0f, 60.0f, 20.0f, "s"));
            g->addChild (makeFloat ("denoise", "Voice Denoise", 0.0f, 100.0f, 30.0f, 0.0f, "%"));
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
            pMode = raw ("mode"); pXover = raw ("xover"); pHold = raw ("hold"); pKill = raw ("kill");
            pDenoise = raw ("denoise");
            for (auto& r : reductionView) r.store (0.0f);
        }

        /** q = largeur à -3 dB (f / bande passante), constante quelle que soit la profondeur : une coupure
            profonde reste étroite (une cloche classique s'élargit énormément quand on la creuse). */
        static float rbjQ (float qWidth, float gainDb) noexcept
        {
            return qWidth / std::pow (10.0f, juce::jmin (-0.01f, gainDb) / 40.0f);
        }

        /** Protection des aigus : au-dessus de 4 kHz, la coupe est plafonnée (et ne s'élargit plus), pour
            garder la clarté et la sibilance de la voix. Plafond plein jusqu'à 6 kHz, puis 14 dB dès 12 kHz. */
        static float airCapDb (float f, float maxRed) noexcept
        {
            const float t = juce::jlimit (0.0f, 1.0f, (f - 6000.0f) / 6000.0f);
            return maxRed + t * (juce::jmin (maxRed, 14.0f) - maxRed);
        }

        /** Fenêtre d'analyse (résolution) : 64 points à 48 kHz. */
        static int fftSizeFor (double sr)
        {
            if (sr > 140000.0) return 256;
            if (sr > 70000.0)  return 128;
            return 64;
        }

        void prepare (double sr, int) override
        {
            N = fftSizeFor (sr);
            hop = N / 4;
            // Fenêtres asymétriques (STFT à faible retard, Mauler & Martin) : analyse longue (résolution
            // fréquentielle de N points) mais synthèse courte sur les L derniers échantillons :
            // la latence ne vaut plus N mais L ~ 1 ms (48 éch. à 48 kHz au lieu de 64 auparavant).
            L = juce::jlimit (2 * hop, N - hop, juce::roundToInt (0.001 * sr / hop) * hop);
            const int M = L / 2;
            specAllowDecay = (float) std::exp (-1.0 / (0.4 * sr / hop));   // autorisation valable ~0,4 s
            order = juce::roundToInt (std::log2 ((double) N));
            fft = std::make_unique<juce::dsp::FFT> (order);
            const float pi = juce::MathConstants<float>::pi;
            window.assign ((size_t) N, 0.0f);
            synWin.assign ((size_t) N, 0.0f);
            double wsum = 0.0;
            for (int i = 0; i < N; ++i)
            {
                const float wa = i < N - M ? std::sqrt (0.5f - 0.5f * std::cos (pi * (float) i / (float) (N - M)))
                                           : std::sqrt (0.5f - 0.5f * std::cos (pi * (float) (i - (N - 2 * M)) / (float) M));
                window[(size_t) i] = wa;
                wsum += wa;
                if (i >= N - L && wa > 1.0e-6f)
                {
                    // produit analyse x synthèse = Hann de L points, somme des recouvrements (pas hop) = 1
                    const float p = (0.5f - 0.5f * std::cos (2.0f * pi * (float) (i - (N - L)) / (float) L)) * 2.0f * (float) hop / (float) L;
                    synWin[(size_t) i] = p / wa;
                }
            }
            magNorm = (float) (2.546 / juce::jmax (1.0, wsum));   // même calibrage que l'ancienne fenêtre
            noiseUp = (float) std::pow (10.0, 6.0 / 10.0 / (sr / hop));    // plancher de bruit : remonte de 6 dB/s au plus
            for (auto& ch : chans)
            {
                ch.inFrame.assign ((size_t) N, 0.0f);
                ch.outAcc.assign ((size_t) N, 0.0f);
                ch.spec.assign ((size_t) N * 2, 0.0f);
                ch.prevPhase.assign ((size_t) N / 2 + 1, 0.0f);
                ch.prevDphi.assign ((size_t) N / 2 + 1, 0.0f);
                ch.stab.assign ((size_t) N / 2 + 1, 0.0f);
                ch.magDb.assign ((size_t) N / 2 + 1, -120.0f);
                ch.pow.assign ((size_t) N / 2 + 1, 0.0f);
                ch.powSlow.assign ((size_t) N / 2 + 1, -1.0f);
                ch.noise.assign ((size_t) N / 2 + 1, 1.0f);
                ch.dnGain.assign ((size_t) N / 2 + 1, 1.0f);
            }
            pers.assign ((size_t) N / 2 + 1, 0.0f);
            specAllow.assign ((size_t) N / 2 + 1, 0.0f);
            gains.assign ((size_t) N / 2 + 1, 1.0f);
            red.assign ((size_t) N / 2 + 1, 0.0f);
            pos = 0;
            // détecteur (chemin d'analyse uniquement, aucune latence) : fenêtre ~43 ms, une analyse toutes les ~2,7 ms
            detN = sr > 100000.0 ? 8192 : sr > 50000.0 ? 4096 : 2048;
            detHop = detN / 16;
            detFft = std::make_unique<juce::dsp::FFT> (juce::roundToInt (std::log2 ((double) detN)));
            detWin.assign ((size_t) detN, 0.0f);
            for (int i = 0; i < detN; ++i) detWin[(size_t) i] = 0.5f - 0.5f * std::cos (2.0f * juce::MathConstants<float>::pi * (float) i / (float) detN);
            detRing.assign ((size_t) detN, 0.0f);
            detSpec.assign ((size_t) detN * 2, 0.0f);
            const size_t K1 = (size_t) detN / 2 + 1;
            detPrevPhase.assign (K1, 0.0f);
            detMag.assign (K1, -150.0f);
            detIf.assign (K1, 0.0f);
            detProm.assign (K1, 0.0f);
            detCum.assign (K1 + 1, 0.0);
            detEvid.assign (K1, 0);
            lastRise.assign (K1, -1000000);
            lastRiseLoose.assign (K1, -1000000);
            detMagHist.assign (K1 * histLen, -150.0f);
            detIfHist.assign (K1 * histLen, 0.0f);
            histPos = 0;
            detPos = 0; detCount = 0; frameCounter = 0;
            for (auto& nt : notches) nt = Notch();
            lastMode = -1;
            updateLatency();
        }

        void updateLatency()
        {
            const int m = vi (pMode);
            if (m != lastMode) { lastMode = m; setLatencySamples (m == 1 ? 0 : L); }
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
                        if (std::abs (nt.gainDb - nt.coefDb) > 0.05f || nt.coefFreq != nt.freq)
                        {
                            nt.c = dsp::makeCoeffs (dsp::FilterType::bell, sampleRate, nt.freq, rbjQ (nt.q, nt.gainDb), nt.gainDb);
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
                    d[i] = ch.outAcc[(size_t) (N - L + pos)];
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
            g.drawText ((lastMode == 1 ? BAL_TR ("Notches  |  latence 0 ms") : lastMode == 0 ? BAL_TR ("Notches + spectral  |  latence ") + juce::String (L * 1000.0 / sampleRate, 1) + " ms"
                                                                         : BAL_TR ("Spectral  |  latence ") + juce::String (L * 1000.0 / sampleRate, 1) + " ms"),
                        r.reduced (6).removeFromTop (14), juce::Justification::topRight);
        }

        std::array<std::atomic<float>, maxN / 2 + 1> reductionView;
        std::atomic<int> viewBins { 0 };
        int getDisplayHeightOverride() const { return 160; }

        static constexpr int maxNotches = 48;
        struct NotchView { std::atomic<float> freq { 0.0f }, db { 0.0f }, q { 10.0f }; };
        std::array<NotchView, maxNotches> notchView;

    private:
        struct Notch
        {
            bool active = false;
            float freq = 1000.0f, q = 20.0f, gainDb = 0.0f, targetDb = 0.0f, coefDb = 1.0f, coefFreq = 0.0f;
            float depthDb = 0.0f;          // profondeur décidée (négative) ; se creuse tant que le larsen insiste
            int born = 0, lastEvidence = 0, lastDeepen = 0, holdUntil = 0, evidenceCount = 0;
            bool confirmed = false;        // larsen avéré (il a fallu agir dessus, ou vu longtemps) : maintien complet
            dsp::BiquadCoeffs c;
            std::array<dsp::Biquad, 2> bq;
        };

        /** Analyse : repère les départs de larsen et pilote les coupe-bandes.

            Un larsen, c'est une sinusoïde seule, à fréquence rigoureusement fixe, dont le niveau MONTE en ligne
            droite (en dB : croissance exponentielle), puis reste collé au plafond. Une voix bouge en hauteur,
            un instrument a des harmoniques à des rapports exacts (2/1, 3/2...) et ne monte pas en ligne droite.
            Détection :
              - départ rapide : montée régulière d'au moins ~3 dB sur ~64 ms, fréquence fixe ;
              - départ lent   : montée régulière sur ~170 ms ;
              - larsen installé : tenue à fréquence fixe sur ~130 ms, sans faiblir ;
              - jamais sur un pic qui a un partenaire harmonique exact (sauf s'il est énorme : urgence).
            Action : un coupe-bande étroit se place aussitôt, à une profondeur estimée d'après la vitesse de montée,
            puis se creuse par pas de 4 dB tant que ça monte encore (boucle fermée : on regarde l'effet du filtre).
            Il est maintenu pendant « Hold », puis remonte doucement. */
        void detectFrame (int)
        {
            ++frameCounter;
            const int K = detN / 2, H = histLen;
            const double binHz = sampleRate / detN;
            const double frameRate = sampleRate / detHop;
            // KILL THEM ALL : priorité absolue au larsen, au détriment du timbre (sensibilité maximale,
            // pas de protection des notes, filtres larges et profonds, confirmation sur une seule trame)
            const bool kill = vb (pKill);
            const float amount = kill ? juce::jmax (0.9f, v (pAmount) * 0.01f) : v (pAmount) * 0.01f;
            const float sens = kill ? juce::jmax (0.95f, v (pSens) * 0.01f) : v (pSens) * 0.01f;
            const float maxRed = kill ? juce::jmax (36.0f, v (pMax)) : v (pMax);
            const int kLo = juce::jmax (4, (int) (v (pLo) / binHz)), kHi = juce::jmin (K - 14, (int) (v (pHi) / binHz) + 1);
            const float promMin = 14.0f - 8.0f * sens;          // émergence minimale (dB) : 8,4 dB par défaut
            const float riseMin = 4.5f - 2.0f * sens;           // montée minimale d'un départ (dB)
            const float tolK = 1.6f - sens;                     // tolérance sur la stabilité de fréquence
            const float floorDb = -80.0f + 15.0f * (1.0f - sens);
            const float norm = 4.0f / (float) detN;

            for (int i = 0; i < detN; ++i) detSpec[(size_t) i] = detRing[(size_t) ((detPos + i) % detN)] * detWin[(size_t) i];
            std::fill (detSpec.begin() + detN, detSpec.end(), 0.0f);
            detFft->performRealOnlyForwardTransform (detSpec.data(), true);

            histPos = (histPos + 1) % H;
            const float ifScale = (float) detN / (juce::MathConstants<float>::twoPi * (float) detHop);
            detCum[0] = 0.0;
            for (int k = 0; k <= K; ++k)
            {
                float m = 1.0e-12f, ph = 0.0f;
                if (k > 0 && k < K)
                {
                    const float re = detSpec[(size_t) (2 * k)], im = detSpec[(size_t) (2 * k + 1)];
                    m = std::sqrt (re * re + im * im);
                    ph = std::atan2 (im, re);
                }
                const float expected = juce::MathConstants<float>::twoPi * (float) k * (float) detHop / (float) detN;
                const float dphi = princarg (ph - detPrevPhase[(size_t) k] - expected);
                detPrevPhase[(size_t) k] = ph;
                detMag[(size_t) k] = 20.0f * std::log10 (m * norm + 1.0e-9f);
                detIf[(size_t) k] = (float) (((float) k + dphi * ifScale) * binHz);
                detMagHist[(size_t) k * (size_t) H + (size_t) histPos] = detMag[(size_t) k];
                detIfHist[(size_t) k * (size_t) H + (size_t) histPos] = detIf[(size_t) k];
                detCum[(size_t) k + 1] = detCum[(size_t) k] + detMag[(size_t) k];
                detEvid[(size_t) k] = (uint8_t) (detEvid[(size_t) k] << 1);
            }
            // émergence : écart avec la moyenne des cases voisines (hors lobe principal)
            for (int k = 3; k < K - 3; ++k)
            {
                const int w = juce::jmax (8, k / 12);
                const int a0 = juce::jmax (1, k - w), a1 = k - 3, b0 = k + 3, b1 = juce::jmin (K - 1, k + w);
                const double sum = (detCum[(size_t) a1 + 1] - detCum[(size_t) a0]) + (detCum[(size_t) b1 + 1] - detCum[(size_t) b0]);
                const int cnt = (a1 - a0 + 1) + (b1 - b0 + 1);
                detProm[(size_t) k] = detMag[(size_t) k] - (float) (sum / juce::jmax (1, cnt));
            }

            auto M = [&] (int k, int back) { return detMagHist[(size_t) k * (size_t) H + (size_t) ((histPos - back + H) % H)]; };
            auto Mx = [&] (int k, int back) { return juce::jmax (M (k - 1, back), M (k, back), M (k + 1, back)); };
            auto Fq = [&] (int k, int back) { return detIfHist[(size_t) k * (size_t) H + (size_t) ((histPos - back + H) % H)]; };
            auto ifSd = [&] (int k, int L)
            {
                float mean = 0.0f;
                for (int j = 0; j < L; ++j) mean += Fq (k, j);
                mean /= (float) L;
                float var = 0.0f;
                for (int j = 0; j < L; ++j) { const float d = Fq (k, j) - mean; var += d * d; }
                return std::sqrt (var / (float) L);
            };
            // montée régulière sur L trames : trois tiers qui montent chacun d'une part comparable
            auto steadyRise = [&] (int k, int L, float minRise, float& rise)
            {
                const int t1 = L / 3, t2 = (2 * L) / 3, t3 = L - 1;
                const float a = Mx (k, t3), b = Mx (k, t2), c = Mx (k, t1), d = Mx (k, 0);
                rise = d - a;
                if (rise < minRise) return false;
                const float r1 = b - a, r2 = c - b, r3 = d - c;
                const float lo = 0.18f * rise, hi = 0.62f * rise;
                return r1 > lo && r2 > lo && r3 > lo && r1 < hi && r2 < hi && r3 < hi;
            };
            auto partner = [&] (int k, double pf)
            {
                if (pf < 50.0 || pf > sampleRate * 0.45) return false;
                const int c = (int) std::lround (pf / binHz);
                for (int j = juce::jmax (2, c - 1); j <= juce::jmin (K - 2, c + 1); ++j)
                    if (detMag[(size_t) j] >= detMag[(size_t) (j - 1)] && detMag[(size_t) j] >= detMag[(size_t) (j + 1)]
                        && detProm[(size_t) j] >= 6.0f && detMag[(size_t) j] >= detMag[(size_t) k] - 18.0f
                        && std::abs (detIf[(size_t) j] - pf) <= juce::jmax (2.0, 0.004 * pf))
                        return true;
                return false;
            };

            const int holdFrames = (int) (v (pHold) * frameRate);
            const bool forever = v (pHold) >= 299.0f;
            const int deepenFrames = juce::jmax (2, (int) ((kill ? 0.025 : 0.045) * frameRate));   // > fenêtre d'analyse + boucle
            const int trendFrames = juce::jmax (2, (int) (0.025 * frameRate));
            const float baseDepth = kill ? 18.0f + 6.0f * amount : 8.0f + 4.0f * amount;

            // un larsen franc est en cours : ses produits de distorsion (enceinte saturée) ne sont pas des larsens
            float howlDb = -200.0f, howlHz = 0.0f;
            for (int k = kLo; k <= kHi; ++k)
                if (detProm[(size_t) k] > 25.0f && detMag[(size_t) k] > howlDb) { howlDb = detMag[(size_t) k]; howlHz = detIf[(size_t) k]; }
            const bool howling = howlDb > -15.0f;
            auto isProduct = [&] (float f)      // multiple (2..8) d'un larsen franc en cours : produit de distorsion
            {
                if (! howling || howlHz <= 0.0f) return false;
                const float r = f / howlHz;
                const float n = std::round (r);
                return n >= 2.0f && n <= 8.0f && std::abs (r - n) < 0.04f * n;
            };

            for (int k = kLo; k <= kHi; ++k)
            {
                const float mk = detMag[(size_t) k];
                if (howling && (mk < howlDb - 12.0f || isProduct (detIf[(size_t) k]))) continue;
                if (mk < floorDb || mk < detMag[(size_t) (k - 1)] || mk <= detMag[(size_t) (k + 1)]) continue;
                if (detProm[(size_t) k] < promMin) continue;
                const float fIf = detIf[(size_t) k];
                const bool ifOk = std::abs (fIf - (float) (k * binHz)) <= (float) binHz;
                const float tol = (1.0f + 0.001f * (float) (k * binHz)) * tolK;

                float rise = 0.0f, riseRate = 0.0f;
                bool fb = false; int why = 0;
                if (ifOk && detProm[(size_t) k] >= promMin + 3.0f && ifSd (k, 12) < (1.2f + 0.0005f * (float) (k * binHz)) * tolK
                    && steadyRise (k, 24, riseMin, rise))
                { fb = true; why = 1; lastRise[(size_t) k] = frameCounter; riseRate = rise / (24.0f / (float) frameRate); }
                else if (ifOk && ifSd (k, 32) < tol && steadyRise (k, H, riseMin, rise))
                { fb = true; why = 2; lastRise[(size_t) k] = frameCounter; riseRate = rise / ((float) H / (float) frameRate); }
                else if (ifOk && detProm[(size_t) k] >= promMin + 6.0f && ifSd (k, 48) < 0.6f * tol)
                {
                    float mn = 1000.0f;
                    for (int j = 0; j < 48; ++j) mn = juce::jmin (mn, Mx (k, j));
                    // un larsen installé a d'abord MONTÉ ; une note tenue arrive d'un coup (attaque)
                    const bool rose = frameCounter - juce::jmax (lastRise[(size_t) (k - 1)], lastRise[(size_t) k], lastRise[(size_t) (k + 1)]) < (int) (1.5 * frameRate);
                    fb = mn >= Mx (k, 0) - 4.0f && Mx (k, 0) - Mx (k, 47) > -1.0f && (rose || mk > -20.0f);
                    why = 3;
                }
                float fEm = fIf;
                {   // montée régulière, même si la fréquence instantanée est brouillée (deux modes qui battent)
                    float r = 0.0f;
                    if (steadyRise (k, 24, riseMin, r)) lastRiseLoose[(size_t) k] = frameCounter;
                }
                if (! fb && mk > -14.0f && detProm[(size_t) k] >= 30.0f)
                {
                    // sifflement franc mais « brouillé » : fort, très émergent, tenu ~110 ms, et monté juste avant
                    float mn = 1000.0f;
                    for (int j = 0; j < 40; ++j) mn = juce::jmin (mn, Mx (k, j));
                    const int lr = juce::jmax (lastRiseLoose[(size_t) (k - 1)], lastRiseLoose[(size_t) k], lastRiseLoose[(size_t) (k + 1)]);
                    if (mn >= mk - 6.0f && (frameCounter - lr < (int) (2.0 * frameRate) || mk > -6.0f))
                    {
                        fb = true; why = 4;
                        const float a = detMag[(size_t) (k - 1)], b = mk, c = detMag[(size_t) (k + 1)];
                        const float den = a - 2.0f * b + c;
                        fEm = (float) ((k + (std::abs (den) > 1.0e-6f ? 0.5f * (a - c) / den : 0.0f)) * binHz);
                    }
                }
                if (! fb) continue;
                const float f = why == 4 ? fEm : fIf;
                const bool emergency = mk > -20.0f && detProm[(size_t) k] > 24.0f;
                if (! emergency && ! kill)
                {
                    // harmonique n d'une note : ses voisines (n-1)/n et (n+1)/n existent, à un rapport EXACT
                    static constexpr double ratios[] = { 2.0, 0.5, 1.5, 2.0 / 3.0, 4.0 / 3.0, 0.75, 1.25, 0.8, 1.2, 5.0 / 6.0, 7.0 / 6.0, 6.0 / 7.0, 1.0 / 3.0 };
                    bool harmonic = false;
                    const int nr = why == 1 ? 2 : (int) (sizeof (ratios) / sizeof (ratios[0]));   // montée nette : test réduit
                    for (int ri = 0; ri < nr; ++ri) if (partner (k, f * ratios[ri])) { harmonic = true; break; }
                    if (harmonic) continue;
                }
                detEvid[(size_t) k] |= 1;
                {   // le moteur spectral (aigus) n'agit que là où le détecteur fin a vu un larsen
                    const int sb = (int) std::lround (f * N / sampleRate);
                    for (int j = juce::jmax (0, sb - 1); j <= juce::jmin (N / 2, sb + 1); ++j) specAllow[(size_t) j] = 1.0f;
                }
                const uint8_t e = (uint8_t) (detEvid[(size_t) (k - 1)] | detEvid[(size_t) k] | detEvid[(size_t) (k + 1)]);
                if (((e & 1) + ((e >> 1) & 1) + ((e >> 2) & 1) + ((e >> 3) & 1)) < (kill ? 1 : 2)) continue;   // confirmé sur 2 trames sur 4

                // coupe-bande : existant (on le recentre), voisin (on l'élargit), ou nouveau
                const float sdF = ifSd (k, 12);
                float q = juce::jlimit (5.0f, 40.0f, f / juce::jmax (10.0f * sdF + 6.0f, f / 40.0f));
                if (kill) q = juce::jlimit (2.0f, 6.0f, q * 0.25f);     // ~1/4 à 2/3 d'octave
                Notch* n = nullptr;
                for (auto& nt : notches)
                    if (nt.active && std::abs (nt.freq - f) < juce::jmax ((float) binHz * 0.8f, 0.35f * nt.freq / nt.q)) { n = &nt; break; }
                if (n == nullptr)
                {
                    // larsens qui repartent juste à côté d'un filtre : la résonance est large (enceinte proche,
                    // retard court) -> on élargit le filtre pour couvrir les deux plutôt que d'empiler des filtres étroits
                    Notch* nb = nullptr; float best = 1.0e9f;
                    for (auto& nt : notches)
                    {
                        if (! nt.active) continue;
                        const float edgeDist = std::abs (nt.freq - f) - 0.5f * nt.freq / nt.q;
                        if (edgeDist < f / (kill ? 6.0f : 14.0f) && edgeDist < best && nt.q > (kill ? 1.2f : 4.0f)) { best = edgeDist; nb = &nt; }
                    }
                    if (nb != nullptr)
                    {
                        const float lo = juce::jmin (f - 0.5f * f / q, nb->freq - 0.5f * nb->freq / nb->q);
                        const float hi = juce::jmax (f + 0.5f * f / q, nb->freq + 0.5f * nb->freq / nb->q);
                        const float fc = 0.5f * (lo + hi);
                        if (fc / (hi - lo) < (kill ? 1.2f : 4.0f)) nb = nullptr;   // pas plus large qu'un tiers d'octave : sinon nouveau filtre
                    }
                    if (nb != nullptr)
                    {
                        const float lo = juce::jmin (f - 0.5f * f / q, nb->freq - 0.5f * nb->freq / nb->q);
                        const float hi = juce::jmax (f + 0.5f * f / q, nb->freq + 0.5f * nb->freq / nb->q);
                        const float fc = 0.5f * (lo + hi);
                        if (debug) std::printf ("  [%.2fs] ELARGIT %.1f Hz (Q %.1f) + %.1f Hz -> %.1f Hz Q %.1f\n", frameCounter / frameRate, nb->freq, nb->q, f, fc, juce::jmax (1.5f, fc / (hi - lo)));
                        nb->freq = fc;
                        nb->q = juce::jmax (kill ? 1.2f : 4.0f, fc / (hi - lo));
                        nb->depthDb = juce::jmax (juce::jmin (nb->depthDb, -baseDepth), kill ? -airCapDb (nb->freq, maxRed) : -12.0f);
                        n = nb;
                    }
                }
                if (n == nullptr)
                {
                    for (auto& nt : notches) if (! nt.active) { n = &nt; break; }
                    if (n == nullptr)   // tous pris : on remplace celui qui n'a plus servi depuis le plus longtemps
                    {
                        for (auto& nt : notches)
                            if (frameCounter - nt.lastEvidence > (int) (0.5 * frameRate) && (n == nullptr || nt.lastEvidence < n->lastEvidence)) n = &nt;
                        if (n == nullptr) continue;
                    }
                    if (debug) std::printf ("  [%.2fs] NOUVEAU %.1f Hz mag %.1f prom %.1f montée %.1f dB/s sd %.2f raison %d | f/2 %.1f dB if %.1f prom %.1f, f/3 %.1f dB if %.1f\n", frameCounter / frameRate, f, mk, detProm[(size_t) k], riseRate, sdF, why,
                                             detMag[(size_t) std::lround (f * 0.5 / binHz)], detIf[(size_t) std::lround (f * 0.5 / binHz)], detProm[(size_t) std::lround (f * 0.5 / binHz)],
                                             detMag[(size_t) std::lround (f / 3.0 / binHz)], detIf[(size_t) std::lround (f / 3.0 / binHz)]);
                    *n = Notch();
                    n->active = true; n->freq = f; n->q = q; n->born = frameCounter;
                    const float excess = riseRate * 0.015f;    // excès de gain de boucle estimé (boucle ~15 ms)
                    n->depthDb = -juce::jmin (airCapDb (f, maxRed), juce::jmax (baseDepth, excess + (kill ? 10.0f : 4.0f)));
                    n->lastDeepen = frameCounter;
                    for (auto& b : n->bq) b.reset();
                }
                else if (! n->confirmed && n->q >= 15.0f)
                    n->freq += 0.2f * (f - n->freq);     // filtre étroit tout neuf : on affine son centre
                n->lastEvidence = frameCounter;
                if (++n->evidenceCount >= (int) (0.05 * frameRate)) n->confirmed = true;
                // un filtre posé sur une détection brève (peut-être une fausse) ne reste que 2 s
                n->holdUntil = frameCounter + (n->confirmed || kill ? holdFrames : (int) (2.0 * frameRate));
            }

            if (debug && frameCounter % (int) (frameRate * 0.5) == 0)
            {
                int kb = kLo;
                for (int k = kLo; k <= kHi; ++k) if (detMag[(size_t) k] > detMag[(size_t) kb]) kb = k;
                float r = 0; const bool sr1 = steadyRise (kb, 24, riseMin, r); float r2 = 0; const bool sr2 = steadyRise (kb, H, riseMin, r2);
                std::printf ("  [%.2fs] pic %.1f Hz mag %.1f prom %.1f sd12 %.2f sd48 %.2f montée64ms %d (%.1f) 170ms %d (%.1f) h2 %d h/2 %d\n", frameCounter / frameRate, detIf[(size_t) kb], detMag[(size_t) kb], detProm[(size_t) kb],
                             ifSd (kb, 12), ifSd (kb, 48), (int) sr1, r, (int) sr2, r2, (int) partner (kb, 2.0 * detIf[(size_t) kb]), (int) partner (kb, 0.5 * detIf[(size_t) kb]));
            }
            // Boucle fermée : on regarde l'effet de chaque filtre. Si le larsen ne retombe pas (ou remonte) :
            //  - pile au centre : le filtre se creuse (mode étroit) ;
            //  - à côté : la résonance est large (le larsen « glisse » au bord du filtre) -> le filtre s'élargit.
            // Hors maintien, le filtre remonte doucement.
            const float releasePerFrame = (float) (6.0 / frameRate * 600.0 / juce::jmax (50.0f, v (pRec)));
            for (auto& nt : notches)
            {
                if (! nt.active) continue;
                const float bwHz = nt.freq / nt.q;
                const int kc = juce::jlimit (3, K - 4, (int) std::lround (nt.freq / binHz));
                const int span = juce::jlimit (1, 12, (int) std::ceil (bwHz / binHz));
                int kp = kc;
                for (int k = juce::jmax (3, kc - span); k <= juce::jmin (K - 4, kc + span); ++k)
                    if (detMag[(size_t) k] > detMag[(size_t) kp]) kp = k;
                const bool recent = frameCounter - nt.lastEvidence < (int) (0.15 * frameRate);
                const bool settled = nt.gainDb <= nt.depthDb + 1.5f;
                const bool loudHowl = detMag[(size_t) kp] > -18.0f && detProm[(size_t) kp] >= 30.0f;
                float fo = detIf[(size_t) kp];
                const bool ifSteady = ifSd (kp, 12) < (1.0f + 0.001f * (float) (kp * binHz)) * tolK && std::abs (fo - (float) (kp * binHz)) <= (float) binHz;
                if (! ifSteady && loudHowl)
                {
                    const float a = detMag[(size_t) (kp - 1)], b = detMag[(size_t) kp], c = detMag[(size_t) (kp + 1)];
                    const float den = a - 2.0f * b + c;
                    fo = (float) ((kp + (std::abs (den) > 1.0e-6f ? 0.5f * (a - c) / den : 0.0f)) * binHz);
                }
                const bool tonal = detProm[(size_t) kp] >= promMin && (ifSteady || loudHowl)
                                   && (! howling || (detMag[(size_t) kp] > howlDb - 12.0f && ! isProduct (fo)));
                if (recent && settled && tonal && frameCounter - nt.lastDeepen >= deepenFrames
                    && Mx (kp, 0) - Mx (kp, deepenFrames) > (nt.confirmed || kill ? -3.0f : 1.0f))   // larsen avéré : ne retombe pas ; sinon : monte encore
                {
                    const float off = std::abs (fo - nt.freq) / bwHz;
                    const float qMin = kill ? 1.2f : 3.0f, wideCap = kill ? maxRed : 18.0f;    // au plus large : ~1/2 octave, -18 dB (Kill : ~1 octave, sans plafond)
                    const float step = kill ? 6.0f : 4.0f;
                    const float cap = airCapDb (nt.freq, maxRed);   // aigus : coupe plafonnée
                    // au-dessus de 4 kHz, on ne s'élargit pas : on creuse plutôt un filtre étroit
                    const bool airWiden = false;
                    if (off < 0.2f || nt.q <= qMin || airWiden)
                        nt.depthDb = juce::jmax (nt.q < 8.0f ? -juce::jmin (cap, wideCap) : -cap, nt.depthDb - step);
                    else
                    {
                        const float lo = juce::jmin (nt.freq - 0.5f * bwHz, fo - 0.35f * bwHz);
                        const float hi = juce::jmax (nt.freq + 0.5f * bwHz, fo + 0.35f * bwHz);
                        nt.freq = 0.5f * (lo + hi);
                        nt.q = juce::jmax (qMin, nt.freq / (hi - lo));
                        const float cap2 = airCapDb (nt.freq, maxRed);
                        nt.depthDb = juce::jmax (nt.depthDb - 2.0f, nt.q < 8.0f ? -juce::jmin (cap2, wideCap) : -cap2);
                    }
                    nt.lastDeepen = frameCounter;
                    nt.confirmed = true;
                    if (debug) std::printf ("  [%.2fs] %s %.1f Hz Q %.1f -> %.0f dB (larsen %.1f Hz, écart %.2f)\n", frameCounter / frameRate,
                                            off < 0.2f ? "creuse" : "élargit", nt.freq, nt.q, nt.depthDb, fo, off);
                }
                if (! forever && frameCounter >= nt.holdUntil)
                    nt.depthDb = juce::jmin (0.0f, nt.depthDb + releasePerFrame);
                nt.targetDb = amount <= 0.0f ? 0.0f : nt.depthDb;
                if (nt.depthDb > -0.2f && nt.gainDb > -0.2f && frameCounter >= nt.holdUntil) { nt.active = false; nt.gainDb = 0.0f; }
            }
            for (int i = 0; i < maxNotches; ++i)
            {
                notchView[(size_t) i].freq.store (notches[(size_t) i].active ? notches[(size_t) i].freq : 0.0f, std::memory_order_relaxed);
                notchView[(size_t) i].db.store (notches[(size_t) i].gainDb, std::memory_order_relaxed);
                notchView[(size_t) i].q.store (notches[(size_t) i].q, std::memory_order_relaxed);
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
            const bool kill = vb (pKill);
            const float amount = kill ? juce::jmax (0.9f, v (pAmount) * 0.01f) : v (pAmount) * 0.01f;
            const float sens = kill ? 1.0f : v (pSens) * 0.01f;
            const float maxRed = kill ? juce::jmax (36.0f, v (pMax)) : v (pMax);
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
            const float norm = magNorm;
            const float dn = juce::jlimit (0.0f, 1.0f, v (pDenoise) * 0.01f);
            denoiseFloor = dbToGain (-18.0f * dn);                        // jusqu'à -18 dB entre les mots
            dnOpen  = (float) (1.0 - std::exp (-1.0 / (0.002 * frameRate)));
            dnClose = (float) (1.0 - std::exp (-1.0 / (0.080 * frameRate)));
            dnSlow  = (float) (1.0 - std::exp (-1.0 / (0.040 * frameRate)));
            dnFast  = (float) (1.0 - std::exp (-1.0 / (0.005 * frameRate)));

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

                // débruitage voix : plancher de bruit par case (statistique de minimum : descend tout de
                // suite, remonte lentement), gain de Wiener adouci, borné par le réglage
                if (denoiseFloor < 0.999f)
                {
                    for (int k = 1; k < K; ++k)
                    {
                        const float re = ch.spec[(size_t) (2 * k)], im = ch.spec[(size_t) (2 * k + 1)];
                        const float pw = re * re + im * im;
                        auto& ps = ch.pow[(size_t) k];
                        auto& sl = ch.powSlow[(size_t) k];
                        if (sl < 0.0f) sl = ps = pw;                              // premier passage
                        ps += dnFast * (pw - ps);                                 // ~5 ms
                        sl += dnSlow * (pw - sl);                                 // ~40 ms : estimation stable du fond
                        auto& nz = ch.noise[(size_t) k];
                        nz = sl < nz ? sl : nz * noiseUp;                         // suit le creux, remonte doucement
                        const float snr = ps / juce::jmax (1.0e-12f, 4.0f * nz);
                        const float g = juce::jlimit (denoiseFloor, 1.0f, 1.0f - 1.0f / juce::jmax (1.0f, snr));
                        auto& dg = ch.dnGain[(size_t) k];
                        dg += (g > dg ? dnOpen : dnClose) * (g - dg);            // s'ouvre vite (attaques), se ferme lentement
                    }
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
                    const bool loud = ch.magDb[(size_t) k] > -20.0f && prom > 20.0f;   // urgence : sifflement franc
                    red[(size_t) k] = juce::jmax (red[(size_t) k], s * p * (loud || kill ? 1.0f : specAllow[(size_t) k]));
                }
            }

            for (auto& a : specAllow) a *= specAllowDecay;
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
                const bool dnOn = denoiseFloor < 0.999f && ! listen;
                for (int k = 0; k <= K; ++k)
                {
                    float g = gains[(size_t) k];
                    if (dnOn && k > 0 && k < K)
                    {
                        // gain lissé sur les cases voisines (moins de « bruit musical »)
                        const float a = ch.dnGain[(size_t) (k - 1)], b = ch.dnGain[(size_t) k], c2 = k + 1 < K ? ch.dnGain[(size_t) (k + 1)] : b;
                        g *= 0.25f * a + 0.5f * b + 0.25f * c2;
                    }
                    ch.spec[(size_t) (2 * k)]     *= g;
                    ch.spec[(size_t) (2 * k + 1)] *= g;
                }
                fft->performRealOnlyInverseTransform (ch.spec.data());

                std::memmove (ch.outAcc.data(), ch.outAcc.data() + hop, sizeof (float) * (size_t) (N - hop));
                std::fill (ch.outAcc.begin() + (N - hop), ch.outAcc.end(), 0.0f);
                for (int i = N - L; i < N; ++i)
                    ch.outAcc[(size_t) i] += ch.spec[(size_t) i] * synWin[(size_t) i];   // synthèse courte : latence L

                std::memmove (ch.inFrame.data(), ch.inFrame.data() + hop, sizeof (float) * (size_t) (N - hop));
            }
        }

        struct Chan
        {
            std::vector<float> inFrame, outAcc, spec, prevPhase, prevDphi, stab, magDb, pow, powSlow, noise, dnGain;
        };

        std::array<Chan, 2> chans;
        std::unique_ptr<juce::dsp::FFT> fft;
        std::vector<float> window, synWin, pers, gains, red, specAllow;
        float magNorm = 0.0f, noiseUp = 1.0f, denoiseFloor = 1.0f, dnOpen = 0.5f, dnClose = 0.05f, dnSlow = 0.01f, dnFast = 0.1f;
        int L = 48;
        float specAllowDecay = 0.999f;
        int N = 256, hop = 64, order = 8, pos = 0;
        std::atomic<float> *pAmount, *pSens, *pMax, *pReact, *pRec, *pLo, *pHi, *pListen, *pMode, *pXover, *pHold, *pKill = nullptr, *pDenoise = nullptr;
        std::unique_ptr<juce::dsp::FFT> detFft;
        std::vector<float> detWin, detRing, detSpec, detPrevPhase, detMag, detIf, detProm, detMagHist, detIfHist;
        std::vector<double> detCum;
        std::vector<uint8_t> detEvid;
        std::vector<int> lastRise, lastRiseLoose;
        static constexpr int histLen = 64;
        int histPos = 0;
        int detN = 2048, detHop = 128, detPos = 0, detCount = 0, frameCounter = 0, lastMode = -1;
        std::array<Notch, maxNotches> notches;
    public:
        bool debug = false;
    };
}
