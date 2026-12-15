#pragma once

#include "BalProcessor.h"

namespace bal
{
    /** Banque de plugins internes BAL. */
    struct InternalPlugins
    {
        static constexpr const char* formatName = "BAL";

        static juce::StringArray getNames();
        static std::unique_ptr<BalProcessor> create (const juce::String& name);
        static juce::String getDescription (const juce::String& name);

        /** Description utilisable par la liste de plugins / la session. */
        static juce::PluginDescription makeDescription (const juce::String& name);
        static bool isInternal (const juce::PluginDescription& d) { return d.pluginFormatName == formatName; }
    };
}
