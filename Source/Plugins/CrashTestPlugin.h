#pragma once

#include "BalProcessor.h"

namespace bal
{
   #if BAL_TESTS
    /** Plugin de test : gain, plantage ou blocage à la demande (sert à valider la sandbox). */
    class CrashTestPlugin : public BalProcessor
    {
    public:
        static APVTS::ParameterLayout layout()
        {
            APVTS::ParameterLayout l;
            auto g = makeGroup ("main", "Test");
            g->addChild (makeFloat ("gain", "Gain", -24.0f, 24.0f, 6.0f, 0.0f, "dB"));
            g->addChild (makeBool ("crash", "Crash", false));
            g->addChild (makeBool ("hang", "Hang", false));
            g->addChild (makeFloat ("lat", "Latence", 0.0f, 64.0f, 0.0f, 0.0f, "ech"));
            l.add (std::move (g));
            return l;
        }
        CrashTestPlugin() : BalProcessor ("BAL CrashTest", layout()) { pGain = raw ("gain"); pCrash = raw ("crash"); pHang = raw ("hang"); pLat = raw ("lat"); }
        void prepare (double, int) override { std::memset (dl, 0, sizeof (dl)); }
        void process (juce::AudioBuffer<float>& b, int nCh, int n) override
        {
            if (vb (pCrash)) { volatile int* p = nullptr; *p = 42; std::abort(); }
            if (vb (pHang)) { for (;;) juce::Thread::sleep (100); }
            const float g = dbToGain (v (pGain));
            for (int c = 0; c < nCh; ++c) b.applyGain (c, 0, n, g);
            const int lat = juce::roundToInt (v (pLat));
            if (lat != getLatencySamples()) setLatencySamples (lat);
            if (lat > 0)   // retard pur (test de la compensation de latence)
                for (int c = 0; c < juce::jmin (nCh, 2); ++c)
                {
                    auto* x = b.getWritePointer (c);
                    for (int i = 0; i < n; ++i)
                    {
                        dl[c][wp[c]] = x[i];
                        x[i] = dl[c][(wp[c] - lat + 128) & 127];
                        wp[c] = (wp[c] + 1) & 127;
                    }
                }
        }
        std::atomic<float> *pGain, *pCrash, *pHang, *pLat;
        float dl[2][128] {};
        int wp[2] {};
    };
   #endif
}
