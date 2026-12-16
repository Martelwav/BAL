#pragma once

#include "../BalCommon.h"


namespace bal
{
    /** Charge CPU de tout l'ordinateur (Windows / macOS / Linux), tous cœurs confondus, 0..1.
        À appeler régulièrement depuis le thread message (≈ 1 fois par seconde) : la valeur
        est la charge moyenne depuis l'appel précédent. Ne touche jamais au thread audio. */
    class SystemLoad
    {
    public:
        static SystemLoad& get() { static SystemLoad s; return s; }

        /** Met à jour si la dernière mesure date de plus de 700 ms, puis renvoie la charge. */
        float update()
        {
            const double now = juce::Time::getMillisecondCounterHiRes();
            if (now - lastMs < 700.0) return load;
            lastMs = now;
            juce::uint64 busy = 0, total = 0;
            if (! read (busy, total)) return load = -1.0f;
            if (prevTotal != 0 && total > prevTotal)
            {
                const double b = (double) (busy - prevBusy), t = (double) (total - prevTotal);
                const float v = (float) juce::jlimit (0.0, 1.0, b / t);
                load = load < 0.0f ? v : load * 0.4f + v * 0.6f;   // léger lissage
            }
            prevBusy = busy; prevTotal = total;
            return load;
        }
        float getLoad() const { return load; }   // < 0 : inconnu

    private:
        static bool read (juce::uint64& busy, juce::uint64& total);

        double lastMs = 0.0;
        juce::uint64 prevBusy = 0, prevTotal = 0;
        float load = -1.0f;
    };

    /** Nom du système, pour les libellés (« Windows », « macOS », « Linux »). */
    inline juce::String systemName()
    {
       #if JUCE_WINDOWS
        return "Windows";
       #elif JUCE_MAC
        return "macOS";
       #else
        return "Linux";
       #endif
    }
}
