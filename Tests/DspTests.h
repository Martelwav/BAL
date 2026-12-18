#pragma once

#include "Plugins/InternalPlugins.h"
#include "Plugins/EQ8.h"
#include "Plugins/DynEQ4.h"
#include "Plugins/Dynamics.h"
#include "Plugins/MultiComp.h"
#include "Plugins/AntiLarsen.h"
#include "Plugins/DeFeed.h"
#include "Plugins/Exciter.h"
#include "Plugins/Reverb.h"
#include "Plugins/ConvReverb.h"
#include "Plugins/Delay.h"
#include "Plugins/CrashTestPlugin.h"
#include <iostream>

namespace baltest
{
    inline int failures = 0, passes = 0;

    inline void check (bool ok, const juce::String& what)
    {
        if (ok) { ++passes; std::cout << "  [OK]   " << what << "\n"; }
        else    { ++failures; std::cout << "  [FAIL] " << what << "\n"; }
    }

    constexpr double SR = 48000.0;
    constexpr int BS = 256;

    inline void setP (bal::BalProcessor& p, const juce::String& id, float plain)
    {
        auto* prm = p.apvts.getParameter (id);
        jassert (prm != nullptr);
        prm->setValueNotifyingHost (prm->convertTo0to1 (plain));
    }

    inline void prep (bal::BalProcessor& p, int ch = 2)
    {
        juce::AudioProcessor::BusesLayout l;
        const auto set = ch == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
        l.inputBuses.add (set); l.outputBuses.add (set);
        p.setBusesLayout (l);
        p.setRateAndBufferSizeDetails (SR, BS);
        p.prepareToPlay (SR, BS);
    }

    /** Fait passer `gen(sampleIndex, channel)` dans le plugin ; retourne le signal de sortie (canal 0). */
    template <typename Gen>
    std::vector<float> run (bal::BalProcessor& p, int numSamples, Gen&& gen, int ch = 2, float* maxAbs = nullptr, bool* finite = nullptr)
    {
        std::vector<float> out;
        out.reserve ((size_t) numSamples);
        juce::AudioBuffer<float> buf (ch, BS);
        juce::MidiBuffer midi;
        float mx = 0; bool fin = true;
        for (int pos = 0; pos < numSamples; pos += BS)
        {
            const int n = juce::jmin (BS, numSamples - pos);
            buf.setSize (ch, n, false, false, true);
            for (int c = 0; c < ch; ++c)
                for (int i = 0; i < n; ++i) buf.setSample (c, i, gen (pos + i, c));
            p.processBlock (buf, midi);
            for (int c = 0; c < ch; ++c)
                for (int i = 0; i < n; ++i)
                {
                    const float s = buf.getSample (c, i);
                    if (! std::isfinite (s)) fin = false;
                    mx = juce::jmax (mx, std::abs (s));
                }
            for (int i = 0; i < n; ++i) out.push_back (buf.getSample (0, i));
        }
        if (maxAbs) *maxAbs = mx;
        if (finite) *finite = fin;
        return out;
    }

    inline float rmsDb (const std::vector<float>& v, size_t from, size_t to)
    {
        double s = 0; to = std::min (to, v.size());
        for (size_t i = from; i < to; ++i) s += (double) v[i] * v[i];
        return bal::gainToDb ((float) std::sqrt (s / std::max<size_t> (1, to - from)));
    }

    inline auto sine (double f, float amp) { return [f, amp] (int i, int) { return amp * (float) std::sin (2.0 * juce::MathConstants<double>::pi * f * i / SR); }; }

    inline float toneGainDb (bal::BalProcessor& p, double f, float amp = 0.25f, double seconds = 1.0)
    {
        const int n = (int) (SR * seconds);
        auto out = run (p, n, sine (f, amp));
        return rmsDb (out, (size_t) n / 2, (size_t) n) - bal::gainToDb (amp / std::sqrt (2.0f));
    }

    inline void runReverbTests();

    inline void runDspTests()
    {
        std::cout << "\n== Banque de plugins BAL ==\n";
        juce::Random rnd (1234);

        // 1) Stabilité de tous les plugins, mono et stéréo
        for (auto& name : bal::InternalPlugins::getNames())
            for (int ch : { 1, 2 })
            {
                auto p = bal::InternalPlugins::create (name);
                prep (*p, ch);
                float mx = 0; bool fin = true;
                run (*p, (int) SR * 2, [&] (int i, int c) {
                    return 0.3f * (rnd.nextFloat() * 2 - 1) + 0.4f * (float) std::sin (0.07 * i + c);
                }, ch, &mx, &fin);
                check (fin && mx < 8.0f, name + (ch == 1 ? " mono" : " stereo") + BAL_TR (" : stable (crête ") + juce::String (mx, 2) + ")");

                // sauvegarde / rappel d'état
                juce::MemoryBlock mb;
                p->getStateInformation (mb);
                auto p2 = bal::InternalPlugins::create (name);
                p2->setStateInformation (mb.getData(), (int) mb.getSize());
                juce::MemoryBlock mb2;
                p2->getStateInformation (mb2);
                if (ch == 2) check (mb == mb2, name + BAL_TR (" : état sauvegardé = état restauré"));
            }

        // 2) EQ8
        {
            bal::EQ8 eq; prep (eq);
            for (int b = 1; b <= 8; ++b) setP (eq, "b" + juce::String (b) + "on", 0);
            setP (eq, "b3on", 1); setP (eq, "b3type", 0); setP (eq, "b3freq", 1000); setP (eq, "b3gain", 12); setP (eq, "b3q", 1);
            const float g1k = toneGainDb (eq, 1000), g100 = toneGainDb (eq, 100);
            check (std::abs (g1k - 12.0f) < 0.5f, "EQ8 cloche +12 dB @1 kHz : " + juce::String (g1k, 2) + " dB");
            check (std::abs (g100) < 0.7f, "EQ8 hors bande @100 Hz : " + juce::String (g100, 2) + " dB");
            setP (eq, "b3on", 0); setP (eq, "b1on", 1); setP (eq, "b1type", 3); setP (eq, "b1freq", 200); setP (eq, "b1slope", 3);
            const float g50 = toneGainDb (eq, 50);
            check (g50 < -40.0f, "EQ8 coupe-bas 48 dB/oct @200 Hz, 50 Hz : " + juce::String (g50, 1) + " dB");
            check (std::abs (eq.responseDb (1000) - 0.0) < 0.5, BAL_TR ("EQ8 courbe d'affichage cohérente"));
        }

        // 3) Compresseur : -6 dBFS crête, seuil -18, ratio 4, genou 0
        {
            bal::Compressor c; prep (c);
            setP (c, "thresh", -18); setP (c, "ratio", 4); setP (c, "knee", 0); setP (c, "attack", 1); setP (c, "release", 50);
            const int n = (int) SR;
            auto out = run (c, n, sine (1000, 0.5f));
            float pk = 0; for (int i = n / 2; i < n; ++i) pk = juce::jmax (pk, std::abs (out[(size_t) i]));
            const float pkDb = bal::gainToDb (pk);
            check (std::abs (pkDb - (-15.0f)) < 1.0f, BAL_TR ("Comp 4:1, entrée -6 dBFS -> sortie ") + juce::String (pkDb, 2) + BAL_TR (" dBFS (théorie -15)"));
        }

        // 4) Multibande : sans compression la somme est à plat
        {
            bal::MultiComp m; prep (m);
            for (int b = 1; b <= 4; ++b) setP (m, "m" + juce::String (b) + "thresh", 0);
            float worst = 0;
            for (double f : { 60.0, 150.0, 400.0, 1000.0, 3000.0, 5000.0, 9000.0 })
                worst = juce::jmax (worst, std::abs (toneGainDb (m, f, 0.1f, 0.5)));
            check (worst < 0.2f, BAL_TR ("MultiComp crossovers LR4 : somme plate (écart max ") + juce::String (worst, 3) + " dB)");
            setP (m, "m4thresh", -40); setP (m, "m4ratio", 10);
            const float gHigh = toneGainDb (m, 10000, 0.3f), gLow = toneGainDb (m, 80, 0.3f);
            check (gHigh < -10.0f && std::abs (gLow) < 1.0f, "MultiComp compresse la bande haute seulement (HF " + juce::String (gHigh, 1) + " dB, BF " + juce::String (gLow, 1) + " dB)");
        }

        // 5) Gate
        {
            bal::Gate g; prep (g);
            setP (g, "thresh", -30); setP (g, "range", -60);
            const float quiet = toneGainDb (g, 500, 0.003f);
            const float loud = toneGainDb (g, 500, 0.3f);
            check (quiet < -50.0f, BAL_TR ("Gate fermé sous le seuil : ") + juce::String (quiet, 1) + " dB");
            check (std::abs (loud) < 0.2f, "Gate ouvert au-dessus : " + juce::String (loud, 2) + " dB");
        }

        // 6) De-esser
        {
            bal::DeEsser d; prep (d);
            setP (d, "freq", 5000); setP (d, "thresh", -35); setP (d, "range", 12);
            const float s = toneGainDb (d, 8000, 0.3f), low = toneGainDb (d, 200, 0.3f);
            check (s < -6.0f, BAL_TR ("DeEsser réduit 8 kHz fort : ") + juce::String (s, 1) + " dB");
            check (std::abs (low) < 0.5f, "DeEsser laisse passer 200 Hz : " + juce::String (low, 2) + " dB");
        }

        // 7) EQ dynamique
        {
            bal::DynEQ4 d; prep (d);
            setP (d, "d1on", 0); setP (d, "d2on", 0); setP (d, "d4on", 0);
            setP (d, "d3on", 1); setP (d, "d3type", 0); setP (d, "d3freq", 2500); setP (d, "d3thresh", -30);
            setP (d, "d3ratio", 10); setP (d, "d3range", -12); setP (d, "d3gain", 0);
            const float loud = toneGainDb (d, 2500, 0.5f), quiet = toneGainDb (d, 2500, 0.005f);
            check (loud < -8.0f, BAL_TR ("DynEQ4 coupe la résonance forte : ") + juce::String (loud, 1) + " dB");
            check (std::abs (quiet) < 0.5f, BAL_TR ("DynEQ4 transparent à faible niveau : ") + juce::String (quiet, 2) + " dB");
        }

        // 8) Bus comp
        {
            bal::BusComp b; prep (b);
            setP (b, "thresh", -20);
            const float g = toneGainDb (b, 300, 0.5f);
            check (g < -4.0f, BAL_TR ("BusComp réduit un signal fort : ") + juce::String (g, 1) + " dB");
        }

        // 9) Anti-larsen : larsen simulé à 2,5 kHz qui monte dans un bruit faible
        {
            bal::AntiLarsen a; prep (a);
            juce::Random r (7);
            const int n = (int) (SR * 3);
            auto out = run (a, n, [&] (int i, int) {
                const float env = juce::jmin (1.0f, (float) i / (float) (SR * 0.5)); // montée en 0,5 s
                return 0.01f * (r.nextFloat() * 2 - 1) + 0.3f * env * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 2500.0 * i / SR);
            });
            const float lvl = rmsDb (out, (size_t) (n - SR / 2), (size_t) n);
            check (lvl < -20.0f, BAL_TR ("AntiLarsen écrase un larsen 2,5 kHz (-13 dBFS -> ") + juce::String (lvl, 1) + " dBFS RMS)");
            check (a.activeNotches.load() >= 1, "AntiLarsen : " + juce::String (a.activeNotches.load()) + BAL_TR (" notch(es) déployé(s)"));

            // une note musicale riche en harmoniques ne doit PAS être filtrée
            bal::AntiLarsen a2; prep (a2);
            auto out2 = run (a2, n, [&] (int i, int) {
                float s = 0; for (int h = 1; h <= 6; ++h) s += 0.15f / h * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * h * i / SR);
                return s;
            });
            check (a2.activeNotches.load() == 0, "AntiLarsen ignore une note tenue harmonique (notches : " + juce::String (a2.activeNotches.load()) + ")");
        }

        // 10) DeFeed : latence exacte et transparence à 0 %
        {
            bal::DeFeed d; prep (d);
            setP (d, "amount", 0); setP (d, "denoise", 0);
            juce::Random r (3);
            std::vector<float> in ((size_t) SR);
            for (auto& s : in) s = 0.3f * (r.nextFloat() * 2 - 1);
            auto out = run (d, (int) in.size(), [&] (int i, int) { return in[(size_t) i]; });
            const int lat = d.getLatencySamples();
            double err = 0, ref = 0;
            for (size_t i = 4096; i < in.size(); ++i) { const double e = out[i] - in[i - (size_t) lat]; err += e * e; ref += (double) in[i - (size_t) lat] * in[i - (size_t) lat]; }
            const float snr = (float) (10.0 * std::log10 (ref / juce::jmax (1.0e-20, err)));
            check (snr > 80.0f, BAL_TR ("DeFeed reconstruction parfaite à 0 % (latence ") + juce::String (lat) + BAL_TR (" éch., SNR ") + juce::String (snr, 1) + " dB)");

            // débruitage voix : bruit de fond seul atténué, voix (syllabes) quasi intacte
            {
                juce::Random rd (31);
                const int nn = (int) (SR * 4);
                std::vector<float> noise ((size_t) nn), voice ((size_t) nn);
                double ph = 0.0;
                for (int i = 0; i < nn; ++i)
                {
                    noise[(size_t) i] = 0.003f * (rd.nextFloat() * 2 - 1);          // souffle ~ -55 dBFS
                    const double t = i / SR;
                    const float env = (std::fmod (t, 0.5) < 0.3) ? 1.0f : 0.0f;    // syllabes de 300 ms
                    ph += 2.0 * juce::MathConstants<double>::pi * 180.0 / SR;
                    float v = 0; for (int h = 1; h <= 12; ++h) v += 0.2f / (float) h * (float) std::sin (h * ph);
                    voice[(size_t) i] = env * v;
                }
                auto measure = [&] (float dnPct, bool withVoice, int from, int to)
                {
                    bal::DeFeed dd; prep (dd);
                    setP (dd, "amount", 0); setP (dd, "denoise", dnPct);
                    auto o = run (dd, nn, [&] (int i, int) { return noise[(size_t) i] + (withVoice ? voice[(size_t) i] : 0.0f); });
                    const int lat = dd.getLatencySamples();
                    double e = 0; for (int i = from; i < to; ++i) e += (double) o[(size_t) (i + lat)] * o[(size_t) (i + lat)];
                    return 10.0 * std::log10 (e / juce::jmax (1, to - from) + 1.0e-20);
                };
                const int a = (int) (SR * 2), b = (int) (SR * 3.5);
                const double noiseOff = measure (0, false, a, b), noiseOn = measure (100, false, a, b);
                // pendant les syllabes (2,05 .. 2,25 s) : énergie de la voix conservée
                const int va = (int) (SR * 2.05), vb2 = (int) (SR * 2.25);
                const double voiceOff = measure (0, true, va, vb2), voiceOn = measure (100, true, va, vb2);
                check (noiseOn - noiseOff < -8.0,
                       juce::String (juce::CharPointer_UTF8 ("DeFeed débruitage 100 % : bruit de fond seul réduit de ")) + juce::String (noiseOff - noiseOn, 1) + " dB");
                check (std::abs (voiceOn - voiceOff) < 1.0,
                       juce::String (juce::CharPointer_UTF8 ("DeFeed débruitage 100 % : voix conservée (")) + juce::String (voiceOn - voiceOff, 2) + " dB)");
            }

            // mode notches : 0 latence, larsen grave à 250 Hz réduit, bruit intact
            {
                bal::DeFeed dn; prep (dn);
                setP (dn, "mode", 1); setP (dn, "amount", 100); setP (dn, "sens", 70);
                juce::Random rn (11);
                const int nn = (int) (SR * 4);
                std::vector<float> noise ((size_t) nn);
                for (auto& x : noise) x = 0.05f * (rn.nextFloat() * 2 - 1);
                auto outN = run (dn, nn, [&] (int i, int) { return noise[(size_t) i] + 0.3f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 250.0 * i / SR); });
                double re = 0, im = 0, nIn = 0, nOut = 0;
                for (int i = nn - (int) SR; i < nn; ++i)
                {
                    const double ph = 2.0 * juce::MathConstants<double>::pi * 250.0 * i / SR;
                    re += outN[(size_t) i] * std::cos (ph); im += outN[(size_t) i] * std::sin (ph);
                }
                const double amp = 2.0 * std::sqrt (re * re + im * im) / SR;
                const float redDb = (float) (20.0 * std::log10 (amp / 0.3));
                // le bruit large bande doit rester quasi intact : on compare l'énergie hors 250 Hz
                juce::ignoreUnused (nIn, nOut);
                check (dn.getLatencySamples() == 0 && redDb < -8.0f,
                       BAL_TR ("DeFeed notches : larsen 250 Hz réduit de ") + juce::String (-redDb, 1) + BAL_TR (" dB, latence 0 éch."));
            }
            {
                bal::DeFeed dq; prep (dq);
                setP (dq, "mode", 1); setP (dq, "amount", 100); setP (dq, "sens", 70);
                juce::Random rq (12);
                const int nn = (int) (SR * 4);
                std::vector<float> noise ((size_t) nn);
                for (auto& x : noise) x = 0.2f * (rq.nextFloat() * 2 - 1);
                auto outQ = run (dq, nn, [&] (int i, int) { return noise[(size_t) i]; });
                double ei = 0, eo = 0;
                for (int i = nn / 2; i < nn; ++i) { ei += (double) noise[(size_t) i] * noise[(size_t) i]; eo += (double) outQ[(size_t) i] * outQ[(size_t) i]; }
                const float diff = (float) (10.0 * std::log10 (eo / ei));
                check (std::abs (diff) < 0.3f, BAL_TR ("DeFeed notches : bruit large bande intact (") + juce::String (diff, 2) + BAL_TR (" dB) — pas de faux larsen"));
            }

            // voix / instrument tenu avec vibrato : ne doit pas être creusé (pas de faux larsen)
            {
                bal::DeFeed dv; prep (dv);
                setP (dv, "mode", 1); setP (dv, "amount", 100);
                const int nn = (int) (SR * 4);
                double ph = 0.0;
                std::vector<float> sig ((size_t) nn);
                for (int i = 0; i < nn; ++i)
                {
                    const double f = 220.0 * (1.0 + 0.012 * std::sin (2.0 * juce::MathConstants<double>::pi * 5.5 * i / SR));
                    ph += 2.0 * juce::MathConstants<double>::pi * f / SR;
                    sig[(size_t) i] = (float) (0.25 * std::sin (ph) + 0.12 * std::sin (2 * ph) + 0.06 * std::sin (3 * ph));
                }
                auto outV = run (dv, nn, [&] (int i, int) { return sig[(size_t) i]; });
                double ei = 0, eo = 0;
                for (int i = nn / 2; i < nn; ++i) { ei += (double) sig[(size_t) i] * sig[(size_t) i]; eo += (double) outV[(size_t) i] * outV[(size_t) i]; }
                const float diff = (float) (10.0 * std::log10 (eo / ei));
                check (diff > -2.0f, BAL_TR ("DeFeed (réglages par défaut 12 ms / 70 %) : voix tenue avec vibrato épargnée (") + juce::String (diff, 2) + " dB)");
            }
            // réaction : un larsen naissant à 1 kHz (montée exponentielle de 40 dB/s, comme dans une vraie boucle)
            // doit être réduit de 6 dB au plus tard 80 ms après avoir atteint son plafond
            {
                bal::DeFeed dr; prep (dr);
                setP (dr, "mode", 1); setP (dr, "amount", 100);
                juce::Random rr (21);
                const int onset = (int) (SR * 0.5);
                const int start = onset + (int) (SR * 50.0 / 40.0);   // -60 dB -> -10 dB à 40 dB/s : plafond atteint
                const int nn = start + (int) (SR * 0.5);
                auto outR = run (dr, nn, [&] (int i, int) {
                    const double t = (i - onset) / SR;
                    const float a = i < onset ? 0.0f : (float) juce::jmin (0.3, 0.0003 * std::pow (10.0, 2.0 * t));
                    return 0.03f * (rr.nextFloat() * 2 - 1) + a * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 1000.0 * i / SR); });
                int reactSamples = -1;
                const int win = 480;
                for (int t = start; t + win < nn; t += win / 2)
                {
                    double re = 0, im = 0;
                    for (int i = t; i < t + win; ++i)
                    {
                        const double phs = 2.0 * juce::MathConstants<double>::pi * 1000.0 * i / SR;
                        re += outR[(size_t) i] * std::cos (phs); im += outR[(size_t) i] * std::sin (phs);
                    }
                    const double amp = 2.0 * std::sqrt (re * re + im * im) / win;
                    if (amp < 0.15) { reactSamples = juce::jmax (1, t + win - start); break; }
                }
                check (reactSamples > 0 && reactSamples < SR * 0.08,
                       BAL_TR ("DeFeed : larsen naissant à 1 kHz réduit de 6 dB en ") + juce::String (reactSamples * 1000.0 / SR, 0) + BAL_TR (" ms (analyse comprise)"));
            }

            bal::DeFeed d2; prep (d2);
            setP (d2, "amount", 100); setP (d2, "sens", 70);
            juce::Random r2 (5);
            const int n = (int) (SR * 3);
            auto out2 = run (d2, n, [&] (int i, int) {
                return 0.05f * (r2.nextFloat() * 2 - 1) + 0.3f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 3150.0 * i / SR);
            });
            // mesure de la sinusoïde par corrélation sur la dernière seconde
            double re = 0, im = 0;
            for (int i = n - (int) SR; i < n; ++i)
            {
                const double ph = 2.0 * juce::MathConstants<double>::pi * 3150.0 * i / SR;
                re += out2[(size_t) i] * std::cos (ph); im += out2[(size_t) i] * std::sin (ph);
            }
            const float amp = (float) (2.0 * std::sqrt (re * re + im * im) / SR);
            const float redDb = bal::gainToDb (amp / 0.3f);
            check (redDb < -10.0f, BAL_TR ("DeFeed réduit un larsen tonal stable : ") + juce::String (redDb, 1) + " dB");
        }

        // 11) Exciter : ajoute du contenu HF
        {
            bal::Exciter e; prep (e);
            setP (e, "amount", 100); setP (e, "drive", 18); setP (e, "freq", 2000);
            setP (e, "listen", 1);
            const int n = (int) SR;
            auto out = run (e, n, sine (3000, 0.3f));
            check (rmsDb (out, (size_t) n / 2, (size_t) n) > -40.0f, BAL_TR ("Exciter génère des harmoniques (latence ") + juce::String (e.getLatencySamples()) + BAL_TR (" éch.)"));
        }
        // 12) Réverbes : latence, temps de réverbération, presets, niveau, charge CPU
        runReverbTests();

        // 13) Délai : temps exact, répétitions, ping-pong, latence nulle
        {
            std::cout << "\n== Délai BAL ==\n";
            bal::Delay d; prep (d);
            setP (d, "time", 100); setP (d, "feedback", 0); setP (d, "pingpong", 0); setP (d, "mix", 50); setP (d, "lowcut", 20); setP (d, "highcut", 20000); setP (d, "damp", 20000);
            check (d.getLatencySamples() == 0, "BAL Delay : latence 0");
            auto o = run (d, (int) SR, [] (int i, int c) { return (i == 0 && c == 0) ? 1.0f : 0.0f; });
            // dry 50 % = 0,5 sur le direct ; écho à 100 ms = 0,5 (wet 50 %, gain 1)
            int at = -1; float best = 0;
            for (int i = 100; i < 9000; ++i) if (std::abs (o[(size_t) i]) > best) { best = std::abs (o[(size_t) i]); at = i; }
            check (std::abs (at - 4800) <= 2, juce::String::fromUTF8 ("BAL Delay : écho à 100 ms (") + juce::String (at * 1000.0 / SR, 2) + " ms)");
            setP (d, "feedback", 50); setP (d, "mix", 100);
            prep (d);
            setP (d, "time", 100); setP (d, "feedback", 50); setP (d, "mix", 100); setP (d, "damp", 20000); setP (d, "lowcut", 20); setP (d, "highcut", 20000);
            auto r = run (d, (int) SR * 2, [] (int i, int c) { return (i == 0 && c == 0) ? 1.0f : 0.0f; });
            auto peakAt = [&] (int c) { float m = 0; for (int i = c - 3; i <= c + 3; ++i) m = juce::jmax (m, std::abs (r[(size_t) i])); return m; };
            const float e1 = peakAt (4800), e2 = peakAt (9600);
            // rapport entre répétitions (le filtre de sortie 20 kHz réduit un peu le pic de l'impulsion)
            check (e1 > 0.5f && e2 / e1 > 0.40f && e2 / e1 < 0.60f,
                   juce::String::fromUTF8 ("BAL Delay : feedback 50 % -> 2e répétition = moitié de la 1re (ratio (") + juce::String (e2 / e1, 2) + ")");
        }
    }

    /** Temps de réverbération mesuré (s) : pente -5..-35 dB de l'intégrale de Schroeder, x2. */
    inline float measureRt60 (const std::vector<float>& h, double sr)
    {
        std::vector<double> e (h.size() + 1, 0.0);
        for (size_t i = h.size(); i-- > 0;) e[i] = e[i + 1] + (double) h[i] * h[i];
        if (e[0] <= 0) return 0.0f;
        int i5 = -1, i35 = -1;
        for (size_t i = 0; i < h.size(); ++i)
        {
            const double db = 10.0 * std::log10 (e[i] / e[0] + 1e-30);
            if (i5 < 0 && db <= -5.0) i5 = (int) i;
            if (i35 < 0 && db <= -35.0) { i35 = (int) i; break; }
        }
        if (i5 < 0 || i35 < 0) return 0.0f;
        return (float) (2.0 * (i35 - i5) / sr);
    }

    /** % d'un cœur pour traiter 10 s stéréo en blocs de `block` échantillons. */
    inline float cpuPercent (bal::BalProcessor& p, int block)
    {
        p.setRateAndBufferSizeDetails (SR, block);
        p.prepareToPlay (SR, block);
        juce::AudioBuffer<float> b (2, block);
        juce::MidiBuffer midi;
        juce::Random r (7);
        const int blocks = (int) (SR * 10.0) / block;
        double best = 1e9;
        for (int rep = 0; rep < 2; ++rep)
        {
            const auto t0 = juce::Time::getHighResolutionTicks();
            for (int k = 0; k < blocks; ++k)
            {
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < block; ++i) b.setSample (c, i, 0.1f * (r.nextFloat() * 2.0f - 1.0f));
                p.processBlock (b, midi);
            }
            best = std::min (best, juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0));
        }
        return (float) (best / 10.0 * 100.0);
    }

    inline void runReverbTests()
    {
        std::cout << "\n== Reverbes BAL ==\n";
        const auto U = [] (const char* t) { return juce::String::fromUTF8 (t); };

        // --- BAL Reverb (algorithmique)
        {
            bal::Reverb rv; prep (rv);
            check (rv.getLatencySamples() == 0, "BAL Reverb : latence 0");
            // impulsion : le direct sort au même échantillon
            setP (rv, "mix", 25);
            auto out = run (rv, BS, [] (int i, int) { return i == 0 ? 1.0f : 0.0f; });
            check (std::abs (out[0] - 1.0f) < 0.01f, U ("BAL Reverb : le direct n'est pas retardé (") + juce::String (out[0], 3) + ")");

            const char* expected[] = { "Hall", "Plate", "Room", "Gated", "Vocal", "Drum" };
            for (int pr = 0; pr < bal::Reverb::numPresets; ++pr)
            {
                bal::Reverb r; prep (r);
                r.applyPreset (pr);
                setP (r, "mix", 50);   // effet seul (direct à 100 %, on le retire)
                setP (r, "predelay", 0);
                const int n = (int) (SR * 7.0);
                auto h = run (r, n, [] (int i, int c) { return i == 0 && c == 0 ? 1.0f : 0.0f; });
                h[0] -= 1.0f;   // retire le direct
                const auto pv = bal::Reverb::presetValues (pr);
                if (pr == bal::Reverb::gated)
                {
                    // porte : plus rien 60 ms après la fermeture
                    auto burst = run (r, (int) SR, [] (int i, int) { return i < 2400 ? 0.5f * std::sin (0.05f * (float) i) : 0.0f; });
                    const float during = rmsDb (burst, 2400, 2400 + 4800);
                    const float after = rmsDb (burst, (size_t) (2400 + SR * 0.45), (size_t) (2400 + SR * 0.55));
                    check (during - after > 50.0f, U ("BAL Reverb Gated : coupe nette après ~320 ms (") + juce::String (during - after, 1) + " dB)");
                }
                else
                {
                    const float rt = measureRt60 (h, SR);
                    check (std::abs (rt - pv.decay) / pv.decay < 0.35f,
                           U ("BAL Reverb ") + expected[pr] + U (" : RT60 mesuré ") + juce::String (rt, 2) + " s (preset " + juce::String (pv.decay, 2) + " s)");
                }
            }

            // niveau : bruit -20 dB, effet seul ≈ même niveau (±8 dB)
            {
                bal::Reverb r; prep (r);
                setP (r, "mix", 100);
                juce::Random rn (3);
                const int n = (int) (SR * 4);
                auto o = run (r, n, [&] (int, int) { return 0.1f * (rn.nextFloat() * 2 - 1) * 1.732f; });
                const float lvl = rmsDb (o, (size_t) n / 2, (size_t) n) + 20.0f;
                check (std::abs (lvl) < 8.0f, U ("BAL Reverb : niveau de l'effet seul ") + juce::String (lvl, 1) + " dB / direct");
            }
            bal::Reverb cpu;
            const float c64 = cpuPercent (cpu, 64), c256 = cpuPercent (cpu, 256);
            std::cout << "  [INFO] BAL Reverb CPU (1 coeur, stereo 48 kHz) : bloc 64 = " << c64 << " %, bloc 256 = " << c256 << " %\n";
            check (c64 < 10.0f, U ("BAL Reverb : charge CPU raisonnable (") + juce::String (c64, 2) + " %)");
        }

        // --- BAL Convolution
        {
            // IR Dirac en fichier : vérifie le chargement .wav ET la latence nulle (sortie = entrée)
            auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("bal_dirac_ir.wav");
            {
                tmp.deleteFile();
                juce::WavAudioFormat wav;
                std::unique_ptr<juce::OutputStream> os (tmp.createOutputStream().release());
                std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (os.get(), SR, 1, 24, {}, 0));
                if (w != nullptr)
                {
                    os.release();
                    juce::AudioBuffer<float> d (1, 4800); d.clear(); d.setSample (0, 0, 1.0f);
                    w->writeFromAudioSampleBuffer (d, 0, d.getNumSamples());
                }
            }
            bal::ConvReverb cv;
            cv.apvts.state.setProperty ("irFile", tmp.getFullPathName(), nullptr);
            setP (cv, "ir", (float) bal::ConvReverb::fileIndex());
            setP (cv, "mix", 100); setP (cv, "lowcut", 20); setP (cv, "highcut", 20000);
            prep (cv);
            check (cv.getLatencySamples() == 0, "BAL Convolution : latence 0");
            {
                auto imp = run (cv, BS, [] (int i, int) { return i == 3 ? 1.0f : 0.0f; });
                int arg = 0;
                for (int i = 0; i < BS; ++i) if (std::abs (imp[(size_t) i]) > std::abs (imp[(size_t) arg])) arg = i;
                check (arg == 3 && std::abs (imp[2]) < 1.0e-6f,
                       U ("BAL Convolution : IR Dirac (.wav) -> l'impulsion ressort au même échantillon (retard ") + juce::String (arg - 3) + U (" éch.)"));
            }
            tmp.deleteFile();

            const auto& irs = bal::ir::builtins();
            for (int k = 0; k < (int) irs.size(); ++k)
            {
                bal::ConvReverb c;
                setP (c, "ir", (float) k);
                setP (c, "mix", 100); setP (c, "lowcut", 20); setP (c, "highcut", 20000);
                prep (c);
                const int n = (int) (SR * (irs[(size_t) k].rtLow + 1.0f));
                auto h = run (c, n, [] (int i, int c2) { return i == 0 && c2 == 0 ? 1.0f : 0.0f; });
                const float rt = measureRt60 (h, SR);
                check (std::abs (rt - irs[(size_t) k].rtMid) / irs[(size_t) k].rtMid < 0.4f,
                       U ("BAL Convolution ") + U (irs[(size_t) k].name) + " : RT60 " + juce::String (rt, 2) + " s");
                juce::Random rr (9);
                auto ns = run (c, (int) (SR * 3), [&] (int, int) { return 0.1f * (rr.nextFloat() * 2 - 1) * 1.732f; });
                const float lvl = rmsDb (ns, (size_t) SR * 2, (size_t) SR * 3) + 20.0f;
                check (std::abs (lvl) < 8.0f, U ("BAL Convolution ") + U (irs[(size_t) k].name) + U (" : niveau effet ") + juce::String (lvl, 1) + " dB");
            }
            for (int k : { 0, 5 })
            {
                bal::ConvReverb c; setP (c, "ir", (float) k);
                const float c64 = cpuPercent (c, 64), c256 = cpuPercent (c, 256);
                std::cout << "  [INFO] BAL Convolution " << irs[(size_t) k].name << " (" << irs[(size_t) k].rtLow * 1.05f
                          << " s) CPU : bloc 64 = " << c64 << " %, bloc 256 = " << c256 << " %\n";
                check (c64 < 25.0f, U ("BAL Convolution : charge CPU raisonnable (") + juce::String (c64, 2) + " %)");
            }
        }
    }
}

