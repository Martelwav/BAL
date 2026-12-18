#pragma once

#include "AppSettings.h"

namespace bal::ui
{
    /** Raccourcis clavier modifiables (Réglages > Raccourcis). Les touches des pads et des cues
        sont enregistrées dans la session (chaque cue / pad a sa propre touche). */
    class Shortcuts
    {
    public:
        struct Action { juce::String id, name, category; juce::KeyPress defaultKey; };

        static Shortcuts& get() { static Shortcuts s; return s; }

        const std::vector<Action>& getActions() const { return actions; }

        juce::KeyPress getKey (const juce::String& id) const
        {
            auto it = keys.find (id);
            return it != keys.end() ? it->second : juce::KeyPress();
        }

        void setKey (const juce::String& id, const juce::KeyPress& k)
        {
            if (k.isValid())   // une touche ne fait qu'une chose : on la retire des autres actions
                for (auto& [other, key] : keys) if (other != id && key == k) key = juce::KeyPress();
            keys[id] = k;
            save();
        }

        void resetAll()
        {
            for (auto& a : actions) keys[a.id] = a.defaultKey;
            save();
        }

        /** Action associée à une touche (vide si aucune). */
        juce::String find (const juce::KeyPress& k) const
        {
            for (auto& [id, key] : keys) if (key.isValid() && key == k) return id;
            return {};
        }

        static juce::String describe (const juce::KeyPress& k)
        {
            if (! k.isValid()) return BAL_TR ("—");
            auto t = k.getTextDescriptionWithIcons();
            return t.replace ("spacebar", BAL_TR ("Espace")).replace ("escape", BAL_TR ("Échap")).replace ("page down", BAL_TR ("Page suiv."))
                    .replace ("page up", BAL_TR ("Page préc.")).replace ("cursor right", BAL_TR ("Flèche droite"))
                    .replace ("cursor left", BAL_TR ("Flèche gauche")).replace ("return", BAL_TR ("Entrée"));
        }

    private:
        Shortcuts()
        {
            const auto cmd = juce::ModifierKeys::commandModifier, shift = juce::ModifierKeys::shiftModifier;
            auto add = [this] (const char* id, const juce::String& name, const juce::String& cat, juce::KeyPress k) { actions.push_back ({ id, name, cat, k }); };
            const juce::String file = BAL_TR ("Fichier"), show = BAL_TR ("Spectacle"), view = BAL_TR ("Affichage"), rack = "Rack", player = BAL_TR ("Lecteur");
            add ("file.new",  BAL_TR ("Nouvelle session"), file, juce::KeyPress ('n', cmd, 0));
            add ("file.open", BAL_TR ("Ouvrir une session"), file, juce::KeyPress ('o', cmd, 0));
            add ("file.save", BAL_TR ("Enregistrer"), file, juce::KeyPress ('s', cmd, 0));
            add ("file.saveAs", BAL_TR ("Enregistrer sous"), file, juce::KeyPress ('s', cmd | shift, 0));
            add ("app.settings", BAL_TR ("Réglages"), file, juce::KeyPress (',', cmd, 0));
            add ("snap.store", BAL_TR ("Stocker un snapshot"), show, juce::KeyPress ('t', cmd, 0));
            add ("snap.next", BAL_TR ("Snapshot suivant"), show, juce::KeyPress (juce::KeyPress::pageDownKey));
            add ("snap.next2", BAL_TR ("Snapshot suivant (2)"), show, juce::KeyPress (juce::KeyPress::rightKey));
            add ("snap.prev", BAL_TR ("Snapshot précédent"), show, juce::KeyPress (juce::KeyPress::pageUpKey));
            add ("snap.prev2", BAL_TR ("Snapshot précédent (2)"), show, juce::KeyPress (juce::KeyPress::leftKey));
            add ("tc.playStop", BAL_TR ("Horloge interne : lecture / stop"), show, juce::KeyPress (juce::KeyPress::spaceKey, shift, 0));
            add ("learn.cancel", BAL_TR ("Annuler le learn / stop tout"), show, juce::KeyPress (juce::KeyPress::escapeKey));
            add ("view.racks", BAL_TR ("Vue racks d'effets"), view, juce::KeyPress ('1', cmd, 0));
            add ("view.player", BAL_TR ("Vue lecteur audio"), view, juce::KeyPress ('2', cmd, 0));
            add ("view.multitrack", BAL_TR ("Vue multipiste"), view, juce::KeyPress ('3', cmd, 0));
            add ("mt.rec", BAL_TR ("Multipiste : enregistrer / arrêter"), view, juce::KeyPress ('r', cmd | juce::ModifierKeys::altModifier, 0));
            add ("mt.play", BAL_TR ("Multipiste : lecture / stop"), view, juce::KeyPress ('p', cmd | juce::ModifierKeys::altModifier, 0));
            add ("view.wires", BAL_TR ("Vue câblage du rack (on / off)"), view, juce::KeyPress ('w', cmd, 0));
            add ("edit.undo", BAL_TR ("Annuler la dernière action"), file, juce::KeyPress ('z', cmd, 0));
            add ("edit.redo", BAL_TR ("Rétablir"), file, juce::KeyPress ('z', cmd | juce::ModifierKeys::shiftModifier, 0));
            add ("edit.redo2", BAL_TR ("Rétablir (2)"), file, juce::KeyPress ('y', cmd, 0));
            add ("panel.bottom", BAL_TR ("Masquer / afficher la timeline (bas)"), view, juce::KeyPress ('1', cmd | juce::ModifierKeys::altModifier, 0));
            add ("panel.snapshots", BAL_TR ("Masquer / afficher les snapshots"), view, juce::KeyPress ('2', cmd | juce::ModifierKeys::altModifier, 0));
            add ("panel.timecode", BAL_TR ("Masquer / afficher le timecode"), view, juce::KeyPress ('3', cmd | juce::ModifierKeys::altModifier, 0));
            add ("live.lock", BAL_TR ("Mode LIVE : verrouiller (déverrouiller = maintenir le cadenas)"), show, juce::KeyPress ('l', cmd, 0));
            add ("view.daylight", BAL_TR ("Mode clair / sombre"), view, juce::KeyPress ('l', cmd | shift, 0));
            add ("rack.add", BAL_TR ("Ajouter un rack"), rack, juce::KeyPress ('r', cmd | shift, 0));
            add ("rack.mute", BAL_TR ("Mute du rack affiché"), rack, juce::KeyPress ('m', cmd, 0));
            add ("rack.editors", BAL_TR ("Ouvrir tous les éditeurs du rack"), rack, juce::KeyPress ('e', cmd, 0));
            add ("rack.addPlugin", BAL_TR ("Ajouter un plugin au rack"), rack, juce::KeyPress ('p', cmd | shift, 0));
            add ("player.go", BAL_TR ("GO (cue en standby)"), player, juce::KeyPress (juce::KeyPress::spaceKey));
            add ("player.pause", BAL_TR ("PAUSE / reprise (lecteur)"), player, juce::KeyPress (juce::KeyPress::F8Key));
            add ("app.panic", BAL_TR ("PANIC : couper tout, vider réverbs et delays"), player, juce::KeyPress (juce::KeyPress::escapeKey, cmd | juce::ModifierKeys::shiftModifier, 0));
            add ("player.stopAll", BAL_TR ("STOP TOUT (lecteur)"), player, juce::KeyPress (juce::KeyPress::escapeKey, shift, 0));
            load();
        }

        void load()
        {
            for (auto& a : actions)
            {
                const auto s = AppSettings::get().getValue ("key." + a.id, "<default>");
                keys[a.id] = s == "<default>" ? a.defaultKey : (s.isEmpty() ? juce::KeyPress() : juce::KeyPress::createFromDescription (s));
            }
        }

        void save()
        {
            for (auto& a : actions) AppSettings::get().setValue ("key." + a.id, getKey (a.id).isValid() ? getKey (a.id).getTextDescription() : juce::String());
            AppSettings::get().saveIfNeeded();
        }

        std::vector<Action> actions;
        std::map<juce::String, juce::KeyPress> keys;
    };

    /** Petite fenêtre qui capture la prochaine touche pressée. */
    class KeyCaptureComponent : public juce::Component
    {
    public:
        explicit KeyCaptureComponent (std::function<void (juce::KeyPress)> done) : onDone (std::move (done))
        {
            setWantsKeyboardFocus (true);
            setSize (420, 140);
        }
        void paint (juce::Graphics& g) override
        {
            g.fillAll (juce::Colour (0xff1a2029));
            g.setColour (juce::Colour (0xfff2b53a));
            g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (6.0f), 8.0f, 2.0f);
            g.setColour (juce::Colours::white);
            g.setFont (juce::FontOptions (20.0f, juce::Font::bold));
            g.drawText (BAL_TR ("Appuyez sur la touche à assigner…"), getLocalBounds().withTrimmedBottom (40), juce::Justification::centred);
            g.setFont (juce::FontOptions (13.0f));
            g.setColour (juce::Colour (0xff8e98a7));
            g.drawText (BAL_TR ("Retour arrière : aucune touche  ·  clic : annuler"), getLocalBounds().withTrimmedTop (70), juce::Justification::centred);
        }
        bool keyPressed (const juce::KeyPress& k) override
        {
            if (k.getKeyCode() == juce::KeyPress::backspaceKey) finish (juce::KeyPress());
            else finish (k);
            return true;
        }
        void mouseDown (const juce::MouseEvent&) override { closeWindow(); }
        void visibilityChanged() override { if (isShowing()) grabKeyboardFocus(); }
        void parentHierarchyChanged() override { juce::MessageManager::callAsync ([sp = juce::Component::SafePointer<KeyCaptureComponent> (this)] { if (sp) sp->grabKeyboardFocus(); }); }

        static void launch (std::function<void (juce::KeyPress)> done)
        {
            juce::DialogWindow::LaunchOptions o;
            o.content.setOwned (new KeyCaptureComponent (std::move (done)));
            o.dialogTitle = BAL_TR ("Raccourci clavier");
            o.dialogBackgroundColour = juce::Colour (0xff1a2029);
            o.useNativeTitleBar = true;
            o.resizable = false;
            o.launchAsync();
        }

    private:
        void finish (juce::KeyPress k)
        {
            auto cb = onDone;
            closeWindow();
            if (cb) cb (k);
        }
        void closeWindow()
        {
            if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
                juce::MessageManager::callAsync ([sp = juce::Component::SafePointer<juce::DialogWindow> (dw)] { if (sp) delete sp.getComponent(); });
        }
        std::function<void (juce::KeyPress)> onDone;
    };
}
