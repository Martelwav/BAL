#pragma once
// Banc d'essai DeFeed en boucle fermée : micro -> DeFeed -> enceinte -> salle -> micro.
// Mesure le gain maximal stable (avant larsen) avec et sans DeFeed, et la coloration sur la musique.

#include <random>

namespace defeedbench
{
    using namespace baltest;

    /** Salle : retard enceinte -> micro + réflexions + couleur de l'enceinte / du micro. */
    struct Room
    {
        explicit Room (unsigned seed)
        {
            std::mt19937 rng (seed);
            auto U = [&] (double a, double b) { return a + (b - a) * (double) (rng() % 100000) / 100000.0; };
            taps = { { (int) (SR * U (0.006, 0.010)), 1.0f }, { (int) (SR * U (0.012, 0.018)), 0.55f },
                     { (int) (SR * U (0.021, 0.030)), 0.35f }, { (int) (SR * U (0.035, 0.050)), 0.25f } };
            // couleur : bosses de l'enceinte et du micro (là où le larsen part en premier)
            eq.push_back (bal::dsp::makeCoeffs (bal::dsp::FilterType::bell, SR, U (200, 320), 3.0, U (3, 6)));
            eq.push_back (bal::dsp::makeCoeffs (bal::dsp::FilterType::bell, SR, U (900, 1400), 4.0, U (3, 6)));
            eq.push_back (bal::dsp::makeCoeffs (bal::dsp::FilterType::bell, SR, U (2200, 3500), 4.0, U (4, 7)));
            eq.push_back (bal::dsp::makeCoeffs (bal::dsp::FilterType::lowCut, SR, 90.0, 0.7, 0.0));
            eq.push_back (bal::dsp::makeCoeffs (bal::dsp::FilterType::highCut, SR, 12000.0, 0.7, 0.0));
            for (auto& c : eq) { bal::dsp::Biquad b; b.c = c; bq.push_back (b); }
            hist.assign (8192, 0.0f);
        }
        void push (float y) { hist[(size_t) w] = y; w = (w + 1) & 8191; }
        /** Ce que le micro reçoit de l'enceinte (gain de boucle linéaire g). */
        float pick (float g)
        {
            float s = 0.0f;
            for (auto& t : taps) s += t.second * hist[(size_t) ((w - t.first) & 8191)];
            for (auto& b : bq) s = b.process (s);
            return g * s;
        }
        std::vector<std::pair<int, float>> taps;
        std::vector<bal::dsp::BiquadCoeffs> eq;
        std::vector<bal::dsp::Biquad> bq;
        std::vector<float> hist;
        int w = 0;
    };

    /** Source : parole (syllabes de bruit formanté) ou musique (notes tenues avec vibrato). */
    struct Source
    {
        Source (bool music, unsigned seed) : isMusic (music), rng (seed) {}
        float next()
        {
            ++t;
            if (isMusic)
            {
                if (t >= noteEnd) { noteEnd = t + (int) (SR * (0.4 + U() * 1.2)); f0 = 110.0 * std::pow (2.0, std::floor (U() * 24.0) / 12.0); }
                const double vib = 1.0 + 0.008 * std::sin (2.0 * juce::MathConstants<double>::pi * 5.0 * t / SR);
                ph += 2.0 * juce::MathConstants<double>::pi * f0 * vib / SR;
                return (float) (0.08 * (std::sin (ph) + 0.5 * std::sin (2 * ph) + 0.3 * std::sin (3 * ph) + 0.15 * std::sin (5 * ph)));
            }
            if (t >= segEnd)
            {
                voiced = ! voiced || U() < 0.3;
                segEnd = t + (int) (SR * (voiced ? 0.08 + U() * 0.2 : 0.04 + U() * 0.25));
                for (int k = 0; k < 3; ++k)
                    f[(size_t) k].c = bal::dsp::makeCoeffs (bal::dsp::FilterType::bandPass, SR, std::array<double, 3> { 400, 1300, 2600 }[(size_t) k] * (0.7 + 0.6 * U()), 5.0, 0.0);
            }
            if (! voiced) return 0.0f;
            const float nz = (float) (U() * 2.0 - 1.0);
            float s = 0.0f;
            for (auto& b : f) s += b.process (nz);
            return 0.25f * s;
        }
        double U() { return (double) (rng() % 100000) / 100000.0; }
        bool isMusic, voiced = false;
        std::mt19937 rng;
        long long t = 0, segEnd = 0, noteEnd = 0;
        double f0 = 220.0, ph = 0.0;
        std::array<bal::dsp::Biquad, 3> f;
    };

    struct Result { bool stable; float levelDb; float worstDb; };

    /** Boucle fermée pendant `seconds`. defeed == nullptr : sans DeFeed. */
    inline Result loop (bal::DeFeed* defeed, float gainDb, bool music, unsigned seed, double seconds = 10.0)
    {
        Room room (seed);
        Source src (music, seed * 7 + 1);
        const int B = 32;                       // petits blocs : la boucle (≥ 6 ms) reste correcte
        juce::AudioBuffer<float> buf (1, B);
        juce::MidiBuffer midi;
        const float g = juce::Decibels::decibelsToGain (gainDb);
        const int total = (int) (SR * seconds);
        double eLast = 0.0, eSrc = 0.0; int nLast = 0;
        float worst = -120.0f;
        double winE = 0.0; int winN = 0;
        for (int pos = 0; pos < total; pos += B)
        {
            float* d = buf.getWritePointer (0);
            float s[B];
            for (int i = 0; i < B; ++i) { s[i] = src.next(); d[i] = s[i] + room.pick (g); }
            if (defeed != nullptr) defeed->processBlock (buf, midi);
            for (int i = 0; i < B; ++i)
            {
                const float y = std::tanh (d[i]);   // limiteur de la console / de l'ampli
                room.push (y);
                if (pos > total - (int) (SR * 4.0)) { eLast += (double) y * y; eSrc += (double) s[i] * s[i]; ++nLast; }
                winE += (double) y * y; ++winN;
                if (winN == 4800) { worst = juce::jmax (worst, (float) (10.0 * std::log10 (winE / winN + 1e-12))); winE = 0.0; winN = 0; }
            }
        }
        const float lvl = (float) (10.0 * std::log10 ((eLast + 1e-12) / (eSrc + 1e-12)));
        return { lvl < 8.0f, lvl, worst };
    }

    inline std::unique_ptr<bal::DeFeed> make (int mode)
    {
        auto d = std::make_unique<bal::DeFeed>();
        juce::AudioProcessor::BusesLayout l;
        l.inputBuses.add (juce::AudioChannelSet::mono()); l.outputBuses.add (juce::AudioChannelSet::mono());
        d->setBusesLayout (l);
        d->setRateAndBufferSizeDetails (SR, 32);
        d->prepareToPlay (SR, 32);
        if (mode >= 0) setP (*d, "mode", (float) mode);
        return d;
    }

    /** Gain maximal stable (dB), par pas de 1 dB. */
    inline float maxStableGain (int mode /* -1 = sans DeFeed */, bool music, unsigned seed)
    {
        float best = -99.0f;
        for (float gdb = -12.0f; gdb <= 24.0f; gdb += 1.0f)
        {
            auto d = mode >= 0 ? make (mode) : nullptr;
            const auto r = loop (mode >= 0 ? d.get() : nullptr, gdb, music, seed);
            if (! r.stable) break;
            best = gdb;
        }
        return best;
    }

    inline void run()
    {
        std::cout << "\n== Banc DeFeed : gain avant larsen (boucle micro -> enceinte -> salle) ==\n";
        float sumRef = 0, sumNotch = 0, sumHyb = 0;
        const int rooms = 4;
        for (unsigned seed = 1; seed <= (unsigned) rooms; ++seed)
        {
            const float ref = maxStableGain (-1, false, seed);
            const float notch = maxStableGain (1, false, seed);
            const float hyb = maxStableGain (0, false, seed);
            std::cout << "  salle " << seed << " : sans DeFeed " << ref << " dB, notches " << notch << " dB (+" << (notch - ref)
                      << "), hybride " << hyb << " dB (+" << (hyb - ref) << ")\n";
            sumRef += ref; sumNotch += notch; sumHyb += hyb;
        }
        const float gainNotch = (sumNotch - sumRef) / rooms, gainHyb = (sumHyb - sumRef) / rooms;
        std::cout << "  MOYENNE : +" << gainNotch << " dB (notches, 0 ms) / +" << gainHyb << " dB (hybride)\n";

        // musique sous le seuil de larsen : DeFeed ne doit pas creuser (coloration), dans les deux modes
        float worstColour = 0.0f, worstColourHyb = 0.0f;
        for (unsigned seed = 1; seed <= 2; ++seed)
        {
            const float ref = maxStableGain (-1, true, seed);
            const auto without = loop (nullptr, ref - 6.0f, true, seed);
            auto d = make (1);
            worstColour = juce::jmin (worstColour, loop (d.get(), ref - 6.0f, true, seed).levelDb - without.levelDb);
            auto h = make (0);
            worstColourHyb = juce::jmin (worstColourHyb, loop (h.get(), ref - 6.0f, true, seed).levelDb - without.levelDb);
        }
        std::cout << "  musique 6 dB sous le larsen : écart de niveau " << worstColour << " dB (notches) / " << worstColourHyb << " dB (hybride)\n";
        check (gainNotch >= 3.0f, BAL_TR ("DeFeed : gain avant larsen +") + juce::String (gainNotch, 1) + BAL_TR (" dB en moyenne (notches, 0 ms)"));
        check (gainHyb >= 8.0f, "DeFeed : +" + juce::String (gainHyb, 1) + " dB (hybride)");
        check (worstColour > -1.5f && worstColourHyb > -2.0f, BAL_TR ("DeFeed : musique sous le seuil peu touchée (") + juce::String (worstColour, 2) + " / " + juce::String (worstColourHyb, 2) + " dB)");
    }
}
