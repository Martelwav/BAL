#pragma once

#include "UiCommon.h"

namespace bal::ui
{
    class SnapshotPanel : public juce::Component,
                          private juce::ListBoxModel
    {
    public:
        explicit SnapshotPanel (Session& s);
        void refresh();
        void paint (juce::Graphics&) override;
        void resized() override;
        int getSelectedIndex() const { return list.getSelectedRow(); }
        /** Mode LIVE : précédent / suivant / rappel et sélection restent disponibles. */
        bool isLiveAllowedAt (juce::Point<int> p) const
        {
            return screenHit (prevBtn, p) || screenHit (nextBtn, p) || screenHit (recallBtn, p) || screenHit (list, p);
        }

    private:
        int getNumRows() override;
        void paintListBoxItem (int row, juce::Graphics&, int w, int h, bool selected) override;
        void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override;
        void listBoxItemClicked (int row, const juce::MouseEvent&) override;
        void rename (int index);

        Session& session;
        juce::ListBox list;
        juce::TextButton storeBtn { BAL_TR ("Stocker") }, updateBtn { BAL_TR ("Mettre à jour") }, recallBtn { BAL_TR ("Rappeler") },
                         renameBtn { BAL_TR ("Nom · note") }, deleteBtn { BAL_TR ("Supprimer") }, upBtn { BAL_TR ("Monter") }, downBtn { BAL_TR ("Descendre") };
        juce::ToggleButton statesToggle { BAL_TR ("Rappeler l'état complet des plugins") };
        TargetButton prevBtn, nextBtn;
        int lastCount = -1, lastCurrent = -2;
        juce::Rectangle<int> noteArea;
        juce::String currentNote, nextNote;
    };
}
