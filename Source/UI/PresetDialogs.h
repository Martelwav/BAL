#pragma once

#include "UiCommon.h"

namespace bal::ui
{
    /** Boîtes de dialogue des presets de rack / chaîne (.balrack). */
    struct PresetDialogs
    {
        static std::unique_ptr<juce::FileChooser>& chooser() { static std::unique_ptr<juce::FileChooser> c; return c; }

        /** Demande un nom de fichier puis appelle writer ; confirme ou signale l'échec. */
        static void save (const juce::String& defaultName, std::function<bool (const juce::File&)> writer)
        {
            auto start = Session::getPresetFolder().getChildFile (juce::File::createLegalFileName (defaultName) + ".balrack");
            chooser() = std::make_unique<juce::FileChooser> (BAL_TR ("Enregistrer le preset"), start, "*.balrack");
            chooser()->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                    | juce::FileBrowserComponent::warnAboutOverwriting,
                                    [writer] (const juce::FileChooser& fc)
            {
                auto f = fc.getResult();
                if (f == juce::File()) return;
                f = f.withFileExtension ("balrack");
                const bool ok = writer (f);
                juce::AlertWindow::showMessageBoxAsync (ok ? juce::MessageBoxIconType::InfoIcon : juce::MessageBoxIconType::WarningIcon, BAL_TR ("Preset"),
                    ok ? BAL_TR ("Preset enregistré avec tous les réglages :\n") + f.getFullPathName()
                       : BAL_TR ("Impossible d'écrire ") + f.getFullPathName());
            });
        }

        static void browse (std::function<void (const juce::File&)> onChosen)
        {
            chooser() = std::make_unique<juce::FileChooser> (BAL_TR ("Ouvrir un preset"), Session::getPresetFolder(), "*.balrack");
            chooser()->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                    [onChosen] (const juce::FileChooser& fc)
            {
                const auto f = fc.getResult();
                if (f.existsAsFile()) onChosen (f);
            });
        }

        /** Sous-menu des presets (ids baseId + i ; baseId - 1 = « Parcourir… »). */
        static juce::PopupMenu menu (int baseId, juce::Array<juce::File>& files)
        {
            juce::PopupMenu m;
            files = Session::listPresets();
            for (int i = 0; i < files.size(); ++i)
                m.addItem (baseId + i, files[i].getFileNameWithoutExtension());
            if (files.isEmpty()) m.addItem (-1, BAL_TR ("(aucun preset dans Documents/BAL/Presets)"), false);
            m.addSeparator();
            m.addItem (baseId - 1, BAL_TR ("Parcourir…"));
            return m;
        }

        static void reportErrors (const juce::StringArray& errors)
        {
            if (! errors.isEmpty())
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, BAL_TR ("Preset"),
                    BAL_TR ("Chargé avec des avertissements (plugins introuvables gardés en place) :\n") + errors.joinIntoString ("\n"));
        }
    };
}
