#pragma once

#include "UiCommon.h"

namespace bal::ui
{
    /** Lecteur audio : cue list (GO / standby / enchaînements) + 16 pads + inspecteur avec forme d'onde.
        Peut être affiché dans la fenêtre principale ou dans une fenêtre séparée. */
    class PlayerPanel : public juce::Component,
                        public juce::FileDragAndDropTarget,
                        public juce::DragAndDropContainer,
                        private juce::ChangeListener,
                        private juce::Timer
    {
    public:
        explicit PlayerPanel (Session& s);
        ~PlayerPanel() override;

        void paint (juce::Graphics&) override;
        void resized() override;
        bool keyPressed (const juce::KeyPress&) override;

        bool isInterestedInFileDrag (const juce::StringArray& files) override;
        void filesDropped (const juce::StringArray& files, int x, int y) override;

        void select (std::shared_ptr<AudioCue> c);
        void repaintPads();
        void setDetached (bool d);
        /** Pads dans leur propre fenêtre (2e écran, régie…) : la cue list prend alors toute la largeur. */
        void detachPads (bool detach);
        bool arePadsDetached() const { return padWindow != nullptr; }

        /** Appelé quand l'utilisateur demande la fenêtre séparée / le rattachement. */
        std::function<bool (const juce::KeyPress&)> onKey;
        /** Mode LIVE : GO, STOP, fenêtre séparée, liste (sélection / standby), pads et écoute restent disponibles. */
        bool isLiveAllowedAt (juce::Point<int> p) const;
        std::function<void()> onToggleDetach;

        Session& session;

        class CueList;
        class Inspector;
        class Pad;
        class Waveform;
        class PadGrid;
        class SplitBar;
        int inspectorH = -1;   // hauteur choisie à la souris (-1 = automatique)

    private:
        void changeListenerCallback (juce::ChangeBroadcaster*) override;
        void timerCallback() override;
        void addFiles();
        void addFilesDirect();
        void addPlaylist();

        TargetButton goBtn, pauseBtn, stopAllBtn, stopListBtn, stopPadsBtn;
        IconButton addBtn { Icon::plus, BAL_TR ("Ajouter des sons") }, removeBtn { Icon::close, BAL_TR ("Supprimer") },
                   upBtn { Icon::up, {}, BAL_TR ("Monter le cue") }, downBtn { Icon::down, {}, BAL_TR ("Descendre le cue") },
                   detachBtn { Icon::window, BAL_TR ("Fenêtre séparée") },
                   csvBtn { Icon::menu, "CSV", BAL_TR ("Cue list en tableur : exporter / importer (Excel, LibreOffice, Google Sheets)") };
        NeonButton selPrevBtn { Icon::up, BAL_TR ("CUE PRÉC."), BAL_TR ("Sélectionner le cue précédent (il passe en standby pour le prochain GO)") },
                   selNextBtn { Icon::down, BAL_TR ("CUE SUIV."), BAL_TR ("Sélectionner le cue suivant (il passe en standby pour le prochain GO)") },
                   assignTopBtn { Icon::assign, BAL_TR ("ASSIGNER"), BAL_TR ("Déclencher le cue ou le pad sélectionné avec une touche du clavier, un contrôleur MIDI ou une commande OSC") };
        juce::ToggleButton goStopsTgl { BAL_TR ("Un GO coupe le cue en cours (fondu)") };
        juce::Viewport inspView;
        std::unique_ptr<SplitBar> split;
        juce::Rectangle<int> toolArea;
        void selectRelative (int delta);
        void showCsvMenu();
        std::unique_ptr<CueList> list;
        std::unique_ptr<Inspector> inspector;
        juce::OwnedArray<Pad> pads;
        std::unique_ptr<PadGrid> padGrid;
        std::unique_ptr<juce::DocumentWindow> padWindow;
        juce::Label standbyCaption, standbyLabel, listCaption;
        std::unique_ptr<juce::FileChooser> chooser;
        int inspectedRevision = 0;
        juce::Rectangle<int> padArea, goArea, noteArea;
        juce::String standbyNote;
        bool lastPlaying = false, detached = false;
    };

    inline juce::String formatTime (double s)
    {
        s = juce::jmax (0.0, s);
        const int m = (int) (s / 60.0);
        return juce::String::formatted ("%d:%04.1f", m, s - m * 60.0);
    }
}
