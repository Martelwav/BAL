#pragma once

#include "../BalCommon.h"
#include <complex>

/*  Briques DSP faible latence utilisées par la banque de plugins BAL.
    Tout est en IIR / zéro latence, sauf BAL DeFeed (STFT, latence déclarée). */

namespace bal::dsp
{
    constexpr double pi = juce::MathConstants<double>::pi;

    //==========================================================================
    struct BiquadCoeffs
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;

        /** Réponse en amplitude (linéaire) à la fréquence f. */
        double magnitude (double f, double sr) const noexcept
        {
            const double w = 2.0 * pi * f / sr;
            const std::complex<double> z1 = std::polar (1.0, -w), z2 = z1 * z1;
            auto num = b0 + b1 * z1 + b2 * z2;
            auto den = 1.0 + a1 * z1 + a2 * z2;
            return std::abs (num / den);
        }
    };

    enum class FilterType
    {
        bell = 0, lowShelf, highShelf, lowCut, highCut, notch, bandPass, allPass, tiltShelf
    };

    /** Formules RBJ (Audio EQ Cookbook). */
    inline BiquadCoeffs makeCoeffs (FilterType type, double sr, double f, double q, double gainDb)
    {
        f = juce::jlimit (5.0, sr * 0.49, f);
        q = juce::jmax (0.05, q);
        const double A = std::pow (10.0, gainDb / 40.0);
        const double w0 = 2.0 * pi * f / sr;
        const double cw = std::cos (w0), sw = std::sin (w0);
        const double alpha = sw / (2.0 * q);
        double b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0;

        switch (type)
        {
            case FilterType::bell:
                b0 = 1 + alpha * A; b1 = -2 * cw; b2 = 1 - alpha * A;
                a0 = 1 + alpha / A; a1 = -2 * cw; a2 = 1 - alpha / A;
                break;
            case FilterType::lowShelf:
            {
                const double sq = 2 * std::sqrt (A) * alpha;
                b0 = A * ((A + 1) - (A - 1) * cw + sq);
                b1 = 2 * A * ((A - 1) - (A + 1) * cw);
                b2 = A * ((A + 1) - (A - 1) * cw - sq);
                a0 = (A + 1) + (A - 1) * cw + sq;
                a1 = -2 * ((A - 1) + (A + 1) * cw);
                a2 = (A + 1) + (A - 1) * cw - sq;
                break;
            }
            case FilterType::highShelf:
            case FilterType::tiltShelf:
            {
                const double sq = 2 * std::sqrt (A) * alpha;
                b0 = A * ((A + 1) + (A - 1) * cw + sq);
                b1 = -2 * A * ((A - 1) + (A + 1) * cw);
                b2 = A * ((A + 1) + (A - 1) * cw - sq);
                a0 = (A + 1) - (A - 1) * cw + sq;
                a1 = 2 * ((A - 1) - (A + 1) * cw);
                a2 = (A + 1) - (A - 1) * cw - sq;
                break;
            }
            case FilterType::lowCut:
                b0 = (1 + cw) / 2; b1 = -(1 + cw); b2 = (1 + cw) / 2;
                a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
                break;
            case FilterType::highCut:
                b0 = (1 - cw) / 2; b1 = 1 - cw; b2 = (1 - cw) / 2;
                a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
                break;
            case FilterType::notch:
                b0 = 1; b1 = -2 * cw; b2 = 1;
                a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
                break;
            case FilterType::bandPass:
                b0 = alpha; b1 = 0; b2 = -alpha;
                a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
                break;
            case FilterType::allPass:
                b0 = 1 - alpha; b1 = -2 * cw; b2 = 1 + alpha;
                a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
                break;
        }

        BiquadCoeffs c;
        c.b0 = b0 / a0; c.b1 = b1 / a0; c.b2 = b2 / a0; c.a1 = a1 / a0; c.a2 = a2 / a0;
        return c;
    }

    /** Biquad forme transposée directe II, état en double. */
    struct Biquad
    {
        BiquadCoeffs c;
        double z1 = 0, z2 = 0;

        void reset() noexcept { z1 = z2 = 0; }

        inline float process (float xin) noexcept
        {
            const double x = xin;
            const double y = c.b0 * x + z1;
            z1 = c.b1 * x - c.a1 * y + z2;
            z2 = c.b2 * x - c.a2 * y;
            return (float) y;
        }

        void processBlock (float* d, int n) noexcept
        {
            for (int i = 0; i < n; ++i) d[i] = process (d[i]);
        }

        void snapDenormals() noexcept
        {
            if (std::abs (z1) < 1.0e-20) z1 = 0;
            if (std::abs (z2) < 1.0e-20) z2 = 0;
        }
    };

    /** Q des sections Butterworth pour un ordre pair donné. */
    inline double butterworthQ (int order, int section)
    {
        return 1.0 / (2.0 * std::cos (pi * (2.0 * section + 1.0) / (2.0 * order)));
    }

    /** Filtre coupe-haut / coupe-bas en cascade : 12 / 24 / 36 / 48 dB/oct. */
    struct CascadeFilter
    {
        std::array<Biquad, 4> stages;
        int numStages = 1;

        void set (bool highPass, double sr, double f, int slopeIndex /*0..3*/)
        {
            numStages = juce::jlimit (1, 4, slopeIndex + 1);
            const int order = numStages * 2;
            for (int s = 0; s < numStages; ++s)
                stages[(size_t) s].c = makeCoeffs (highPass ? FilterType::lowCut : FilterType::highCut,
                                                   sr, f, butterworthQ (order, s), 0.0);
        }

        void reset() { for (auto& s : stages) s.reset(); }

        inline float process (float x) noexcept
        {
            for (int s = 0; s < numStages; ++s) x = stages[(size_t) s].process (x);
            return x;
        }

        double magnitude (double f, double sr) const
        {
            double m = 1.0;
            for (int s = 0; s < numStages; ++s) m *= stages[(size_t) s].c.magnitude (f, sr);
            return m;
        }
    };

    //==========================================================================
    /** Linkwitz-Riley 24 dB/oct : deux Butterworth 2e ordre en cascade. */
    struct LR4
    {
        Biquad lp1, lp2, hp1, hp2;

        void set (double sr, double f)
        {
            const auto l = makeCoeffs (FilterType::highCut, sr, f, juce::MathConstants<double>::sqrt2 * 0.5, 0);
            const auto h = makeCoeffs (FilterType::lowCut,  sr, f, juce::MathConstants<double>::sqrt2 * 0.5, 0);
            lp1.c = lp2.c = l;
            hp1.c = hp2.c = h;
        }

        void reset() { lp1.reset(); lp2.reset(); hp1.reset(); hp2.reset(); }

        inline void split (float x, float& lo, float& hi) noexcept
        {
            lo = lp2.process (lp1.process (x));
            hi = hp2.process (hp1.process (x)); // LR4 : LP + HP = passe-tout, bandes en phase
        }
    };

    /** Passe-tout de compensation de phase d'un LR4 (= passe-tout 2e ordre Q=0.707). */
    struct LR4AllPass
    {
        Biquad ap;
        void set (double sr, double f) { ap.c = makeCoeffs (FilterType::allPass, sr, f, juce::MathConstants<double>::sqrt2 * 0.5, 0); }
        void reset() { ap.reset(); }
        inline float process (float x) noexcept { return ap.process (x); }
    };

    //==========================================================================
    /** Suiveur d'enveloppe (crête ou RMS) avec attaque/relâchement séparés. */
    struct EnvelopeFollower
    {
        double env = 0, attCoef = 0, relCoef = 0;
        bool rms = false;

        static double coefFor (double ms, double sr) { return ms <= 0.0 ? 0.0 : std::exp (-1.0 / (0.001 * ms * sr)); }

        void set (double sr, double attackMs, double releaseMs, bool useRms)
        {
            attCoef = coefFor (attackMs, sr);
            relCoef = coefFor (releaseMs, sr);
            rms = useRms;
        }

        void reset() { env = 0; }

        inline float process (float x) noexcept
        {
            const double in = rms ? (double) x * x : std::abs ((double) x);
            const double c = in > env ? attCoef : relCoef;
            env = in + c * (env - in);
            if (env < 1.0e-25) env = 0;
            return (float) (rms ? std::sqrt (env) : env);
        }
    };

    /** Calcul de gain d'un compresseur à genou doux (domaine dB). Retourne la réduction (<= 0). */
    inline float compressorGainDb (float inDb, float threshDb, float ratio, float kneeDb) noexcept
    {
        const float over = inDb - threshDb;
        const float slope = 1.0f / ratio - 1.0f;
        if (kneeDb > 0.0f && std::abs (over) <= kneeDb * 0.5f)
        {
            const float x = over + kneeDb * 0.5f;
            return slope * x * x / (2.0f * kneeDb);
        }
        return over > 0.0f ? slope * over : 0.0f;
    }

    /** Lissage dB de la réduction de gain (attaque/relâchement en domaine log, type VCA). */
    struct GainSmoother
    {
        float state = 0.0f;
        float attCoef = 0.0f, relCoef = 0.0f;

        void set (double sr, double attackMs, double releaseMs)
        {
            attCoef = (float) EnvelopeFollower::coefFor (attackMs, sr);
            relCoef = (float) EnvelopeFollower::coefFor (releaseMs, sr);
        }

        void reset() { state = 0.0f; }

        /** target <= 0 dB (réduction). L'attaque s'applique quand la réduction augmente. */
        inline float process (float targetDb) noexcept
        {
            const float c = targetDb < state ? attCoef : relCoef;
            state = targetDb + c * (state - targetDb);
            return state;
        }
    };

    /** Saturation douce. */
    inline float softClip (float x) noexcept { return std::tanh (x); }

    /** Meter de réduction de gain partagé avec l'UI. */
    struct GrMeter
    {
        std::atomic<float> grDb { 0.0f };
        void push (float db) noexcept { if (db < grDb.load (std::memory_order_relaxed)) grDb.store (db, std::memory_order_relaxed); }
        float readAndReset() noexcept { return grDb.exchange (0.0f); }
    };
}
