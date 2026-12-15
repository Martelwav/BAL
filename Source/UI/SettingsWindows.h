#pragma once

#include "UiCommon.h"

namespace bal::ui
{
    class SettingsWindow : public juce::DocumentWindow
    {
    public:
        SettingsWindow (Session& s, int initialTab = 0);
        void closeButtonPressed() override;
        static void show (Session& s, int tab = 0);
        static void closeIfOpen();
        /** Recrée la fenêtre (même onglet, même place) après un changement de thème / taille de texte. */
        static void refreshIfOpen (Session& s);
    };
}
