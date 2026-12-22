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

/** Littéral UTF-8 -> juce::String traduit dans la langue de l'interface (français par défaut).
    JUCE interprète les const char* comme de l'ASCII : tout texte affiché passe par BAL_TR. */
#define BAL_TR(literal) ::bal::tr (literal)

#include "Translations.h"
#include <unordered_map>
#include <string>
#include <cstdlib>

namespace bal
{
    /** Langue de l'interface : 0 = français, 1 = anglais. Héritée par les process sandbox via BAL_LANG. */
    inline std::atomic<int>& uiLanguage()
    {
        static std::atomic<int> l { [] { const char* e = std::getenv ("BAL_LANG"); return (e != nullptr && e[0] == 'e' && e[1] == 'n') ? 1 : 0; }() };
        return l;
    }

    inline bool isEnglish() noexcept { return uiLanguage().load (std::memory_order_relaxed) == 1; }

    inline void setLanguage (bool english)
    {
        uiLanguage().store (english ? 1 : 0);
       #if JUCE_WINDOWS
        _putenv_s ("BAL_LANG", english ? "en" : "fr");
       #else
        setenv ("BAL_LANG", english ? "en" : "fr", 1);
       #endif
    }

    inline juce::String tr (const char* utf8)
    {
        if (isEnglish())
        {
            static const std::unordered_map<std::string, const char*> table = []
            {
                std::unordered_map<std::string, const char*> m;
                for (auto& p : i18n::englishTable) m.emplace (p.fr, p.en);
                return m;
            }();
            if (auto it = table.find (utf8); it != table.end()) return juce::String (juce::CharPointer_UTF8 (it->second));
        }
        return juce::String (juce::CharPointer_UTF8 (utf8));
    }
}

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
    inline std::atomic<int>& objectIdCounter()
    {
        static std::atomic<int> counter { 1000 };
        return counter;
    }

    /** Faux si le bloc contient un NaN ou un infini (test sur les bits : insensible aux options du compilateur). */
    inline bool allFinite (const float* x, int n) noexcept
    {
        juce::uint32 bad = 0;
        for (int i = 0; i < n; ++i)
        {
            juce::uint32 b;
            std::memcpy (&b, x + i, sizeof (b));
            bad |= (juce::uint32) ((b & 0x7f800000u) == 0x7f800000u);
        }
        return bad == 0;
    }

    inline int nextObjectId()
    {
        const int v = objectIdCounter().fetch_add (1) + 1;
        if (v > 0 && v < 2000000000) return v;
        // jamais atteint en pratique (2 milliards d'objets) : on repart sans débordement
        objectIdCounter().store (1000000);
        return objectIdCounter().fetch_add (1) + 1;
    }

    /** Utilisé au chargement d'une session : les objets créés ensuite n'auront jamais un id déjà pris.
        Instantané (avant : une boucle jusqu'à l'id, soit des milliards de tours pour un fichier abîmé). */
    inline void bumpObjectIdAbove (int id)
    {
        if (id <= 0 || id >= 1900000000) return;   // id aberrant (fichier abîmé) : ignoré
        auto& c = objectIdCounter();
        int cur = c.load();
        while (cur < id && ! c.compare_exchange_weak (cur, id)) {}
    }
}

namespace bal
{
    /** Plugins « shell » qui contiennent des centaines de plugins (Waves : WaveShell) : leur scan et leur
        premier chargement prennent bien plus longtemps qu'un plugin ordinaire (vérification des licences). */
    inline bool isSlowShellPlugin (const juce::String& fileOrIdentifier)
    {
        return fileOrIdentifier.containsIgnoreCase ("WaveShell") || fileOrIdentifier.containsIgnoreCase ("Waves");
    }

    /** Ajoute VST3/AU/LV2… au gestionnaire de formats (API changée à partir de JUCE 8.0.11+). */
    inline void addDefaultPluginFormats (juce::AudioPluginFormatManager& fm)
    {
       #if JUCE_MODULE_AVAILABLE_juce_audio_processors_headless
        juce::addDefaultFormatsToManager (fm);
       #else
        fm.addDefaultFormats();
       #endif
    }
}
