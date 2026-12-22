#pragma once

#include "RackView.h"
#include "SnapshotPanel.h"
#include "TimelinePanel.h"
#include "PlayerPanel.h"
#include "MultitrackPanel.h"
#include "LiveLock.h"
#include "LearnMode.h"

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

            hideBtn.setTooltip (BAL_TR ("Masquer jusqu'au prochain changement d'état"));
        }
        void setAlerts (const std::vector<Session::EngineAlert>& a, bool blinkOn)
        {
            juce::String key;
            for (auto& x : a) key << x.engineId << (int) x.state << x.message << "|";
            if (key != lastKey) { lastKey = key; dismissed = false; }
            alerts = a; blink = blinkOn;
            splitEngine = syncEngine = 0;
            for (auto& x : a) if (x.canSplit) splitEngine = x.engineId;
            for (auto& x : a)
                if (x.kind == Session::EngineAlert::Kind::health && x.state != AudioEngine::Health::ok && syncEngine == 0) syncEngine = x.engineId;
            if (splitEngine != 0) syncEngine = 0;
            syncBtn.setTooltip (splitEngine != 0 ? BAL_TR ("Sépare l'entrée et la sortie en deux moteurs et synchronise leurs horloges (rééchantillonnage adaptatif)")
                                                 : BAL_TR ("Ferme et rouvre la carte son, calée sur la fréquence du driver : remet à zéro les tampons et les décrochages"));
            const bool show = splitEngine != 0 || syncEngine != 0;
            if (syncBtn.isVisible() != show) { syncBtn.setVisible (show); resized(); }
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
        int splitEngine = 0, syncEngine = 0;
        bool dismissed = false;
    private:
        std::vector<Session::EngineAlert> alerts;
        juce::String lastKey;
        bool blink = false;
    };

    /** Petit bouton de panneau masquable : chevron (panneau visible) ou bandeau avec titre (panneau masqué). */
    class PanelToggle : public juce::Button
    {
    public:
        enum class Edge { bottom, right, topRight };
        PanelToggle (Edge e, juce::String title) : juce::Button (title), edge (e), label (std::move (title))
        {
            setMouseCursor (juce::MouseCursor::PointingHandCursor);
        }
        bool collapsed = false;
        void paintButton (juce::Graphics& g, bool over, bool down) override
        {
            auto r = getLocalBounds().toFloat().reduced (1.0f);
            g.setColour ((collapsed ? col::accent.withAlpha (over ? 0.30f : 0.18f) : col::panel.brighter (over ? 0.25f : 0.08f)).darker (down ? 0.2f : 0.0f));
            g.fillRoundedRectangle (r, 4.0f);
            g.setColour (collapsed ? col::accent : col::line.brighter (0.4f));
            g.drawRoundedRectangle (r, 4.0f, 1.0f);
            g.setColour (collapsed ? col::text : col::dim.brighter (over ? 0.5f : 0.0f));
            // chevron : direction dans laquelle le panneau va s'ouvrir / se fermer
            auto chev = [&] (juce::Rectangle<float> a, float angle)
            {
                juce::Path p;
                const float s = juce::jmin (a.getWidth(), a.getHeight()) * 0.28f;
                p.startNewSubPath (-s, -s * 0.5f); p.lineTo (0.0f, s * 0.5f); p.lineTo (s, -s * 0.5f);
                g.strokePath (p, juce::PathStrokeType (1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded),
                              juce::AffineTransform::rotation (angle).translated (a.getCentre()));
            };
            const float pi = juce::MathConstants<float>::pi;
            if (edge == Edge::right && collapsed)
            {
                chev (r.removeFromTop (24.0f), pi * 0.5f);
                g.setFont (titleFont (12.0f));
                juce::GlyphArrangement ga;
                ga.addLineOfText (g.getCurrentFont(), label, 0.0f, 0.0f);
                juce::Path tp; ga.createPath (tp);
                const auto b = tp.getBounds();
                g.fillPath (tp, juce::AffineTransform::translation (-b.getCentreX(), -b.getCentreY())
                                    .rotated (-pi * 0.5f).translated (r.getCentreX(), r.getY() + b.getWidth() * 0.5f + 8.0f));
                return;
            }
            if (collapsed && r.getWidth() > 80.0f)
            {
                chev (r.removeFromLeft (26.0f), edge == Edge::bottom ? pi : pi * 0.5f);
                g.setFont (titleFont (12.0f));
                g.drawText (label, r, juce::Justification::centredLeft);
                return;
            }
            const float a = edge == Edge::bottom ? (collapsed ? pi : 0.0f)
                          : edge == Edge::right  ? -pi * 0.5f
                                                 : (collapsed ? pi * 0.5f : -pi * 0.5f);
            chev (r, a);
        }
    private:
        Edge edge;
        juce::String label;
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
        void selectFirstRack();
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
        void askUnlock();
        void askLivePassword();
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
        DrawnIconButton langBtn, remoteBtn;
        Segmented modeSel { { BAL_TR ("Simple"), BAL_TR ("Avancé") } };   // mode d'interface, toujours visible en bas
        TargetButton panicBtn { session, "PANIC" };
        NeonButton learnBtn { Icon::assign, "LEARN", BAL_TR ("Mode LEARN : cliquez une commande de jeu (GO, STOP, transport, mute, bypass, volumes, snapshots, onglets…), puis appuyez sur une touche, un contrôleur MIDI ou envoyez un OSC pour l'assigner  ·  Échap : terminer") };
        std::unique_ptr<LearnOverlay> learnOverlay, playerOverlay;
        bool learnMode = false;
        void setLearnMode (bool on);
        bool advanced = true;   // mode avancé (timeline, snapshots, timecode, mélange de cartes)

        /** Barre du haut : CPU de l'ordinateur et latence entrée › sortie, toujours visibles. */
        class TopPerf : public juce::Component, public juce::SettableTooltipClient
        {
        public:
            void set (const juce::String& cpuCaption, float cpu, double latencyMs)
            {
                if (cpuCaption == caption && std::abs (cpu - cpuLoad) < 0.005f && std::abs (latencyMs - lat) < 0.05) return;
                caption = cpuCaption; cpuLoad = cpu; lat = latencyMs; repaint();
            }
            bool stacked = false;   // barre du haut serrée : une seule tuile, CPU au-dessus de la latence
            void paint (juce::Graphics& g) override
            {
                auto r = getLocalBounds().toFloat();
                const auto cc = cpuLoad < 0.0f ? col::dim : cpuLoad > 0.85f ? col::red : cpuLoad > 0.6f ? col::orange : col::green;
                const auto lc = lat > 20.0 ? col::orange : col::green;
                if (stacked)
                {
                    g.setColour (col::field);
                    g.fillRoundedRectangle (r, 5.0f);
                    g.setColour (col::line);
                    g.drawRoundedRectangle (r.reduced (0.5f), 5.0f, 1.0f);
                    auto in = r.reduced (8.0f, 4.0f);
                    auto row = [&] (juce::Rectangle<float> a, const juce::String& cap, const juce::String& val, juce::Colour c)
                    {
                        g.setColour (col::dim);
                        g.setFont (uiFont (10.5f, true));
                        g.drawText (cap, a, juce::Justification::centredLeft, true);
                        g.setColour (c);
                        g.setFont (monoFont (15.0f));
                        g.drawText (val, a, juce::Justification::centredRight, true);
                    };
                    row (in.removeFromTop (in.getHeight() / 2.0f), caption, cpuLoad < 0.0f ? juce::String ("?") : juce::String (juce::roundToInt (cpuLoad * 100.0f)) + " %", cc);
                    row (in, latCaption, juce::String (lat, 1) + " ms", lc);
                    g.setColour (cc);
                    g.fillRect (r.reduced (6.0f, 0).removeFromBottom (2.0f).withWidth ((r.getWidth() - 12.0f) * juce::jlimit (0.0f, 1.0f, cpuLoad)));
                    return;
                }
                const float w = (r.getWidth() - 6.0f) / 2.0f;
                auto tile = [&] (juce::Rectangle<float> t, const juce::String& cap, const juce::String& val, float load, juce::Colour c)
                {
                    g.setColour (col::field);
                    g.fillRoundedRectangle (t, 5.0f);
                    g.setColour (col::line);
                    g.drawRoundedRectangle (t.reduced (0.5f), 5.0f, 1.0f);
                    auto in = t.reduced (8.0f, 4.0f);
                    g.setColour (col::dim);
                    g.setFont (uiFont (10.5f, true));
                    g.drawText (cap, in.removeFromTop (13.0f), juce::Justification::centredLeft, true);
                    if (load >= 0.0f)
                    {
                        auto bar = in.removeFromBottom (4.0f);
                        g.setColour (col::line);
                        g.fillRoundedRectangle (bar, 2.0f);
                        g.setColour (c);
                        g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * juce::jlimit (0.0f, 1.0f, load)), 2.0f);
                        in.removeFromBottom (2.0f);
                    }
                    g.setColour (c);
                    g.setFont (monoFont (juce::jmin (20.0f, in.getHeight())));
                    g.drawText (val, in, juce::Justification::centredLeft, true);
                };
                tile (r.withWidth (w), caption, cpuLoad < 0.0f ? juce::String ("?") : juce::String (juce::roundToInt (cpuLoad * 100.0f)) + " %",
                      juce::jmax (0.0f, cpuLoad), cc);
                tile (r.withTrimmedLeft (w + 6.0f), latCaption, juce::String (lat, 1) + " ms", -1.0f, lc);
            }
            juce::String latCaption;
        private:
            juce::String caption { "CPU" };
            float cpuLoad = -1.0f;
            double lat = 0.0;
        };
        TopPerf topPerf;
        PanelToggle bottomToggle { PanelToggle::Edge::bottom, BAL_TR ("TIMELINE · MAPPINGS · PERFORMANCES · JOURNAL") },
                    snapsToggle { PanelToggle::Edge::right, "SNAPSHOTS" },
                    tcToggle { PanelToggle::Edge::topRight, "TIMECODE" };
        bool hideBottom = false, hideSnaps = false, hideTc = false;
    public:
        /** Masque / affiche un panneau : 0 = bas (timeline…), 1 = snapshots, 2 = timecode et transport. */
        void togglePanel (int which);
        /** Ctrl+Z / Ctrl+Maj+Z. */
        void undoRedo (bool redo);
    private:
        juce::Rectangle<int> footerArea;
        juce::TooltipWindow tooltips { this, 600 };
        std::unique_ptr<juce::FileChooser> chooser;
        int selectedRackId = 0, lastRackCount = -1, bannerTicks = 0;
        juce::String lastTitle;
        static constexpr int topH = 64;
    };
}
