#pragma once

#include "../Core/PluginManager.h"

namespace bal
{
    /** Préférences de l'application (fichier BAL.settings à côté de la liste des plugins). */
    struct AppSettings
    {
        static juce::PropertiesFile& get()
        {
            static std::unique_ptr<juce::PropertiesFile> file = []
            {
                juce::PropertiesFile::Options o;
                o.applicationName = "BAL";
                o.filenameSuffix = ".settings";
                o.osxLibrarySubFolder = "Application Support";
                o.folderName = "BAL";
                auto f = PluginManager::getSettingsDirectory().getChildFile ("BAL.settings");
                return std::make_unique<juce::PropertiesFile> (f, o);
            }();
            return *file;
        }

        static float uiScale()        { return (float) juce::jlimit (0.7, 2.0, get().getDoubleValue ("uiScale", 1.0)); }
        static float textScale()      { return (float) juce::jlimit (0.8, 1.6, get().getDoubleValue ("textScale", 1.0)); }
        static bool daylight()        { return get().getBoolValue ("daylight", false); }
        static bool sandboxDefault()  { return get().getBoolValue ("sandboxDefault", false); }
        static bool pluginsOnTop()    { return get().getBoolValue ("pluginsOnTop", false); }
        static bool matchDriverRate() { return get().getBoolValue ("matchDriverRate", true); }
        static bool multicore()       { return get().getBoolValue ("audio.multicore", true); }

        /** Mode avancé (timeline / cues, snapshots, timecode, mélange de cartes son). Premier lancement :
            mode simple ; une installation qui existait déjà garde tout (mode avancé). */
        static bool advanced()
        {
            auto& p = get();
            if (! p.containsKey ("ui.advanced"))
            {
                // installation déjà utilisée (fenêtre ou session mémorisées, réglages d'affichage) : on garde tout
                bool existing = false;
                for (auto* k : { "window", "lastSession", "language", "uiScale", "textScale", "daylight", "ui.hideBottom", "sandboxDefault" })
                    existing |= p.containsKey (k);
                existing |= PluginManager::getSettingsDirectory().getChildFile ("plugins.xml").existsAsFile();
                p.setValue ("ui.advanced", existing);
                p.saveIfNeeded();
            }
            return p.getBoolValue ("ui.advanced", false);
        }
        static void setAdvanced (bool on) { get().setValue ("ui.advanced", on); get().saveIfNeeded(); }
    };
}
