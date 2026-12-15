#pragma once

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
#include <juce_osc/juce_osc.h>

#if JUCE_MAJOR_VERSION < 8
 /* Compatibilité JUCE 7 (build Windows MinGW) : FontOptions n'existe qu'à partir de JUCE 8. */
 #include <juce_graphics/juce_graphics.h>
 namespace juce
 {
     struct FontOptions
     {
         FontOptions (float h, int style = Font::plain) : height (h), styleFlags (style) {}
         FontOptions (const String& n, float h, int style) : name (n), height (h), styleFlags (style) {}
         operator Font() const { return name.isEmpty() ? Font (height, styleFlags) : Font (name, height, styleFlags); }
         String name; float height; int styleFlags;
     };
 }
#endif

#include <atomic>
#include <memory>
#include <vector>
#include <array>
#include <functional>

/** Littéral UTF-8 -> juce::String (JUCE interprète les const char* comme de l'ASCII). */
#define BAL_TR(literal) juce::String (juce::CharPointer_UTF8 (literal))

#ifndef BAL_VERSION_STRING
 #define BAL_VERSION_STRING "1.0.0"
#endif

namespace bal
{
    constexpr int maxRackChannels   = 8;
    constexpr int maxPluginChannels = 16;
    constexpr int maxBlockSize      = 4096;

    inline float dbToGain (float db) noexcept   { return db <= -120.0f ? 0.0f : std::pow (10.0f, db * 0.05f); }
    inline float gainToDb (float g) noexcept    { return g <= 1.0e-6f ? -120.0f : 20.0f * std::log10 (g); }

    /** Lock-free peak meter written by the audio thread and read by the UI. */
    struct PeakMeter
    {
        std::atomic<float> peak { 0.0f };

        void push (const float* data, int n) noexcept
        {
            float m = 0.0f;
            for (int i = 0; i < n; ++i)
                m = juce::jmax (m, std::abs (data[i]));
            float old = peak.load (std::memory_order_relaxed);
            if (m > old)
                peak.store (m, std::memory_order_relaxed);
        }

        /** UI side: reads then decays the value. */
        float readAndDecay (float decay = 0.80f) noexcept
        {
            float v = peak.load (std::memory_order_relaxed);
            peak.store (v * decay, std::memory_order_relaxed);
            return v;
        }
    };

    /** Unique integer IDs so that mappings and snapshots survive re-ordering. */
    inline int nextObjectId()
    {
        static std::atomic<int> counter { 1000 };
        return ++counter;
    }

    inline void bumpObjectIdAbove (int id)
    {
        // used when loading sessions so newly created objects never collide
        while (nextObjectId() <= id) {}
    }
}
