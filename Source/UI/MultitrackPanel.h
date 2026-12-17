#pragma once

#include "UiCommon.h"

namespace bal::ui
{
    /** Onglet « Multipiste » : enregistrement des entrées en WAV nommés et relecture pour la balance virtuelle. */
    class MultitrackPanel : public juce::Component,
                            public juce::FileDragAndDropTarget,
                            private juce::Timer,
                            private juce::ChangeListener
    {
    public:
        explicit MultitrackPanel (Session& s);
        ~MultitrackPanel() override;

        void paint (juce::Graphics&) override;
        void paintOverChildren (juce::Graphics&) override;
        void resized() override;

        // glisser-déposer de fichiers audio (multipiste déjà enregistré) sur les pistes
        bool isInterestedInFileDrag (const juce::StringArray& files) override;
        void fileDragEnter (const juce::StringArray&, int x, int y) override { fileDragMove ({}, x, y); }
        void fileDragMove (const juce::StringArray&, int x, int y) override;
        void fileDragExit (const juce::StringArray&) override { dropTrack = -2; repaint(); }
        void filesDropped (const juce::StringArray& files, int x, int y) override;

        void record();
        void playOrStop();
        void stop();

        class TrackRow;
        class TakeTimeline;
        /** Mode LIVE : transport, choix de prise, timeline (déplacement, boucle, marqueurs) et M / S restent disponibles. */
        bool isLiveAllowedAt (juce::Point<int> p) const;

    private:
        void timerCallback() override;
        void changeListenerCallback (juce::ChangeBroadcaster*) override;
        void rebuildRows();
        void refreshTakes();
        void refreshEngines();
        void updateTransport();
        void chooseFolder();

        Session& session;
        MultitrackRecorder& mt;

        IconButton recBtn { Icon::none, "REC", BAL_TR ("Enregistrer toutes les pistes armées (un WAV par piste)") },
                   playBtn { Icon::play, BAL_TR ("LECTURE"), BAL_TR ("Relire la prise sélectionnée") },
                   stopBtn { Icon::stop, "STOP" },
                   folderBtn { Icon::attach, BAL_TR ("Dossier"), BAL_TR ("Choisir le dossier des prises") },
                   revealBtn { Icon::window, BAL_TR ("Ouvrir"), BAL_TR ("Ouvrir le dossier de la prise dans l'explorateur") };
        juce::Label dropHint, counter, takeInfo, cEngine, cTracks, cFormat, cTake, cTakes, diskLabel, listCaption, hdrName, hdrIn, hdrOut, hdrLevel;
        juce::ComboBox engineBox, tracksBox, formatBox, takesBox;
        juce::TextEditor takeName;
        std::unique_ptr<TakeTimeline> timeline;
        IconButton loopBtn { Icon::loop, BAL_TR ("Boucle"), BAL_TR ("Boucler la portion sélectionnée sur la timeline (glisser pour la choisir)") },
                   markerBtn { Icon::plus, BAL_TR ("Marqueur"), BAL_TR ("Ajouter un marqueur à la position actuelle (touche M)") },
                   prevMarkerBtn { Icon::prev, {}, BAL_TR ("Marqueur précédent") },
                   nextMarkerBtn { Icon::next, {}, BAL_TR ("Marqueur suivant") },
                   toStartBtn { Icon::toStart, {}, BAL_TR ("Retour au début") },
                   gridBtn { Icon::grid, BAL_TR ("Grille de patch"), BAL_TR ("Patcher entrées et sorties de toutes les pistes dans une grille (une piste peut aller vers plusieurs sorties)") },
                   resetBtn { Icon::close, BAL_TR ("Réinitialiser"), BAL_TR ("Remettre le multipiste à l'état d'origine (les fichiers enregistrés ne sont pas effacés)") };
        juce::TextButton zoomInBtn { "+" }, zoomOutBtn { juce::String::fromUTF8 ("\xe2\x88\x92") }, zoomFitBtn { BAL_TR ("Tout") };
        void showPatchGrid();
        void resetMultitrack();
        void gotoMarker (int dir);
        bool keyPressed (const juce::KeyPress&) override;
        juce::TextButton armAll { BAL_TR ("Tout armer") }, armNone { BAL_TR ("Tout désarmer") },
                         inputsSeq { BAL_TR ("Entrées 1 → N") }, namesFromTake { BAL_TR ("Noms de la prise") };
        juce::Viewport viewport;
        juce::Component rowsHolder;
        juce::OwnedArray<TrackRow> rows;
        std::unique_ptr<juce::FileChooser> chooser;
        juce::Array<juce::File> takes;
        juce::Rectangle<int> transportArea;
        int dropTrack = -2;                 // piste visée pendant un glisser (-2 : aucun glisser en cours)
        int trackAt (int y) const;
        static constexpr int assignedItemId = 10000;
        bool blink = false;
        int blinkCount = 0;
    };
}
