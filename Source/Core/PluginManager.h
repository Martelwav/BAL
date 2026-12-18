#pragma once

#include "PluginRunner.h"

namespace bal
{
    /** Formats de plugins, liste des plugins connus, scan hors process et création des runners. */
    class PluginManager : public juce::ChangeBroadcaster
    {
    public:
        PluginManager();
        ~PluginManager() override;

        juce::AudioPluginFormatManager& getFormatManager()   { return formatManager; }
        juce::KnownPluginList& getKnownPlugins()             { return knownPlugins; }

        /** Plugins internes BAL + plugins tiers scannés. */
        juce::Array<juce::PluginDescription> getAllPlugins() const;
        juce::PopupMenu buildPluginMenu (int firstId, juce::Array<juce::PluginDescription>& outList) const;
        bool findDescription (const juce::String& identifier, juce::PluginDescription& out) const;

        /** Crée le(s) runner(s) d'un plugin. sandbox=true : process séparé protégé. */
        std::unique_ptr<PluginRunner> createRunner (const juce::PluginDescription& desc, bool sandbox,
                                                    int requestedChannels, double sampleRate, int blockSize,
                                                    juce::String& error);

        /** Par défaut, les plugins tiers sont chargés en sandbox, les internes BAL dans le process. */
        bool shouldSandboxByDefault (const juce::PluginDescription& d) const;
        bool sandboxThirdPartyByDefault = false;   // in-process par défaut : latence et CPU minimum

        /** Après un scan annulé : retire de la liste noire le plugin dont l'analyse a été interrompue. */
        void forgetCancelledFile();

        void saveKnownList();
        void loadKnownList();
        /** Retire de la liste noire les shells Waves (WaveShell) : un ancien scan trop court les y avait mis. */
        int unblacklistSlowShells();
        static juce::File getSettingsDirectory();

        /** Scanner qui exécute l'analyse de chaque plugin dans un process jetable. */
        class OutOfProcessScanner;

    private:
        juce::AudioPluginFormatManager formatManager;
        juce::KnownPluginList knownPlugins;
    };
}
