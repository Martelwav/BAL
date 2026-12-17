#pragma once

#include "BalProcessor.h"

namespace bal
{
    //==========================================================================
    /** BAL Comp — compresseur feed-forward, genou doux, détection crête/RMS,
        filtre passe-haut de sidechain, mix parallèle, makeup auto. Zéro latence. */
    class Compressor : public BalProcessor
    {
    public:
        static APVTS::ParameterLayout createLayout()
        {
            APVTS::ParameterLayout l;
            auto g = makeGroup ("main", "Compressor");
            g->addChild (makeFloat ("thresh", "Threshold", -60.0f, 0.0f, -18.0f, 0.0f, "dB", 0.1f));
            g->addChild (makeFloat ("ratio", "Ratio", 1.0f, 20.0f, 4.0f, 4.0f, ":1"));
            g->addChild (makeFloat ("knee", "Knee", 0.0f, 24.0f, 6.0f, 0.0f, "dB"));
            g->addChild (makeFloat ("attack", "Attack", 0.05f, 200.0f, 10.0f, 10.0f, "ms"));
            g->addChild (makeFloat ("release", "Release", 5.0f, 2000.0f, 150.0f, 150.0f, "ms"));
            g->addChild (makeChoice ("detector", "Detector", { "Peak", "RMS" }, 0));
            l.add (std::move (g));
            auto o = makeGroup ("out", "Output");
            o->addChild (makeFloat ("schpf", "SC HPF", 20.0f, 500.0f, 20.0f, 100.0f, "Hz"));
            o->addChild (makeFloat ("makeup", "Makeup", -12.0f, 24.0f, 0.0f, 0.0f, "dB", 0.1f));
            o->addChild (makeBool  ("automakeup", "Auto Makeup", false));
            o->addChild (makeFloat ("mix", "Mix", 0.0f, 100.0f, 100.0f, 0.0f, "%"));
            o->addChild (makeBool  ("link", "Stereo Link", true));
            l.add (std::move (o));
            return l;
        }

        Compressor() : BalProcessor ("BAL Comp", createLayout())
        {
            pThresh = raw ("thresh"); pRatio = raw ("ratio"); pKnee = raw ("knee"); pAtt = raw ("attack");
            pRel = raw ("release"); pDet = raw ("detector"); pHpf = raw ("schpf"); pMakeup = raw ("makeup");
            pAuto = raw ("automakeup"); pMix = raw ("mix"); pLink = raw ("link");
        }

        bool showsGainReduction() const override { return true; }
        int getDisplayHeight() const override { return 120; }

        void prepare (double, int) override
        {
            for (auto& h : hpf) h.reset();
            for (auto& e : rmsEnv) e.reset();
            for (auto& s : smooth) s.reset();
            lastHpf = -1;
        }

        void process (juce::AudioBuffer<float>& buf, int nCh, int n) override
        {
            const float thresh = v (pThresh), ratio = v (pRatio), knee = v (pKnee);
            const bool rms = vi (pDet) == 1, link = vb (pLink);
            const float hpfF = v (pHpf);
            float makeup = v (pMakeup);
            if (vb (pAuto)) makeup += -thresh * (1.0f - 1.0f / ratio) * 0.5f;
            const float mkG = dbToGain (makeup), mix = v (pMix) * 0.01f;

            if (hpfF != lastHpf)
            {
                const auto c = dsp::makeCoeffs (dsp::FilterType::lowCut, sampleRate, hpfF, 0.707, 0);
                for (auto& h : hpf) h.c = c;
                lastHpf = hpfF;
            }
            for (auto& s : smooth) s.set (sampleRate, v (pAtt), v (pRel));
            for (auto& e : rmsEnv) e.set (sampleRate, 5.0, 5.0, true);

            float maxGr = 0.0f;
            for (int i = 0; i < n; ++i)
            {
                float det[2] = { 0, 0 };
                for (int c = 0; c < nCh; ++c)
                {
                    float x = buf.getReadPointer (c)[i];
                    if (hpfF > 21.0f) x = hpf[(size_t) c].process (x);
                    det[c] = rms ? rmsEnv[(size_t) c].process (x) : std::abs (x);
                }
                if (link || nCh == 1)
                {
                    const float d = nCh == 2 ? juce::jmax (det[0], det[1]) : det[0];
                    const float gr = smooth[0].process (dsp::compressorGainDb (gainToDb (d), thresh, ratio, knee));
                    const float g = dbToGain (gr) * mkG;
                    for (int c = 0; c < nCh; ++c)
                    {
                        auto* p = buf.getWritePointer (c);
                        p[i] = p[i] * (1.0f - mix) + p[i] * g * mix;
                    }
                    maxGr = juce::jmin (maxGr, gr);
                }
                else
                {
                    for (int c = 0; c < nCh; ++c)
                    {
                        const float gr = smooth[(size_t) c].process (dsp::compressorGainDb (gainToDb (det[c]), thresh, ratio, knee));
                        auto* p = buf.getWritePointer (c);
                        p[i] = p[i] * (1.0f - mix) + p[i] * dbToGain (gr) * mkG * mix;
                        maxGr = juce::jmin (maxGr, gr);
                    }
                }
            }
            grMeter.push (maxGr);
            lastGr.store (maxGr);
        }

        void paintDisplay (juce::Graphics& g, juce::Rectangle<float> r) override
        {
            // Courbe de transfert
            g.setColour (juce::Colour (0xff15181d));
            g.fillRoundedRectangle (r, 4.0f);
            auto sq = r.withSizeKeepingCentre (r.getHeight(), r.getHeight()).reduced (6);
            g.setColour (juce::Colours::white.withAlpha (0.08f));
            g.drawRect (sq);
            g.drawLine (sq.getX(), sq.getBottom(), sq.getRight(), sq.getY());
            juce::Path p;
            const float thresh = param ("thresh"), ratio = param ("ratio"), knee = param ("knee");
            for (float in = -60.0f; in <= 0.0f; in += 0.5f)
            {
                const float out = in + dsp::compressorGainDb (in, thresh, ratio, knee);
                const float x = sq.getX() + (in + 60.0f) / 60.0f * sq.getWidth();
                const float y = sq.getBottom() - (out + 60.0f) / 60.0f * sq.getHeight();
                if (in == -60.0f) p.startNewSubPath (x, y); else p.lineTo (x, y);
            }
            g.setColour (juce::Colour (0xff81c784));
            g.strokePath (p, juce::PathStrokeType (2.0f));
            g.setColour (juce::Colours::white.withAlpha (0.6f));
            g.setFont (11.0f);
            g.drawText ("GR " + juce::String (lastGr.load(), 1) + " dB", r.removeFromLeft (90).reduced (6), juce::Justification::topLeft);
        }

    private:
        std::atomic<float> *pThresh, *pRatio, *pKnee, *pAtt, *pRel, *pDet, *pHpf, *pMakeup, *pAuto, *pMix, *pLink;
        std::array<dsp::Biquad, 2> hpf;
        std::array<dsp::EnvelopeFollower, 2> rmsEnv;
        std::array<dsp::GainSmoother, 2> smooth;
        float lastHpf = -1;
        std::atomic<float> lastGr { 0.0f };
    };

    //==========================================================================
    /** BAL BusComp — compresseur de bus type "glue" VCA : ratios, attaques et
        relâchements à crans, release auto à double constante de temps. */
    class BusComp : public BalProcessor
    {
    public:
        static inline const float ratios[]   = { 1.5f, 2.0f, 4.0f, 10.0f };
        static inline const float attacks[]  = { 0.1f, 0.3f, 1.0f, 3.0f, 10.0f, 30.0f };
        static inline const float releases[] = { 100.0f, 300.0f, 600.0f, 1200.0f, -1.0f };
        static inline const float hpfs[]     = { 0.0f, 60.0f, 90.0f, 150.0f };

        static APVTS::ParameterLayout createLayout()
        {
            APVTS::ParameterLayout l;
            auto g = makeGroup ("main", "Bus Comp");
            g->addChild (makeFloat  ("thresh", "Threshold", -40.0f, 0.0f, -12.0f, 0.0f, "dB", 0.1f));
            g->addChild (makeChoice ("ratio", "Ratio", { "1.5:1", "2:1", "4:1", "10:1" }, 2));
            g->addChild (makeChoice ("attack", "Attack", { "0.1 ms", "0.3 ms", "1 ms", "3 ms", "10 ms", "30 ms" }, 4));
            g->addChild (makeChoice ("release", "Release", { "0.1 s", "0.3 s", "0.6 s", "1.2 s", "Auto" }, 4));
            l.add (std::move (g));
            auto o = makeGroup ("out", "Output");
            o->addChild (makeChoice ("schpf", "SC HPF", { "Off", "60 Hz", "90 Hz", "150 Hz" }, 0));
            o->addChild (makeFloat  ("makeup", "Makeup", 0.0f, 20.0f, 0.0f, 0.0f, "dB", 0.1f));
            o->addChild (makeFloat  ("mix", "Mix", 0.0f, 100.0f, 100.0f, 0.0f, "%"));
            l.add (std::move (o));
            return l;
        }

        BusComp() : BalProcessor ("BAL BusComp", createLayout())
        {
            pThresh = raw ("thresh"); pRatio = raw ("ratio"); pAtt = raw ("attack"); pRel = raw ("release");
            pHpf = raw ("schpf"); pMakeup = raw ("makeup"); pMix = raw ("mix");
        }

        bool showsGainReduction() const override { return true; }
        int getDisplayHeight() const override { return 175; }

        void prepare (double, int) override
        {
            for (auto& h : hpf) h.reset();
            fast.reset(); slow.reset(); detEnv.reset();
            lastHpf = -1;
        }

        void process (juce::AudioBuffer<float>& buf, int nCh, int n) override
        {
            const float thresh = v (pThresh);
            const float ratio = ratios[juce::jlimit (0, 3, vi (pRatio))];
            const float att = attacks[juce::jlimit (0, 5, vi (pAtt))];
            const float rel = releases[juce::jlimit (0, 4, vi (pRel))];
            const int hpfIdx = juce::jlimit (0, 3, vi (pHpf));
            const float mkG = dbToGain (v (pMakeup)), mix = v (pMix) * 0.01f;

            if (hpfIdx != lastHpf)
            {
                if (hpfIdx > 0)
                {
                    const auto c = dsp::makeCoeffs (dsp::FilterType::lowCut, sampleRate, hpfs[hpfIdx], 0.707, 0);
                    for (auto& h : hpf) h.c = c;
                }
                lastHpf = hpfIdx;
            }
            const bool autoRel = rel < 0.0f;
            fast.set (sampleRate, att, autoRel ? 120.0 : rel);
            slow.set (sampleRate, att, 1500.0);
            detEnv.set (sampleRate, 0.0, 8.0, true);

            float maxGr = 0.0f, inPk = 0.0f;
            for (int c = 0; c < nCh; ++c) inPk = juce::jmax (inPk, buf.getMagnitude (c, 0, n));
            for (int i = 0; i < n; ++i)
            {
                float d = 0.0f;
                for (int c = 0; c < nCh; ++c)
                {
                    float x = buf.getReadPointer (c)[i];
                    if (hpfIdx > 0) x = hpf[(size_t) c].process (x);
                    d = juce::jmax (d, std::abs (x));
                }
                const float level = detEnv.process (d) * 1.41f; // RMS -> équivalent crête
                const float target = dsp::compressorGainDb (gainToDb (level), thresh, ratio, 3.0f);
                float gr = fast.process (target);
                if (autoRel) gr = 0.6f * gr + 0.4f * slow.process (target);
                const float g = dbToGain (gr) * mkG;
                for (int c = 0; c < nCh; ++c)
                {
                    auto* p = buf.getWritePointer (c);
                    p[i] = p[i] * (1.0f - mix) + p[i] * g * mix;
                }
                maxGr = juce::jmin (maxGr, gr);
            }
            grMeter.push (maxGr);
            needle.store (maxGr);
            float outPk = 0.0f;
            for (int c = 0; c < nCh; ++c) outPk = juce::jmax (outPk, buf.getMagnitude (c, 0, n));
            inLevel.store (juce::jmax (inLevel.load (std::memory_order_relaxed), inPk), std::memory_order_relaxed);
            outLevel.store (juce::jmax (outLevel.load (std::memory_order_relaxed), outPk), std::memory_order_relaxed);
        }

        void paintDisplay (juce::Graphics& g, juce::Rectangle<float> r) override
        {
            // Vumètre néon : arc de réduction de gain (0 à -20 dB) avec aiguille lumineuse, mémoire de crête,
            // et barres d'entrée / sortie de chaque côté.
            const juce::Colour cyan (0xff3fd8f2), violet (0xffb45cff), red (0xffff4d6a), amber (0xfff2b53a);
            g.setGradientFill (juce::ColourGradient (juce::Colour (0xff121722), r.getCentreX(), r.getY(), juce::Colour (0xff080a0f), r.getCentreX(), r.getBottom(), false));
            g.fillRoundedRectangle (r, 8.0f);
            g.setColour (cyan.withAlpha (0.25f));
            g.drawRoundedRectangle (r.reduced (0.5f), 8.0f, 1.0f);

            // mesures lissées (interface)
            displayNeedle += (needle.load() - displayNeedle) * 0.35f;
            const float gr = juce::jlimit (-20.0f, 0.0f, displayNeedle);
            if (gr < peakGr || peakHoldFrames <= 0) { if (gr < peakGr) peakHoldFrames = 45; peakGr = juce::jmin (gr, peakGr + (peakHoldFrames <= 0 ? 0.4f : 0.0f)); }
            --peakHoldFrames;
            peakGr = juce::jmin (0.0f, peakGr);
            auto toDb = [] (float x) { return x > 1.0e-5f ? 20.0f * std::log10 (x) : -100.0f; };
            shownIn = juce::jmax (shownIn - 1.0f, toDb (inLevel.exchange (0.0f)));
            shownOut = juce::jmax (shownOut - 1.0f, toDb (outLevel.exchange (0.0f)));

            auto area = r.reduced (10.0f, 8.0f);
            auto leftBar = area.removeFromLeft (24.0f).reduced (4.0f, 0.0f);
            auto rightBar = area.removeFromRight (24.0f).reduced (4.0f, 0.0f);
            area.reduce (10.0f, 0.0f);

            auto levelBar = [&] (juce::Rectangle<float> b, float db, const char* label)
            {
                auto lab = b.removeFromBottom (12.0f);
                g.setColour (juce::Colour (0xff05070a)); g.fillRoundedRectangle (b, 3.0f);
                const float f = juce::jlimit (0.0f, 1.0f, (db + 48.0f) / 48.0f);
                auto fill = b.withTrimmedTop (b.getHeight() * (1.0f - f));
                if (fill.getHeight() > 0.5f)
                {
                    g.setGradientFill (juce::ColourGradient (red, 0, b.getY(), cyan, 0, b.getBottom(), false));
                    g.fillRoundedRectangle (fill.reduced (2.0f, 1.0f), 2.0f);
                    g.setColour (cyan.withAlpha (0.15f)); g.fillRoundedRectangle (fill, 3.0f);
                }
                g.setColour (juce::Colours::white.withAlpha (0.4f)); g.setFont (9.0f);
                g.drawText (label, lab.expanded (6.0f, 0.0f), juce::Justification::centred, false);
            };
            levelBar (leftBar, shownIn, "IN");
            levelBar (rightBar, shownOut, "OUT");

            // arc
            const float a0 = -1.25f, a1 = 1.25f;
            const float radius = juce::jmin (area.getWidth() * 0.5f / std::sin (a1) - 6.0f, area.getHeight() - 20.0f);
            const auto c = juce::Point<float> (area.getCentreX(), area.getY() + radius + 14.0f);   // 0 dB à gauche... -20 dB à droite
            auto angleFor = [&] (float db) { return juce::jmap (juce::jlimit (-20.0f, 0.0f, db), 0.0f, -20.0f, a0, a1); };
            auto colourFor = [&] (float db) { return db > -6.0f ? cyan.interpolatedWith (violet, -db / 6.0f) : violet.interpolatedWith (red, juce::jlimit (0.0f, 1.0f, (-db - 6.0f) / 10.0f)); };
            const int segs = 40;
            for (int k = 0; k < segs; ++k)
            {
                const float dbA = -20.0f * k / segs, dbB = -20.0f * (k + 1) / segs;
                const bool lit = dbB >= gr - 0.25f;
                juce::Path seg;
                seg.addCentredArc (c.x, c.y, radius, radius, 0.0f, angleFor (dbA) + 0.012f, angleFor (dbB) - 0.012f, true);
                const auto col = colourFor (dbA);
                if (lit)
                {
                    g.setColour (col.withAlpha (0.20f)); g.strokePath (seg, juce::PathStrokeType (14.0f));
                    g.setColour (col); g.strokePath (seg, juce::PathStrokeType (6.0f));
                }
                else
                {
                    g.setColour (col.withAlpha (0.12f)); g.strokePath (seg, juce::PathStrokeType (6.0f));
                }
            }
            // graduations
            g.setFont (10.0f);
            for (int db : { 0, -3, -6, -10, -15, -20 })
            {
                const float a = angleFor ((float) db);
                const auto dir = juce::Point<float> (std::sin (a), -std::cos (a));
                g.setColour (juce::Colours::white.withAlpha (0.35f));
                g.drawLine ({ c + dir * (radius - 9.0f), c + dir * (radius - 5.0f) }, 1.0f);
                g.setColour (juce::Colours::white.withAlpha (0.55f));
                g.drawText (juce::String (db), juce::Rectangle<float> (22, 11).withCentre (c + dir * (radius - 18.0f)), juce::Justification::centred);
            }
            // mémoire de crête
            if (peakGr < -0.2f)
            {
                const auto dir = juce::Point<float> (std::sin (angleFor (peakGr)), -std::cos (angleFor (peakGr)));
                g.setColour (amber); g.drawLine ({ c + dir * (radius - 4.0f), c + dir * (radius + 6.0f) }, 2.0f);
            }
            // aiguille néon
            {
                const auto dir = juce::Point<float> (std::sin (angleFor (gr)), -std::cos (angleFor (gr)));
                const juce::Line<float> ln (c, c + dir * (radius + 4.0f));
                const auto col = colourFor (gr);
                g.setColour (col.withAlpha (0.18f)); g.drawLine (ln, 7.0f);
                g.setColour (col.withAlpha (0.45f)); g.drawLine (ln, 3.5f);
                g.setColour (juce::Colours::white); g.drawLine (ln, 1.4f);
                g.setColour (col); g.fillEllipse (c.x - 5.0f, c.y - 5.0f, 10.0f, 10.0f);
            }
            // lecture numérique
            g.setColour (juce::Colours::white);
            g.setFont (juce::FontOptions (20.0f, juce::Font::bold));
            g.drawText (juce::String (gr, 1), juce::Rectangle<float> (90.0f, 22.0f).withCentre ({ c.x, c.y - radius * 0.42f }), juce::Justification::centred);
            g.setColour (juce::Colours::white.withAlpha (0.45f));
            g.setFont (9.5f);
            g.drawText ("GR dB", juce::Rectangle<float> (90.0f, 12.0f).withCentre ({ c.x, c.y - radius * 0.42f + 16.0f }), juce::Justification::centred);
        }

    private:
        std::atomic<float> *pThresh, *pRatio, *pAtt, *pRel, *pHpf, *pMakeup, *pMix;
        std::array<dsp::Biquad, 2> hpf;
        dsp::GainSmoother fast, slow;
        dsp::EnvelopeFollower detEnv;
        int lastHpf = -1;
        std::atomic<float> needle { 0.0f }, inLevel { 0.0f }, outLevel { 0.0f };
        float displayNeedle = 0.0f, peakGr = 0.0f, shownIn = -100.0f, shownOut = -100.0f;
        int peakHoldFrames = 0;
    };

    //==========================================================================
    /** BAL Gate — noise gate avec hystérésis, hold, range, filtres de clé et écoute de la clé. */
    class Gate : public BalProcessor
    {
    public:
        static APVTS::ParameterLayout createLayout()
        {
            APVTS::ParameterLayout l;
            auto g = makeGroup ("main", "Gate");
            g->addChild (makeFloat ("thresh", "Threshold", -80.0f, 0.0f, -40.0f, 0.0f, "dB", 0.1f));
            g->addChild (makeFloat ("range", "Range", -80.0f, 0.0f, -80.0f, 0.0f, "dB", 0.1f));
            g->addChild (makeFloat ("hyst", "Hysteresis", 0.0f, 12.0f, 4.0f, 0.0f, "dB"));
            g->addChild (makeFloat ("attack", "Attack", 0.05f, 50.0f, 0.5f, 2.0f, "ms"));
            g->addChild (makeFloat ("hold", "Hold", 0.0f, 500.0f, 50.0f, 80.0f, "ms"));
            g->addChild (makeFloat ("release", "Release", 5.0f, 2000.0f, 150.0f, 150.0f, "ms"));
            l.add (std::move (g));
            auto k = makeGroup ("key", "Key");
            k->addChild (makeFloat ("kh", "Key HPF", 20.0f, 2000.0f, 20.0f, 150.0f, "Hz"));
            k->addChild (makeFloat ("kl", "Key LPF", 1000.0f, 20000.0f, 20000.0f, 5000.0f, "Hz"));
            k->addChild (makeBool  ("listen", "Key Listen", false));
            l.add (std::move (k));
            return l;
        }

        Gate() : BalProcessor ("BAL Gate", createLayout())
        {
            pThresh = raw ("thresh"); pRange = raw ("range"); pHyst = raw ("hyst"); pAtt = raw ("attack");
            pHold = raw ("hold"); pRel = raw ("release"); pKh = raw ("kh"); pKl = raw ("kl"); pListen = raw ("listen");
        }

        bool showsGainReduction() const override { return true; }
        int getDisplayHeight() const override { return 40; }

        void prepare (double, int) override
        {
            for (auto& f : kh) f.reset();
            for (auto& f : kl) f.reset();
            env.reset(); gain = 0.0f; holdCounter = 0; open = false; lastKh = lastKl = -1;
        }

        void process (juce::AudioBuffer<float>& buf, int nCh, int n) override
        {
            const float thresh = v (pThresh), floorG = dbToGain (v (pRange)), hyst = v (pHyst);
            const float khF = v (pKh), klF = v (pKl);
            const bool listen = vb (pListen);
            const int holdSamples = (int) (v (pHold) * 0.001 * sampleRate);
            const float attC = (float) dsp::EnvelopeFollower::coefFor (v (pAtt), sampleRate);
            const float relC = (float) dsp::EnvelopeFollower::coefFor (v (pRel), sampleRate);
            env.set (sampleRate, 0.0, 2.0, false);

            if (khF != lastKh) { const auto c = dsp::makeCoeffs (dsp::FilterType::lowCut, sampleRate, khF, 0.707, 0); for (auto& f : kh) f.c = c; lastKh = khF; }
            if (klF != lastKl) { const auto c = dsp::makeCoeffs (dsp::FilterType::highCut, sampleRate, klF, 0.707, 0); for (auto& f : kl) f.c = c; lastKl = klF; }

            const float openLin = dbToGain (thresh), closeLin = dbToGain (thresh - hyst);
            float minG = 1.0f;
            for (int i = 0; i < n; ++i)
            {
                float key[2] = { 0, 0 }, d = 0.0f;
                for (int c = 0; c < nCh; ++c)
                {
                    float x = buf.getReadPointer (c)[i];
                    if (khF > 21.0f) x = kh[(size_t) c].process (x);
                    if (klF < 19900.0f) x = kl[(size_t) c].process (x);
                    key[c] = x;
                    d = juce::jmax (d, std::abs (x));
                }
                const float e = env.process (d);
                if (e >= openLin) { open = true; holdCounter = holdSamples; }
                else if (e < closeLin)
                {
                    if (holdCounter > 0) --holdCounter;
                    else open = false;
                }
                const float target = open ? 1.0f : floorG;
                gain = target + (target > gain ? attC : relC) * (gain - target);
                minG = juce::jmin (minG, gain);

                for (int c = 0; c < nCh; ++c)
                {
                    auto* p = buf.getWritePointer (c);
                    p[i] = listen ? key[c] : p[i] * gain;
                }
            }
            grMeter.push (gainToDb (minG));
            isOpen.store (open);
        }

        void paintDisplay (juce::Graphics& g, juce::Rectangle<float> r) override
        {
            const bool o = isOpen.load();
            g.setColour (o ? juce::Colour (0xff43a047) : juce::Colour (0xff3a1f1f));
            g.fillRoundedRectangle (r.reduced (2), 4.0f);
            g.setColour (juce::Colours::white);
            g.drawText (o ? "OPEN" : "CLOSED", r, juce::Justification::centred);
        }

    private:
        std::atomic<float> *pThresh, *pRange, *pHyst, *pAtt, *pHold, *pRel, *pKh, *pKl, *pListen;
        std::array<dsp::Biquad, 2> kh, kl;
        dsp::EnvelopeFollower env;
        float gain = 0.0f, lastKh = -1, lastKl = -1;
        int holdCounter = 0;
        bool open = false;
        std::atomic<bool> isOpen { false };
    };

    //==========================================================================
    /** BAL DeEsser — détection passe-haut ou passe-bande, mode bande partagée
        (crossover Linkwitz-Riley : seuls les aigus sont atténués, bandes en phase) ou large bande. */
    class DeEsser : public BalProcessor
    {
    public:
        static APVTS::ParameterLayout createLayout()
        {
            APVTS::ParameterLayout l;
            auto g = makeGroup ("main", "De-Esser");
            g->addChild (makeFloat  ("freq", "Frequency", 2000.0f, 12000.0f, 6000.0f, 5000.0f, "Hz"));
            g->addChild (makeFloat  ("thresh", "Threshold", -60.0f, 0.0f, -30.0f, 0.0f, "dB", 0.1f));
            g->addChild (makeFloat  ("range", "Range", 0.0f, 24.0f, 10.0f, 0.0f, "dB", 0.1f));
            g->addChild (makeFloat  ("release", "Release", 10.0f, 300.0f, 60.0f, 60.0f, "ms"));
            l.add (std::move (g));
            auto m = makeGroup ("mode", "Mode");
            m->addChild (makeChoice ("mode", "Mode", { "Split", "Wide" }, 0));
            m->addChild (makeChoice ("det", "Detection", { "High Pass", "Band Pass" }, 0));
            m->addChild (makeBool   ("listen", "Listen", false));
            l.add (std::move (m));
            return l;
        }

        DeEsser() : BalProcessor ("BAL DeEsser", createLayout())
        {
            pFreq = raw ("freq"); pThresh = raw ("thresh"); pRange = raw ("range"); pRel = raw ("release");
            pMode = raw ("mode"); pDet = raw ("det"); pListen = raw ("listen");
        }

        bool showsGainReduction() const override { return true; }

        void prepare (double, int) override
        {
            for (auto& f : det) f.reset();
            for (auto& f : split) f.reset();
            smooth.reset(); env.reset(); lastF = -1; lastDet = -1;
        }

        void process (juce::AudioBuffer<float>& buf, int nCh, int n) override
        {
            const float f = v (pFreq), thresh = v (pThresh), range = v (pRange);
            const bool splitMode = vi (pMode) == 0, listen = vb (pListen);
            const int detType = vi (pDet);
            if (f != lastF || detType != lastDet)
            {
                const auto dc = detType == 0 ? dsp::makeCoeffs (dsp::FilterType::lowCut, sampleRate, f, 0.707, 0)
                                             : dsp::makeCoeffs (dsp::FilterType::bandPass, sampleRate, f, 1.4, 0);
                for (auto& d : det) d.c = dc;
                for (auto& s : split) s.set (sampleRate, f * 0.7);
                lastF = f; lastDet = detType;
            }
            env.set (sampleRate, 0.0, 5.0, false);
            smooth.set (sampleRate, 0.5, v (pRel));

            float minGr = 0.0f;
            for (int i = 0; i < n; ++i)
            {
                float d = 0.0f, side[2] = { 0, 0 };
                for (int c = 0; c < nCh; ++c)
                {
                    side[c] = det[(size_t) c].process (buf.getReadPointer (c)[i]);
                    d = juce::jmax (d, std::abs (side[c]));
                }
                const float over = gainToDb (env.process (d)) - thresh;
                const float gr = smooth.process (-juce::jlimit (0.0f, range, over * 0.75f));
                const float g = dbToGain (gr);
                minGr = juce::jmin (minGr, gr);
                for (int c = 0; c < nCh; ++c)
                {
                    auto* p = buf.getWritePointer (c);
                    if (listen) { p[i] = side[c]; continue; }
                    if (splitMode)
                    {
                        float lo, hi; // crossover LR4 : bandes en phase, lo + hi = passe-tout
                        split[(size_t) c].split (p[i], lo, hi);
                        p[i] = lo + g * hi;
                    }
                    else p[i] *= g;
                }
            }
            grMeter.push (minGr);
        }

    private:
        std::atomic<float> *pFreq, *pThresh, *pRange, *pRel, *pMode, *pDet, *pListen;
        std::array<dsp::Biquad, 2> det;
        std::array<dsp::LR4, 2> split;
        dsp::EnvelopeFollower env;
        dsp::GainSmoother smooth;
        float lastF = -1;
        int lastDet = -1;
    };
}
