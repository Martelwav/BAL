#pragma once

#include "BalProcessor.h"

namespace bal
{
    /** Réponses impulsionnelles (IR) livrées avec BAL Convolution.
        Les IR « BAL » sont calculées par BAL (bruit filtré en 3 bandes à décroissance propre,
        réflexions précoces discrètes, décorrélation stéréo) : libres de droits. */
    namespace ir
    {
        struct Recipe
        {
            const char* name;
            const char* credit;
            float rtLow, rtMid, rtHigh;   // temps de réverbération par bande (s)
            float buildupMs;              // montée de la queue diffuse
            int   erCount;                // réflexions précoces
            float erSpreadMs;
            float brightness;             // 0..1 : part d'aigus
            unsigned seed;
        };

        inline const std::vector<Recipe>& builtins()
        {
            static const std::vector<Recipe> list {
                { "Salle de concert (BAL)", "IR BAL (libre de droits)", 2.8f, 2.4f, 1.4f, 40.0f, 14, 80.0f, 0.55f, 11u },
                { "Plaque (BAL)",           "IR BAL (libre de droits)", 2.0f, 2.0f, 1.6f,  2.0f,  0,  0.0f, 0.80f, 23u },
                { "Chambre d'écho (BAL)",   "IR BAL (libre de droits)", 1.3f, 1.1f, 0.7f, 15.0f,  8, 30.0f, 0.60f, 37u },
                { "Théâtre (BAL)",          "IR BAL (libre de droits)", 1.6f, 1.3f, 0.8f, 25.0f, 12, 55.0f, 0.50f, 41u },
                { "Studio (BAL)",           "IR BAL (libre de droits)", 0.5f, 0.4f, 0.25f, 5.0f, 10, 20.0f, 0.55f, 53u },
                { "Cathédrale (BAL)",       "IR BAL (libre de droits)", 6.5f, 5.5f, 2.8f, 80.0f, 10, 120.0f, 0.45f, 67u },
            };
            return list;
        }

        /** Génère une IR stéréo à la fréquence d'échantillonnage demandée. */
        inline juce::AudioBuffer<float> generate (const Recipe& r, double sr)
        {
            const int len = juce::jmax (64, (int) (sr * (double) r.rtLow * 1.05));
            juce::AudioBuffer<float> b (2, len);
            b.clear();
            const auto lpC = dsp::makeCoeffs (dsp::FilterType::highCut, sr, 400.0, 0.707, 0);
            const auto hpC = dsp::makeCoeffs (dsp::FilterType::lowCut, sr, 4000.0, 0.707, 0);
            const double kL = -6.9078 / ((double) r.rtLow * sr), kM = -6.9078 / ((double) r.rtMid * sr),
                         kH = -6.9078 / ((double) r.rtHigh * sr);
            const double build = juce::jmax (1.0, (double) r.buildupMs * 0.001 * sr);
            for (int c = 0; c < 2; ++c)
            {
                juce::Random rnd ((juce::int64) r.seed * 7919 + c * 104729);
                dsp::Biquad lp1, lp2, hp1, hp2;
                lp1.c = lp2.c = lpC; hp1.c = hp2.c = hpC;
                float* d = b.getWritePointer (c);
                for (int i = 0; i < len; ++i)
                {
                    const float x = (rnd.nextFloat() + rnd.nextFloat() - 1.0f);
                    const float lo = lp2.process (lp1.process (x));
                    const float hi = hp2.process (hp1.process (x));
                    const float mid = x - lo - hi;
                    const double t = (double) i;
                    const float env = (float) (1.0 - std::exp (-t / build));
                    d[i] = env * (lo * (float) std::exp (kL * t)
                                + mid * (float) std::exp (kM * t)
                                + hi * r.brightness * 1.6f * (float) std::exp (kH * t));
                }
                // réflexions précoces : impulsions discrètes, plus fortes que la queue au début
                juce::Random er ((juce::int64) r.seed * 31 + c * 17);
                for (int k = 0; k < r.erCount; ++k)
                {
                    const float tMs = 1.5f + r.erSpreadMs * std::pow ((float) (k + er.nextFloat()) / (float) r.erCount, 1.3f);
                    const int at = (int) (tMs * 0.001f * (float) sr);
                    if (at >= len - 4) continue;
                    const float g = (er.nextBool() ? 1.0f : -1.0f) * 2.2f * std::pow (0.82f, (float) k);
                    d[at] += g; d[at + 1] += 0.5f * g; d[at + 2] += 0.2f * g;   // légèrement adoucie
                }
            }
            return b;
        }
    }

    /** BAL Convolution — réverbe à convolution sans latence (convolution partitionnée non uniforme :
        tête traitée au bloc audio, queue en grandes partitions FFT). IR fournies ou fichier .wav. */
    class ConvReverb : public BalProcessor, private juce::Timer
    {
    public:
        static juce::StringArray irNames()
        {
            juce::StringArray s;
            for (auto& r : ir::builtins()) s.add (juce::String::fromUTF8 (r.name));
            s.add (juce::String::fromUTF8 ("Fichier .wav…"));
            return s;
        }

        static int fileIndex() { return (int) ir::builtins().size(); }

        static APVTS::ParameterLayout createLayout()
        {
            APVTS::ParameterLayout l;
            auto g = makeGroup ("ir", "IR");
            g->addChild (makeChoice ("ir", "IR", irNames(), 0));
            g->addChild (makeFloat ("length", "Length", 10.0f, 100.0f, 100.0f, 0.0f, "%"));
            g->addChild (makeFloat ("predelay", "Pre-Delay", 0.0f, 200.0f, 0.0f, 40.0f, "ms", 0.1f));
            l.add (std::move (g));
            auto t = makeGroup ("tone", "Tone");
            t->addChild (makeFloat ("lowcut", "Low Cut", 20.0f, 1000.0f, 80.0f, 150.0f, "Hz"));
            t->addChild (makeFloat ("highcut", "High Cut", 1000.0f, 20000.0f, 14000.0f, 8000.0f, "Hz"));
            t->addChild (makeFloat ("width", "Width", 0.0f, 150.0f, 100.0f, 0.0f, "%"));
            l.add (std::move (t));
            auto o = makeGroup ("out", "Output");
            o->addChild (makeFloat ("mix", "Dry / Wet", 0.0f, 100.0f, 25.0f, 0.0f, "%"));
            o->addChild (makeFloat ("output", "Output", -24.0f, 12.0f, 0.0f, 0.0f, "dB", 0.1f));
            l.add (std::move (o));
            return l;
        }

        ConvReverb() : BalProcessor ("BAL Convolution", createLayout()),
                       conv (juce::dsp::Convolution::NonUniform { headSize })
        {
            pIr = raw ("ir"); pLen = raw ("length"); pPre = raw ("predelay"); pLow = raw ("lowcut");
            pHigh = raw ("highcut"); pWidth = raw ("width"); pMix = raw ("mix"); pOut = raw ("output");
            startTimerHz (10);
        }

        ~ConvReverb() override { stopTimer(); }

        double getTailLengthSeconds() const override { return (double) irSeconds.load() + v (pPre) * 0.001; }

        int getDisplayHeight() const override { return 110; }

        /** Recharge l'IR choisie (thread message ou préparation, jamais le thread audio). */
        void reloadIr()
        {
            const int idx = vi (pIr);
            const float lenPct = v (pLen);
            const auto irPath = apvts.state.getProperty ("irFile").toString();
            // chemin d'un autre système (session Windows ouverte sur Mac) : IR absente, pas un chemin relatif
            const auto file = juce::File::isAbsolutePath (irPath) ? juce::File (irPath) : juce::File();
            juce::AudioBuffer<float> b;
            double bsr = sampleRate;
            juce::String nm, credit;
            if (idx < fileIndex())
            {
                const auto& r = ir::builtins()[(size_t) idx];
                b = ir::generate (r, sampleRate);
                nm = juce::String::fromUTF8 (r.name); credit = juce::String::fromUTF8 (r.credit);
            }
            else if (file.existsAsFile())
            {
                juce::AudioFormatManager fm;
                fm.registerBasicFormats();
                if (std::unique_ptr<juce::AudioFormatReader> rd { fm.createReaderFor (file) })
                {
                    const int n = (int) std::min<juce::int64> (rd->lengthInSamples, (juce::int64) (rd->sampleRate * 20.0));
                    b.setSize (2, n);
                    b.clear();
                    rd->read (&b, 0, n, 0, true, true);   // un fichier mono est copié sur les 2 canaux
                    bsr = rd->sampleRate;
                    nm = file.getFileName();
                    credit = BAL_TR ("Fichier utilisateur");
                }
            }
            if (b.getNumSamples() == 0) { nm = BAL_TR ("Aucune IR (cliquez pour charger un .wav)"); b.setSize (2, 1); b.clear(); b.setSample (0, 0, 1.0f); b.setSample (1, 0, 1.0f); }

            // Longueur : fondu de la fin de l'IR
            if (lenPct < 99.5f && b.getNumSamples() > 64)
            {
                const int keep = juce::jmax (64, (int) (b.getNumSamples() * lenPct * 0.01f));
                const int fade = juce::jmax (32, keep / 3);
                for (int c = 0; c < b.getNumChannels(); ++c)
                {
                    float* d = b.getWritePointer (c);
                    for (int i = keep - fade; i < keep; ++i)
                    {
                        const float x = (float) (i - (keep - fade)) / (float) fade;
                        d[i] *= 0.5f * (1.0f + std::cos (juce::MathConstants<float>::pi * x));
                    }
                }
                b.setSize (b.getNumChannels(), keep, true);
            }

            // aperçu pour l'affichage (enveloppe en dB)
            {
                const int cols = 200, n = b.getNumSamples();
                std::vector<float> env ((size_t) cols, -90.0f);
                for (int k = 0; k < cols; ++k)
                {
                    const int a = k * n / cols, e = juce::jmax (a + 1, (k + 1) * n / cols);
                    float m = 0.0f;
                    for (int c = 0; c < b.getNumChannels(); ++c)
                        m = juce::jmax (m, b.getMagnitude (c, a, juce::jmin (n, e) - a));
                    env[(size_t) k] = m;
                }
                const float peak = juce::jmax (1.0e-9f, *std::max_element (env.begin(), env.end()));
                for (auto& x : env) x = juce::Decibels::gainToDecibels (x / peak, -90.0f);
                const juce::ScopedLock sl (displayLock);
                displayEnv = std::move (env);
                displayName = nm;
                displayCredit = credit;
            }

            irSeconds.store ((float) (b.getNumSamples() / juce::jmax (1.0, bsr)));
            loadedIdx = idx; loadedLen = lenPct; loadedFile = irPath; loadedSr = sampleRate;
            conv.loadImpulseResponse (std::move (b), bsr, juce::dsp::Convolution::Stereo::yes,
                                      juce::dsp::Convolution::Trim::no, juce::dsp::Convolution::Normalise::yes);
        }

        void loadFile (const juce::File& f)
        {
            apvts.state.setProperty ("irFile", f.getFullPathName(), nullptr);
            setParamFromUi ("ir", (float) fileIndex());
            reloadIr();
        }

        void prepare (double sr, int block) override
        {
            maxBlock = juce::jmax (16, block);
            reloadIr();
            conv.prepare ({ sr, (juce::uint32) maxBlock, 2 });
            conv.reset();
            wet.setSize (2, maxBlock);
            preBuf.assign (2, std::vector<float> ((size_t) juce::nextPowerOfTwo ((int) (0.21 * sr) + 4), 0.0f));
            preMask = (int) preBuf[0].size() - 1;
            prePos = 0;
            for (auto& f : lowF) f.reset();
            for (auto& f : highF) f.reset();
            lastLow = lastHigh = -1.0f;
            curMix = v (pMix) * 0.01f;
            curOut = dbToGain (v (pOut));
        }

        /** PANIC : queue coupée net, l'IR reste chargée. */
        void reset() override
        {
            conv.reset();
            for (auto& b : preBuf) std::fill (b.begin(), b.end(), 0.0f);
            for (auto& f : lowF) f.reset();
            for (auto& f : highF) f.reset();
        }

        void process (juce::AudioBuffer<float>& buf, int nCh, int n) override
        {
            if (preBuf.empty()) return;
            const double sr = sampleRate;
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
            const int pre = juce::jlimit (0, preMask - 1, (int) (v (pPre) * 0.001 * sr));
            const float width = v (pWidth) * 0.01f;
            const float targetMix = v (pMix) * 0.01f, targetOut = dbToGain (v (pOut));
            const float mixStep = (targetMix - curMix) / (float) juce::jmax (1, n);
            const float outStep = (targetOut - curOut) / (float) juce::jmax (1, n);

            for (int start = 0; start < n; start += maxBlock)
            {
                const int m = juce::jmin (maxBlock, n - start);
                float* L = buf.getWritePointer (0) + start;
                float* R = nCh > 1 ? buf.getWritePointer (1) + start : nullptr;
                float* wl = wet.getWritePointer (0);
                float* wr = wet.getWritePointer (1);
                for (int i = 0; i < m; ++i)
                {
                    preBuf[0][(size_t) prePos] = L[i];
                    preBuf[1][(size_t) prePos] = R != nullptr ? R[i] : L[i];
                    const int rp = (prePos - pre) & preMask;
                    wl[i] = preBuf[0][(size_t) rp];
                    wr[i] = preBuf[1][(size_t) rp];
                    prePos = (prePos + 1) & preMask;
                }
                juce::dsp::AudioBlock<float> blk (wet.getArrayOfWritePointers(), 2, (size_t) m);
                conv.process (juce::dsp::ProcessContextReplacing<float> (blk));

                for (int i = 0; i < m; ++i)
                {
                    float a = highF[0].process (lowF[0].process (wl[i])) * wetGain;
                    float b = highF[1].process (lowF[1].process (wr[i])) * wetGain;
                    const float mid = 0.5f * (a + b), sd = 0.5f * (a - b) * width;
                    a = mid + sd; b = mid - sd;
                    curMix += mixStep; curOut += outStep;
                    const float dryG = juce::jmin (1.0f, 2.0f * (1.0f - curMix));
                    const float wetG = juce::jmin (1.0f, 2.0f * curMix);
                    if (R != nullptr)
                    {
                        L[i] = (L[i] * dryG + a * wetG) * curOut;
                        R[i] = (R[i] * dryG + b * wetG) * curOut;
                    }
                    else
                        L[i] = (L[i] * dryG + 0.5f * (a + b) * wetG) * curOut;
                }
            }
            curMix = targetMix; curOut = targetOut;
        }

        //======================================================================
        void paintDisplay (juce::Graphics& g, juce::Rectangle<float> r) override
        {
            g.setGradientFill (juce::ColourGradient (juce::Colour (0xff10141b), 0, r.getY(), juce::Colour (0xff0b0e13), 0, r.getBottom(), false));
            g.fillRoundedRectangle (r, 6.0f);
            g.setColour (juce::Colour (0x303fd8f2));
            g.drawRoundedRectangle (r, 6.0f, 1.0f);
            std::vector<float> env;
            juce::String nm, credit;
            {
                const juce::ScopedLock sl (displayLock);
                env = displayEnv; nm = displayName; credit = displayCredit;
            }
            auto plot = r.reduced (8.0f, 6.0f).withTrimmedTop (30.0f);
            if (! env.empty())
            {
                juce::Path p;
                p.startNewSubPath (plot.getX(), plot.getBottom());
                for (size_t k = 0; k < env.size(); ++k)
                {
                    const float x = plot.getX() + plot.getWidth() * (float) k / (float) (env.size() - 1);
                    const float y = juce::jmap (juce::jlimit (-60.0f, 0.0f, env[k]), -60.0f, 0.0f, plot.getBottom(), plot.getY());
                    p.lineTo (x, y);
                }
                p.lineTo (plot.getRight(), plot.getBottom());
                p.closeSubPath();
                g.setGradientFill (juce::ColourGradient (juce::Colour (0x663fd8f2), 0, plot.getY(), juce::Colour (0x10b45cff), 0, plot.getBottom(), false));
                g.fillPath (p);
            }
            g.setColour (juce::Colours::white.withAlpha (0.9f));
            g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
            auto top = r.reduced (10.0f, 6.0f).removeFromTop (16.0f);
            g.drawText (nm + "  (" + juce::String (irSeconds.load(), 2) + " s)", top, juce::Justification::left);
            g.setColour (juce::Colours::white.withAlpha (0.5f));
            g.setFont (juce::FontOptions (11.0f));
            g.drawText (credit, r.reduced (10.0f, 6.0f).withTrimmedTop (16.0f).removeFromTop (14.0f), juce::Justification::left);
            g.drawText (BAL_TR ("Cliquer : charger un fichier .wav"), top, juce::Justification::right);
        }

        void displayMouse (const juce::MouseEvent&, juce::Rectangle<float>, bool isDown) override
        {
            if (! isDown) return;
            chooser = std::make_unique<juce::FileChooser> (BAL_TR ("Choisir une réponse impulsionnelle"),
                                                           juce::File (apvts.state.getProperty ("irFile").toString()),
                                                           "*.wav;*.aif;*.aiff;*.flac");
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [this] (const juce::FileChooser& fc)
                                  {
                                      const auto f = fc.getResult();
                                      if (f.existsAsFile()) loadFile (f);
                                  });
        }

        /** Gain appliqué à l'effet après la normalisation de l'IR par JUCE (niveau voisin du direct). */
        float wetGain = 8.0f;   // mesuré : la normalisation JUCE laisse l'effet ~18 dB sous le direct

    private:
        void timerCallback() override
        {
            if (vi (pIr) != loadedIdx || std::abs (v (pLen) - loadedLen) > 0.01f || sampleRate != loadedSr
                || (vi (pIr) == fileIndex() && apvts.state.getProperty ("irFile").toString() != loadedFile))
                reloadIr();
        }

        static constexpr int headSize = 1024;
        std::atomic<float> *pIr, *pLen, *pPre, *pLow, *pHigh, *pWidth, *pMix, *pOut;
        juce::dsp::Convolution conv;
        juce::AudioBuffer<float> wet;
        int maxBlock = 512;
        std::vector<std::vector<float>> preBuf;
        int preMask = 0, prePos = 0;
        std::array<dsp::Biquad, 2> lowF, highF;
        float lastLow = -1, lastHigh = -1, curMix = 0.25f, curOut = 1.0f;
        int loadedIdx = -1;
        float loadedLen = -1.0f;
        double loadedSr = 0.0;
        juce::String loadedFile;
        std::atomic<float> irSeconds { 0.0f };
        juce::CriticalSection displayLock;
        std::vector<float> displayEnv;
        juce::String displayName, displayCredit;
        std::unique_ptr<juce::FileChooser> chooser;
    };
}
