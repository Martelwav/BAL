#pragma once

#include "RackView.h"
#include "SnapshotPanel.h"
#include "TimelinePanel.h"
#include "PlayerPanel.h"
#include "MultitrackPanel.h"
#include "LiveLock.h"

namespace bal::ui
{
    /** Bandeau d'alerte : moteur audio déconnecté (rouge, clignotant) ou instable (orange). */
    class EngineAlertBar : public juce::Component
    {
    public:
        EngineAlertBar()
        {
            addAndMakeVisible (settingsBtn);
            settingsBtn.setTooltip (BAL_TR ("Ouvrir les réglages audio pour choisir ou rebrancher la carte son"));
            addAndMakeVisible (hideBtn);
            addChildComponent (syncBtn);
            syncBtn.setTooltip (BAL_TR ("Sépare l'entrée et la sortie en deux moteurs et synchronise leurs horloges (rééchantillonnage adaptatif)"));
            hideBtn.setTooltip (BAL_TR ("Masquer jusqu'au prochain changement d'état"));
        }
        void setAlerts (const std::vector<Session::EngineAlert>& a, bool blinkOn)
        {
            juce::String key;
            for (auto& x : a) key << x.engineId << (int) x.state << x.message << "|";
            if (key != lastKey) { lastKey = key; dismissed = false; }
            alerts = a; blink = blinkOn;
            splitEngine = 0;
            for (auto& x : a) if (x.canSplit) splitEngine = x.engineId;
            if (syncBtn.isVisible() != (splitEngine != 0)) { syncBtn.setVisible (splitEngine != 0); resized(); }
            repaint();
        }
        bool shouldShow() const { return ! alerts.empty() && ! dismissed; }
        bool hasDisconnected() const
        {
            for (auto& x : alerts) if (x.state == AudioEngine::Health::disconnected && x.kind != Session::EngineAlert::Kind::preparation) return true;
            return false;
        }
        bool onlyKind (Session::EngineAlert::Kind k) const
        {
            for (auto& x : alerts) if (x.kind != k) return false;
            return ! alerts.empty();
        }
        void paint (juce::Graphics& g) override
        {
            const bool disc = hasDisconnected();
            const bool prep = onlyKind (Session::EngineAlert::Kind::preparation);
            auto base = disc ? col::red : prep ? juce::Colour (0xff2f6fcf) : juce::Colour (0xffe8892b);
            auto r = getLocalBounds().toFloat();
            g.setColour (base.withAlpha (disc && blink ? 0.95f : 0.75f));
            g.fillRect (r);
            g.setColour (base.brighter (0.4f));
            g.fillRect (r.removeFromBottom (2.0f));
            // pictogramme ⚠ dessiné
            auto ic = getLocalBounds().removeFromLeft (44).toFloat().withSizeKeepingCentre (24, 22);
            juce::Path tri; tri.addTriangle (ic.getCentreX(), ic.getY(), ic.getRight(), ic.getBottom(), ic.getX(), ic.getBottom());
            g.setColour (juce::Colours::white); g.fillPath (tri);
            g.setColour (base.darker (0.3f));
            g.fillRoundedRectangle (ic.getCentreX() - 1.5f, ic.getY() + 7.0f, 3.0f, 8.0f, 1.5f);
            g.fillEllipse (ic.getCentreX() - 1.8f, ic.getBottom() - 5.0f, 3.6f, 3.6f);

            auto t = getLocalBounds().withTrimmedLeft (48).withTrimmedRight (syncBtn.isVisible() ? 490 : 330);
            juce::String title = disc ? BAL_TR ("MOTEUR AUDIO DÉCONNECTÉ")
                               : prep ? BAL_TR ("MODE PRÉPARATION (SANS CARTE SON)")
                               : onlyKind (Session::EngineAlert::Kind::missingChannels) ? BAL_TR ("ENTRÉES / SORTIES MANQUANTES")
                               : BAL_TR ("MOTEUR AUDIO INSTABLE");
            juce::StringArray lines;
            for (auto& x : alerts) lines.add (x.engineName + " : " + x.message);
            g.setColour (juce::Colours::white);
            g.setFont (titleFont (18.0f));
            const int tw = textWidth (g.getCurrentFont(), title) + 16;
            g.drawText (title, t.removeFromLeft (tw), juce::Justification::centredLeft);
            g.setFont (uiFont (14.0f, true));
            g.drawFittedText (lines.joinIntoString ("   |   "), t, juce::Justification::centredLeft, 2);
        }
        void resized() override
        {
            auto r = getLocalBounds().reduced (8, 6);
            hideBtn.setBounds (r.removeFromRight (90));
            r.removeFromRight (6);
            settingsBtn.setBounds (r.removeFromRight (150));
            r.removeFromRight (6);
            if (syncBtn.isVisible()) syncBtn.setBounds (r.removeFromRight (150));
        }
        juce::TextButton settingsBtn { BAL_TR ("Réglages audio") }, hideBtn { BAL_TR ("Masquer") }, syncBtn { BAL_TR ("Synchroniser") };
        int splitEngine = 0;
        bool dismissed = false;
    private:
        std::vector<Session::EngineAlert> alerts;
        juce::String lastKey;
        bool blink = false;
    };

    class MainComponent : public juce::Component,
                          private juce::Timer,
                          private juce::ChangeListener,
                          private juce::ListBoxModel
    {
    public:
        explicit MainComponent (Session& s);
        ~MainComponent() override;

        void paint (juce::Graphics&) override;
        void resized() override;
        bool keyPressed (const juce::KeyPress&) override;
        /** Raccourcis (aussi appelé par la fenêtre du lecteur détaché). */
        bool handleKey (const juce::KeyPress&);
        void mouseUp (const juce::MouseEvent&) override;

        void newSession();
        void openFile (const juce::File& f);
        void openSession();
        void saveSession (bool saveAs, std::function<void()> then = {});
        /** Demande d'enregistrer si nécessaire, puis appelle `then`. */
        void confirmDiscard (std::function<void()> then);
        void updateTitle();

    private:
        void timerCallback() override;
        void changeListenerCallback (juce::ChangeBroadcaster*) override;

        int getNumRows() override;
        void paintListBoxItem (int row, juce::Graphics&, int w, int h, bool selected) override;
        void selectedRowsChanged (int row) override;
        void listBoxItemClicked (int row, const juce::MouseEvent&) override;
        void addRack();
        void rackMenu (int row);
        void selectRack (int rackId);
        void showMainMenu();
        void showAbout();
        void setView (int v);
        void revertToSaved();
        void recoverAutosave();
        void detachPlayer (bool detach);
        bool playerVisibleForKeys() const;

        Session& session;
        juce::TextButton newBtn { BAL_TR ("Nouveau") }, openBtn { BAL_TR ("Ouvrir") }, saveBtn { BAL_TR ("Enregistrer") },
                         settingsBtn { BAL_TR ("Réglages") }, cancelLearnBtn { BAL_TR ("Annuler le learn") };
        IconButton playBtn { Icon::play, BAL_TR ("LECTURE"), BAL_TR ("Horloge interne : lecture (barre d'espace)") },
                   stopBtn { Icon::stop, "STOP", BAL_TR ("Horloge interne : stop") },
                   rewindBtn { Icon::toStart, BAL_TR ("DÉBUT"), BAL_TR ("Horloge interne : retour à 00:00:00:00") },
                   addRackBtn { Icon::plus, BAL_TR ("Ajouter un rack") }, menuBtn { Icon::menu, "Menu" };
        Segmented viewSel { { BAL_TR ("Racks d'effets"), BAL_TR ("Lecteur audio"), BAL_TR ("Multipiste") } };
        std::unique_ptr<MultitrackPanel> multitrackPanel;
        LockButton lockBtn;
        std::unique_ptr<LockShield> rackShield, playerShield, timelineShield, snapshotShield, multitrackShield;
        void setLiveLock (bool on);
        void paintOverChildren (juce::Graphics&) override;
        juce::Label tcLabel, tcSource, tcCaption, engineStatus, banner, sessionName, racksCaption;
        juce::ListBox rackList;
        RackView rackView;
        SnapshotPanel snapshots;
        TimelinePanel bottom;
        juce::StretchableLayoutManager layout;
        std::unique_ptr<juce::StretchableLayoutResizerBar> divider;
        juce::Component topArea, racksPage;
        juce::Component centre, playerHolder;
        std::unique_ptr<PlayerPanel> playerPanel;
        std::unique_ptr<juce::DocumentWindow> playerWindow;
        juce::Label detachedNote;
        EngineAlertBar alertBar;
        bool alertWasShown = false;
        int blinkCounter = 0;
        juce::TextButton reattachBtn { BAL_TR ("Rattacher le lecteur ici") };
        int view = 0;
        juce::Label footerLeft, footerCentre;
        juce::TextButton langBtn;
        juce::Rectangle<int> footerArea;
        juce::TooltipWindow tooltips { this, 600 };
        std::unique_ptr<juce::FileChooser> chooser;
        int selectedRackId = 0, lastRackCount = -1, bannerTicks = 0;
        juce::String lastTitle;
        static constexpr int topH = 64;
    };
}
