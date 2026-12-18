#pragma once

#include "../BalCommon.h"

namespace bal
{
    /** Pont audio entre deux périphériques qui n'ont PAS la même horloge.

        Deux cartes son (ou une entrée et une sortie distinctes) ne tournent jamais exactement à la même
        vitesse : quelques dizaines de ppm d'écart suffisent à vider ou remplir n'importe quel buffer en
        quelques minutes -> clic, trou, décrochage. Le pont corrige en continu :

        - le périphérique source écrit ses blocs dans un buffer circulaire sans verrou (1 écrivain, 1 lecteur) ;
        - le périphérique destination relit avec un rééchantillonneur à ratio variable (sinc fenêtré 32 points,
          interpolation polyphase) ;
        - une boucle PI ajuste le ratio pour garder le remplissage sur sa consigne : la dérive d'horloge
          est absorbée en douceur (corrections de quelques ppm, inaudibles) ;
        - il gère aussi des fréquences nominales différentes (44,1 kHz -> 48 kHz…) ;
        - gigue : l'irrégularité d'arrivée des blocs (pilotes Windows, USB…) est mesurée des deux côtés et la
          consigne de remplissage s'agrandit pour la couvrir ; après un décrochage, la marge grandit encore
          (buffer « suffisant » trouvé tout seul). La latence ajoutée est publiée pour la compensation.

        Les deux threads audio ne s'attendent jamais l'un l'autre. */
    class ClockBridge
    {
    public:
        static constexpr int maxChannels = 32;
        static constexpr int taps = 32, phases = 512;

        ClockBridge (int sourceEngineId, int destEngineId, int numChannels,
                     double sourceRate, double destRate, int sourceBlock, int destBlock)
            : sourceId (sourceEngineId), destId (destEngineId),
              numCh (juce::jlimit (1, maxChannels, numChannels)),
              srcRate (sourceRate), dstRate (destRate)
        {
            capacity = juce::nextPowerOfTwo (juce::jmax (16384, 8 * (sourceBlock + destBlock) + 4096));
            mask = (juce::uint64) capacity - 1;
            ring.setSize (numCh, capacity);
            ring.clear();
            output.setSize (numCh, maxBlockSize);
            output.clear();
            nominal = srcRate / dstRate;
            // consigne : un bloc source + un bloc destination (en échantillons source) + marge + demi-filtre
            target = (double) sourceBlock + (double) destBlock * nominal
                     + juce::jmax (96.0, 0.5 * ((double) sourceBlock + (double) destBlock * nominal)) + taps / 2;
            baseTarget = target;
            maxExtra = 0.25 * srcRate;   // jamais plus de 250 ms de marge ajoutée
            latency.store ((int) std::round ((target + taps / 2) / nominal));
            buildTable();
        }

        int getSourceId() const noexcept   { return sourceId; }
        int getDestId() const noexcept     { return destId; }
        int getNumChannels() const noexcept { return numCh; }

        //======================================================================
        /** Thread audio de la source. */
        void write (const float* const* in, int numIn, int n, double nowSeconds = -1.0) noexcept
        {
            if (nowSeconds < 0.0) nowSeconds = juce::Time::getMillisecondCounterHiRes() * 0.001;
            const auto w = written.load (std::memory_order_relaxed);
            const auto r = readIndex.load (std::memory_order_acquire);
            if (w + (juce::uint64) n - r > (juce::uint64) capacity)
            {
                overruns.fetch_add (1, std::memory_order_relaxed);   // lecteur arrêté : on écrase, il se resynchronisera
            }
            const int start = (int) (w & mask);
            const int first = juce::jmin (n, capacity - start);
            for (int c = 0; c < numCh; ++c)
            {
                const float* src = c < numIn ? in[c] : nullptr;
                auto* d = ring.getWritePointer (c);
                if (src != nullptr)
                {
                    juce::FloatVectorOperations::copy (d + start, src, first);
                    if (first < n) juce::FloatVectorOperations::copy (d, src + first, n - first);
                }
                else
                {
                    juce::FloatVectorOperations::clear (d + start, first);
                    if (first < n) juce::FloatVectorOperations::clear (d, n - first);
                }
            }
            // gigue d'arrivée des blocs source (écart à l'intervalle attendu), pic à décroissance lente
            const double prevT = lastWriteTime.load (std::memory_order_relaxed);
            if (prevT > 0.0)
            {
                const double expected = (double) lastWriteBlock.load (std::memory_order_relaxed) / srcRate;
                const double j = std::abs ((nowSeconds - prevT) - expected);
                const double p = srcJitterPeak.load (std::memory_order_relaxed);
                srcJitterPeak.store (j > p ? juce::jmin (j, 0.1) : p * 0.9997, std::memory_order_relaxed);
            }
            lastWriteBlock.store (n, std::memory_order_relaxed);
            lastWriteTime.store (nowSeconds, std::memory_order_relaxed);
            written.store (w + (juce::uint64) n, std::memory_order_release);
        }

        /** Thread audio de la destination : produit n échantillons dans getOutput(). */
        void read (int n, double nowSeconds = -1.0) noexcept
        {
            if (nowSeconds < 0.0) nowSeconds = juce::Time::getMillisecondCounterHiRes() * 0.001;
            n = juce::jmin (n, output.getNumSamples());
            const auto w = written.load (std::memory_order_acquire);
            // position estimée de la source « maintenant » : supprime la dent de scie due à la taille
            // de ses blocs (sinon elle se replie près du continu quand les tailles de blocs sont multiples)
            const double since = juce::jlimit (0.0, (double) lastWriteBlock.load (std::memory_order_relaxed) / srcRate,
                                               nowSeconds - lastWriteTime.load (std::memory_order_relaxed));
            const double wEst = (double) w + since * srcRate;
            const double needed = (double) n * nominal * 1.02 + taps;

            // gigue côté destination (même mesure) puis consigne = base + couverture de la gigue + marge apprise
            if (lastReadTime > 0.0)
            {
                const double j = std::abs ((nowSeconds - lastReadTime) - (double) lastReadBlock / dstRate);
                dstJitterPeak = j > dstJitterPeak ? juce::jmin (j, 0.1) : dstJitterPeak * 0.9997;
            }
            lastReadTime = nowSeconds; lastReadBlock = n;
            {
                const double jitterCover = 2.0 * (srcJitterPeak.load (std::memory_order_relaxed) + dstJitterPeak) * srcRate;
                const double wanted = baseTarget + juce::jmin (maxExtra, juce::jmax (extraMargin, jitterCover));
                // la consigne ne monte que par paliers (> 5 %) et ne redescend que lentement : pas de pompage
                if (wanted > target * 1.05) target = wanted;
                else if (wanted < target) target = juce::jmax (wanted, target - 0.02 * (double) n);
                latency.store ((int) std::round ((target + taps / 2) / nominal), std::memory_order_relaxed);
                targetSamples.store ((float) target, std::memory_order_relaxed);
            }

            if (! locked)
            {
                // attendre d'avoir de quoi tenir la consigne, puis s'aligner dessus
                if ((double) w >= target + needed)
                {
                    readPos = (double) w - target;
                    locked = true;
                    filtered = target;
                    integral = 0.0;
                    fadeIn = 0;
                }
                else { output.clear (0, n); return; }
            }

            double avail = (double) w - readPos;
            const double availEst = wEst - readPos;
            if (avail > (double) capacity - 2.0 * needed || avail > target * 4.0 + 8192.0)
            {
                // trop d'avance (lecteur en retard / source qui a sauté) : on se recale
                readPos = (double) w - target; avail = target;
                filtered = target; integral = 0.0;
                resyncs.fetch_add (1, std::memory_order_relaxed);
                fadeIn = 0;
            }

            // boucle PI sur le remplissage : ratio = nominal × (1 + correction)
            const double dt = (double) n / dstRate;
            const double a = 1.0 - std::exp (-dt / 0.8);
            filtered += a * (availEst - filtered);
            // PI critique (ζ = 1, ωn = 0,15 rad/s) : rattrapage doux, sans oscillation ni modulation audible
            const double err = filtered - target;                 // en échantillons source
            const double F = srcRate, wn = 0.12;
            const double kp = 2.0 * wn / F, ki = wn * wn / F;
            integral = juce::jlimit (-0.002, 0.002, integral + ki * err * dt);
            const double corr = juce::jlimit (-0.003, 0.003, kp * err + integral);
            ratio = nominal * (1.0 + corr);
            correctionPpm.store ((float) (corr * 1.0e6), std::memory_order_relaxed);
            fillSamples.store ((float) filtered, std::memory_order_relaxed);

            if (avail < (double) n * ratio + taps / 2 + 2)
            {
                // la source n'a pas livré (périphérique arrêté, gros décrochage) : silence + nouveau calage
                output.clear (0, n);
                locked = false;
                lastUnderrunAvail.store ((float) avail);
                underruns.fetch_add (1, std::memory_order_relaxed);
                // décrochage en cours de route : marge agrandie (buffer suffisant trouvé tout seul)
                extraMargin = juce::jmin (maxExtra, juce::jmax (extraMargin * 1.5, extraMargin + juce::jmax (256.0, 0.5 * (baseTarget))));
                return;
            }

            const int half = taps / 2;
            for (int c = 0; c < numCh; ++c)
            {
                const float* src = ring.getReadPointer (c);
                float* d = output.getWritePointer (c);
                double pos = readPos;
                for (int i = 0; i < n; ++i)
                {
                    const double ip = std::floor (pos);
                    const double frac = pos - ip;
                    const auto base = (juce::uint64) ip - (juce::uint64) (half - 1);
                    const double ph = frac * phases;
                    const int p0 = juce::jmin (phases - 1, (int) ph);
                    const float t = (float) (ph - p0);
                    const float* k0 = table.data() + (size_t) p0 * taps;
                    const float* k1 = k0 + taps;
                    float acc = 0.0f;
                    for (int k = 0; k < taps; ++k)
                    {
                        const float coef = k0[k] + t * (k1[k] - k0[k]);
                        acc += coef * src[(base + (juce::uint64) k) & mask];
                    }
                    d[i] = acc;
                    pos += ratio;
                }
            }
            readPos += ratio * n;
            readIndex.store ((juce::uint64) readPos - (juce::uint64) half, std::memory_order_release);

            if (fadeIn < fadeLen)
            {
                for (int i = 0; i < n && fadeIn + i < fadeLen; ++i)
                {
                    const float g = (float) (fadeIn + i) / (float) fadeLen;
                    for (int c = 0; c < numCh; ++c) output.getWritePointer (c)[i] *= g;
                }
                fadeIn += n;
            }
        }

        const float* const* getOutput() const noexcept { return output.getArrayOfReadPointers(); }

        /** Latence ajoutée par le pont, en échantillons de la destination. */
        int getLatencySamples() const noexcept { return latency.load (std::memory_order_relaxed); }
        /** Consigne de remplissage actuelle (échantillons source) et gigue mesurée (s), pour l'affichage. */
        std::atomic<float> targetSamples { 0.0f };
        double getJitterSeconds() const noexcept { return srcJitterPeak.load (std::memory_order_relaxed); }

        std::atomic<int> underruns { 0 }, overruns { 0 }, resyncs { 0 };
        std::atomic<float> correctionPpm { 0.0f }, fillSamples { 0.0f }, lastUnderrunAvail { 0.0f };
        bool isLocked() const noexcept { return locked; }

    private:
        void buildTable()
        {
            // sinc fenêtré (Kaiser β=8), coupure sous le Nyquist le plus bas des deux périphériques
            table.assign ((size_t) (phases + 1) * taps, 0.0f);
            const double cutoff = 0.94 * juce::jmin (1.0, 1.0 / nominal);
            const double beta = 8.0;
            auto bessel0 = [] (double x) { double s = 1.0, t = 1.0; for (int k = 1; k < 30; ++k) { t *= (x / (2.0 * k)) * (x / (2.0 * k)); s += t; } return s; };
            const double i0b = bessel0 (beta);
            for (int p = 0; p <= phases; ++p)
            {
                const double frac = (double) p / phases;
                double sum = 0.0;
                for (int k = 0; k < taps; ++k)
                {
                    const double x = (double) k - (taps / 2 - 1) - frac;     // distance à la position lue
                    const double sx = cutoff * x;
                    const double sinc = std::abs (sx) < 1.0e-9 ? 1.0 : std::sin (juce::MathConstants<double>::pi * sx) / (juce::MathConstants<double>::pi * sx);
                    const double wpos = x / (taps / 2.0);
                    const double win = std::abs (wpos) >= 1.0 ? 0.0 : bessel0 (beta * std::sqrt (1.0 - wpos * wpos)) / i0b;
                    const double v = cutoff * sinc * win;
                    table[(size_t) p * taps + (size_t) k] = (float) v;
                    sum += v;
                }
                // gain DC exactement unitaire pour chaque phase
                for (int k = 0; k < taps; ++k) table[(size_t) p * taps + (size_t) k] = (float) (table[(size_t) p * taps + (size_t) k] / sum);
            }
        }

        const int sourceId, destId, numCh;
        const double srcRate, dstRate;
        int capacity = 16384;
        juce::uint64 mask = 16383;
        juce::AudioBuffer<float> ring, output;
        std::vector<float> table;
        std::atomic<juce::uint64> written { 0 }, readIndex { 0 };
        std::atomic<int> lastWriteBlock { 0 }, latency { 0 };
        std::atomic<double> srcJitterPeak { 0.0 };
        std::atomic<double> lastWriteTime { 0.0 };

        // état du lecteur (thread destination uniquement)
        double nominal = 1.0, ratio = 1.0, target = 512.0, readPos = 0.0, filtered = 0.0, integral = 0.0;
        double baseTarget = 512.0, extraMargin = 0.0, maxExtra = 12000.0, dstJitterPeak = 0.0, lastReadTime = 0.0;
        int lastReadBlock = 0;
        bool locked = false;
        int fadeIn = 0;
        static constexpr int fadeLen = 256;
    };
}
