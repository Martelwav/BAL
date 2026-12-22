#include "../Core/SystemLoad.h"
#include "MainComponent.h"
#include "Updater.h"
#include <BalFonts.h>
#include "Shortcuts.h"
#include "AppSettings.h"
#include "PresetDialogs.h"
#include "SettingsWindows.h"
#include "../BalBranding.h"

namespace bal::ui
{
    namespace
    {
        /** Fenêtre séparée du lecteur audio : à la fermeture, le lecteur revient dans la fenêtre principale. */
        class PlayerWindow : public juce::DocumentWindow
        {
        public:
            PlayerWindow (std::function<void()> onClose)
                : DocumentWindow (BAL_TR ("BAL — Lecteur audio"), col::bg, DocumentWindow::allButtons), closeCb (std::move (onClose))
            {
                setUsingNativeTitleBar (true);
                setResizable (true, false);
                setResizeLimits (900, 560, 10000, 10000);
            }
            void closeButtonPressed() override { juce::MessageManager::callAsync ([cb = closeCb] { cb(); }); }
        private:
            std::function<void()> closeCb;
        };
    }

    MainComponent::MainComponent (Session& s)
        : session (s), rackView (s), snapshots (s), bottom (s, snapshots)
    {
        setOpaque (true);
        setWantsKeyboardFocus (true);
        advanced = AppSettings::advanced();

        newBtn.onClick = [this] { if (! blockedByLiveLock (&newBtn)) newSession(); };
        openBtn.onClick = [this] { if (! blockedByLiveLock (&openBtn)) openSession(); };
        saveBtn.onClick = [this] { saveSession (false); };
        newBtn.setTooltip (BAL_TR ("Nouvelle session (Ctrl/Cmd+N)"));
        openBtn.setTooltip (BAL_TR ("Ouvrir une session (Ctrl/Cmd+O)"));
        saveBtn.setTooltip (BAL_TR ("Enregistrer (Ctrl/Cmd+S) · Enregistrer sous : Menu ou Ctrl/Cmd+Maj+S"));
        settingsBtn.onClick = [this] { if (! blockedByLiveLock (&settingsBtn)) SettingsWindow::show (session); };
        addAndMakeVisible (lockBtn);
        lockBtn.onChange = [this] (bool on) { setLiveLock (on); };
        lockBtn.onUnlockRequest = [this]
        {
            if (! AppSettings::livePasswordSet()) return false;
            askUnlock();
            return true;
        };
        addChildComponent (alertBar);
        alertBar.settingsBtn.onClick = [this] { SettingsWindow::show (session, 0); };
        alertBar.syncBtn.onClick = [this]
        {
            juce::String msg;
            if (alertBar.splitEngine != 0) session.splitEngineDevices (alertBar.splitEngine, msg);
            else if (auto* e = session.findEngineExact (alertBar.syncEngine)) msg = e->name + " : " + e->syncToDriver();
            if (msg.isNotEmpty()) session.notify (msg);
        };
        alertBar.hideBtn.onClick = [this] { alertBar.dismissed = true; alertBar.setVisible (false); alertWasShown = false; resized(); };
        settingsBtn.setTooltip (BAL_TR ("Réglages : audio, plugins, MIDI / OSC, timecode, sandbox"));
        playBtn.onClick = [this] { session.timecode.play(); };
        stopBtn.onClick = [this] { session.timecode.stop(); };
        rewindBtn.onClick = [this] { session.timecode.locate (0.0); };
        cancelLearnBtn.onClick = [this] { session.control->cancelLearn(); };
        cancelLearnBtn.setColour (juce::TextButton::buttonColourId, col::learn.darker (0.3f));
        addRackBtn.onClick = [this] { if (! blockedByLiveLock (&addRackBtn)) addRack(); };
        menuBtn.onClick = [this] { showMainMenu(); };
        viewSel.onChange = [this] (int v) { setView (v); };

        styleCaption (tcCaption, "TIMECODE", juce::Justification::centred);
        tcLabel.setFont (monoFont (24.0f));
        tcLabel.setJustificationType (juce::Justification::centred);
        tcLabel.setColour (juce::Label::backgroundColourId, col::field);
        tcLabel.setColour (juce::Label::outlineColourId, col::line);
        tcLabel.setColour (juce::Label::textColourId, col::green);
        tcLabel.setTooltip (BAL_TR ("Clic : réglages du timecode (source LTC / MTC / interne, offset, roue libre)"));
        tcLabel.addMouseListener (this, false);
        tcSource.setFont (uiFont (11.0f, true));
        tcSource.setJustificationType (juce::Justification::centred);
        engineStatus.setFont (uiFont (12.0f));
        engineStatus.setColour (juce::Label::textColourId, col::dim);
        banner.setFont (uiFont (14.0f, true));
        banner.setJustificationType (juce::Justification::centredLeft);
        sessionName.setFont (uiFont (13.0f));
        sessionName.setColour (juce::Label::textColourId, col::dim);
        styleCaption (racksCaption, "RACKS");

        for (auto* c : std::initializer_list<juce::Component*> { &menuBtn, &newBtn, &openBtn, &saveBtn, &settingsBtn, &playBtn, &stopBtn, &viewSel,
                                                               &rewindBtn, &tcLabel, &tcSource, &tcCaption, &engineStatus, &banner, &cancelLearnBtn, &sessionName })
            addAndMakeVisible (c);
        cancelLearnBtn.setVisible (false);
        for (auto* c : std::initializer_list<juce::Component*> { &playBtn, &stopBtn, &rewindBtn, &viewSel }) setLearnable (*c);

        rackList.setModel (this);
        rackList.setRowHeight (56);
        rackList.setColour (juce::ListBox::backgroundColourId, col::row);
        setButtonStyle (addRackBtn, "neon");
        addRackBtn.setTooltip (BAL_TR ("Ajouter une chaîne d'effets (mono, stéréo ou multicanal)"));
        racksPage.addAndMakeVisible (racksCaption);
        racksPage.addAndMakeVisible (rackList);
        racksPage.addAndMakeVisible (addRackBtn);
        racksPage.addAndMakeVisible (rackView);

        playerPanel = std::make_unique<PlayerPanel> (session);
        playerPanel->onToggleDetach = [this] { detachPlayer (playerWindow == nullptr); };
        playerPanel->onKey = [this] (const juce::KeyPress& k) { return handleKey (k); };
        playerHolder.addAndMakeVisible (*playerPanel);
        detachedNote.setText (BAL_TR ("Le lecteur audio est ouvert dans une fenêtre séparée."), juce::dontSendNotification);
        detachedNote.setFont (uiFont (17.0f));
        detachedNote.setColour (juce::Label::textColourId, col::dim);
        detachedNote.setJustificationType (juce::Justification::centred);
        reattachBtn.onClick = [this] { detachPlayer (false); };
        setButtonStyle (reattachBtn, "primary");
        playerHolder.addChildComponent (detachedNote);
        playerHolder.addChildComponent (reattachBtn);

        centre.addAndMakeVisible (racksPage);
        centre.addChildComponent (playerHolder);
        multitrackPanel = std::make_unique<MultitrackPanel> (session);
        centre.addChildComponent (*multitrackPanel);
        topArea.addAndMakeVisible (centre);
        topArea.addAndMakeVisible (snapshots);

        footerLeft.setText ("BAL " + juce::String (BAL_VERSION_STRING) + BAL_TR ("  ·  La Boîte A Live  ·  logiciel libre (AGPLv3)"), juce::dontSendNotification);
        langBtn.setButtonText (bal::isEnglish() ? juce::String (juce::CharPointer_UTF8 ("Français")) : juce::String ("English"));
        langBtn.fontSize = 15.0f;
        langBtn.drawIcon = [] (juce::Graphics& g, juce::Rectangle<float> r, juce::Colour)
        {
            if (bal::isEnglish()) branding::drawBaguette (g, r); else branding::drawUkFlag (g, r);
        };
        langBtn.setTooltip (bal::isEnglish() ? juce::String ("Switch the interface to French")
                                              : juce::String (juce::CharPointer_UTF8 ("Passer l'interface en anglais (English)")));
        langBtn.onClick = []
        {
            const bool en = ! bal::isEnglish();
            AppSettings::get().setValue ("language", en ? "en" : "fr");
            AppSettings::get().saveIfNeeded();
            bal::setLanguage (en);
            juce::MessageManager::callAsync ([] { if (rebuildUi) rebuildUi(); });
        };
        addAndMakeVisible (langBtn);
        modeSel.setSelected (advanced ? 1 : 0);
        modeSel.setTooltip (BAL_TR ("Simple : racks, lecteur audio, multipiste. Avancé : en plus la timeline et les cues, les snapshots, le timecode et le mélange de cartes son."));
        modeSel.onChange = [] (int i)
        {
            AppSettings::setAdvanced (i == 1);
            if (rebuildUi) juce::MessageManager::callAsync ([] { if (rebuildUi) rebuildUi(); });
        };
        addAndMakeVisible (modeSel);
        remoteBtn.setTooltip (BAL_TR ("Télécommande sur téléphone / tablette : GO, cues, pads, snapshots, mutes (QR code à scanner)"));
        remoteBtn.onClick = [this] { SettingsWindow::show (session, 7); };
        remoteBtn.fontSize = 14.0f;
        remoteBtn.drawIcon = [] (juce::Graphics& g, juce::Rectangle<float> r, juce::Colour c) { branding::drawPhone (g, r, c); };
        addAndMakeVisible (remoteBtn);

        // PANIC : toujours accessible (même verrouillé), pilotable en MIDI / OSC (clic droit = learn)
        panicBtn.target.type = ControlTarget::Type::panic;
        setButtonStyle (panicBtn, "danger");
        panicBtn.setTooltip (BAL_TR ("PANIC : coupe tous les sons (lecteur, multipiste) et vide les réverbs / delays des racks  ·  Ctrl/Cmd+Maj+Échap  ·  clic droit : MIDI / OSC learn  ·  OSC /bal/panic"));
        panicBtn.onClick = [this] { session.panic(); };
        addAndMakeVisible (panicBtn);

        // LEARN global : tout bouton devient assignable (touche / MIDI / OSC)
        learnBtn.fontSize = 18.0f;
        learnBtn.onClick = [this] { setLearnMode (! learnMode); };
        addAndMakeVisible (learnBtn);
        learnOverlay = std::make_unique<LearnOverlay> (session, [this] (juce::Point<int> p)
        {
            for (auto* c : std::initializer_list<juce::Component*> { &learnBtn, &panicBtn, &cancelLearnBtn })
                if (c->isVisible() && c->getBounds().contains (p)) return true;
            return false;
        });
        addChildComponent (*learnOverlay);
        session.control->onUiButton = [] (int hash) { learn::trigger (hash); };
        topPerf.latCaption = BAL_TR ("ENTRÉE › SORTIE");
        topPerf.setTooltip (BAL_TR ("Charge CPU de tout l'ordinateur et latence entrée › sortie la plus longue (carte son et plugins compris)"));
        addAndMakeVisible (topPerf);

        // panneaux masquables (état gardé d'une séance à l'autre)
        hideBottom = AppSettings::get().getBoolValue ("ui.hideBottom", false);
        hideSnaps  = AppSettings::get().getBoolValue ("ui.hideSnapshots", false);
        hideTc     = AppSettings::get().getBoolValue ("ui.hideTimecode", false);

        bottomToggle.onClick = [this] { togglePanel (0); };
        snapsToggle.onClick  = [this] { togglePanel (1); };
        tcToggle.onClick     = [this] { togglePanel (2); };
        bottomToggle.setTooltip (BAL_TR ("Masquer / afficher la timeline, les mappings, les performances et le journal"));
        snapsToggle.setTooltip (BAL_TR ("Masquer / afficher les snapshots"));
        tcToggle.setTooltip (BAL_TR ("Masquer / afficher le timecode et le transport"));
        // mode simple : timeline / cues, snapshots et timecode masqués (rien n'est supprimé)
        for (auto* t : { &bottomToggle, &snapsToggle, &tcToggle }) { addChildComponent (t); t->setVisible (advanced); }
        for (auto* l : { &footerLeft, &footerCentre })
        {
            l->setFont (uiFont (12.0f));
            l->setColour (juce::Label::textColourId, col::dim);
            addAndMakeVisible (l);
        }
        footerCentre.setJustificationType (juce::Justification::centred);
        addAndMakeVisible (topArea);
        addAndMakeVisible (bottom);

        layout.setItemLayout (0, 380, -1.0, -0.72);
        layout.setItemLayout (1, 6, 6, 6);
        layout.setItemLayout (2, 120, -0.6, -0.28);
        divider = std::make_unique<juce::StretchableLayoutResizerBar> (&layout, 1, false);
        addAndMakeVisible (*divider);

        session.addChangeListener (this);
        session.control->addChangeListener (this);
        selectFirstRack();
        rackList.updateContent();

        setSize (1440, 900);
        startTimerHz (30);

        // mode LIVE : boucliers sur les zones d'édition, commandes de jeu laissées libres
        rackShield = std::make_unique<LockShield> (rackView);
        rackShield->allowWhere ([this] (juce::Point<int> p) { return rackView.isLiveAllowedAt (p); });
        playerShield = std::make_unique<LockShield> (*playerPanel);
        playerShield->allowWhere ([this] (juce::Point<int> p) { return playerPanel->isLiveAllowedAt (p); });
        timelineShield = std::make_unique<LockShield> (bottom);
        timelineShield->allowWhere ([this] (juce::Point<int> p) { return bottom.isLiveAllowedAt (p); });
        snapshotShield = std::make_unique<LockShield> (snapshots);
        snapshotShield->allowWhere ([this] (juce::Point<int> p) { return snapshots.isLiveAllowedAt (p); });
        multitrackShield = std::make_unique<LockShield> (*multitrackPanel);
        multitrackShield->allowWhere ([this] (juce::Point<int> p) { return multitrackPanel->isLiveAllowedAt (p); });
        if (AppSettings::get().getBoolValue ("liveLocked", false)) lockBtn.set (true);

        // vue reprise telle quelle (onglet, rack affiché, lecteur détaché)
        {
            auto& u = session.uiState;
            if (u.hasProperty ("rack") && session.findRack ((int) u["rack"]) != nullptr) selectRack ((int) u["rack"]);
            if (u.hasProperty ("view")) setView (juce::jlimit (0, 2, (int) u["view"]));
            if ((bool) u["playerDetached"]) juce::MessageManager::callAsync ([sp = juce::Component::SafePointer<MainComponent> (this)]
                                                                          { if (sp != nullptr) sp->detachPlayer (true); });
        }
        for (auto* t : { &bottomToggle, &snapsToggle, &tcToggle }) t->toFront (false);
        updateTitle();
    }

    void MainComponent::setView (int v)
    {
        // un learn MIDI / OSC encore en attente ne survit pas à un changement d'onglet
        if (v != view && session.control->isLearning())
        {
            session.control->cancelLearn();
            LearnHighlight::show (nullptr, session);
            session.notify (BAL_TR ("Learn annulé (changement d'onglet)"));
        }
        view = v;
        viewSel.setSelected (v);
        racksPage.setVisible (v == 0);
        playerHolder.setVisible (v == 1);
        multitrackPanel->setVisible (v == 2);
        if (v == 1 && playerWindow == nullptr) playerPanel->grabKeyboardFocus();
    }

    void MainComponent::detachPlayer (bool detach)
    {
        if (learnMode) setLearnMode (false);
        if (detach && playerWindow == nullptr)
        {
            playerHolder.removeChildComponent (playerPanel.get());
            playerWindow = std::make_unique<PlayerWindow> ([this] { detachPlayer (false); });
            playerWindow->setContentNonOwned (playerPanel.get(), false);
            playerWindow->centreWithSize (1280, 820);
            playerWindow->setVisible (true);
            playerPanel->setDetached (true);
            playerPanel->grabKeyboardFocus();
            detachedNote.setVisible (true);
            reattachBtn.setVisible (true);
            setView (0);
        }
        else if (! detach && playerWindow != nullptr)
        {
            playerWindow->clearContentComponent();
            playerWindow.reset();
            playerHolder.addAndMakeVisible (*playerPanel);
            playerPanel->setDetached (false);
            detachedNote.setVisible (false);
            reattachBtn.setVisible (false);
            resized();
            setView (1);
        }
    }

    bool MainComponent::playerVisibleForKeys() const { return view == 1 && playerWindow == nullptr; }

    MainComponent::~MainComponent()
    {
        stopTimer();
        session.control->onUiButton = nullptr;
        playerOverlay.reset();
        if (playerWindow != nullptr) { playerWindow->clearContentComponent(); playerWindow.reset(); }
        session.removeChangeListener (this);
        session.control->removeChangeListener (this);
    }

    //==========================================================================
    void MainComponent::setLiveLock (bool on)
    {
        AppSettings::get().setValue ("liveLocked", on);
        AppSettings::get().saveIfNeeded();
        session.setEditorsLocked (on);
        if (on)
        {
            if (session.control->isLearning()) session.control->cancelLearn();
            SettingsWindow::closeIfOpen();
            session.notify (BAL_TR ("Mode LIVE activé : édition verrouillée (maintenir le cadenas 1 s pour déverrouiller)"));
        }
        else session.notify (BAL_TR ("Mode LIVE désactivé : édition possible"));
        repaint();
    }

    // La saisie part directement dans le champ (sinon Entrée validerait un mot de passe vide)
    static void focusPasswordField (juce::AlertWindow& w)
    {
        juce::Timer::callAfterDelay (100, [field = juce::Component::SafePointer<juce::TextEditor> (w.getTextEditor ("pw"))]
                                          { if (field != nullptr) field->grabKeyboardFocus(); });
    }

    // Déverrouillage : avec mot de passe, on le demande ; sans, le maintien 1 s du cadenas reste la règle
    void MainComponent::askUnlock()
    {
        if (! liveLocked.load()) return;
        if (! AppSettings::livePasswordSet()) { LockToast::show (&lockBtn, BAL_TR ("Maintenez le cadenas 1 seconde pour déverrouiller")); return; }

        juce::AlertWindow w (BAL_TR ("Déverrouiller BAL"), BAL_TR ("Entrez le mot de passe du mode LIVE."), juce::MessageBoxIconType::QuestionIcon);
        w.addTextEditor ("pw", {}, BAL_TR ("Mot de passe"), true);
        w.addButton (BAL_TR ("Déverrouiller"), 1, juce::KeyPress (juce::KeyPress::returnKey));
        w.addButton (BAL_TR ("Annuler"), 0, juce::KeyPress (juce::KeyPress::escapeKey));
        focusPasswordField (w);
        if (w.runModalLoop() != 1) return;

        if (AppSettings::checkLivePassword (w.getTextEditorContents ("pw")))
            lockBtn.set (false);
        else
            LockToast::show (&lockBtn, BAL_TR ("Mot de passe incorrect"));
    }

    // Mot de passe optionnel du mode LIVE (vide = aucun). Ne sert qu'à déverrouiller.
    void MainComponent::askLivePassword()
    {
        juce::AlertWindow w (BAL_TR ("Mot de passe de verrouillage"),
                             BAL_TR ("Demandé pour déverrouiller le mode LIVE. Laissez vide pour ne pas en mettre."),
                             juce::MessageBoxIconType::QuestionIcon);
        w.addTextEditor ("pw", {}, BAL_TR ("Nouveau mot de passe"), true);
        w.addButton (BAL_TR ("Enregistrer"), 1, juce::KeyPress (juce::KeyPress::returnKey));
        w.addButton (BAL_TR ("Annuler"), 0, juce::KeyPress (juce::KeyPress::escapeKey));
        focusPasswordField (w);
        if (w.runModalLoop() != 1) return;

        const auto pw = w.getTextEditorContents ("pw");
        AppSettings::setLivePassword (pw);
        session.notify (pw.isEmpty() ? BAL_TR ("Mot de passe de verrouillage retiré")
                                     : BAL_TR ("Mot de passe de verrouillage enregistré"));
    }

    void MainComponent::paintOverChildren (juce::Graphics& g)
    {
        if (! liveLocked.load()) return;
        auto r = getLocalBounds().toFloat();
        g.setColour (col::red);
        g.drawRect (r, 3.0f);
        // badge « LIVE — VERROUILLÉ » sur le liseré du bas
        const juce::String t = BAL_TR ("LIVE — VERROUILLÉ");
        g.setFont (titleFont (15.0f));
        const float w = textWidth (g.getCurrentFont(), t) + 24.0f;
        juce::Rectangle<float> b (r.getCentreX() - w / 2, r.getBottom() - 24.0f, w, 21.0f);
        g.fillRoundedRectangle (b, 4.0f);
        g.setColour (juce::Colours::white);
        g.drawText (t, b, juce::Justification::centred);
    }

    void MainComponent::paint (juce::Graphics& g)
    {
        g.fillAll (col::bg);
        auto top = getLocalBounds().removeFromTop (topH);
        g.setColour (col::bg.darker (0.15f));
        g.fillRect (top);
        g.setColour (col::line);
        g.fillRect (top.removeFromBottom (1));
        drawLogo (g, { 12.0f, 11.0f, 42.0f, 42.0f });
        g.setColour (col::text);
        g.setFont (titleFont (22.0f));
        g.drawText (BAL_TR ("La Boîte A Live"), 62, 10, 170, 26, juce::Justification::centredLeft);

        g.setColour (col::bg.darker (0.15f));
        g.fillRect (footerArea);
        g.setColour (col::line);
        g.fillRect (footerArea.withHeight (1));
        branding::drawFavSignature (g, footerArea.toFloat().reduced (12, 0), col::text.withAlpha (0.3f), 12.0f);
    }

    void MainComponent::resized()
    {
        if (learnOverlay != nullptr) learnOverlay->setBounds (getLocalBounds());
        auto r = getLocalBounds();
        footerArea = r.removeFromBottom (32);
        footerLeft.setBounds (footerArea.withWidth (380).withTrimmedLeft (8));

        langBtn.setBounds (footerArea.getRight() - 150 - 128, footerArea.getY() + 3, 124, footerArea.getHeight() - 6);
        remoteBtn.setBounds (langBtn.getX() - 246, footerArea.getY() + 3, 240, footerArea.getHeight() - 6);
        modeSel.setBounds (remoteBtn.getX() - 186, footerArea.getY() + 3, 180, footerArea.getHeight() - 6);
        footerCentre.setBounds (footerArea.withLeft (footerArea.getX() + 330).withRight (modeSel.getX() - 6));
        auto top = r.removeFromTop (topH).reduced (10, 10);
        if (alertBar.isVisible()) alertBar.setBounds (r.removeFromTop (40));
        sessionName.setBounds (62, 34, 170, 18);
        top.removeFromLeft (230);
        // largeurs adaptées à la place disponible : le timecode doit toujours rester entier
        const bool narrow = getWidth() < 1500;
        // mode avancé (timecode + transport en plus) : barre du haut resserrée sous 2200 px
        const bool compact = narrow || (advanced && ! this->hideTc && getWidth() < 2200);
        bool hideTc = this->hideTc || ! advanced;
        // place nécessaire à droite (timecode, transport, CPU / latence, PANIC, bandeau minimal)
        const int transportW = compact ? 204 : 246;
        const int perfW = compact ? 150 : 250, panicW = compact ? 76 : 92, tcMin = narrow ? 160 : 170, learnW = compact ? 84 : 118;
        auto rightNeed = [&] { return (advanced ? (hideTc ? 96 : 18) + 4 : 4)
                                    + (hideTc ? 0 : transportW + 8 + tcMin) + 12 + perfW + 8 + panicW + 8 + learnW + 12 + 16; };
        // à gauche, par ordre de sacrifice : Nouveau / Ouvrir / Enregistrer (dans le Menu), puis Réglages,
        // puis (fenêtre très étroite) le timecode / transport se replie : PANIC et CPU restent toujours visibles
        const int menuW = narrow ? 78 : 90, lockW = narrow ? 84 : compact ? 96 : 120;
        const int fileW = (narrow ? 76 : 84) * 2 + (narrow ? 92 : 100) + 12 + 6;
        const int settingsW = (narrow ? 80 : 88) + 10;
        const int viewIdeal = compact ? 330 : 360, viewMin = 240;
        const int leftBase = menuW + 8 + lockW + 10 + 10;
        if (! hideTc && top.getWidth() - rightNeed() - leftBase < viewMin) hideTc = true;
        int spare = top.getWidth() - rightNeed() - leftBase;
        const bool showSettings = spare - viewMin >= settingsW;
        if (showSettings) spare -= settingsW;
        const bool showFiles = showSettings && spare - viewMin >= fileW;
        if (showFiles) spare -= fileW;
        const int viewW = juce::jlimit (viewMin, viewIdeal, spare);
        for (auto* b : { &newBtn, &openBtn, &saveBtn }) b->setVisible (showFiles);
        settingsBtn.setVisible (showSettings);

        menuBtn.setBounds (top.removeFromLeft (menuW));
        top.removeFromLeft (8);
        if (showFiles)
        {
            for (auto* b : { &newBtn, &openBtn, &saveBtn }) { b->setBounds (top.removeFromLeft (b == &saveBtn ? (narrow ? 92 : 100) : (narrow ? 76 : 84))); top.removeFromLeft (4); }
            top.removeFromLeft (6);
        }
        if (showSettings)
        {
            settingsBtn.setBounds (top.removeFromLeft (narrow ? 80 : 88));
            top.removeFromLeft (10);
        }
        lockBtn.setBounds (top.removeFromLeft (lockW).reduced (0, 1));
        top.removeFromLeft (10);
        viewSel.setBounds (top.removeFromLeft (viewW).withSizeKeepingCentre (viewW, 38));
        top.removeFromLeft (10);

        tcToggle.collapsed = hideTc;
        tcToggle.setTooltip (hideTc && ! this->hideTc ? BAL_TR ("Fenêtre trop étroite : agrandissez-la pour afficher le timecode et le transport")
                                                      : BAL_TR ("Masquer / afficher le timecode et le transport"));
        if (advanced) tcToggle.setBounds (top.removeFromRight (hideTc ? 96 : 18).withSizeKeepingCentre (hideTc ? 96 : 18, hideTc ? 30 : 46));
        top.removeFromRight (4);
        for (auto* c : std::initializer_list<juce::Component*> { &rewindBtn, &playBtn, &stopBtn, &tcCaption, &tcSource, &tcLabel })
            c->setVisible (! hideTc);
        auto transport = hideTc ? juce::Rectangle<int>() : top.removeFromRight (transportW);
        const int tw = transport.getWidth() / 3;
        rewindBtn.setBounds (transport.removeFromLeft (tw).reduced (2, 2));
        playBtn.setBounds (transport.removeFromLeft (tw).reduced (2, 2));
        stopBtn.setBounds (transport.reduced (2, 2));
        if (! hideTc) top.removeFromRight (8);
        auto tc = hideTc ? juce::Rectangle<int>() : top.removeFromRight (juce::jlimit (tcMin, compact ? 180 : 236, top.getWidth() / 2));
        tcCaption.setBounds (tc.removeFromTop (12));
        tcSource.setBounds (tc.removeFromBottom (13));
        tcLabel.setBounds (tc);
        // police ajustée à la largeur : « 00:00:00:00 » toujours entier
        if (! hideTc) tcLabel.setFont (monoFont (juce::jmin ((float) tc.getHeight() - 2.0f, (float) tc.getWidth() / 7.6f) / textScale));
        top.removeFromRight (12);
        // CPU + latence (toujours visibles) et PANIC, à gauche du timecode
        topPerf.stacked = compact;
        topPerf.setBounds (top.removeFromRight (perfW).withSizeKeepingCentre (perfW, 44));
        top.removeFromRight (8);
        panicBtn.setBounds (top.removeFromRight (panicW).withSizeKeepingCentre (panicW, 40));
        top.removeFromRight (8);
        learnBtn.setBounds (top.removeFromRight (learnW).withSizeKeepingCentre (learnW, 44));
        top.removeFromRight (12);
        auto bannerArea = top;
        cancelLearnBtn.setBounds (bannerArea.removeFromRight (130).reduced (0, 6));
        banner.setBounds (bannerArea.removeFromTop (bannerArea.getHeight() / 2 + 2));
        engineStatus.setBounds (bannerArea);

        const bool hideBottom = this->hideBottom || ! advanced;
        const bool hideSnaps = this->hideSnaps || ! advanced;
        bottomToggle.collapsed = hideBottom;
        bottom.setVisible (! hideBottom);
        divider->setVisible (! hideBottom);
        if (hideBottom)
        {
            if (advanced) bottomToggle.setBounds (r.removeFromBottom (24).reduced (8, 2));
            topArea.setBounds (r);
        }
        else
        {
            juce::Component* comps[] = { &topArea, divider.get(), &bottom };
            layout.layOutComponents (comps, 3, r.getX(), r.getY(), r.getWidth(), r.getHeight(), true, true);
            bottomToggle.setBounds (bottom.getRight() - 30, bottom.getY() + 3, 24, 20);   // dans la barre d'onglets du bas
        }

        auto t = topArea.getLocalBounds().reduced (8);
        snapsToggle.collapsed = hideSnaps;
        snapshots.setVisible (! hideSnaps);
        if (hideSnaps)
        {
            if (advanced) snapsToggle.setBounds (t.removeFromRight (24).translated (topArea.getX(), topArea.getY()));
        }
        else
        {
            snapshots.setBounds (t.removeFromRight (290));
            snapsToggle.setBounds (topArea.getX() + snapshots.getRight() - 28, topArea.getY() + snapshots.getY() + 6, 22, 22);
        }
        t.removeFromRight (8);
        centre.setBounds (t);
        racksPage.setBounds (centre.getLocalBounds());
        playerHolder.setBounds (centre.getLocalBounds());
        multitrackPanel->setBounds (centre.getLocalBounds());
        if (playerWindow == nullptr) playerPanel->setBounds (playerHolder.getLocalBounds());
        detachedNote.setBounds (playerHolder.getLocalBounds().withSizeKeepingCentre (500, 30).translated (0, -24));
        reattachBtn.setBounds (playerHolder.getLocalBounds().withSizeKeepingCentre (240, 36).translated (0, 22));

        auto p = racksPage.getLocalBounds();
        auto left = p.removeFromLeft (240);
        racksCaption.setBounds (left.removeFromTop (18));
        addRackBtn.setBounds (left.removeFromBottom (34).reduced (0, 2));
        rackList.setBounds (left.withTrimmedBottom (6));
        p.removeFromLeft (8);
        rackView.setBounds (p);
    }

    void MainComponent::undoRedo (bool redo)
    {
        if (blockedByLiveLock (&menuBtn)) return;
        const bool ok = redo ? session.redo() : session.undo();
        if (! ok)
        {
            LockToast::show (&menuBtn, redo ? BAL_TR ("Rien à rétablir") : BAL_TR ("Rien à annuler"));
            return;
        }
        if (session.lastUndoRebuiltRacks || session.findRack (selectedRackId) == nullptr)
        {
            const auto racks = session.getAllRacksOrdered();
            rackList.updateContent();
            selectRack (session.findRack (selectedRackId) != nullptr ? selectedRackId : (racks.empty() ? 0 : racks.front()->getId()));
        }
        rackView.refresh();
        rackList.repaint();
        LockToast::show (&menuBtn, redo ? BAL_TR ("Rétabli (Ctrl/Cmd+Maj+Z)") : BAL_TR ("Annulé (Ctrl/Cmd+Z)"));
        updateTitle();
    }

    void MainComponent::togglePanel (int which)
    {
        bool& flag = which == 0 ? hideBottom : which == 1 ? hideSnaps : hideTc;
        flag = ! flag;
        AppSettings::get().setValue (which == 0 ? "ui.hideBottom" : which == 1 ? "ui.hideSnapshots" : "ui.hideTimecode", flag);
        AppSettings::get().saveIfNeeded();
        resized();
        for (auto* t : { &bottomToggle, &snapsToggle, &tcToggle }) { t->toFront (false); t->repaint(); }
        repaint();
    }

    void MainComponent::mouseUp (const juce::MouseEvent& e)
    {
        if (e.eventComponent == &tcLabel) SettingsWindow::show (session, 3);
    }

    bool MainComponent::keyPressed (const juce::KeyPress& k)
    {
        return handleKey (k);
    }

    void MainComponent::setLearnMode (bool on)
    {
        learnMode = on;
        learnBtn.setLit (on);
        if (! on && session.control->isLearning()) session.control->cancelLearn();
        learnOverlay->setBounds (getLocalBounds());
        learnOverlay->setVisible (on);
        if (on) { learnOverlay->toFront (false); learnOverlay->refreshMapped(); }
        playerOverlay.reset();
        if (on && playerWindow != nullptr)   // lecteur dans sa propre fenêtre : calque aussi
        {
            playerOverlay = std::make_unique<LearnOverlay> (session, nullptr);
            playerPanel->addAndMakeVisible (*playerOverlay);
            playerOverlay->setBounds (playerPanel->getLocalBounds());
            playerOverlay->refreshMapped();
        }
        session.control->lastLearnMessage = {};
        repaint();
    }

    bool MainComponent::handleKey (const juce::KeyPress& k)
    {
        // learn en attente : la touche pressée est assignée à l'élément choisi
        if (session.control->learnKey (k)) { session.markDirty(); return true; }
        if (k.isKeyCode (juce::KeyPress::escapeKey) && learnMode && ! session.control->isLearning()) { setLearnMode (false); return true; }
        // touches assignées par LEARN (prioritaires : choisies explicitement)
        if (! learnMode && session.control->handleKey (k)) return true;
        const bool playerTab = playerVisibleForKeys();
        const auto id = Shortcuts::get().find (k);
        auto snap = [this] (ControlTarget::Type t) { ControlTarget c; c.type = t; session.setTargetValue (c, 1.0f, Session::ChangeSource::ui); };
        if (id.isNotEmpty())
        {
            static const juce::StringArray editing { "file.new", "file.open", "app.settings", "snap.store", "rack.add", "rack.addPlugin", "view.daylight" };
            if (editing.contains (id) && blockedByLiveLock (this)) return true;
            if (id == "file.save")        { saveSession (false); return true; }
            if (id == "file.saveAs")      { saveSession (true); return true; }
            if (id == "file.open")        { openSession(); return true; }
            if (id == "file.new")         { newSession(); return true; }
            if (id == "app.settings")     { SettingsWindow::show (session); return true; }
            if (id == "snap.store")       { session.storeSnapshot ({}); return true; }
            if (id == "snap.next" || id == "snap.next2") { snap (ControlTarget::Type::snapshotNext); return true; }
            if (id == "snap.prev" || id == "snap.prev2") { snap (ControlTarget::Type::snapshotPrev); return true; }
            if (id == "view.racks")       { setView (0); return true; }
            if (id == "view.player")      { setView (1); return true; }
            if (id == "view.multitrack")  { setView (2); return true; }
            if (id == "live.lock")        { if (! liveLocked.load()) lockBtn.set (true); else LockToast::show (&lockBtn, BAL_TR ("Maintenez le cadenas 1 seconde pour déverrouiller")); return true; }
            if (id == "mt.rec")           { setView (2); multitrackPanel->record(); return true; }
            if (id == "mt.play")          { setView (2); multitrackPanel->playOrStop(); return true; }
            if (id == "view.wires")       { rackView.toggleWireView(); return true; }
            if (id == "edit.undo")        { undoRedo (false); return true; }
            if (id == "edit.redo" || id == "edit.redo2") { undoRedo (true); return true; }
            if (id == "panel.bottom")     { togglePanel (0); return true; }
            if (id == "panel.snapshots")  { togglePanel (1); return true; }
            if (id == "panel.timecode")   { togglePanel (2); return true; }
            if (id == "view.daylight")
            {
                AppSettings::get().setValue ("daylight", ! daylightMode);
                applyTheme (! daylightMode);
                if (rebuildUi) juce::MessageManager::callAsync ([] { if (rebuildUi) rebuildUi(); });
                return true;
            }
            if (id == "rack.add")         { addRack(); return true; }
            if (id == "rack.mute")
            {
                if (auto r = rackView.getRack())
                {
                    ControlTarget t; t.type = ControlTarget::Type::rackMute; t.rackId = r->getId();
                    session.setTargetValue (t, r->mute.load() ? 0.0f : 1.0f, Session::ChangeSource::ui);
                }
                return true;
            }
            if (id == "rack.editors")     { rackView.openAllEditorsPublic(); return true; }
            if (id == "rack.addPlugin")   { if (auto r = rackView.getRack()) AddSlotButton::showInsertMenu (session, r, -1, &rackView); return true; }
            if (id == "learn.cancel")
            {
                if (session.control->isLearning()) session.control->cancelLearn();
                else if (playerTab) session.player->stopAll (1.0);
                return true;
            }
            if (id == "player.stopAll")   { session.player->stopAll (1.0); return true; }
            if (id == "player.go" && playerTab) { session.player->playOrResume(); return true; }
            if (id == "player.pause")    { session.player->togglePause(); return true; }
            if (id == "app.panic")       { session.panic(); return true; }
            if (id == "tc.playStop" && session.timecode.getSource() == TimecodeManager::Source::internal)
            {
                if (session.timecode.isRunning()) session.timecode.stop(); else session.timecode.play();
                return true;
            }
        }

        // touches assignées aux pads et aux cues (bouton « Assigner » de l'inspecteur) : actives partout
        const auto desc = k.getTextDescription();
        auto& pl = *session.player;
        for (int i = 0; i < AudioPlayer::numPads; ++i)
            if (auto& p = pl.pads[(size_t) i]; p != nullptr && p->hotkey.isNotEmpty() && juce::KeyPress::createFromDescription (p->hotkey) == k)
            { pl.triggerPad (i, true); return true; }
        for (auto& c : pl.cues)
            if (c->hotkey.isNotEmpty() && juce::KeyPress::createFromDescription (c->hotkey) == k)
            { if (pl.isPlaying (c->id)) pl.stopCue (c->id); else pl.playCue (c->id); return true; }
        juce::ignoreUnused (desc);

        // espace : GO dans le lecteur, sinon horloge interne
        if (k.isKeyCode (juce::KeyPress::spaceKey) && ! playerTab && session.timecode.getSource() == TimecodeManager::Source::internal)
        {
            if (session.timecode.isRunning()) session.timecode.stop(); else session.timecode.play();
            return true;
        }
        return false;
    }

    //==========================================================================
    void MainComponent::timerCallback()
    {
        if (playerOverlay != nullptr && playerOverlay->getBounds() != playerPanel->getLocalBounds()) playerOverlay->setBounds (playerPanel->getLocalBounds());
        {
            auto& u = session.uiState;   // l'état de la vue part avec la sauvegarde automatique
            u.setProperty ("view", view, nullptr);
            u.setProperty ("rack", selectedRackId, nullptr);
            u.setProperty ("playerDetached", playerWindow != nullptr, nullptr);
        }
        rackView.refresh();
        snapshots.refresh();
        bottom.refresh();

        // timecode
        auto& tc = session.timecode;
        tcLabel.setText (tc.getDisplayString(), juce::dontSendNotification);
        const auto src = tc.getSource();
        juce::String srcTxt = src == TimecodeManager::Source::internal ? BAL_TR ("INTERNE") : src == TimecodeManager::Source::ltc ? "LTC" : "MTC";
        if (src != TimecodeManager::Source::internal)
            srcTxt << (tc.isRunning() ? BAL_TR (" · LOCK ") + juce::String (tc.getFps(), tc.getFps() == 29.97 ? 2 : 0) + " i/s" : tc.hasSignal() ? BAL_TR (" · ARRÊT") : BAL_TR (" · PAS DE SIGNAL"));
        tcSource.setText (srcTxt, juce::dontSendNotification);
        tcSource.setColour (juce::Label::textColourId, tc.isRunning() ? col::green : col::dim);
        tcLabel.setColour (juce::Label::textColourId, tc.isRunning() ? col::green : col::yellow);
        const bool internal = src == TimecodeManager::Source::internal;
        playBtn.setVisible (internal); stopBtn.setVisible (internal); rewindBtn.setVisible (internal);

        // moteurs
        juce::StringArray parts;
        for (auto* e : session.getEngines())
            parts.add (e->name + " : " + e->getDeviceDescription() + BAL_TR ("  ·  CPU ") + juce::String (juce::roundToInt (e->getCpuUsage() * 100)) + " %"
                       + (e->getXRunCount() > 0 ? BAL_TR ("  ·  xruns ") + juce::String (e->getXRunCount()) : juce::String()));
        engineStatus.setText (parts.joinIntoString ("    |    "), juce::dontSendNotification);

        // alertes moteur audio
        {
            const auto alerts = session.getEngineAlerts();
            blinkCounter = (blinkCounter + 1) % 30;
            alertBar.setAlerts (alerts, blinkCounter < 15);
            const bool show = alertBar.shouldShow();
            if (show != alertWasShown)
            {
                alertWasShown = show;
                alertBar.setVisible (show);
                resized();
            }
            bool disc = false, unst = false;
            for (auto& a : alerts) (a.state == AudioEngine::Health::disconnected ? disc : unst) = true;
            engineStatus.setColour (juce::Label::textColourId, disc ? col::red : unst ? juce::Colour (0xffe8892b) : col::dim);
        }

        // résumé performances dans la barre du bas
        {
            float chains = 0.0f, pl = 0.0f; int worst = 0; double sr = 48000.0;
            for (auto& r : session.getAllRacksOrdered())
            {
                chains += r->cpuLoad.load();
                auto* e = session.findEngine (r->engineId);
                const int tot = r->getTotalLatencySamples() + (e ? e->getDeviceLatencySamples() : 0);
                if (tot > worst) { worst = tot; sr = juce::jmax (1.0, r->getSampleRate()); }
            }
            for (auto* e : session.getEngines()) pl += session.player->getCpuLoad (e->getId());
            {
                const bool on = session.remote->isRunning();
                const auto t = on ? BAL_TR ("TÉLÉCOMMANDE : ACTIVE") + (session.remote->getNumRecentClients() > 0 ? " (" + juce::String (session.remote->getNumRecentClients()) + ")" : juce::String())
                                  : BAL_TR ("TÉLÉCOMMANDE (téléphone)");
                if (remoteBtn.getButtonText() != t) remoteBtn.setButtonText (t);
                remoteBtn.setColour (juce::TextButton::buttonColourId, on ? col::green.withAlpha (0.55f) : col::panel2);
            }
            const float sys = SystemLoad::get().update();
            topPerf.set ("CPU " + systemName().toUpperCase(), sys, worst * 1000.0 / sr);
            footerCentre.setText (BAL_TR ("BAL : chaînes ") + juce::String (chains * 100.0f, 1) + BAL_TR (" %  ·  lecteur ") + juce::String (pl * 100.0f, 1)
                                  + " %"
                                  + (session.player->getNumPlaying() > 0 ? BAL_TR ("  ·  lecture : ") + juce::String (session.player->getNumPlaying()) + BAL_TR (" son(s)") : juce::String()),
                                  juce::dontSendNotification);
        }

        // learn / notifications
        const bool learning = session.control->isLearning();
        cancelLearnBtn.setVisible (learning);
        for (auto& n : session.consumeNotifications())
        {
            bottom.log (n);
            banner.setText (n.fromFirstOccurrenceOf ("  ", false, false), juce::dontSendNotification);
            banner.setColour (juce::Label::textColourId, n.contains ("CRASH") ? col::red : col::text);
            bannerTicks = 150;
        }
        if (learning)
        {
            banner.setText (session.control->lastLearnMessage, juce::dontSendNotification);
            banner.setColour (juce::Label::textColourId, col::learn);
        }
        else if (bannerTicks > 0 && --bannerTicks == 0) banner.setText ({}, juce::dontSendNotification);
        else if (bannerTicks == 0 && session.control->lastActivity.isNotEmpty())
        {
            banner.setText (session.control->lastActivity, juce::dontSendNotification);
            banner.setColour (juce::Label::textColourId, col::dim);
        }

        if ((juce::Time::getMillisecondCounter() / 33) % 10 == 0) { rackList.repaint(); updateTitle(); }
    }

    void MainComponent::changeListenerCallback (juce::ChangeBroadcaster* src)
    {
        if (src == session.control.get())
        {
            if (! session.control->isLearning() && session.control->lastLearnMessage.isNotEmpty())
            {
                bottom.log ("Learn : " + session.control->lastLearnMessage);
                banner.setText (BAL_TR ("Appris : ") + session.control->lastLearnMessage, juce::dontSendNotification);
                banner.setColour (juce::Label::textColourId, col::learn);
                bannerTicks = 120;
                session.control->lastLearnMessage = {};
                session.markDirty();
                repaint();
            }
            return;
        }
        const auto racks = session.getAllRacksOrdered();
        if (session.findRack (selectedRackId) == nullptr)
            selectRack (racks.empty() ? 0 : racks.front()->getId());
        else
            rackView.setRack (session.findRack (selectedRackId));
        rackList.updateContent();
        rackList.repaint();
        updateTitle();
    }

    void MainComponent::updateTitle()
    {
        const auto t = (session.currentFile.existsAsFile() ? session.currentFile.getFileNameWithoutExtension() : juce::String (BAL_TR ("Sans titre")))
                     + (session.dirty.load() ? " *" : "") + BAL_TR (" — La Boîte A Live");
        sessionName.setText ((session.currentFile.existsAsFile() ? session.currentFile.getFileNameWithoutExtension() : juce::String (BAL_TR ("Session sans titre")))
                             + (session.dirty.load() ? BAL_TR ("  · modifiée") : juce::String()), juce::dontSendNotification);
        if (t != lastTitle)
        {
            lastTitle = t;
            if (auto* w = findParentComponentOfClass<juce::DocumentWindow>()) w->setName (t);
        }
    }

    //==========================================================================
    int MainComponent::getNumRows() { return (int) session.getAllRacksOrdered().size(); }

    void MainComponent::paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected)
    {
        auto r = session.getRackAtPosition (row);
        if (r == nullptr) return;
        g.setColour (selected ? col::panel2 : col::panel);
        g.fillRect (0, 0, w, h);
        if (selected)
        {
            g.setGradientFill (neonGradient ({ 0.0f, 0.0f, (float) w, (float) h }, 0.12f));
            g.fillRect (0, 0, w, h);
            g.setGradientFill (juce::ColourGradient (col::neonCyan, 0, 0, col::neonViolet, 0, (float) h, false));
            g.fillRect (0, 0, 3, h);
        }
        int nameW = w - 50;
        if (r->mute.load())
        {
            // pastille MUTE bien visible
            juce::Rectangle<float> pill ((float) w - 96.0f, 5.0f, 56.0f, 18.0f);
            g.setColour (col::red);
            g.fillRoundedRectangle (pill, 4.0f);
            g.setColour (juce::Colours::white);
            g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
            g.drawText (BAL_TR ("MUTÉ"), pill, juce::Justification::centred);
            g.setColour (col::red.withAlpha (0.8f));
            g.fillRect (0, 0, 3, h);
            nameW = w - 106;
        }
        g.setColour (col::text);
        g.setFont (juce::FontOptions (14.0f, juce::Font::bold));
        g.drawText (r->name, 12, 4, nameW, 20, juce::Justification::centredLeft);
        auto* e = session.findEngine (r->engineId);
        g.setColour (col::dim);
        g.setFont (11.0f);
        g.drawText ((r->getNumChannels() == 1 ? juce::String ("Mono") : r->getNumChannels() == 2 ? juce::String (BAL_TR ("Stéréo")) : juce::String (r->getNumChannels()) + " ch")
                    + BAL_TR (" · ") + juce::String (r->getNumSlots()) + BAL_TR (" plugins · ") + (e ? e->name : juce::String ("?")),
                    12, 22, w - 50, 15, juce::Justification::centredLeft);
        {
            const double sr = juce::jmax (1.0, r->getSampleRate());
            const float cpu = r->cpuLoad.load();
            g.setColour (cpu > 0.7f ? col::red : cpu > 0.4f ? col::yellow : col::dim);
            g.drawText ("lat. " + juce::String (r->getTotalLatencySamples() * 1000.0 / sr, 1) + BAL_TR (" ms · CPU ") + juce::String (cpu * 100.0f, 1) + " %",
                        12, 36, w - 50, 15, juce::Justification::centredLeft);
        }

        // mini-meters de sortie
        for (int c = 0; c < juce::jmin (2, r->getNumChannels()); ++c)
        {
            const float lvl = r->outMeters[c].peak.load();
            const float frac = juce::jlimit (0.0f, 1.0f, (gainToDb (lvl) + 60.0f) / 60.0f);
            juce::Rectangle<float> bar ((float) w - 30 + c * 9, 6.0f, 6.0f, (float) h - 12);
            g.setColour (juce::Colours::black);
            g.fillRect (bar);
            if (gainToDb (lvl) > -1.0f) g.setColour (col::red);
            else g.setGradientFill (juce::ColourGradient (col::neonViolet, 0, bar.getY(), col::neonCyan, 0, bar.getBottom(), false));
            g.fillRect (bar.withTop (bar.getBottom() - bar.getHeight() * frac));
        }
        g.setColour (col::line);
        g.drawHorizontalLine (h - 1, 0.0f, (float) w);
    }

    void MainComponent::selectedRowsChanged (int row)
    {
        if (auto r = session.getRackAtPosition (row)) { selectedRackId = r->getId(); rackView.setRack (r); }
    }

    void MainComponent::listBoxItemClicked (int row, const juce::MouseEvent& e)
    {
        if (e.mods.isPopupMenu() && ! blockedByLiveLock (&rackList)) rackMenu (row);
    }

    void MainComponent::selectRack (int rackId)
    {
        selectedRackId = rackId;
        const auto racks = session.getAllRacksOrdered();
        for (size_t i = 0; i < racks.size(); ++i)
            if (racks[i]->getId() == rackId) rackList.selectRow ((int) i, false, true);
        rackView.setRack (session.findRack (rackId));
    }

    void MainComponent::selectFirstRack()
    {
        const auto r = session.getRackAtPosition (0);
        selectRack (r != nullptr ? r->getId() : 0);   // session sans rack : la vue se vide
    }

    void MainComponent::addRack()
    {
        juce::PopupMenu m, engines;
        int i = 0;
        for (auto* e : session.getEngines())
        {
            juce::PopupMenu sub;
            sub.addItem (1000 + i * 10 + 1, "Mono");
            sub.addItem (1000 + i * 10 + 2, BAL_TR ("Stéréo"));
            sub.addItem (1000 + i * 10 + 4, BAL_TR ("4 canaux"));
            sub.addItem (1000 + i * 10 + 8, BAL_TR ("8 canaux"));
            m.addSubMenu (e->name, sub);
            ++i;
        }
        juce::Array<juce::File> presets;
        m.addSeparator();
        m.addSubMenu (BAL_TR ("Depuis un preset"), PresetDialogs::menu (5000, presets));
        branding::addToMenu (m);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&addRackBtn), [this, presets] (int r)
        {
            auto fromPreset = [this] (const juce::File& f)
            {
                const auto cur = session.findRack (selectedRackId);
                const int eid = cur != nullptr ? cur->engineId.load() : session.getEngines().front()->getId();
                juce::StringArray errs;
                if (auto rk = session.addRackFromPreset (f, eid, errs)) selectRack (rk->getId());
                PresetDialogs::reportErrors (errs);
            };
            if (r == 4999) { PresetDialogs::browse (fromPreset); return; }
            if (r >= 5000 && r - 5000 < presets.size()) { fromPreset (presets[r - 5000]); return; }
            if (r < 1000) return;
            auto engines = session.getEngines();
            const int ei = (r - 1000) / 10, ch = (r - 1000) % 10;
            if (! juce::isPositiveAndBelow (ei, (int) engines.size())) return;
            auto rack = session.addRack (engines[(size_t) ei]->getId(), "Rack " + juce::String ((int) session.getAllRacksOrdered().size() + 1), ch);
            if (rack)
            {
                selectRack (rack->getId());
                juce::Component::SafePointer<MainComponent> sp (this);   // nouveau rack : on propose tout de suite de le nommer
                juce::MessageManager::callAsync ([sp] { if (sp != nullptr) sp->rackView.startRename(); });
            }
        });
    }

    void MainComponent::rackMenu (int row)
    {
        auto r = session.getRackAtPosition (row);
        if (r == nullptr) return;
        juce::PopupMenu m;
        m.addItem (6, BAL_TR ("Renommer le rack…"));
        m.addItem (1, "Mute", true, r->mute.load());
        m.addItem (2, BAL_TR ("Monter"), row > 0);
        m.addItem (3, BAL_TR ("Descendre"), row < getNumRows() - 1);
        m.addSeparator();
        m.addItem (5, BAL_TR ("Enregistrer comme preset de rack…"));
        m.addSeparator();
        m.addItem (4, BAL_TR ("Supprimer le rack"));
        branding::addToMenu (m);
        m.showMenuAsync ({}, [this, r, row] (int res)
        {
            if (res == 1) { ControlTarget t; t.type = ControlTarget::Type::rackMute; t.rackId = r->getId(); session.setTargetValue (t, r->mute.load() ? 0.0f : 1.0f, Session::ChangeSource::ui); }
            if (res == 2) session.moveRack (r->getId(), row - 1);
            if (res == 3) session.moveRack (r->getId(), row + 1);
            if (res == 6)
            {
                selectRack (r->getId());
                juce::Component::SafePointer<MainComponent> sp (this);
                juce::MessageManager::callAsync ([sp] { if (sp != nullptr) sp->rackView.startRename(); });
            }
            if (res == 5) PresetDialogs::save (r->name, [this, r] (const juce::File& f) { return session.saveRackPreset (*r, f); });
            if (res == 4)
                juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::WarningIcon, BAL_TR ("Supprimer"), BAL_TR ("Supprimer le rack « ") + r->name + BAL_TR (" » et ses plugins ?"),
                    BAL_TR ("Supprimer"), BAL_TR ("Annuler"), nullptr, juce::ModalCallbackFunction::create ([this, r] (int ok) { if (ok == 1) session.removeRack (r->getId()); }));
            rackList.updateContent();
            rackList.repaint();
            selectRack (selectedRackId);
        });
    }

    //==========================================================================
    void MainComponent::showMainMenu()
    {
        juce::PopupMenu m, help;
        m.addItem (1, BAL_TR ("Nouvelle session"));
        m.addItem (2, BAL_TR ("Ouvrir une session…"));
        m.addItem (3, BAL_TR ("Enregistrer"));
        m.addItem (4, BAL_TR ("Enregistrer sous…"));
        m.addSeparator();
        m.addItem (7, BAL_TR ("Annuler la dernière action") + "   (Ctrl/Cmd+Z)", session.canUndo());
        m.addItem (8, BAL_TR ("Rétablir") + "   (Ctrl/Cmd+Maj+Z)", session.canRedo());
        m.addItem (5, BAL_TR ("Revenir à la version enregistrée"), session.currentFile.existsAsFile() && session.dirty.load());
        m.addItem (6, BAL_TR ("Récupérer la sauvegarde automatique…"), Session::getAutosaveFile().existsAsFile() || Session::getAutosavePreviousFile().existsAsFile());
        m.addSeparator();
        m.addItem (10, BAL_TR ("Réglages audio (moteurs, drivers)…"));
        m.addItem (11, BAL_TR ("Plugins : scanner / gérer…"));
        m.addItem (12, BAL_TR ("MIDI / OSC…"));
        m.addItem (13, BAL_TR ("Timecode…"));
        m.addItem (14, BAL_TR ("Sandbox…"));
        m.addSeparator();
        {
            juce::PopupMenu panels;
            panels.addItem (60, BAL_TR ("Timeline · mappings · journal (bas)"), true, ! hideBottom);
            panels.addItem (61, BAL_TR ("Snapshots (droite)"), true, ! hideSnaps);
            panels.addItem (62, BAL_TR ("Timecode et transport (haut)"), true, ! hideTc);
            m.addSubMenu (BAL_TR ("Panneaux affichés"), panels, advanced);
        }
        m.addItem (63, BAL_TR ("Mode avancé (timeline, snapshots, timecode, mélange de cartes)"), true, advanced);
        m.addItem (64, BAL_TR ("PANIC : couper tout"));
        m.addItem (22, BAL_TR ("Télécommande (téléphone / tablette)…") + (session.remote->isRunning() ? BAL_TR ("  · active") : juce::String()));
        m.addSeparator();
        m.addItem (65, liveLocked.load() ? BAL_TR ("Déverrouiller le mode LIVE…") : BAL_TR ("Verrouiller le mode LIVE"));
        m.addItem (66, BAL_TR ("Mot de passe de verrouillage…"));
        m.addSeparator();
        m.addItem (20, BAL_TR ("Lecteur audio : GO"));
        m.addItem (21, BAL_TR ("Lecteur audio : stop tout (fondu)"));
        m.addSeparator();
        help.addItem (30, BAL_TR ("Ouvrir le dossier des réglages"));
        help.addItem (31, BAL_TR ("Afficher le fichier de la session"), session.currentFile.existsAsFile());
        m.addSubMenu (BAL_TR ("Aide"), help);
        m.addItem (41, BAL_TR ("Rechercher une mise à jour…"));
        m.addItem (40, BAL_TR ("À propos de BAL…"));
        m.addSeparator();
        m.addItem (50, BAL_TR ("Quitter"));
        branding::addToMenu (m);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&menuBtn), [this] (int r)
        {
            if (((r >= 1 && r <= 2) || (r >= 5 && r <= 6) || (r >= 10 && r <= 14) || r == 41) && blockedByLiveLock (&menuBtn)) return;
            switch (r)
            {
                case 1: newSession(); break;
                case 2: openSession(); break;
                case 3: saveSession (false); break;
                case 4: saveSession (true); break;
                case 5: revertToSaved(); break;
                case 7: undoRedo (false); break;
                case 8: undoRedo (true); break;
                case 6: recoverAutosave(); break;
                case 10: SettingsWindow::show (session, 0); break;
                case 11: SettingsWindow::show (session, 1); break;
                case 12: SettingsWindow::show (session, 2); break;
                case 13: SettingsWindow::show (session, 3); break;
                case 14: SettingsWindow::show (session, 4); break;
                case 20: session.player->go(); break;
                case 21: session.player->stopAll (1.0); break;
                case 22: SettingsWindow::show (session, 7); break;
                case 65: if (liveLocked.load()) askUnlock(); else lockBtn.set (true); break;
                case 66: askLivePassword(); break;
                case 60: case 61: case 62: togglePanel (r - 60); break;
                case 63:
                    AppSettings::setAdvanced (! advanced);
                    if (rebuildUi) juce::MessageManager::callAsync ([] { if (rebuildUi) rebuildUi(); });
                    break;
                case 64: session.panic(); break;
                case 30: PluginManager::getSettingsDirectory().startAsProcess(); break;
                case 31: session.currentFile.revealToUser(); break;
                case 40: showAbout(); break;
                case 41: updater::checkNow(); break;
                case 50: juce::JUCEApplication::getInstance()->systemRequestedQuit(); break;
                default: break;
            }
        });
    }

    namespace
    {
        class AboutBox : public juce::Component
        {
        public:
            AboutBox()
            {
                setSize (540, 470);
                balLogo = juce::ImageCache::getFromMemory (BalFonts::logo_128_png, BalFonts::logo_128_pngSize);
                favLogo = juce::ImageCache::getFromMemory (BalFonts::fav_logo_png, BalFonts::fav_logo_pngSize);
            }
            void paint (juce::Graphics& g) override
            {
                g.fillAll (col::bg);
                auto r = getLocalBounds().reduced (24);
                auto head = r.removeFromTop (64);
                if (balLogo.isValid())
                    g.drawImage (balLogo, head.removeFromLeft (64).toFloat(), juce::RectanglePlacement::centred);
                head.removeFromLeft (14);
                g.setColour (col::accent);
                g.setFont (juce::FontOptions (34.0f, juce::Font::bold));
                g.drawText ("BAL", head.removeFromTop (38), juce::Justification::centredLeft);
                g.setColour (col::text);
                g.setFont (juce::FontOptions (16.0f));
                g.drawText (BAL_TR ("La Boîte A Live  ·  version ") + juce::String (BAL_VERSION_STRING), head, juce::Justification::centredLeft);
                r.removeFromTop (14);
                g.setColour (col::dim);
                g.setFont (juce::FontOptions (13.0f));
                g.drawFittedText ((BAL_TR ("Hôte de plugins pour le spectacle vivant : racks d'effets, sandbox anti-crash, snapshots, ") + BAL_TR ("contrôle MIDI / OSC, timecode, lecteur audio avec cue list et pads, multipiste.\n\n") + BAL_TR ("Logiciel libre sous licence AGPLv3, fourni tel quel : testez-le avant votre premier show.\n") + BAL_TR ("Construit avec JUCE. ASIO est une marque de Steinberg Media Technologies GmbH.")),
                                  r.removeFromTop (110), juce::Justification::topLeft, 8);

                // Crédits
                g.setColour (col::line);
                g.fillRect (r.removeFromTop (1));
                r.removeFromTop (12);
                g.setColour (col::accent);
                g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
                g.drawText (BAL_TR ("CRÉDITS"), r.removeFromTop (20), juce::Justification::centredLeft);
                r.removeFromTop (8);
                auto credits = r.removeFromTop (130);
                if (favLogo.isValid())
                {
                    auto logoArea = credits.removeFromLeft (200).toFloat();
                    // le logo est noir / blanc / bleu : posé sur une carte claire pour rester lisible en thème sombre
                    auto card = logoArea.withSizeKeepingCentre (200.0f, 200.0f * favLogo.getHeight() / favLogo.getWidth() + 16.0f);
                    g.setColour (juce::Colours::white);
                    g.fillRoundedRectangle (card, 8.0f);
                    g.drawImage (favLogo, card.reduced (8.0f), juce::RectanglePlacement::centred);
                }
                credits.removeFromLeft (20);
                g.setColour (col::text);
                g.setFont (juce::FontOptions (15.0f, juce::Font::bold));
                g.drawText (BAL_TR ("Conçu par French AV"), credits.removeFromTop (24), juce::Justification::centredLeft);
                g.setColour (col::dim);
                g.setFont (juce::FontOptions (13.0f));
                g.drawFittedText (BAL_TR ("Idée, cahier des charges et tests terrain : French AV.\nDéveloppé avec Claude (Anthropic)."),
                                  credits.removeFromTop (60), juce::Justification::topLeft, 4);
                g.setColour (col::accent);
                g.drawText ("martelwav.github.io/french-av", credits.removeFromTop (20), juce::Justification::centredLeft);
                branding::draw (g, r.removeFromBottom (30).toFloat(), juce::Justification::centredLeft, col::text, 16.0f);
            }
        private:
            juce::Image balLogo, favLogo;
        };
    }

    void MainComponent::showAbout()
    {
        juce::DialogWindow::LaunchOptions o;
        o.content.setOwned (new AboutBox());
        o.dialogTitle = BAL_TR ("À propos de BAL");
        o.dialogBackgroundColour = col::bg;
        o.useNativeTitleBar = true;
        o.resizable = false;
        o.launchAsync();
    }

    void MainComponent::confirmDiscard (std::function<void()> then)
    {
        if (! session.dirty.load()) { then(); return; }
        juce::AlertWindow::showYesNoCancelBox (juce::MessageBoxIconType::QuestionIcon, BAL_TR ("Session modifiée"),
            BAL_TR ("Enregistrer les modifications avant de continuer ?"), BAL_TR ("Enregistrer"), BAL_TR ("Ne pas enregistrer"), BAL_TR ("Annuler"), nullptr,
            juce::ModalCallbackFunction::create ([this, then] (int r)
            {
                if (r == 1) saveSession (false, then);
                else if (r == 2) then();
            }));
    }

    void MainComponent::revertToSaved()
    {
        const auto f = session.currentFile;
        juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::WarningIcon, BAL_TR ("Revenir à la version enregistrée"),
            BAL_TR ("Abandonner les modifications et recharger « ") + f.getFileName() + BAL_TR (" » ?"), BAL_TR ("Recharger"), BAL_TR ("Annuler"), nullptr,
            juce::ModalCallbackFunction::create ([this, f] (int r)
            {
                if (r == 0) return;
                juce::StringArray errors;
                session.loadFromFile (f, errors);
                for (auto& e : errors) session.notify (e);
                if (rebuildUi) juce::MessageManager::callAsync ([] { if (rebuildUi) rebuildUi(); });
            }));
    }

    void MainComponent::recoverAutosave()
    {
        juce::PopupMenu m;
        int id = 1;
        for (auto& f : { Session::getAutosaveFile(), Session::getAutosavePreviousFile() })
        {
            if (f.existsAsFile())
                m.addItem (id, (id == 1 ? BAL_TR ("Dernière sauvegarde automatique") : BAL_TR ("Sauvegarde précédente"))
                                 + "  (" + f.getLastModificationTime().toString (true, true, false, true) + ")");
            ++id;
        }
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&menuBtn), [this] (int r)
        {
            if (r <= 0) return;
            const auto src = r == 1 ? Session::getAutosaveFile() : Session::getAutosavePreviousFile();
            // copie : la sauvegarde automatique suivante ne doit pas écraser ce qu'on est en train de relire
            const auto copy = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("BAL-recuperation.bal");
            if (! src.copyFileTo (copy)) return;
            confirmDiscard ([this, copy]
            {
                juce::StringArray errors; juce::String info;
                if (session.restoreAutosave (copy, errors, info)) session.notify (info);
                for (auto& e : errors) session.notify (e);
                if (rebuildUi) juce::MessageManager::callAsync ([] { if (rebuildUi) rebuildUi(); });
            });
        });
    }

    void MainComponent::newSession()
    {
        confirmDiscard ([this]
        {
            session.newSession();
            selectFirstRack();
            updateTitle();
        });
    }

    void MainComponent::openFile (const juce::File& f)
    {
        if (! f.existsAsFile()) return;
        confirmDiscard ([this, f]
        {
            juce::StringArray errors;
            juce::MouseCursor::showWaitCursor();
            session.loadFromFile (f, errors);
            juce::MouseCursor::hideWaitCursor();
            for (auto& e : errors) session.notify (e);
            selectFirstRack();
            updateTitle();
        });
    }

    void MainComponent::openSession()
    {
        confirmDiscard ([this]
        {
            chooser = std::make_unique<juce::FileChooser> (BAL_TR ("Ouvrir une session BAL"), session.currentFile, "*.bal");
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& fc)
            {
                const auto f = fc.getResult();
                if (! f.existsAsFile()) return;
                juce::StringArray errors;
                juce::MouseCursor::showWaitCursor();
                session.loadFromFile (f, errors);
                juce::MouseCursor::hideWaitCursor();
                for (auto& e : errors) session.notify (e);
                if (! errors.isEmpty())
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, BAL_TR ("Chargement"), errors.joinIntoString ("\n"));
                selectFirstRack();
                updateTitle();
            });
        });
    }

    void MainComponent::saveSession (bool saveAs, std::function<void()> then)
    {
        if (! saveAs && session.currentFile != juce::File())
        {
            const bool ok = session.saveToFile (session.currentFile);
            if (! ok) juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, BAL_TR ("Erreur"), BAL_TR ("Impossible d'enregistrer la session."));
            updateTitle();
            if (ok && then) then();   // échec : on ne ferme / ne remplace surtout pas la session
            return;
        }
        chooser = std::make_unique<juce::FileChooser> (BAL_TR ("Enregistrer la session"),
                                                       session.currentFile == juce::File() ? juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("Session.bal")
                                                                                           : session.currentFile, "*.bal");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting, [this, then] (const juce::FileChooser& fc)
        {
            auto f = fc.getResult();
            if (f == juce::File()) return;
            if (! f.hasFileExtension ("bal")) f = f.withFileExtension ("bal");
            const bool ok = session.saveToFile (f);
            if (! ok) juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, BAL_TR ("Erreur"), BAL_TR ("Impossible d'enregistrer la session."));
            updateTitle();
            if (ok && then) then();
        });
    }
}
