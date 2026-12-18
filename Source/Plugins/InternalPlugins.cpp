#include "InternalPlugins.h"
#include "EQ8.h"
#include "DynEQ4.h"
#include "Dynamics.h"
#include "MultiComp.h"
#include "AntiLarsen.h"
#include "DeFeed.h"
#include "Exciter.h"
#include "Reverb.h"
#include "ConvReverb.h"
#include "Delay.h"
#include "CrashTestPlugin.h"

namespace bal
{

    namespace
    {
        struct Entry
        {
            juce::String name;
            juce::String category;
            juce::String description;
            std::function<std::unique_ptr<BalProcessor>()> make;
        };

        const std::vector<Entry>& entries()
        {
            static const std::vector<Entry> list {
                { "BAL EQ8",        "EQ",       BAL_TR ("EQ paramétrique 8 bandes"),                      [] { return std::make_unique<EQ8>(); } },
                { "BAL DynEQ4",     "EQ",       "EQ dynamique 4 bandes",                         [] { return std::make_unique<DynEQ4>(); } },
                { "BAL Comp",       "Dynamics", "Compresseur",                                   [] { return std::make_unique<Compressor>(); } },
                { "BAL MultiComp",  "Dynamics", "Compresseur multibande 4 bandes",               [] { return std::make_unique<MultiComp>(); } },
                { "BAL DeEsser",    "Dynamics", BAL_TR ("De-esser bande partagée / large bande"),         [] { return std::make_unique<DeEsser>(); } },
                { "BAL Gate",       "Dynamics", "Noise gate",                                    [] { return std::make_unique<Gate>(); } },
                { "BAL AntiLarsen", "Feedback", BAL_TR ("Anti-larsen automatique à notches (mono/stéréo)"), [] { return std::make_unique<AntiLarsen>(); } },
                { "BAL DeFeed",     "Feedback", BAL_TR ("Réducteur de larsen spectral large bande"),      [] { return std::make_unique<DeFeed>(); } },
                { "BAL Exciter",    "Enhancer", "Exciter harmonique",                            [] { return std::make_unique<Exciter>(); } },
                { "BAL Reverb",     "Reverb",   BAL_TR ("Réverbe algorithmique (Hall, Plate, Room, Gated, Vocal, Drum)"), [] { return std::make_unique<Reverb>(); } },
                { "BAL Convolution", "Reverb",  BAL_TR ("Réverbe à convolution sans latence (IR fournies ou .wav)"), [] { return std::make_unique<ConvReverb>(); } },
                { "BAL Delay",      "Delay",    BAL_TR ("Délai stéréo sans latence (temps, feedback, ping-pong, amortissement des aigus)"), [] { return std::make_unique<Delay>(); } },
                { "BAL BusComp",    "Dynamics", "Compresseur de bus (glue)",                     [] { return std::make_unique<BusComp>(); } },
               #if BAL_TESTS
                { "BAL CrashTest",  "Test",     "Plugin de test (crash / blocage)",              [] { return std::make_unique<CrashTestPlugin>(); } },
               #endif
            };
            return list;
        }
    }

    juce::StringArray InternalPlugins::getNames()
    {
        juce::StringArray s;
        for (auto& e : entries()) s.add (e.name);
        return s;
    }

    std::unique_ptr<BalProcessor> InternalPlugins::create (const juce::String& name)
    {
        for (auto& e : entries())
            if (name == e.name) return e.make();
        return {};
    }

    juce::String InternalPlugins::getDescription (const juce::String& name)
    {
        for (auto& e : entries())
            if (name == e.name) return e.description;
        return {};
    }

    juce::PluginDescription InternalPlugins::makeDescription (const juce::String& name)
    {
        juce::PluginDescription d;
        d.name = name;
        d.descriptiveName = getDescription (name);
        d.pluginFormatName = formatName;
        d.manufacturerName = "BAL Audio";
        d.version = BAL_VERSION_STRING;
        d.fileOrIdentifier = "bal:" + name;
        d.uniqueId = d.deprecatedUid = (int) (juce::String ("bal:" + name).hashCode());
        d.isInstrument = false;
        d.numInputChannels = 2;
        d.numOutputChannels = 2;
        for (auto& e : entries())
            if (name == e.name) d.category = e.category;
        return d;
    }
}
