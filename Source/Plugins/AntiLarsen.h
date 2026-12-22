#pragma once

#include "BalProcessor.h"

namespace bal
{
    /** Détecteur de larsen : FFT 4096 / hop 1024 sur un chemin d'analyse séparé
        (le signal audio ne subit aucune latence). Un pic est considéré comme larsen s'il est
        - très émergent par rapport à son voisinage (rapport crête/moyenne),
        - stable en fréquence et persistant sur plusieurs trames,
        - stable ou croissant en niveau,
        - sans structure harmonique (une note chantée/jouée a des harmoniques, un larsen non). */
    class FeedbackDetector
    {
    public:
        static constexpr int order = 12, N = 1 << order, hop = N / 4;
        static constexpr int numDisplayPoints = 256;

        FeedbackDetector() : fft (order)
        {
            fifo.assign (N, 0.0f);
            window.resize (N);
            fftData.assign ((size_t) N * 2, 0.0f);
            magDb.assign ((size_t) N / 2 + 1, -120.0f);
            for (int i = 0; i < N; ++i)
                window[(size_t) i] = 0.5f - 0.5f * std::cos (2.0f * juce::MathConstants<float>::pi * (float) i / (float) N);
            for (auto& d : display) d.store (-120.0f);
        }

        void reset()
        {
            std::fill (fifo.begin(), fifo.end(), 0.0f);
            fifoPos = 0; hopCounter = 0;
            for (auto& t : tracks) t.active = false;
        }

        struct Settings { float parThresh = 15, minLevel = -50; int persistence = 6; bool detectEnabled = true; };

        /** Pousse des échantillons ; appelle onDetect(freqHz) pour chaque larsen confirmé. */
        template <typename Fn>
        void push (const float* x, int n, double sr, const Settings& s, Fn&& onDetect)
        {
            for (int i = 0; i < n; ++i)
            {
                fifo[(size_t) fifoPos] = x[i];
                fifoPos = (fifoPos + 1) & (N - 1);
                if (++hopCounter >= hop)
                {
                    hopCounter = 0;
                    analyse (sr, s, onDetect);
                }
            }
        }

        std::array<std::atomic<float>, numDisplayPoints> display;

    private:
        template <typename Fn>
        void analyse (double sr, const Settings& s, Fn&& onDetect)
        {
            for (int i = 0; i < N; ++i)
                fftData[(size_t) i] = fifo[(size_t) ((fifoPos + i) & (N - 1))] * window[(size_t) i];
            std::fill (fftData.begin() + N, fftData.end(), 0.0f);
            fft.performFrequencyOnlyForwardTransform (fftData.data(), true);

            const float norm = 4.0f / (float) N;
            for (int k = 0; k <= N / 2; ++k)
                magDb[(size_t) k] = 20.0f * std::log10 (fftData[(size_t) k] * norm + 1.0e-9f);

            const double binHz = sr / N;
            // spectre d'affichage (log, 20 Hz - 20 kHz)
            for (int p = 0; p < numDisplayPoints; ++p)
            {
                const double f = 20.0 * std::pow (1000.0, (double) p / (numDisplayPoints - 1));
                const int k = juce::jlimit (1, N / 2 - 1, (int) std::round (f / binHz));
                const float old = display[(size_t) p].load (std::memory_order_relaxed);
                display[(size_t) p].store (juce::jmax (magDb[(size_t) k], old - 3.0f), std::memory_order_relaxed);
            }

            struct Cand { float freq, level, par; };
            Cand cands[16]; int numCands = 0;

            const int kmin = juce::jmax (3, (int) std::ceil (60.0 / binHz));
            const int kmax = juce::jmin (N / 2 - 3, (int) (juce::jmin (16000.0, sr * 0.45) / binHz));

            auto localPar = [&] (int k)
            {
                double sum = 0; int cnt = 0;
                for (int j = k - 40; j <= k + 40; ++j)
                {
                    if (j < 1 || j > N / 2 - 1 || std::abs (j - k) < 6) continue;
                    sum += magDb[(size_t) j]; ++cnt;
                }
                return cnt > 0 ? magDb[(size_t) k] - (float) (sum / cnt) : 0.0f;
            };

            auto peakNear = [&] (int k, float& lvl)
            {
                if (k < 2 || k > N / 2 - 2) return false;
                int best = k;
                for (int j = k - 2; j <= k + 2; ++j) if (magDb[(size_t) j] > magDb[(size_t) best]) best = j;
                lvl = magDb[(size_t) best];
                return true;
            };

            for (int k = kmin; k <= kmax && numCands < 16; ++k)
            {
                const float b = magDb[(size_t) k];
                if (b < s.minLevel) continue;
                if (! (b > magDb[(size_t) k - 1] && b >= magDb[(size_t) k + 1] && b > magDb[(size_t) k - 2] && b >= magDb[(size_t) k + 2]))
                    continue;
                const float par = localPar (k);
                if (par < s.parThresh) continue;

                // rejet des sons harmoniques (voix / instruments tenus)
                bool musical = false;
                // le pic appartient-il à une série harmonique ? (multiples 2f, 3f ou sous-harmoniques f/2..f/6)
                for (double h : { 2.0, 3.0, 1.0 / 2, 1.0 / 3, 1.0 / 4, 1.0 / 5, 1.0 / 6 })
                {
                    float lvl;
                    const int kh = (int) std::round (k * h);
                    if (kh < 3 || std::abs (kh - k) < 3 || ! peakNear (kh, lvl)) continue;
                    if (lvl > b - 25.0f && localPar (kh) > s.parThresh - 6.0f) { musical = true; break; }
                }
                if (musical) continue;

                const float a = magDb[(size_t) k - 1], c = magDb[(size_t) k + 1];
                const float denom = a - 2.0f * b + c;
                const float pOff = std::abs (denom) > 1.0e-6f ? juce::jlimit (-0.5f, 0.5f, 0.5f * (a - c) / denom) : 0.0f;
                cands[numCands++] = { (float) ((k + pOff) * binHz), b, par };
            }

            // suivi temporel
            bool matched[16] = {};
            for (auto& t : tracks)
            {
                if (! t.active) continue;
                int best = -1;
                for (int i = 0; i < numCands; ++i)
                {
                    const float tol = juce::jmax ((float) binHz * 2.0f, t.freq * 0.015f);
                    if (! matched[i] && std::abs (cands[i].freq - t.freq) < tol) { best = i; break; }
                }
                if (best < 0)
                {
                    if (++t.missed > 2) t.active = false;
                    continue;
                }
                matched[best] = true;
                t.freq = 0.5f * (t.freq + cands[best].freq);
                t.lastDb = cands[best].level;
                t.missed = 0;
                if (++t.count >= s.persistence && t.lastDb >= t.firstDb - 2.0f)
                {
                    if (s.detectEnabled) onDetect (t.freq);
                    t.count = s.persistence / 2; // doit se reconfirmer pour creuser davantage
                    t.firstDb = t.lastDb;
                }
            }
            for (int i = 0; i < numCands; ++i)
            {
                if (matched[i]) continue;
                for (auto& t : tracks)
                    if (! t.active) { t = { cands[i].freq, cands[i].level, cands[i].level, 1, 0, true }; break; }
            }
        }

        juce::dsp::FFT fft;
        std::vector<float> fifo, window, fftData, magDb;
        int fifoPos = 0, hopCounter = 0;
        struct Track { float freq = 0, firstDb = 0, lastDb = 0; int count = 0, missed = 0; bool active = false; };
        std::array<Track, 24> tracks {};
    };

    //==========================================================================
    /** BAL AntiLarsen — suppression automatique de larsen par filtres notch étroits.
        Mono ou stéréo (lié : un banc commun / délié : un banc par canal). Zéro latence audio. */
    class AntiLarsen : public BalProcessor
    {
    public:
        static constexpr int maxNotches = 12;

        static APVTS::ParameterLayout createLayout()
        {
            APVTS::ParameterLayout l;
            auto d = makeGroup ("det", "Detection");
            d->addChild (makeFloat  ("par", "Detect Thresh", 6.0f, 30.0f, 15.0f, 0.0f, "dB", 0.5f));
            d->addChild (makeFloat  ("minlvl", "Min Level", -80.0f, -10.0f, -50.0f, 0.0f, "dBFS", 1.0f));
            d->addChild (makeChoice ("speed", "Speed", { "Slow", "Normal", "Fast" }, 1));
            d->addChild (makeChoice ("mode", "Mode", { "Auto", "Freeze" }, 0));
            d->addChild (makeBool   ("link", "Stereo Link", true));
            l.add (std::move (d));
            auto f = makeGroup ("flt", "Filters");
            f->addChild (makeFloat ("filters", "Max Filters", 1.0f, (float) maxNotches, 8.0f, 0.0f, "", 1.0f));
            f->addChild (makeFloat ("depth", "Max Depth", 3.0f, 30.0f, 18.0f, 0.0f, "dB", 0.5f));
            f->addChild (makeFloat ("q", "Notch Q", 4.0f, 60.0f, 25.0f, 15.0f));
            f->addChild (makeFloat ("release", "Release", 0.0f, 120.0f, 0.0f, 20.0f, "s"));
            f->addChild (makeBool  ("clear", "Clear (toggle)", false));
            l.add (std::move (f));
            return l;
        }

        AntiLarsen() : BalProcessor ("BAL AntiLarsen", createLayout())
        {
            pPar = raw ("par"); pMin = raw ("minlvl"); pSpeed = raw ("speed"); pMode = raw ("mode"); pLink = raw ("link");
            pFilters = raw ("filters"); pDepth = raw ("depth"); pQ = raw ("q"); pRel = raw ("release"); pClear = raw ("clear");
        }

        int getDisplayHeight() const override { return 180; }

        void prepare (double, int block) override
        {
            for (auto& b : banks) b.reset();
            mono.assign ((size_t) juce::jmax (block, 4096), 0.0f);
            lastClear = vb (pClear);
            timeSec = 0.0;
        }

        void process (juce::AudioBuffer<float>& buf, int nCh, int n) override
        {
            const bool clear = vb (pClear);
            if (clear != lastClear) { for (auto& b : banks) b.clearNotches(); lastClear = clear; }

            const bool link = vb (pLink) || nCh == 1;
            FeedbackDetector::Settings s;
            s.parThresh = v (pPar); s.minLevel = v (pMin);
            static constexpr int persistenceForSpeed[] = { 10, 6, 3 };
            s.persistence = persistenceForSpeed[juce::jlimit (0, 2, vi (pSpeed))];
            s.detectEnabled = vi (pMode) == 0;
            BankSettings bs { juce::jlimit (1, maxNotches, vi (pFilters)), v (pDepth), v (pQ), v (pRel), vi (pMode) == 1 };

            const double dt = n / sampleRate;
            timeSec += dt;

            if (link)
            {
                if ((int) mono.size() < n) return; // ne devrait jamais arriver
                for (int i = 0; i < n; ++i)
                {
                    float m = 0.0f;
                    for (int c = 0; c < nCh; ++c) m += buf.getReadPointer (c)[i];
                    mono[(size_t) i] = m / (float) nCh;
                }
                banks[0].detector.push (mono.data(), n, sampleRate, s, [&] (float f) { banks[0].trigger (f, bs, timeSec); });
                banks[0].update (bs, sampleRate, timeSec, dt);
                for (int c = 0; c < nCh; ++c) banks[0].processChannel (buf.getWritePointer (c), n, c);
                banks[1].clearNotches();
            }
            else
            {
                for (int c = 0; c < nCh; ++c)
                {
                    auto& b = banks[(size_t) c];
                    b.detector.push (buf.getReadPointer (c), n, sampleRate, s, [&] (float f) { b.trigger (f, bs, timeSec); });
                    b.update (bs, sampleRate, timeSec, dt);
                    b.processChannel (buf.getWritePointer (c), n, 0);
                }
            }

            int active = 0;
            for (auto& b : banks) for (auto& nt : b.notches) if (nt.used) ++active;
            activeNotches.store (active);
        }

        void paintDisplay (juce::Graphics& g, juce::Rectangle<float> r) override
        {
            g.setColour (juce::Colour (0xff15181d));
            g.fillRoundedRectangle (r, 4.0f);
            draw::grid (g, r, 30.0f);
            auto& det = banks[0].detector;
            juce::Path p;
            for (int i = 0; i < FeedbackDetector::numDisplayPoints; ++i)
            {
                const float x = r.getX() + r.getWidth() * (float) i / (FeedbackDetector::numDisplayPoints - 1);
                const float db = det.display[(size_t) i].load (std::memory_order_relaxed);
                const float y = juce::jmap (juce::jlimit (-100.0f, 0.0f, db), -100.0f, 0.0f, r.getBottom(), r.getY());
                if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
            }
            g.setColour (juce::Colour (0xff4fc3f7).withAlpha (0.7f));
            g.strokePath (p, juce::PathStrokeType (1.2f));

            g.setFont (10.0f);
            for (int bi = 0; bi < 2; ++bi)
                for (auto& nt : banks[(size_t) bi].notchView)
                {
                    const float f = nt.freq.load(), depth = nt.depth.load();
                    if (f <= 0.0f || depth <= 0.05f) continue;
                    const float x = draw::freqToX (f, r);
                    const float h = depth / 30.0f * r.getHeight();
                    g.setColour ((bi == 0 ? juce::Colour (0xffef5350) : juce::Colour (0xffffb74d)).withAlpha (0.8f));
                    g.fillRect (x - 1.5f, r.getY(), 3.0f, h);
                    g.drawText (juce::String (juce::roundToInt (f)), juce::Rectangle<float> (x - 25, r.getY() + h + 2, 50, 12), juce::Justification::centred);
                }
            g.setColour (juce::Colours::white.withAlpha (0.7f));
            g.drawText (BAL_TR ("Notches actifs : ") + juce::String (activeNotches.load()), r.reduced (6).removeFromTop (14), juce::Justification::topRight);
        }

        std::atomic<int> activeNotches { 0 };

    private:
        struct BankSettings { int maxFilters; float maxDepth, q, release; bool frozen; };

        struct Notch { bool used = false; float freq = 0, depthTarget = 0, depthCur = 0, lastDepth = -1; double lastTrigger = 0; };
        struct NotchView { std::atomic<float> freq { 0.0f }, depth { 0.0f }; };

        struct Bank
        {
            FeedbackDetector detector;
            std::array<Notch, maxNotches> notches;
            std::array<std::array<dsp::Biquad, 2>, maxNotches> filters;
            std::array<NotchView, maxNotches> notchView;

            void reset()
            {
                detector.reset();
                clearNotches();
            }

            void clearNotches()
            {
                for (size_t i = 0; i < notches.size(); ++i)
                {
                    notches[i] = {};
                    for (auto& f : filters[i]) f.reset();
                    notchView[i].freq.store (0.0f); notchView[i].depth.store (0.0f);
                }
            }

            void trigger (float f, const BankSettings& s, double now)
            {
                if (s.frozen) return;
                // notch existant à moins de 1/12 d'octave -> on creuse
                for (auto& nt : notches)
                    if (nt.used && std::abs (std::log2 (f / nt.freq)) < 1.0f / 12.0f)
                    {
                        nt.depthTarget = juce::jmin (s.maxDepth, nt.depthTarget + 3.0f);
                        nt.lastTrigger = now;
                        return;
                    }
                int used = 0;
                for (auto& nt : notches) used += nt.used ? 1 : 0;
                Notch* slot = nullptr;
                if (used < s.maxFilters)
                {
                    for (auto& nt : notches) if (! nt.used) { slot = &nt; break; }
                }
                else
                {
                    // remplace le plus ancien
                    for (auto& nt : notches)
                        if (nt.used && (slot == nullptr || nt.lastTrigger < slot->lastTrigger)) slot = &nt;
                }
                if (slot == nullptr) return;
                const size_t idx = (size_t) (slot - notches.data());
                *slot = { true, f, juce::jmin (s.maxDepth, 6.0f), 0.0f, -1.0f, now };
                for (auto& fl : filters[idx]) fl.reset();
            }

            float lastQ = -1.0f;
            void update (const BankSettings& s, double sr, double now, double dt)
            {
                int usedCount = 0;
                const bool qChanged = std::abs (s.q - lastQ) > 0.01f;   // largeur modifiée : les notchs déjà posés suivent
                lastQ = s.q;
                for (size_t i = 0; i < notches.size(); ++i)
                {
                    auto& nt = notches[i];
                    if (! nt.used) { notchView[i].depth.store (0.0f); continue; }
                    if (++usedCount > s.maxFilters) { nt.used = false; continue; }
                    nt.depthTarget = juce::jmin (nt.depthTarget, s.maxDepth);
                    if (! s.frozen && s.release > 0.0f && now - nt.lastTrigger > s.release)
                    {
                        nt.depthTarget -= (float) (2.0 * dt); // remontée lente de 2 dB/s
                        if (nt.depthTarget <= 0.0f && nt.depthCur <= 0.1f) { nt.used = false; continue; }
                    }
                    const float step = (float) (60.0 * dt); // déploiement rapide : 60 dB/s
                    nt.depthCur += juce::jlimit (-step, step, juce::jmax (0.0f, nt.depthTarget) - nt.depthCur);
                    if (std::abs (nt.depthCur - nt.lastDepth) > 0.05f || nt.lastDepth < 0 || qChanged)
                    {
                        const auto c = dsp::makeCoeffs (dsp::FilterType::bell, sr, nt.freq, s.q, -nt.depthCur);
                        for (auto& f : filters[i]) f.c = c;
                        nt.lastDepth = nt.depthCur;
                    }
                    notchView[i].freq.store (nt.freq);
                    notchView[i].depth.store (nt.depthCur);
                }
            }

            void processChannel (float* d, int n, int ch)
            {
                for (size_t i = 0; i < notches.size(); ++i)
                {
                    if (! notches[i].used) continue;
                    auto& f = filters[i][(size_t) ch];
                    for (int s = 0; s < n; ++s) d[s] = f.process (d[s]);
                }
            }
        };

        std::array<Bank, 2> banks;
        std::vector<float> mono;
        std::atomic<float> *pPar, *pMin, *pSpeed, *pMode, *pLink, *pFilters, *pDepth, *pQ, *pRel, *pClear;
        bool lastClear = false;
        double timeSec = 0.0;
    };
}
