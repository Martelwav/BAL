#pragma once
// Banc d'essai DeFeed en boucle fermée : micro -> DeFeed -> enceinte -> salle -> micro.
//
// Situations simulées (réponses de salle aléatoires, différentes à chaque graine) :
//   0 retour de scène        : enceinte à 1-2 m, latence de la carte son, réflexions + réverbération
//   1 micro contre l'enceinte : couplage direct très fort, peu de salle
//   2 ordinateur portable     : micro et haut-parleurs intégrés, petite enceinte très colorée, ~15 ms de latence
//   3 salle réverbérante      : beaucoup de modes de salle
//
// Mesures :
//   - montée du gain (comme un ingénieur qui « sonne » le système) : gain atteint avant larsen installé,
//     et nombre de départs de larsen entendus en route (fenêtres de 50 ms où ça siffle) ;
//   - coloration de la voix et de la musique sous le seuil (écart de niveau, faux filtres).

#include <random>
#include <complex>

namespace defeedbench
{
    using namespace baltest;

    inline double U (std::mt19937& r, double a, double b) { return a + (b - a) * (double) (r() % 1000000) / 1000000.0; }

    /** Salle : chemin enceinte -> micro (retard, réflexions éparses, réverbération, couleur). */
    struct Room
    {
        Room (unsigned seed, int type)
        {
            std::mt19937 rng (seed * 7919u + (unsigned) type * 104729u);
            auto ms = [] (double m) { return (int) (SR * m * 0.001); };
            auto sign = [&] { return (rng() & 1) ? 1.0f : -1.0f; };
            double d0 = 5, early = 0.4, tail = 0.3, rt = 0.6; int nEarly = 6, nTail = 40;
            switch (type)
            {
                case 0: d0 = U (rng, 4, 7);   early = 0.45; tail = 0.30; rt = 0.6; nEarly = 6; nTail = 40; break;
                case 1: d0 = U (rng, 3, 4.5); early = 0.15; tail = 0.10; rt = 0.4; nEarly = 3; nTail = 24; break;
                case 2: d0 = U (rng, 12, 22); early = 0.35; tail = 0.12; rt = 0.4; nEarly = 4; nTail = 24; break;
                default: d0 = U (rng, 8, 14); early = 0.45; tail = 0.60; rt = 1.1; nEarly = 8; nTail = 64; break;
            }
            taps.push_back ({ ms (d0), 1.0f });
            for (int i = 0; i < nEarly; ++i)
                taps.push_back ({ ms (d0 + (type == 2 ? U (rng, 0.4, 3.0) : U (rng, 1.5, 30.0))), sign() * (float) (early * U (rng, 0.4, 1.0)) });
            for (int i = 0; i < nTail; ++i)
            {
                const double t = U (rng, 25.0, 450.0);
                taps.push_back ({ ms (d0 + t), sign() * (float) (tail * U (rng, 0.3, 1.0) * std::pow (10.0, -3.0 * t * 0.001 / rt)) });
            }
            using FT = bal::dsp::FilterType;
            auto add = [&] (FT t, double f, double q, double g) { bal::dsp::Biquad b; b.c = bal::dsp::makeCoeffs (t, SR, f, q, g); bq.push_back (b); };
            if (type == 2)
            {
                add (FT::lowCut, 380.0, 0.7, 0.0); add (FT::lowCut, 380.0, 0.7, 0.0);
                add (FT::bell, U (rng, 700, 1000), 3.0, U (rng, 3, 6));
                add (FT::bell, U (rng, 1500, 2600), 4.0, U (rng, 6, 10));
                add (FT::bell, U (rng, 3200, 5000), 4.0, U (rng, 5, 9));
                add (FT::highCut, 9000.0, 0.7, 0.0);
            }
            else
            {
                add (FT::bell, U (rng, 180, 320), 2.5, U (rng, 2, 5));
                add (FT::bell, U (rng, 800, 1500), 3.0, U (rng, 3, 6));
                add (FT::bell, U (rng, 2200, 4000), 3.5, U (rng, 3, 7));
                add (FT::lowCut, 80.0, 0.7, 0.0);
                add (FT::highCut, 13000.0, 0.7, 0.0);
            }
            hist.assign (32768, 0.0f);
            dist = type == 2 ? 0.25f : 0.08f;   // distorsion paire de l'enceinte (petits haut-parleurs : forte)
        }
        void push (float y) { hist[(size_t) w] = y + dist * y * y; w = (w + 1) & 32767; }
        float dist = 0.0f;
        float pick (float g)
        {
            float s = 0.0f;
            for (auto& t : taps) s += t.second * hist[(size_t) ((w - t.first) & 32767)];
            for (auto& b : bq) s = b.process (s);
            return g * s;
        }
        std::vector<std::pair<int, float>> taps;
        std::vector<bal::dsp::Biquad> bq;
        std::vector<float> hist;
        int w = 0;
    };

    /** Voix parlée : syllabes voisées (impulsions glottiques, intonation, formants), consonnes, silences. */
    struct Speech
    {
        explicit Speech (unsigned seed) : rng (seed) { base = U (rng, 95, 210); }
        float next()
        {
            if (t >= segEnd) newSegment();
            ++t;
            const double pos = (double) (t - segStart) / std::max<long long> (1, segEnd - segStart);
            env += ((kind != 0 && segEnd - t > (long long) (SR * 0.02)) ? 1.0 - env : -env) * (kind == 1 ? 0.004 : 0.01);
            float x = 0.0f;
            if (kind == 1)
            {
                const double f0 = f0a + (f0b - f0a) * pos;
                ph += f0 * (1.0 + 0.004 * (U (rng, -1, 1))) / SR;
                float pulse = 0.0f;
                if (ph >= 1.0) { ph -= 1.0; pulse = 1.0f; }
                glot = 0.96f * glot + 0.04f * pulse;   // pente spectrale de la glotte
                glot2 = 0.85f * glot2 + 0.15f * glot;
                x = glot2 * speechGain;
                float s = 0.0f;
                for (size_t k = 0; k < 3; ++k) s += formantGain[k] * fm[k].process (x);
                x = s * 0.5f;
            }
            else if (kind == 2)
                x = 0.15f * fm[2].process ((float) U (rng, -1, 1));
            return (float) env * x;
        }
        void newSegment()
        {
            const double r = U (rng, 0, 1);
            kind = r < 0.25 ? 0 : r < 0.8 ? 1 : 2;
            const double dur = kind == 0 ? U (rng, 0.05, 0.35) : kind == 1 ? U (rng, 0.08, 0.28) : U (rng, 0.04, 0.12);
            segStart = t; segEnd = t + (long long) (SR * dur);
            using FT = bal::dsp::FilterType;
            if (kind == 1)
            {
                f0a = base * U (rng, 0.85, 1.2); f0b = f0a * U (rng, 0.8, 1.2);
                const double F[3] = { U (rng, 300, 800), U (rng, 900, 2300), U (rng, 2300, 3300) };
                for (size_t k = 0; k < 3; ++k) fm[k].c = bal::dsp::makeCoeffs (FT::bandPass, SR, F[k], 6.0, 0.0);
                formantGain = { 1.0f, 0.6f, 0.3f };
            }
            else if (kind == 2)
                fm[2].c = bal::dsp::makeCoeffs (FT::bandPass, SR, U (rng, 3000, 6500), 1.5, 0.0);
        }
        std::mt19937 rng;
        long long t = 0, segStart = 0, segEnd = 0;
        int kind = 0;
        double base = 140, f0a = 140, f0b = 140, ph = 0, env = 0;
        float glot = 0, glot2 = 0, speechGain = 80.0f;
        std::array<bal::dsp::Biquad, 3> fm;
        std::array<float, 3> formantGain { 1, 0.6f, 0.3f };
    };

    /** Musique : accords de notes riches en harmoniques ; vibrato, notes tenues SANS vibrato (orgue, nappe)
        et notes pincées qui décroissent. Les notes tenues sans vibrato sont le piège classique d'un anti-larsen. */
    struct Music
    {
        explicit Music (unsigned seed) : rng (seed) {}
        struct Note { double f = 0, ph[6] {}, amp = 0, vibD = 0, vibR = 5, decay = 0; long long end = 0; int kind = 0; double env = 0; };
        float next()
        {
            ++t;
            if (t >= nextOn)
            {
                auto& n = notes[(size_t) (voice++ % notes.size())];
                n = Note();
                n.f = 110.0 * std::pow (2.0, std::floor (U (rng, 0, 30)) / 12.0);
                n.kind = (int) (U (rng, 0, 3));
                n.vibD = n.kind == 0 ? U (rng, 0.004, 0.008) : 0.0;
                n.vibR = U (rng, 4.5, 6.0);
                n.decay = n.kind == 2 ? std::pow (10.0, -2.0 / (SR * U (rng, 0.6, 1.5))) : 1.0;
                n.end = t + (long long) (SR * U (rng, 0.4, 2.2));
                n.amp = 0.05;
                nextOn = t + (long long) (SR * U (rng, 0.15, 0.7));
            }
            double s = 0;
            static constexpr double H[6] = { 1.0, 0.5, 0.35, 0.2, 0.12, 0.08 };
            for (auto& n : notes)
            {
                if (n.f <= 0) continue;
                const double target = t < n.end ? 1.0 : 0.0;
                n.env += (target - n.env) * (target > n.env ? (n.kind == 2 ? 0.05 : 0.003) : 0.0015);
                n.amp *= n.decay;
                const double f = n.f * (1.0 + n.vibD * std::sin (2.0 * juce::MathConstants<double>::pi * n.vibR * t / SR));
                for (int h = 0; h < 6; ++h)
                {
                    n.ph[h] += 2.0 * juce::MathConstants<double>::pi * f * (h + 1) / SR;
                    if (f * (h + 1) < 15000.0) s += n.amp * n.env * H[h] * std::sin (n.ph[h]);
                }
            }
            return (float) s;
        }
        std::mt19937 rng;
        long long t = 0, nextOn = 0;
        int voice = 0;
        std::array<Note, 4> notes;
    };

    struct Source
    {
        Source (bool music, unsigned seed) : isMusic (music), sp (seed), mu (seed) {}
        float next() { return isMusic ? mu.next() : sp.next(); }
        bool isMusic; Speech sp; Music mu;
    };

    /** Boucle fermée, gain variable dans le temps (dB = gainAt(seconde)). */
    struct LoopStats
    {
        std::vector<int> howlPerStep, winsPerStep;  // par palier de gain
        double eOut = 0, eSrc = 0;                  // énergies (pour la coloration)
    };

    template <typename GainFn>
    inline LoopStats runLoop (bal::DeFeed* defeed, int type, unsigned seed, bool music, double seconds, GainFn gainAt, double stepSec)
    {
        Room room (seed, type);
        Source src (music, seed * 31u + 5u);
        const int B = 32;
        juce::AudioBuffer<float> buf (1, B);
        juce::MidiBuffer midi;
        const int total = (int) (SR * seconds), win = (int) (SR * 0.05);
        LoopStats st;
        st.howlPerStep.assign ((size_t) (seconds / stepSec) + 2, 0);
        st.winsPerStep.assign (st.howlPerStep.size(), 0);
        double ey = 0, es = 0; int wn = 0;
        for (int pos = 0; pos < total; pos += B)
        {
            const float g = juce::Decibels::decibelsToGain ((float) gainAt (pos / SR));
            float* d = buf.getWritePointer (0);
            float s[B];
            for (int i = 0; i < B; ++i) { s[i] = src.next(); d[i] = s[i] + room.pick (g); }
            if (defeed != nullptr) defeed->processBlock (buf, midi);
            for (int i = 0; i < B; ++i)
            {
                const float y = std::tanh (d[i]);    // limiteur de la console / de l'ampli
                room.push (y);
                ey += (double) y * y; es += (double) s[i] * s[i];
                st.eOut += (double) y * y; st.eSrc += (double) s[i] * s[i];
                if (++wn == win)
                {
                    // fenêtre « qui siffle » : la sortie dépasse nettement ce que la source fournit
                    const double lv = 10.0 * std::log10 (ey / win + 1e-14);
                    const bool howl = lv > -34.0 && ey > 10.0 * es;
                    const size_t step = juce::jmin (st.howlPerStep.size() - 1, (size_t) ((pos + i) / SR / stepSec));
                    st.howlPerStep[step] += howl ? 1 : 0;
                    st.winsPerStep[step] += 1;
                    ey = es = 0; wn = 0;
                }
            }
        }
        return st;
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

    /** Perte moyenne (dB, puissance) des coupe-bandes sur la bande de la voix (150 Hz - 6 kHz, échelle log). */
    inline float meanLossDb (bal::DeFeed& d)
    {
        double acc = 0; int n = 0;
        for (double f = 150.0; f <= 6000.0; f *= 1.02, ++n)
        {
            double p = 1.0;
            for (auto& nv : d.notchView)
            {
                const float fr = nv.freq.load(), db = nv.db.load();
                if (fr <= 0.0f || db > -0.1f) continue;
                const auto c = bal::dsp::makeCoeffs (bal::dsp::FilterType::bell, SR, fr, bal::DeFeed::rbjQ (nv.q.load(), db), db);
                const double w = 2.0 * juce::MathConstants<double>::pi * f / SR;
                const std::complex<double> z1 = std::polar (1.0, -w), z2 = std::polar (1.0, -2.0 * w);
                const auto h = (c.b0 + c.b1 * z1 + c.b2 * z2) / (1.0 + c.a1 * z1 + c.a2 * z2);
                p *= std::norm (h);
            }
            const int bins = d.viewBins.load();
            if (bins > 2)
            {
                const int kb = juce::jlimit (0, bins - 1, (int) std::lround (f / (SR * 0.5) * (bins - 1)));
                p *= std::pow (10.0, -d.reductionView[(size_t) kb].load() / 10.0);
            }
            acc += p;
        }
        return (float) (10.0 * std::log10 (acc / n));
    }

    struct Ramp { float reached; int howls; float loss = 0; int notches = 0; };

    /** Montée lente du gain (1 dB toutes les 2 s) : gain atteint avant qu'un larsen ne s'installe
        (plus de 40 % du palier qui siffle), et nombre de fenêtres de 50 ms qui ont sifflé en route. */
    inline Ramp ramp (int mode, int type, unsigned seed, float fromDb, float toDb)
    {
        const double stepSec = 2.0;
        const double seconds = (toDb - fromDb + 1.0) * stepSec;
        auto d = mode >= 0 ? make (mode) : nullptr;
        if (d != nullptr && std::getenv ("BAL_DEFEED_TRACE") != nullptr && std::atoi (std::getenv ("BAL_DEFEED_TRACE")) == type * 10 + mode) d->debug = true;
        const auto st = runLoop (d.get(), type, seed, false, seconds, [&] (double sec) { return fromDb + std::floor (sec / stepSec); }, stepSec);
        Ramp r { fromDb - 1.0f, 0 };
        if (d != nullptr && d->debug)
            for (size_t i = 0; i < st.howlPerStep.size(); ++i) std::printf ("  palier %zu (t=%.0fs, gain %.0f dB) : %d/%d\n", i, i * stepSec, fromDb + i, st.howlPerStep[i], st.winsPerStep[i]);
        for (size_t i = 0; i < st.howlPerStep.size(); ++i)
        {
            if (st.winsPerStep[i] == 0) break;
            if (st.howlPerStep[i] > (int) (0.4 * st.winsPerStep[i])) break;
            r.reached = fromDb + (float) i;
            r.howls += st.howlPerStep[i];
        }
        if (d != nullptr)
        {
            r.loss = meanLossDb (*d);
            for (auto& nv : d->notchView) if (nv.freq.load() > 0.0f && nv.db.load() < -1.0f) ++r.notches;
        }
        return r;
    }

    inline void calibrate()
    {
        for (int m = 0; m < 2; ++m)
        {
            Source src (m == 1, 3);
            double e = 0, pk = 0; const int n = (int) (SR * 20);
            double ek[3] {}; int nk[3] {};
            for (int i = 0; i < n; ++i) { const double x = src.next(); e += x * x; pk = std::max (pk, std::abs (x)); ek[src.sp.kind] += x * x; ++nk[src.sp.kind]; }
            if (m == 0) for (int k = 1; k < 3; ++k) std::cout << " type " << k << " RMS " << 10.0 * std::log10 (ek[k] / juce::jmax (1, nk[k])) << "\n";
            std::cout << (m ? "musique" : "voix") << " : RMS " << 10.0 * std::log10 (e / n) << " dBFS, crête " << 20.0 * std::log10 (pk) << " dBFS\n";
        }
    }

    /** Réponse de la boucle de chaque salle : combien de pics à moins de X dB du maximum, et perte minimale
        (idéale) pour gagner X dB en ne coupant que l'excès. */
    inline void analyseRooms()
    {
        static const char* names[] = { "retour", "contre", "portable", "réverb" };
        for (int type = 0; type < 4; ++type)
        {
            Room room (1, type);
            const int N = 65536;
            std::vector<float> ir ((size_t) N * 2, 0.0f);
            room.dist = 0.0f;
            for (int i = 0; i < N; ++i) { room.push (i == 0 ? 1.0f : 0.0f); ir[(size_t) i] = room.pick (1.0f); }
            juce::dsp::FFT fft (16);
            fft.performFrequencyOnlyForwardTransform (ir.data());
            std::vector<float> db ((size_t) N / 2);
            float mx = -200;
            const int k0 = (int) (150.0 * N / SR), k1 = (int) (8000.0 * N / SR);
            for (int k = k0; k <= k1; ++k) { db[(size_t) k] = 20.0f * std::log10 (ir[(size_t) k] + 1e-9f); mx = juce::jmax (mx, db[(size_t) k]); }
            for (float X : { 3.0f, 6.0f, 9.0f, 12.0f })
            {
                int peaks = 0; double acc = 0; int n = 0;
                for (int k = k0 + 1; k < k1; ++k)
                    if (db[(size_t) k] > mx - X && db[(size_t) k] >= db[(size_t) k - 1] && db[(size_t) k] >= db[(size_t) k + 1]) ++peaks;
                // perte idéale (sur 150 Hz - 6 kHz, échelle log) pour ramener tout sous (mx - X)
                for (double f = 150.0; f <= 6000.0; f *= 1.002, ++n)
                {
                    const float v = db[(size_t) std::lround (f * N / SR)];
                    const float cut = juce::jmax (0.0f, v - (mx - X));
                    acc += std::pow (10.0, -cut / 10.0);
                }
                std::cout << "  " << names[type] << " : +" << X << " dB -> " << peaks << " pics à couper, perte idéale " << 10.0 * std::log10 (acc / n) << " dB\n";
            }
        }
    }

    /** Coût de calcul : fraction d'un cœur pour traiter du stéréo en temps réel. */
    inline void cpu()
    {
        for (double sr : { 48000.0, 96000.0, 192000.0 })
            for (int mode : { 0, 1 })
            {
                bal::DeFeed d;
                juce::AudioProcessor::BusesLayout l;
                l.inputBuses.add (juce::AudioChannelSet::stereo()); l.outputBuses.add (juce::AudioChannelSet::stereo());
                d.setBusesLayout (l); d.setRateAndBufferSizeDetails (sr, 64); d.prepareToPlay (sr, 64);
                setP (d, "mode", (float) mode);
                juce::AudioBuffer<float> b (2, 64); juce::MidiBuffer mi; juce::Random r (1);
                const int blocks = (int) (sr * 10 / 64);
                const auto t0 = juce::Time::getMillisecondCounterHiRes();
                for (int i = 0; i < blocks; ++i)
                {
                    for (int c = 0; c < 2; ++c) for (int j = 0; j < 64; ++j) b.setSample (c, j, 0.1f * (r.nextFloat() - 0.5f) + 0.05f * (float) std::sin (0.07 * (i * 64 + j)));
                    d.processBlock (b, mi);
                }
                const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
                std::cout << "  CPU " << sr / 1000 << " kHz " << (mode == 0 ? "hybride" : "notches") << " : " << juce::String (ms / 100.0, 2) << " % d'un cœur, latence " << d.getLatencySamples() * 1000.0 / sr << " ms\n";
            }
    }

    inline void run (bool quick = false)
    {
        if (std::getenv ("BAL_DEFEED_CPU") != nullptr) { cpu(); return; }
        if (std::getenv ("BAL_DEFEED_ROOMS") != nullptr) { analyseRooms(); return; }
        if (std::getenv ("BAL_DEFEED_CAL") != nullptr) { calibrate(); return; }
        std::cout << "\n== Banc DeFeed : boucle micro -> enceinte -> salle (montée du gain, 1 dB / 2 s) ==\n";
        static const char* names[] = { "retour de scène", "micro contre l'enceinte", "ordinateur portable", "salle réverbérante" };
        const int seeds = quick ? 1 : 2;
        float sumN = 0, sumH = 0; int sumHowlN = 0, sumHowlH = 0, nRooms = 0;
        std::vector<std::pair<int, unsigned>> rooms;
        for (int type = 0; type < 4; ++type)
            for (unsigned s = 1; s <= (unsigned) seeds; ++s) rooms.push_back ({ type, s });
        std::vector<float> refs;
        for (auto [type, seed] : rooms)
        {
            const auto ref = ramp (-1, type, seed, -40.0f, 10.0f);
            const auto nt = ramp (1, type, seed, ref.reached - 6.0f, ref.reached + 30.0f);
            const auto hy = ramp (0, type, seed, ref.reached - 6.0f, ref.reached + 30.0f);
            std::cout << "  " << names[type] << " #" << seed << " : seuil sans DeFeed " << ref.reached << " dB | notches +"
                      << (nt.reached - ref.reached) << " dB (" << nt.howls << " sifflements, " << nt.notches << " filtres, perte voix " << juce::String (nt.loss, 1)
                      << " dB) | hybride +" << (hy.reached - ref.reached) << " dB (" << hy.howls << " sifflements, perte " << juce::String (hy.loss, 1) << " dB)\n";
            sumN += nt.reached + nt.loss - ref.reached; sumH += hy.reached + hy.loss - ref.reached;
            sumHowlN += nt.howls; sumHowlH += hy.howls; ++nRooms;
            refs.push_back (ref.reached);
        }
        // gain fixe 6 dB au-dessus du seuil, on parle 30 s : combien de sifflements après la mise en place ?
        int howlAfterN = 0, howlAfterH = 0;
        {
            int i = 0; int totN = 0, totH = 0; float lossN = 0;
            for (auto [type, seed] : rooms)
            {
                const float g = refs[(size_t) i++] + 6.0f;
                auto cst = [&] (double) { return (double) g; };
                for (int mode = 1; mode >= 0; --mode)
                {
                    auto d = make (mode);
                    if (std::getenv ("BAL_DEFEED_TRACE") != nullptr && std::atoi (std::getenv ("BAL_DEFEED_TRACE")) == 100 + type * 10 + mode) d->debug = true;
                    const auto st = runLoop (d.get(), type, seed, false, 30.0, cst, 1.0);
                    int first = 0, later = 0;
                    for (size_t k = 0; k < st.howlPerStep.size(); ++k) (k < 3 ? first : later) += st.howlPerStep[k];
                    int nf = 0; for (auto& nv : d->notchView) if (nv.freq.load() > 0.0f && nv.db.load() < -1.0f) ++nf;
                    const float loss = meanLossDb (*d);
                    if (d->debug)
                        for (auto& nv : d->notchView)
                            if (nv.freq.load() > 0.0f) std::printf ("    filtre %.1f Hz Q %.1f %.1f dB\n", nv.freq.load(), nv.q.load(), nv.db.load());
                    std::cout << "    +6 dB " << names[type] << " #" << seed << (mode == 1 ? " notches" : " hybride") << " : sifflements " << first
                              << " (3 premières s) puis " << later << ", " << nf << " filtres, perte voix " << juce::String (loss, 1) << " dB\n";
                    if (mode == 1) { totN += later; lossN += loss; } else totH += later;
                }
            }
            howlAfterN = totN; howlAfterH = totH;
            std::cout << "  +6 dB : sifflements après 3 s : notches " << totN << " (perte moyenne " << lossN / (float) rooms.size() << " dB), hybride " << totH << "\n";
        }
        // KILL THEM ALL : même situation (+6 dB) puis plus dur (+10 dB), notches et hybride, normal vs Kill
        int killLater[2] = { 0, 0 }, normLater10 = 0, killLater10 = 0; float killLoss = 0;
        {
            int i = 0;
            for (auto [type, seed] : rooms)
            {
                const float thr = refs[(size_t) i++];
                for (float over : { 6.0f, 10.0f })
                {
                    auto cst = [&] (double) { return (double) (thr + over); };
                    for (int kill = 0; kill <= 1; ++kill)
                        for (int mode = 1; mode >= 0; --mode)
                        {
                            if (over == 6.0f && kill == 0) continue;   // déjà mesuré plus haut
                            auto d = make (mode);
                            setP (*d, "kill", (float) kill);
                            const auto st = runLoop (d.get(), type, seed, false, 30.0, cst, 1.0);
                            int later = 0;
                            for (size_t k = 3; k < st.howlPerStep.size(); ++k) later += st.howlPerStep[k];
                            const float loss = meanLossDb (*d);
                            std::cout << "    +" << (int) over << " dB " << names[type] << " #" << seed << (mode == 1 ? " notches" : " hybride")
                                      << (kill ? " KILL" : "") << " : sifflements après 3 s " << later << ", perte voix " << juce::String (loss, 1) << " dB\n";
                            if (over == 6.0f && kill) { killLater[mode] += later; if (mode == 1) killLoss += loss; }
                            if (over == 10.0f && mode == 1) (kill ? killLater10 : normLater10) += later;
                        }
                }
            }
            std::cout << "  KILL +6 dB : sifflements après 3 s : notches " << killLater[1] << " (normal " << howlAfterN << ", perte moyenne "
                      << killLoss / (float) rooms.size() << " dB), hybride " << killLater[0] << " (normal " << howlAfterH << ")\n";
            std::cout << "  +10 dB notches : normal " << normLater10 << " / KILL " << killLater10 << "\n";
            check (killLater[1] <= howlAfterN && killLater10 <= normLater10,
                   juce::String::fromUTF8 ("DeFeed Kill them all : moins de sifflements qu'en mode normal (+6 dB : ") + juce::String (killLater[1]) + " / "
                   + juce::String (howlAfterN) + ", +10 dB : " + juce::String (killLater10) + " / " + juce::String (normLater10) + ")");
        }
        const float gN = sumN / (float) nRooms, gH = sumH / (float) nRooms;
        std::cout << "  MOYENNE : notches +" << gN << " dB net (gain atteint + perte voix) (" << sumHowlN << " sifflements), hybride +" << gH << " dB (" << sumHowlH << " sifflements)\n";

        // fausses détections, sans boucle (la source seule) : voix et musique ne doivent pas être creusées
        float worstVoice = 0, worstMusic = 0, worstMusicH = 0;
        int falseNotches = 0;
        auto none = [] (double) { return -120.0; };
        for (unsigned seed = 1; seed <= 3; ++seed)
            for (int music = 0; music < 2; ++music)
            {
                const auto ref = runLoop (nullptr, 0, seed, music == 1, 15.0, none, 15.0);
                for (int mode = 1; mode >= (music ? 0 : 1); --mode)
                {
                    auto d = make (mode);
                    if (std::getenv ("BAL_DEFEED_TRACE") != nullptr && std::atoi (std::getenv ("BAL_DEFEED_TRACE")) == 200 + (int) seed * 10 + music) d->debug = mode == 1;
                    const auto w = runLoop (d.get(), 0, seed, music == 1, 15.0, none, 15.0);
                    const float diff = (float) (10.0 * std::log10 ((w.eOut + 1e-12) / (ref.eOut + 1e-12)));
                    if (music == 0) worstVoice = juce::jmin (worstVoice, diff);
                    else if (mode == 1) worstMusic = juce::jmin (worstMusic, diff);
                    else worstMusicH = juce::jmin (worstMusicH, diff);
                    if (music == 1 && mode == 1)
                        for (auto& nv : d->notchView) if (nv.freq.load() > 0.0f && nv.db.load() < -3.0f) ++falseNotches;
                }
            }
        std::cout << "  sans larsen (source seule) : voix " << worstVoice << " dB, musique " << worstMusic
                  << " dB (notches) / " << worstMusicH << " dB (hybride), filtres posés sur la musique : " << falseNotches << "\n";

        check (howlAfterN < 400 && howlAfterH < 150, juce::String::fromUTF8 ("DeFeed : gain 6 dB au-dessus du seuil, larsen tenu (sifflements après 3 s : ")
               + juce::String (howlAfterN) + " notches / " + juce::String (howlAfterH) + " hybride)");
        check (worstVoice > -0.8f && worstMusic > -1.0f && worstMusicH > -2.0f,
               BAL_TR ("DeFeed : musique sous le seuil peu touchée (") + juce::String (worstMusic, 2) + " / " + juce::String (worstMusicH, 2) + " dB)");
    }
}
