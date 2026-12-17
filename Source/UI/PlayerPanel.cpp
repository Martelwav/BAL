#include "PlayerPanel.h"
#include "Shortcuts.h"
#include "LiveLock.h"
#include "../BalBranding.h"

namespace bal::ui
{
    namespace
    {
        const juce::uint32 palette[] = { 0xfff2b53a, 0xff2fbf6c, 0xff5aa9e6, 0xffb36bff, 0xffe2433f, 0xff3cc8b4, 0xfff08a3a, 0xff8e98a7 };
        const char* audioWildcard = "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg;*.m4a;*.caf;*.wma";

        bool isAudioFile (const juce::File& f) { return f.hasFileExtension ("wav;aif;aiff;flac;mp3;ogg;m4a;caf;wma;bwf"); }

        juce::String describeOutputs (Session& s, const AudioCue& c)
        {
            juce::StringArray parts;
            for (auto o : c.outputs) parts.add (juce::String (o + 1));
            auto* e = s.findEngine (c.engineId);
            return (s.getEngines().size() > 1 && e ? e->name + " " : juce::String()) + "Out " + parts.joinIntoString ("+");
        }

        void panelBg (juce::Graphics& g, juce::Rectangle<int> r)
        {
            g.setColour (col::panel);
            g.fillRoundedRectangle (r.toFloat(), 8.0f);
            g.setColour (col::line);
            g.drawRoundedRectangle (r.toFloat().reduced (0.5f), 8.0f, 1.0f);
        }
    }

    //==========================================================================
    /** Forme d'onde avec points d'entrée (E) et de sortie (S) déplaçables. */
    class PlayerPanel::Waveform : public juce::Component, public juce::SettableTooltipClient, private juce::ChangeListener
    {
    public:
        Waveform (PlayerPanel& o) : owner (o), thumb (512, o.session.player->getFormats(), cache)
        {
            thumb.addChangeListener (this);
            setTooltip (BAL_TR ("Glissez les repères E (entrée) et S (sortie). Clic : place le repère le plus proche. Double-clic : tout le fichier. Ctrl + molette ou + / − : zoom ; molette : défiler."));
            zoomInBtn.onClick = [this] { zoomAround (viewStart + viewLength() * 0.5, 0.5); };
            zoomOutBtn.onClick = [this] { zoomAround (viewStart + viewLength() * 0.5, 2.0); };
            zoomFitBtn.onClick = [this] { zoom = 1.0; viewStart = 0.0; repaint(); };
            zoomInBtn.setTooltip (BAL_TR ("Zoom avant (Ctrl + molette)"));
            zoomOutBtn.setTooltip (BAL_TR ("Zoom arrière (Ctrl + molette)"));
            zoomFitBtn.setTooltip (BAL_TR ("Afficher tout le fichier"));
            for (auto* b : { &zoomInBtn, &zoomOutBtn, &zoomFitBtn }) addAndMakeVisible (b);
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (4, 0).removeFromTop (30).withTrimmedTop (2);
            zoomFitBtn.setBounds (r.removeFromRight (52)); r.removeFromRight (3);
            zoomOutBtn.setBounds (r.removeFromRight (34)); r.removeFromRight (3);
            zoomInBtn.setBounds (r.removeFromRight (34));
        }

        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
        {
            const double len = thumb.getTotalLength();
            if (len <= 0.0) return;
            if (e.mods.isCommandDown() || e.mods.isCtrlDown())
            {
                const float dy = w.deltaY != 0.0f ? w.deltaY : w.deltaX;
                if (dy != 0.0f) zoomAround (xToTime ((float) e.x), dy > 0 ? 0.8 : 1.25);
                return;
            }
            if (zoom <= 1.0) { Component::mouseWheelMove (e, w); return; }
            const float d = w.deltaX != 0.0f ? -w.deltaX : -w.deltaY;
            viewStart = juce::jlimit (0.0, juce::jmax (0.0, len - viewLength()), viewStart + d * viewLength() * 0.5);
            repaint();
        }

        void zoomAround (double t, double factor)
        {
            const double len = thumb.getTotalLength();
            if (len <= 0.0) return;
            const double oldLen = viewLength();
            zoom = juce::jlimit (1.0, juce::jmax (1.0, len / 0.02), zoom / factor);   // jusqu'à ~20 ms à l'écran
            const double newLen = viewLength();
            const double rel = oldLen > 0 ? (t - viewStart) / oldLen : 0.5;
            viewStart = juce::jlimit (0.0, juce::jmax (0.0, len - newLen), t - rel * newLen);
            repaint();
        }
        ~Waveform() override { thumb.removeChangeListener (this); }

        std::function<void()> onChanged;

        void setCue (std::shared_ptr<AudioCue> c)
        {
            cue = c;
            if (c == nullptr) { thumb.clear(); file = juce::File(); repaint(); return; }
            if (c->file != file)
            {
                file = c->file;
                thumb.setSource (new juce::FileInputSource (file));
                zoom = 1.0; viewStart = 0.0;
            }
            repaint();
        }

        void paint (juce::Graphics& g) override
        {
            auto r = getLocalBounds().toFloat();
            g.setColour (col::field);
            g.fillRoundedRectangle (r, 6.0f);
            g.setColour (col::line);
            g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, 1.0f);
            auto area = r.reduced (2.0f, 14.0f);
            const double len = thumb.getTotalLength();
            if (cue == nullptr || len <= 0.0)
            {
                g.setColour (col::faint);
                g.setFont (uiFont (13.0f));
                g.drawText (cue == nullptr ? juce::String (BAL_TR ("Forme d'onde")) : BAL_TR ("Analyse du fichier…"), r, juce::Justification::centred);
                return;
            }
            if (viewStart + viewLength() > len) viewStart = juce::jmax (0.0, len - viewLength());
            g.setColour (cue->colour.withAlpha (0.85f));
            thumb.drawChannels (g, area.toNearestInt(), viewStart, viewStart + viewLength(), 1.0f);

            const float xin = juce::jlimit (area.getX(), area.getRight(), timeToX (cue->inPoint));
            const float xout = juce::jlimit (area.getX(), area.getRight(), timeToX (cue->outPoint > 0 ? juce::jmin (cue->outPoint, len) : len));
            g.setColour (col::bg.withAlpha (0.72f));
            g.fillRect (juce::Rectangle<float> (area.getX(), r.getY(), xin - area.getX(), r.getHeight()));
            g.fillRect (juce::Rectangle<float> (xout, r.getY(), area.getRight() - xout, r.getHeight()));

            auto marker = [&] (float x, juce::Colour c, const char* label)
            {
                g.setColour (c);
                g.fillRect (x - 1.0f, r.getY() + 2.0f, 2.0f, r.getHeight() - 4.0f);
                auto flag = juce::Rectangle<float> (x - 9.0f, r.getY() + 1.0f, 18.0f, 14.0f);
                g.fillRoundedRectangle (flag, 3.0f);
                g.setColour (col::amberInk);
                g.setFont (uiFont (11.0f, true));
                g.drawText (label, flag, juce::Justification::centred);
            };
            const auto visible = [&] (double t) { return t >= viewStart - 1.0e-6 && t <= viewStart + viewLength() + 1.0e-6; };
            if (visible (cue->inPoint)) marker (xin, col::accent, "E");
            if (visible (cue->outPoint > 0 ? juce::jmin (cue->outPoint, len) : len)) marker (xout, col::red, "S");

            auto& pl = *owner.session.player;
            if (pl.isPlaying (cue->id))
            {
                const double dur = juce::jmax (0.001, cue->playDuration());
                const double pos = cue->inPoint + std::fmod (pl.getPositionSeconds (cue->id), dur);
                g.setColour (col::text);
                g.fillRect (timeToX (pos) - 0.75f, r.getY(), 1.5f, r.getHeight());
            }
            g.setColour (col::dim);
            g.setFont (uiFont (11.0f));
            g.drawText (formatTime (viewStart), r.reduced (6, 1), juce::Justification::bottomLeft);
            g.drawText (formatTime (viewStart + viewLength()), r.reduced (6, 1), juce::Justification::bottomRight);
            if (zoom > 1.001)
            {
                g.setColour (col::accent);
                g.drawText (juce::String::fromUTF8 ("zoom ×") + juce::String (zoom, zoom < 10 ? 1 : 0), r.reduced (6, 1), juce::Justification::centredBottom);
                // barre de position dans le fichier
                const float bw = (float) getWidth() - 4.0f;
                g.fillRect (2.0f + (float) (viewStart / len) * bw, r.getBottom() - 3.0f, juce::jmax (4.0f, (float) (viewLength() / len) * bw), 2.0f);
            }
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (cue == nullptr || thumb.getTotalLength() <= 0.0) return;
            const float xin = timeToX (cue->inPoint), xout = timeToX (cue->outPoint > 0 ? cue->outPoint : thumb.getTotalLength());
            dragging = std::abs (e.x - xin) <= std::abs (e.x - xout) ? 1 : 2;
            if (e.mods.isShiftDown()) dragging = 2;
            mouseDrag (e);
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (cue == nullptr || dragging == 0) return;
            const double len = thumb.getTotalLength();
            const double t = juce::jlimit (0.0, len, xToTime ((float) e.x));
            const double out = cue->outPoint > 0 ? cue->outPoint : len;
            if (dragging == 1) cue->inPoint = juce::jlimit (0.0, juce::jmax (0.0, out - 0.05), t);
            else cue->outPoint = juce::jlimit (cue->inPoint + 0.05, len, t) >= len - 0.001 ? 0.0 : juce::jlimit (cue->inPoint + 0.05, len, t);
            repaint();
            if (onChanged) onChanged();
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (cue != nullptr && dragging == 1) owner.session.player->reload (*cue); // la tête en RAM suit le point d'entrée
            if (cue != nullptr && dragging != 0) owner.session.markDirty();
            dragging = 0;
        }

        void mouseDoubleClick (const juce::MouseEvent&) override { resetPoints(); }

        void resetPoints()
        {
            if (cue == nullptr) return;
            const bool hadIn = cue->inPoint > 0.0;
            cue->inPoint = 0.0; cue->outPoint = 0.0;
            if (hadIn) owner.session.player->reload (*cue);
            owner.session.markDirty();
            repaint();
            if (onChanged) onChanged();
        }

    private:
        void changeListenerCallback (juce::ChangeBroadcaster*) override { repaint(); }
        double viewLength() const { return juce::jmax (0.001, thumb.getTotalLength()) / juce::jmax (1.0, zoom); }
        float timeToX (double t) const
        {
            return 2.0f + (float) ((t - viewStart) / viewLength()) * ((float) getWidth() - 4.0f);
        }
        double xToTime (float x) const { return viewStart + (x - 2.0f) / juce::jmax (1.0f, (float) getWidth() - 4.0f) * viewLength(); }
        double zoom = 1.0, viewStart = 0.0;
        juce::TextButton zoomInBtn { "+" }, zoomOutBtn { "-" }, zoomFitBtn { BAL_TR ("Tout") };

        PlayerPanel& owner;
        juce::AudioThumbnailCache cache { 8 };
        juce::AudioThumbnail thumb;
        juce::File file;
        std::shared_ptr<AudioCue> cue;
        int dragging = 0;
    };

    //==========================================================================
    class PlayerPanel::CueList : public juce::Component, private juce::ListBoxModel
    {
    public:
        explicit CueList (PlayerPanel& o) : owner (o)
        {
            list.setModel (this);
            list.setRowHeight (40);
            list.setColour (juce::ListBox::backgroundColourId, col::row);
            addAndMakeVisible (list);
        }
        void resized() override { list.setBounds (getLocalBounds().reduced (1)); }
        void update() { list.updateContent(); list.repaint(); }
        int getSelected() const { return list.getSelectedRow(); }
        void selectRow (int r) { list.selectRow (r); }
        void paint (juce::Graphics& g) override
        {
            g.setColour (col::row);
            g.fillRoundedRectangle (getLocalBounds().toFloat(), 6.0f);
            if (owner.session.player->cues.empty())
            {
                g.setColour (col::faint);
                g.setFont (uiFont (15.0f));
                g.drawFittedText (BAL_TR ("Glissez vos fichiers audio ici\nou cliquez sur « Ajouter des sons »"), getLocalBounds(), juce::Justification::centred, 2);
            }
        }

    private:
        AudioPlayer& player() { return *owner.session.player; }
        int getNumRows() override { return (int) player().cues.size(); }

        void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected) override
        {
            if (row >= (int) player().cues.size()) return;
            auto& c = *player().cues[(size_t) row];
            const bool standby = row == player().standby;
            const bool playing = player().isPlaying (c.id);
            g.setColour (selected ? col::keyHi : (row % 2 ? col::row : col::row.brighter (0.03f)));
            g.fillRect (0, 0, w, h);
            if (selected)   // cue en cours d'édition dans l'inspecteur
            {
                g.setColour (col::neonCyan.withAlpha (0.12f));
                g.fillRect (0, 0, w, h);
                g.setColour (col::neonCyan);
                g.fillRect (w - 4, 0, 4, h);
            }

            if (playing && c.media)
            {
                const double pos = player().getPositionSeconds (c.id), dur = juce::jmax (0.001, c.playDuration());
                g.setColour (col::green.withAlpha (0.22f));
                g.fillRect (0.0f, 0.0f, (float) w * (float) juce::jlimit (0.0, 1.0, std::fmod (pos, dur) / dur), (float) h);
            }
            g.setColour (c.colour);
            g.fillRect (0, 0, 4, h);
            if (standby)
            {
                g.setColour (col::accent);
                g.drawRect (0, 0, w, h, 2);
                drawIcon (g, Icon::play, { 10.0f, h / 2.0f - 8.0f, 16.0f, 16.0f }, col::accent);
            }
            else if (playing) drawIcon (g, Icon::play, { 10.0f, h / 2.0f - 8.0f, 16.0f, 16.0f }, col::green);

            g.setColour (col::dim);
            g.setFont (titleFont (16.0f));
            g.drawText (juce::String (row + 1), 30, 0, 30, h, juce::Justification::centredLeft);
            g.setColour (c.media ? col::text : (c.loadError.isNotEmpty() ? col::red : col::dim));
            g.setFont (uiFont (17.0f, playing || standby));
            const auto shownName = c.name + (c.media == nullptr ? (c.loadError.isNotEmpty() ? BAL_TR ("  (introuvable)") : BAL_TR ("  (chargement…)")) : juce::String());
            g.drawText (shownName, 60, 0, w - 400, h, juce::Justification::centredLeft);
            if (c.notes.isNotEmpty())   // note du cue, à la suite du nom
            {
                const int nameW = juce::roundToInt (textWidth (g.getCurrentFont(), shownName)) + 18;
                if (nameW < w - 420)
                {
                    g.setColour (col::yellow.withAlpha (0.85f));
                    g.setFont (uiFont (14.0f));
                    g.drawText (juce::String (juce::CharPointer_UTF8 ("\xe2\x9c\x8e ")) + c.notes.replaceCharacters ("\r\n", "  "),
                                60 + nameW, 0, w - 400 - nameW, h, juce::Justification::centredLeft, true);
                }
            }

            // badges
            float bx = (float) w - 340.0f;
            auto badge = [&] (Icon icon, const juce::String& tip)
            {
                juce::ignoreUnused (tip);
                drawIcon (g, icon, { bx, h / 2.0f - 7.0f, 14.0f, 14.0f }, col::dim);
                bx += 20.0f;
            };
            if (c.follow == AudioCue::Follow::autoContinue) badge (Icon::cont, "auto-continue");
            if (c.follow == AudioCue::Follow::autoFollow) badge (Icon::follow, "auto-follow");
            if (c.loop) badge (Icon::loop, BAL_TR ("boucle"));
            g.setFont (uiFont (13.0f));
            g.setColour (col::dim);
            if (c.snapshotId != 0) g.drawText ("SNAP", (int) bx, 0, 40, h, juce::Justification::centredLeft);
            g.drawText (describeOutputs (owner.session, c), w - 260, 0, 110, h, juce::Justification::centred);
            if (c.media)
            {
                const double dur = c.playDuration();
                g.setColour (playing ? col::text : col::dim);
                g.setFont (titleFont (17.0f));
                const auto t = playing ? "-" + formatTime (dur - std::fmod (player().getPositionSeconds (c.id), juce::jmax (0.001, dur))) : formatTime (dur);
                g.drawText (t, w - 140, 0, 80, h, juce::Justification::centredRight);
            }
            const float lvl = playing ? player().getLevel (c.id) : 0.0f;
            const float frac = juce::jlimit (0.0f, 1.0f, (gainToDb (lvl) + 60.0f) / 60.0f);
            g.setColour (col::field);
            g.fillRoundedRectangle ((float) w - 50.0f, (float) h / 2.0f - 4.0f, 40.0f, 8.0f, 2.0f);
            g.setColour (gainToDb (lvl) > -1.0f ? col::red : col::green);
            g.fillRoundedRectangle ((float) w - 50.0f, (float) h / 2.0f - 4.0f, 40.0f * frac, 8.0f, 2.0f);
            g.setColour (col::line);
            g.drawHorizontalLine (h - 1, 0.0f, (float) w);
        }

        void selectedRowsChanged (int row) override
        {
            if (juce::isPositiveAndBelow (row, (int) player().cues.size())) owner.select (player().cues[(size_t) row]);
        }

        // double-clic (ou Entrée) : mettre en standby — la sélection, elle, ne sert qu'à l'édition
        void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override
        {
            if (juce::isPositiveAndBelow (row, (int) player().cues.size())) { player().setStandby (row); update(); }
        }

        void returnKeyPressed (int row) override
        {
            if (juce::isPositiveAndBelow (row, (int) player().cues.size())) { player().setStandby (row); update(); }
        }

        void deleteKeyPressed (int row) override
        {
            if (blockedByLiveLock (&list) || ! juce::isPositiveAndBelow (row, (int) player().cues.size())) return;
            player().removeCue (player().cues[(size_t) row]->id);
        }

        void listBoxItemClicked (int row, const juce::MouseEvent& e) override
        {
            // un clic (même sur la ligne déjà sélectionnée) ouvre toujours le cue dans l'inspecteur
            if (! e.mods.isPopupMenu() && juce::isPositiveAndBelow (row, (int) player().cues.size())) { owner.select (player().cues[(size_t) row]); return; }
            if (! e.mods.isPopupMenu() || ! juce::isPositiveAndBelow (row, (int) player().cues.size())) return;
            auto cue = player().cues[(size_t) row];
            juce::PopupMenu m;
            m.addSectionHeader (cue->name);
            m.addItem (1, BAL_TR ("Lancer"));
            m.addItem (2, BAL_TR ("Stop (avec fondu)"), player().isPlaying (cue->id));
            m.addItem (3, BAL_TR ("Mettre en standby (prochain GO)"));
            m.addItem (4, BAL_TR ("Recharger le fichier"));
            m.addSeparator();
            m.addItem (5, BAL_TR ("MIDI / OSC Learn : lancer ce cue"));
            m.addItem (6, BAL_TR ("Supprimer"));
            branding::addToMenu (m);
            m.showMenuAsync ({}, [this, cue, row] (int r)
            {
                if ((r == 4 || r == 5 || r == 6) && blockedByLiveLock (&list)) return;
                if (r == 1) player().playCue (cue->id);
                else if (r == 2) player().stopCue (cue->id);
                else if (r == 3) { player().setStandby (row); update(); }
                else if (r == 4) player().reload (*cue);
                else if (r == 5) { ControlTarget t; t.type = ControlTarget::Type::cuePlay; t.index = row; owner.session.control->startLearn (t); LearnHighlight::show (this, owner.session); }
                else if (r == 6) player().removeCue (cue->id);
            });
        }

        PlayerPanel& owner;
        juce::ListBox list;
    };

    //==========================================================================
    //==========================================================================
    /** EQ 3 bandes + passe-haut et compresseur d'un cue (comme dans Point Vidéo). */
    class CueFxComponent : public juce::Component
    {
    public:
        CueFxComponent (Session& s, std::shared_ptr<AudioCue> c) : session (s), cue (std::move (c))
        {
            auto knob = [this] (juce::Slider& k, juce::Label& l, const juce::String& name, double lo, double hi, double v, double mid,
                                const juce::String& suffix, std::function<void (float)> set)
            {
                k.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
                k.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 70, 16);
                k.setRange (lo, hi, 0.1);
                if (mid > lo && mid < hi) k.setSkewFactorFromMidPoint (mid);   // milieu hors bornes = facteur infini (NaN, gel puis plantage)
                k.setValue (v, juce::dontSendNotification);
                k.setTextValueSuffix (suffix);
                k.onValueChange = [this, &k, set] { set ((float) k.getValue()); session.markDirty(); };
                k.getProperties().set ("neon", true);
                addAndMakeVisible (k);
                styleCaption (l, name, juce::Justification::centred);
                addAndMakeVisible (l);
            };
            auto& f = cue->fx;
            knob (hpf, lHpf, BAL_TR ("PASSE-HAUT"), 20, 400, f.hpfHz, 80, " Hz", [this] (float x) { cue->fx.hpfHz = x; });
            knob (low, lLow, BAL_TR ("GRAVES"), -15, 15, f.lowDb, 0, " dB", [this] (float x) { cue->fx.lowDb = x; });
            knob (midF, lMidF, BAL_TR ("MÉDIUM FRÉQ."), 200, 8000, f.midHz, 1200, " Hz", [this] (float x) { cue->fx.midHz = x; });
            knob (mid, lMid, BAL_TR ("MÉDIUM"), -15, 15, f.midDb, 0, " dB", [this] (float x) { cue->fx.midDb = x; });
            knob (high, lHigh, BAL_TR ("AIGUS"), -15, 15, f.highDb, 0, " dB", [this] (float x) { cue->fx.highDb = x; });
            knob (thr, lThr, BAL_TR ("SEUIL"), -50, 0, f.threshDb, 0, " dB", [this] (float x) { cue->fx.threshDb = x; });
            knob (ratio, lRatio, "RATIO", 1, 20, f.ratio, 4, ":1", [this] (float x) { cue->fx.ratio = x; });
            knob (att, lAtt, BAL_TR ("ATTAQUE"), 0.1, 100, f.attackMs, 10, " ms", [this] (float x) { cue->fx.attackMs = x; });
            knob (rel, lRel, BAL_TR ("RELÂCHE"), 10, 1000, f.releaseMs, 150, " ms", [this] (float x) { cue->fx.releaseMs = x; });
            knob (mk, lMk, "GAIN", 0, 24, f.makeupDb, 0, " dB", [this] (float x) { cue->fx.makeupDb = x; });
            for (auto* k : { &low, &mid, &high }) k->setDoubleClickReturnValue (true, 0.0);
            eqOn.setButtonText ("EQ"); compOn.setButtonText (BAL_TR ("COMPRESSEUR"));
            styleToggle (eqOn, col::green); styleToggle (compOn, col::green);
            eqOn.setToggleState (f.eqOn, juce::dontSendNotification);
            compOn.setToggleState (f.compOn, juce::dontSendNotification);
            eqOn.onClick = [this] { cue->fx.eqOn = eqOn.getToggleState(); session.markDirty(); };
            compOn.onClick = [this] { cue->fx.compOn = compOn.getToggleState(); session.markDirty(); };
            addAndMakeVisible (eqOn); addAndMakeVisible (compOn);
            setSize (5 * 92 + 24, 2 * 130 + 24);
        }
        void paint (juce::Graphics& g) override
        {
            g.fillAll (col::panel);
            drawRackUnit (g, getLocalBounds().toFloat().reduced (2.0f), true, false);
        }
        void resized() override
        {
            auto r = getLocalBounds().reduced (12);
            auto place = [] (juce::Rectangle<int> row, std::initializer_list<std::pair<juce::Slider*, juce::Label*>> ks)
            {
                const int w = row.getWidth() / 5;
                for (auto [k, l] : ks) { auto a = row.removeFromLeft (w); l->setBounds (a.removeFromTop (14)); k->setBounds (a.reduced (4, 0)); }
            };
            auto row1 = r.removeFromTop (r.getHeight() / 2);
            eqOn.setBounds (row1.removeFromTop (24).withWidth (90));
            place (row1, { { &hpf, &lHpf }, { &low, &lLow }, { &midF, &lMidF }, { &mid, &lMid }, { &high, &lHigh } });
            compOn.setBounds (r.removeFromTop (24).withWidth (140));
            place (r, { { &thr, &lThr }, { &ratio, &lRatio }, { &att, &lAtt }, { &rel, &lRel }, { &mk, &lMk } });
        }
    private:
        Session& session;
        std::shared_ptr<AudioCue> cue;
        juce::Slider hpf, low, midF, mid, high, thr, ratio, att, rel, mk;
        juce::Label lHpf, lLow, lMidF, lMid, lHigh, lThr, lRatio, lAtt, lRel, lMk;
        juce::TextButton eqOn, compOn;
    };

    class PlayerPanel::Inspector : public juce::Component
    {
    public:
        explicit Inspector (PlayerPanel& o) : owner (o), wave (o)
        {
            styleCaption (lName, BAL_TR ("NOM")); styleCaption (lEngine, BAL_TR ("MOTEUR AUDIO")); styleCaption (lOut, BAL_TR ("SORTIE"));
            styleCaption (lGain, "VOLUME"); styleCaption (lFadeIn, BAL_TR ("FONDU D'ENTRÉE")); styleCaption (lFadeOut, BAL_TR ("FONDU DE SORTIE"));
            styleCaption (lFollow, BAL_TR ("ENCHAÎNEMENT")); styleCaption (lSnap, BAL_TR ("SNAPSHOT AU GO")); styleCaption (lWave, BAL_TR ("FORME D'ONDE · POINTS D'ENTRÉE / SORTIE"));
            styleCaption (lNote, BAL_TR ("NOTE (affichée en gros au standby / GO)"));
            for (auto* l : { &lName, &lEngine, &lOut, &lGain, &lFadeIn, &lFadeOut, &lFollow, &lSnap, &lWave, &lNote }) addAndMakeVisible (l);
            note.setTextToShowWhenEmpty (BAL_TR ("ex. Attendre le top régie"), col::dim);
            note.onTextChange = [this] { if (cue) { cue->notes = note.getText(); changed(); } };
            addAndMakeVisible (note);
            title.setFont (titleFont (18.0f));
            addAndMakeVisible (title);
            times.setFont (uiFont (13.0f));
            times.setColour (juce::Label::textColourId, col::text);
            times.setJustificationType (juce::Justification::centredRight);
            addAndMakeVisible (times);
            addAndMakeVisible (wave);
            wave.onChanged = [this] { updateTimes(); owner.list->update(); owner.repaintPads(); };

            name.onTextChange = [this] { if (cue) { cue->name = name.getText(); changed(); } };
            fileBtn.onClick = [this] { chooseFile(); };
            engine.onChange = [this] { if (! cue) return; auto e = owner.session.getEngines(); const int i = engine.getSelectedItemIndex();
                                       if (juce::isPositiveAndBelow (i, (int) e.size())) { cue->engineId = e[(size_t) i]->getId(); fillOutputs(); changed(); } };
            outputs.onChange = [this]
            {
                if (! cue) return;
                const int id = outputs.getSelectedId();
                if (id >= 2000) cue->outputs = { id - 2000 };
                else if (id >= 1000) cue->outputs = { (id - 1000) * 2, (id - 1000) * 2 + 1 };
                changed();
            };
            for (auto* s : { &gain, &fadeIn, &fadeOut })
            {
                s->setSliderStyle (juce::Slider::LinearHorizontal);
                s->setTextBoxStyle (juce::Slider::TextBoxRight, false, 62, 20);
                addAndMakeVisible (*s);
            }
            gain.setRange (-60.0, 12.0, 0.1); gain.setSkewFactorFromMidPoint (-12.0); gain.setTextValueSuffix (" dB"); gain.setDoubleClickReturnValue (true, 0.0);
            gain.onValueChange = [this] { if (cue) { cue->gainDb.store ((float) gain.getValue()); changed(); } };
            fadeIn.setRange (0.0, 20.0, 0.05); fadeIn.setSkewFactorFromMidPoint (2.0); fadeIn.setTextValueSuffix (" s");
            fadeOut.setRange (0.0, 20.0, 0.05); fadeOut.setSkewFactorFromMidPoint (2.0); fadeOut.setTextValueSuffix (" s");
            fadeIn.onValueChange = [this] { if (cue) { cue->fadeIn = fadeIn.getValue(); changed(); } };
            fadeOut.onValueChange = [this] { if (cue) { cue->fadeOut = fadeOut.getValue(); changed(); } };
            loop.onClick = [this] { if (cue) { cue->loop = loop.getToggleState(); changed(); } };
            styleToggle (loop, col::accent);
            follow.onChange = [this]
            {
                if (! cue) return;
                if (cue->padIndex >= 0) cue->padMode = (AudioCue::PadMode) follow.getSelectedItemIndex();
                else cue->follow = (AudioCue::Follow) follow.getSelectedItemIndex();
                changed();
            };
            snapshot.onChange = [this]
            {
                if (! cue) return;
                const int i = snapshot.getSelectedId() - 2;
                cue->snapshotId = juce::isPositiveAndBelow (i, (int) owner.session.snapshots.size()) ? owner.session.snapshots[(size_t) i].id : 0;
                changed();
            };
            colourBtn.onClick = [this]
            {
                if (! cue) return;
                int idx = 0;
                for (int i = 0; i < 8; ++i) if (cue->colour == juce::Colour (palette[i])) idx = i + 1;
                cue->colour = juce::Colour (palette[idx % 8]);
                colourBtn.setColour (juce::TextButton::buttonColourId, cue->colour.darker (0.4f));
                wave.repaint();
                changed();
            };
            playBtn.onClick = [this] { if (cue) owner.session.player->playCue (cue->id); };
            stopBtn.onClick = [this] { if (cue) owner.session.player->stopCue (cue->id); };
            resetBtn.onClick = [this] { wave.resetPoints(); };
            assignBtn.onClick = [this] { showAssignMenu(); };
            fxBtn.onClick = [this]
            {
                if (! cue) return;
                juce::CallOutBox::launchAsynchronously (std::make_unique<CueFxComponent> (owner.session, cue), fxBtn.getScreenBounds(), nullptr);
            };
            for (auto* b : { &assignBtn, &fxBtn }) addAndMakeVisible (b);
            resetBtn.setTooltip (BAL_TR ("Remet l'entrée au début et la sortie à la fin du fichier"));
            setButtonStyle (playBtn, "go");
            for (auto* c : std::initializer_list<juce::Component*> { &name, &fileBtn, &engine, &outputs, &loop, &follow, &snapshot, &colourBtn, &fileLabel, &playBtn, &stopBtn, &resetBtn })
                addAndMakeVisible (c);
            fileLabel.setColour (juce::Label::textColourId, col::dim);
            fileLabel.setFont (uiFont (12.0f));
            setCue (nullptr);
        }

        void setCue (std::shared_ptr<AudioCue> c)
        {
            cue = nullptr;
            wave.setCue (c);
            const bool en = c != nullptr;
            for (auto* comp : getChildren()) if (comp != &title && comp != &fileLabel) comp->setEnabled (en);
            if (! en)
            {
                title.setText (BAL_TR ("INSPECTEUR"), juce::dontSendNotification);
                name.setText ({}, false);
                note.setText ({}, false);
                fileLabel.setText (BAL_TR ("Sélectionnez un cue ou un pad (clic droit sur un pad > Réglages)"), juce::dontSendNotification);
                times.setText ({}, juce::dontSendNotification);
                repaint();
                return;
            }
            title.setText ((c->padIndex >= 0 ? "PAD " + juce::String (c->padIndex + 1) : juce::String ("CUE"))
                           + (c->hotkey.isNotEmpty() ? BAL_TR ("  [") + Shortcuts::describe (juce::KeyPress::createFromDescription (c->hotkey)) + "]" : juce::String()),
                           juce::dontSendNotification);
            name.setText (c->name, false);
            note.setText (c->notes, false);
            fileLabel.setText (c->file.getFullPathName() + (c->media ? BAL_TR ("   ·   ") + juce::String (c->media->numChannels) + BAL_TR (" can. · ")
                               + juce::String (c->media->sampleRate / 1000.0, 1) + " kHz" : juce::String()), juce::dontSendNotification);
            engine.clear (juce::dontSendNotification);
            int i = 0;
            for (auto* e : owner.session.getEngines()) { engine.addItem (e->name, ++i); if (e->getId() == c->engineId) engine.setSelectedId (i, juce::dontSendNotification); }
            gain.setValue (c->gainDb.load(), juce::dontSendNotification);
            fadeIn.setValue (c->fadeIn, juce::dontSendNotification);
            fadeOut.setValue (c->fadeOut, juce::dontSendNotification);
            loop.setToggleState (c->loop, juce::dontSendNotification);
            follow.clear (juce::dontSendNotification);
            if (c->padIndex >= 0)
            {
                lFollow.setText (BAL_TR ("MODE DU PAD"), juce::dontSendNotification);
                follow.addItemList ({ BAL_TR ("Bascule (appui = lecture / stop)"), BAL_TR ("One-shot (joue jusqu'au bout)"), BAL_TR ("Relance (repart du début)") }, 1);
                follow.setSelectedItemIndex ((int) c->padMode, juce::dontSendNotification);
            }
            else
            {
                lFollow.setText (BAL_TR ("ENCHAÎNEMENT"), juce::dontSendNotification);
                follow.addItemList ({ BAL_TR ("Aucun (attend GO)"), BAL_TR ("Auto-continue (part avec le suivant)"), BAL_TR ("Auto-follow (suivant à la fin)") }, 1);
                follow.setSelectedItemIndex ((int) c->follow, juce::dontSendNotification);
            }
            snapshot.clear (juce::dontSendNotification);
            snapshot.addItem (BAL_TR ("(aucun)"), 1);
            snapshot.setSelectedId (1, juce::dontSendNotification);
            for (size_t k = 0; k < owner.session.snapshots.size(); ++k)
            {
                snapshot.addItem (juce::String ((int) k + 1) + ". " + owner.session.snapshots[k].name, (int) k + 2);
                if (owner.session.snapshots[k].id == c->snapshotId) snapshot.setSelectedId ((int) k + 2, juce::dontSendNotification);
            }
            colourBtn.setColour (juce::TextButton::buttonColourId, c->colour.darker (0.4f));
            cue = c;
            fillOutputs();
            updateTimes();
            repaint();
        }

        std::shared_ptr<AudioCue> getCue() const { return cue; }
        bool isLiveAllowedAt (juce::Point<int> p) const { return screenHit (playBtn, p) || screenHit (stopBtn, p); }

        void refreshPlayhead() { if (cue && owner.session.player->isPlaying (cue->id)) wave.repaint(); }

        void updateTimes()
        {
            if (! cue || ! cue->media) { times.setText ({}, juce::dontSendNotification); return; }
            times.setText (BAL_TR ("Entrée ") + formatTime (cue->inPoint) + BAL_TR ("   ·   Sortie ")
                           + formatTime (cue->outPoint > 0 ? cue->outPoint : cue->media->durationSeconds())
                           + BAL_TR ("   ·   Durée jouée ") + formatTime (cue->playDuration()), juce::dontSendNotification);
        }

        void fillOutputs()
        {
            if (! cue) return;
            outputs.clear (juce::dontSendNotification);
            auto* e = owner.session.findEngine (cue->engineId);
            const auto names = e ? owner.session.getPlannedChannelNames (*e, true) : juce::StringArray();
            const int n = juce::jmax (2, names.size());
            for (int k = 0; k + 1 < n; k += 2) outputs.addItem ("Out " + juce::String (k + 1) + "-" + juce::String (k + 2) + BAL_TR ("  (stéréo)"), 1000 + k / 2);
            for (int k = 0; k < n; ++k) outputs.addItem ("Out " + juce::String (k + 1) + "  " + names[k], 2000 + k);
            if (cue->outputs.size() == 1) outputs.setSelectedId (2000 + cue->outputs[0], juce::dontSendNotification);
            else if (cue->outputs.size() >= 2 && cue->outputs[0] % 2 == 0) outputs.setSelectedId (1000 + cue->outputs[0] / 2, juce::dontSendNotification);
        }

        void paint (juce::Graphics& g) override { panelBg (g, getLocalBounds()); }

        void resized() override
        {
            auto r = getLocalBounds().reduced (12, 8);
            auto top = r.removeFromTop (24);
            title.setBounds (top.removeFromLeft (170));
            stopBtn.setBounds (top.removeFromRight (70));
            top.removeFromRight (6);
            playBtn.setBounds (top.removeFromRight (90));
            top.removeFromRight (6);
            resetBtn.setBounds (top.removeFromRight (130));
            top.removeFromRight (6);
            fxBtn.setBounds (top.removeFromRight (110));
            top.removeFromRight (6);
            assignBtn.setBounds (top.removeFromRight (110));
            r.removeFromTop (6);
            auto wl = r.removeFromTop (16);
            times.setBounds (wl.removeFromRight (380));
            lWave.setBounds (wl);
            wave.setBounds (r.removeFromTop (juce::jlimit (56, 140, r.getHeight() - 4 * 44 - 8)));
            r.removeFromTop (8);

            auto field = [&] (juce::Rectangle<int>& row, int w, juce::Label& l, juce::Component& c)
            {
                auto a = row.removeFromLeft (w);
                row.removeFromLeft (10);
                l.setBounds (a.removeFromTop (15));
                c.setBounds (a.withHeight (26));
            };
            auto row1 = r.removeFromTop (44);
            field (row1, 230, lName, name);
            fileBtn.setBounds (row1.removeFromLeft (100).withTrimmedTop (15).withHeight (26));
            row1.removeFromLeft (10);
            colourBtn.setBounds (row1.removeFromLeft (80).withTrimmedTop (15).withHeight (26));
            row1.removeFromLeft (10);
            loop.setBounds (row1.removeFromLeft (100).withTrimmedTop (15).withHeight (26));
            row1.removeFromLeft (10);
            fileLabel.setBounds (row1.withTrimmedTop (15).withHeight (26));

            auto row2 = r.removeFromTop (44);
            field (row2, 150, lEngine, engine);
            field (row2, 200, lOut, outputs);
            field (row2, 220, lGain, gain);

            auto row3 = r.removeFromTop (44);
            field (row3, 170, lFadeIn, fadeIn);
            field (row3, 170, lFadeOut, fadeOut);
            field (row3, 240, lFollow, follow);

            auto row4 = r.removeFromTop (44);
            field (row4, 240, lSnap, snapshot);
            lNote.setBounds (row4.removeFromTop (15));
            note.setBounds (row4.withHeight (26));
        }

    private:
        void showAssignMenu()
        {
            if (! cue) return;
            juce::PopupMenu m;
            const juce::KeyPress cur = cue->hotkey.isEmpty() ? juce::KeyPress() : juce::KeyPress::createFromDescription (cue->hotkey);
            m.addSectionHeader (BAL_TR ("Déclencher « ") + cue->name + BAL_TR (" » avec…"));
            m.addItem (1, BAL_TR ("Une touche du clavier…   (actuelle : ") + Shortcuts::describe (cur) + ")");
            m.addItem (2, BAL_TR ("Un contrôleur MIDI ou une commande OSC (learn)"));
            m.addSeparator();
            m.addItem (3, BAL_TR ("Effacer la touche clavier"), cur.isValid());
            m.addItem (4, BAL_TR ("Effacer les assignations MIDI / OSC"));
            juce::Component::SafePointer<Inspector> safe (this);
            auto c = cue;
            m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&assignBtn), [safe, c] (int r)
            {
                if (safe == nullptr || r == 0) return;
                auto& session = safe->owner.session;
                ControlTarget t;
                if (c->padIndex >= 0) { t.type = ControlTarget::Type::padTrigger; t.index = c->padIndex; }
                else
                {
                    t.type = ControlTarget::Type::cuePlay;
                    auto& cues = session.player->cues;
                    for (size_t i = 0; i < cues.size(); ++i) if (cues[i] == c) t.index = (int) i;
                }
                if (r == 1)
                    KeyCaptureComponent::launch ([safe, c] (juce::KeyPress k)
                    {
                        c->hotkey = k.isValid() ? k.getTextDescription() : juce::String();
                        if (k.isValid() && Shortcuts::get().find (k).isNotEmpty())
                            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "BAL",
                                BAL_TR ("Cette touche est aussi un raccourci de BAL (Réglages > Raccourcis) : le raccourci reste prioritaire."));
                        if (safe != nullptr) { safe->owner.session.markDirty(); safe->setCue (c); }
                    });
                else if (r == 2) { session.control->startLearn (t); LearnHighlight::show (safe.getComponent(), session); }
                else if (r == 3) { c->hotkey = {}; session.markDirty(); safe->setCue (c); }
                else if (r == 4) session.control->removeMappingsFor (t);
            });
        }

        void changed()
        {
            owner.session.markDirty();
            owner.list->update();
            owner.repaintPads();
            updateTimes();
        }

        void chooseFile()
        {
            if (! cue) return;
            chooser = std::make_unique<juce::FileChooser> (BAL_TR ("Fichier audio"), cue->file, audioWildcard);
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this, c = cue] (const juce::FileChooser& fc)
            {
                const auto f = fc.getResult();
                if (! f.existsAsFile()) return;
                c->file = f;
                c->inPoint = c->outPoint = 0.0;
                if (c->name.isEmpty()) c->name = f.getFileNameWithoutExtension();
                c->media.reset();
                owner.session.player->reload (*c);
                setCue (c);
                changed();
            });
        }

        PlayerPanel& owner;
        std::shared_ptr<AudioCue> cue;
        juce::Label title, times, lName, lEngine, lOut, lGain, lFadeIn, lFadeOut, lFollow, lSnap, lWave, lNote, fileLabel;
        Waveform wave;
        juce::TextEditor name, note;
        juce::TextButton fileBtn { BAL_TR ("Fichier…") }, colourBtn { BAL_TR ("Couleur") }, playBtn { BAL_TR ("Écouter") }, stopBtn { "Stop" },
                         resetBtn { BAL_TR ("Tout le fichier") }, loop { BAL_TR ("Boucle") };
        IconButton assignBtn { Icon::assign, BAL_TR ("Assigner"), BAL_TR ("Déclencher ce cue / pad avec une touche du clavier, un contrôleur MIDI ou une commande OSC") },
                   fxBtn { Icon::grid, BAL_TR ("EQ · Comp"), BAL_TR ("Égaliseur 3 bandes + passe-haut et compresseur de ce cue") };
        juce::ComboBox engine, outputs, follow, snapshot;
        juce::Slider gain, fadeIn, fadeOut;
        std::unique_ptr<juce::FileChooser> chooser;
    };

    //==========================================================================
    class PlayerPanel::Pad : public juce::Component, public juce::FileDragAndDropTarget
    {
    public:
        Pad (PlayerPanel& o, int i) : owner (o), index (i) {}

        void paintOverChildren (juce::Graphics& g) override
        {
            auto c = cue();
            if (c == nullptr || c->hotkey.isEmpty()) return;
            const auto t = Shortcuts::describe (juce::KeyPress::createFromDescription (c->hotkey));
            g.setFont (uiFont (11.5f, true));
            const float w = textWidth (g.getCurrentFont(), t) + 12.0f;
            juce::Rectangle<float> badge ((float) getWidth() - w - 10.0f, 10.0f, w, 18.0f);
            g.setColour (col::bg.withAlpha (0.85f));
            g.fillRoundedRectangle (badge, 4.0f);
            g.setColour (col::accent);
            g.drawRoundedRectangle (badge, 4.0f, 1.0f);
            g.drawText (t, badge, juce::Justification::centred);
        }

        std::shared_ptr<AudioCue> cue() const { return owner.session.player->pads[(size_t) index]; }

        void paint (juce::Graphics& g) override
        {
            auto r = getLocalBounds().toFloat().reduced (4);
            auto c = cue();
            auto& pl = *owner.session.player;
            const bool playing = c && pl.isPlaying (c->id);
            // touche de console
            const auto base = c ? (playing ? c->colour : col::panel2) : col::row;
            g.setGradientFill (juce::ColourGradient (base.brighter (0.08f), 0, r.getY(), base.darker (0.08f), 0, r.getBottom(), false));
            g.fillRoundedRectangle (r, 8.0f);
            if (c && ! playing)
            {
                g.setColour (c->colour);
                g.fillRoundedRectangle (r.withHeight (5.0f).reduced (8.0f, 0).translated (0, 6.0f), 2.5f);
            }
            if (playing && c->media)
            {
                const double dur = juce::jmax (0.001, c->playDuration()), pos = std::fmod (pl.getPositionSeconds (c->id), dur);
                g.setColour (juce::Colours::black.withAlpha (0.35f));
                g.fillRoundedRectangle (r.withTop (r.getBottom() - 6).withWidth (r.getWidth() * (float) (pos / dur)), 3.0f);
            }
            g.setColour (selected ? col::accent : (c ? col::line.brighter (0.2f) : col::line));
            g.drawRoundedRectangle (r, 8.0f, selected ? 2.0f : 1.0f);
            ControlTarget t; t.type = ControlTarget::Type::padTrigger; t.index = index;
            if (isTargetMapped (owner.session, t)) { g.setColour (col::learn); g.fillEllipse (r.getRight() - 14, r.getY() + 16, 6, 6); }

            const auto ink = playing ? (c->colour.getPerceivedBrightness() > 0.55f ? col::amberInk : juce::Colours::white) : col::text;
            g.setColour (playing ? ink : col::dim);
            const float fs = juce::jlimit (10.0f, 15.0f, juce::jmin (r.getWidth(), r.getHeight()) * 0.13f);
            g.setFont (titleFont (fs));
            g.drawText (juce::String (index + 1), juce::jmin (r.getWidth(), r.getHeight()) < 80.0f ? r.reduced (6, 5) : r.reduced (10, 12), juce::Justification::topLeft);
            g.setColour (c ? ink : col::faint);
            g.setFont (uiFont (fs, true));
            const bool compact = juce::jmin (r.getWidth(), r.getHeight()) < 80.0f;   // grilles denses : nom seul
            g.drawFittedText (c ? c->name : BAL_TR ("vide"), (compact ? r.reduced (4, 16) : r.reduced (10, 22)).toNearestInt(), juce::Justification::centred, compact ? 2 : 3, 0.7f);
            if (c && ! compact)
            {
                const juce::String modes[] = { BAL_TR ("BASCULE"), "ONE-SHOT", BAL_TR ("RELANCE") };
                g.setFont (uiFont (11.0f, true));
                g.setColour (playing ? ink : col::dim);
                g.drawText (modes[(int) c->padMode], r.reduced (10, 8), juce::Justification::bottomLeft);
                if (c->loop) drawIcon (g, Icon::loop, { r.getCentreX() - 6.0f, r.getBottom() - 21.0f, 12.0f, 12.0f }, playing ? ink : col::dim);
                if (c->media) g.drawText (formatTime (c->playDuration()), r.reduced (10, 8), juce::Justification::bottomRight);
            }
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu()) { if (! blockedByLiveLock (this)) menu(); return; }
            if (cue() == nullptr) { owner.select (nullptr); if (! blockedByLiveLock (this)) assignFile(); return; }
            owner.session.player->triggerPad (index, true);
            owner.select (cue());
        }

        bool isInterestedInFileDrag (const juce::StringArray& f) override { return ! liveLocked.load() && f.size() > 0 && isAudioFile (juce::File (f[0])); }
        void filesDropped (const juce::StringArray& f, int, int) override
        {
            owner.select (owner.session.player->assignPad (index, juce::File (f[0])));
        }

        bool selected = false;

    private:
        void assignFile()
        {
            chooser = std::make_unique<juce::FileChooser> (BAL_TR ("Fichier pour le pad ") + juce::String (index + 1), juce::File(), audioWildcard);
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& fc)
            {
                if (fc.getResult().existsAsFile()) owner.select (owner.session.player->assignPad (index, fc.getResult()));
            });
        }

        void menu()
        {
            juce::PopupMenu m;
            auto c = cue();
            m.addSectionHeader ("Pad " + juce::String (index + 1) + (c ? " : " + c->name : juce::String()));
            m.addItem (2, BAL_TR ("Réglages du pad : forme d'onde, entrée / sortie, sortie audio…"), c != nullptr);
            m.addItem (1, BAL_TR ("Assigner un fichier audio…"));
            m.addSeparator();
            m.addItem (3, "MIDI / OSC Learn");
            m.addItem (4, BAL_TR ("Supprimer le mapping"), c != nullptr);
            m.addItem (5, BAL_TR ("Vider le pad"), c != nullptr);
            branding::addToMenu (m);
            m.showMenuAsync ({}, [this, c] (int r)
            {
                ControlTarget t; t.type = ControlTarget::Type::padTrigger; t.index = index;
                if (r == 1) assignFile();
                else if (r == 2) owner.select (c);
                else if (r == 3) { owner.session.control->startLearn (t); LearnHighlight::show (this, owner.session); }
                else if (r == 4) owner.session.control->removeMappingsFor (t);
                else if (r == 5 && c) { owner.session.player->removeCue (c->id); owner.select (nullptr); }
                repaint();
            });
        }

        PlayerPanel& owner;
        const int index;
        std::unique_ptr<juce::FileChooser> chooser;
    };

    //==========================================================================
    /** Grille de pads : taille au choix (de 1 x 1 à 8 x 8), affichable dans une fenêtre séparée. */
    class PlayerPanel::PadGrid : public juce::Component
    {
    public:
        explicit PadGrid (PlayerPanel& o) : owner (o)
        {
            setWantsKeyboardFocus (true);
            styleCaption (caption, "PADS");
            styleCaption (help, BAL_TR ("clic : jouer  ·  clic droit : réglages, learn  ·  glisser un fichier sur un pad"), juce::Justification::centredRight);
            help.setFont (uiFont (12.0f));
            help.setMinimumHorizontalScale (0.6f);
            for (auto [c, r] : grids) gridBox.addItem (juce::String (c) + " x " + juce::String (r) + "  (" + juce::String (c * r) + " pads)", c * 10 + r);
            gridBox.setTooltip (BAL_TR ("Taille de la grille de pads (colonnes x lignes)"));
            gridBox.onChange = [this]
            {
                const int id = gridBox.getSelectedId();
                if (id <= 0) return;
                if (blockedByLiveLock (&gridBox)) { syncGrid(); return; }
                owner.session.player->setPadGrid (id / 10, id % 10);
                layoutPads();
            };
            detachBtn.onClick = [this] { owner.detachPads (! owner.arePadsDetached()); };
            for (auto* c : std::initializer_list<juce::Component*> { &caption, &help, &gridBox, &detachBtn }) addAndMakeVisible (c);
            syncGrid();
        }

        void syncGrid()
        {
            auto& pl = *owner.session.player;
            gridBox.setSelectedId (pl.padCols * 10 + pl.padRows, juce::dontSendNotification);
            if (gridBox.getSelectedId() == 0) gridBox.setText (juce::String (pl.padCols) + " x " + juce::String (pl.padRows), juce::dontSendNotification);
            detachBtn.icon = owner.arePadsDetached() ? Icon::attach : Icon::window;
            detachBtn.setButtonText (owner.arePadsDetached() ? BAL_TR ("Rattacher") : BAL_TR ("Fenêtre pads"));
            detachBtn.setTooltip (owner.arePadsDetached() ? BAL_TR ("Remettre les pads à côté de la cue list")
                                                          : BAL_TR ("Ouvrir les pads dans leur propre fenêtre (2e écran, etc.)"));
            layoutPads();
        }

        void resized() override
        {
            auto r = getLocalBounds();
            auto head = r.removeFromTop (34);
            caption.setBounds (head.removeFromLeft (54));
            const bool wide = head.getWidth() >= 330;
            detachBtn.setBounds (head.removeFromRight (wide ? 140 : 40).reduced (0, 2));
            detachBtn.setButtonText (wide ? (owner.arePadsDetached() ? BAL_TR ("Rattacher") : BAL_TR ("Fenêtre pads")) : juce::String());
            head.removeFromRight (6);
            gridBox.setBounds (head.removeFromRight (juce::jmin (170, head.getWidth())).reduced (0, 3));
            head.removeFromRight (6);
            help.setVisible (head.getWidth() >= 220);
            help.setBounds (head);
            r.removeFromTop (4);
            padArea = r;
            layoutPads();
        }

        void layoutPads()
        {
            auto& pl = *owner.session.player;
            const int cols = pl.padCols, rows = pl.padRows, n = pl.getNumActivePads();
            // cases carrées tant que possible, centrées dans la zone
            const int cell = juce::jmax (20, juce::jmin (padArea.getWidth() / cols, padArea.getHeight() / rows));
            const int cw = owner.arePadsDetached() ? padArea.getWidth() / cols : cell;
            const int ch = owner.arePadsDetached() ? padArea.getHeight() / rows : cell;
            for (int i = 0; i < owner.pads.size(); ++i)
            {
                auto* p = owner.pads[i];
                p->setVisible (i < n);
                if (i < n) p->setBounds (padArea.getX() + (i % cols) * cw, padArea.getY() + (i / cols) * ch, cw, ch);
            }
        }

        bool keyPressed (const juce::KeyPress& k) override { return owner.keyPressed (k); }

        juce::Rectangle<int> padArea;

    private:
        static constexpr std::pair<int, int> grids[] = { { 2, 2 }, { 3, 3 }, { 4, 2 }, { 4, 3 }, { 4, 4 }, { 5, 4 }, { 6, 4 }, { 8, 2 }, { 8, 4 }, { 6, 6 }, { 8, 6 }, { 8, 8 } };
        PlayerPanel& owner;
        juce::Label caption, help;
        juce::ComboBox gridBox;
        IconButton detachBtn { Icon::window, BAL_TR ("Fenêtre pads") };
    };

    namespace
    {
        class PadWindow : public juce::DocumentWindow
        {
        public:
            PadWindow (std::function<void()> onClose)
                : DocumentWindow (BAL_TR ("BAL — Pads"), col::bg, DocumentWindow::allButtons), closeCb (std::move (onClose))
            {
                setUsingNativeTitleBar (true);
                setResizable (true, false);
                setResizeLimits (300, 260, 10000, 10000);
            }
            void closeButtonPressed() override { juce::MessageManager::callAsync ([cb = closeCb] { cb(); }); }
        private:
            std::function<void()> closeCb;
        };
    }

    void PlayerPanel::detachPads (bool detach)
    {
        if (detach && padWindow == nullptr)
        {
            removeChildComponent (padGrid.get());
            juce::Component::SafePointer<PlayerPanel> sp (this);
            auto w = std::make_unique<PadWindow> ([sp] { if (sp != nullptr) sp->detachPads (false); });
            w->setContentNonOwned (padGrid.get(), false);
            padWindow = std::move (w);
            padWindow->centreWithSize (760, 760);
            padWindow->setVisible (true);
            padGrid->syncGrid();
            padGrid->grabKeyboardFocus();
        }
        else if (! detach && padWindow != nullptr)
        {
            padWindow->clearContentComponent();
            padWindow.reset();
            addAndMakeVisible (*padGrid);
            padGrid->syncGrid();
        }
        resized();
        repaint();
    }

    //==========================================================================
    PlayerPanel::PlayerPanel (Session& s) : session (s), goBtn (s, "GO"), stopAllBtn (s, BAL_TR ("STOP TOUT"))
    {
        setWantsKeyboardFocus (true);
        goBtn.target.type = ControlTarget::Type::cueGo;
        stopAllBtn.target.type = ControlTarget::Type::cueStopAll;
        list = std::make_unique<CueList> (*this);
        inspector = std::make_unique<Inspector> (*this);
        addAndMakeVisible (*list);
        addAndMakeVisible (*inspector);
        padGrid = std::make_unique<PadGrid> (*this);
        addAndMakeVisible (*padGrid);
        for (int i = 0; i < AudioPlayer::numPads; ++i) padGrid->addChildComponent (pads.add (new Pad (*this, i)));
        padGrid->syncGrid();

        setButtonStyle (goBtn, "go");
        goBtn.setTooltip (BAL_TR ("Lance le cue en standby  ·  barre d'espace  ·  clic droit : MIDI / OSC learn"));
        goBtn.onClick = [this] { session.player->go(); };
        setButtonStyle (stopAllBtn, "danger");
        stopAllBtn.setTooltip (BAL_TR ("Arrête tous les sons avec un fondu d'1 s  ·  Échap  ·  clic droit : learn"));
        stopAllBtn.onClick = [this] { session.player->stopAll (1.0); };
        setButtonStyle (addBtn, "primary");
        addBtn.onClick = [this] { addFiles(); };
        removeBtn.setTooltip (BAL_TR ("Supprime le cue ou le pad sélectionné"));
        removeBtn.onClick = [this]
        {
            if (auto c = inspector->getCue()) { session.player->removeCue (c->id); select (nullptr); }
        };
        upBtn.onClick = [this] { const int i = list->getSelected(); if (i > 0) { session.player->moveCue (i, i - 1); list->selectRow (i - 1); } };
        downBtn.onClick = [this] { const int i = list->getSelected(); if (i >= 0) { session.player->moveCue (i, i + 1); list->selectRow (juce::jmin (i + 1, (int) session.player->cues.size() - 1)); } };
        detachBtn.onClick = [this] { if (onToggleDetach) onToggleDetach(); };
        csvBtn.onClick = [this] { showCsvMenu(); };
        for (auto* b : std::initializer_list<juce::Component*> { &goBtn, &stopAllBtn, &addBtn, &removeBtn, &upBtn, &downBtn, &detachBtn, &csvBtn }) addAndMakeVisible (b);

        styleCaption (standbyCaption, BAL_TR ("PROCHAIN CUE (STANDBY)"));
        standbyLabel.setFont (titleFont (24.0f));
        standbyLabel.setColour (juce::Label::textColourId, col::text);
        styleCaption (listCaption, "CUE LIST");
        for (auto* l : { &standbyCaption, &standbyLabel, &listCaption }) addAndMakeVisible (l);

        session.player->addChangeListener (this);
        startTimerHz (20);
    }

    PlayerPanel::~PlayerPanel()
    {
        session.player->removeChangeListener (this);
        if (padWindow != nullptr) { padWindow->clearContentComponent(); padWindow.reset(); }
    }

    void PlayerPanel::setDetached (bool d)
    {
        detached = d;
        detachBtn.icon = d ? Icon::attach : Icon::window;
        detachBtn.setButtonText (d ? BAL_TR ("Rattacher") : BAL_TR ("Fenêtre séparée"));
        detachBtn.setTooltip (d ? BAL_TR ("Remettre le lecteur dans la fenêtre principale") : BAL_TR ("Ouvrir le lecteur dans sa propre fenêtre (2e écran, etc.)"));
        repaint();
    }

    bool PlayerPanel::keyPressed (const juce::KeyPress& k)
    {
        if (onKey) return onKey (k);
        if (k.isKeyCode (juce::KeyPress::spaceKey)) { session.player->go(); return true; }
        if (k.isKeyCode (juce::KeyPress::escapeKey)) { session.player->stopAll (1.0); return true; }
        return false;
    }

    void PlayerPanel::repaintPads() { for (auto* p : pads) p->repaint(); }

    void PlayerPanel::select (std::shared_ptr<AudioCue> c)
    {
        inspector->setCue (c);
        for (auto* p : pads) { p->selected = c != nullptr && p->cue() == c; p->repaint(); }
    }

    void PlayerPanel::showCsvMenu()
    {
        juce::PopupMenu m;
        m.addItem (1, BAL_TR ("Exporter la cue list (CSV)…"), ! session.player->cues.empty());
        m.addSeparator();
        m.addItem (2, BAL_TR ("Importer : remplacer la cue list…"));
        m.addItem (3, BAL_TR ("Importer : ajouter à la fin…"));
        m.addSeparator();
        m.addItem (4, BAL_TR ("Créer un modèle vide à remplir…"));
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&csvBtn), [this] (int r)
        {
            if (r == 0) return;
            if (r >= 2 && r <= 3 && blockedByLiveLock (&csvBtn)) return;
            const auto base = session.currentFile.existsAsFile() ? session.currentFile.getParentDirectory()
                                                                  : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
            if (r == 1 || r == 4)
            {
                const auto name = r == 4 ? BAL_TR ("Modèle cue list BAL.csv")
                                         : (session.currentFile.existsAsFile() ? session.currentFile.getFileNameWithoutExtension() : juce::String ("BAL")) + " - cue list.csv";
                chooser = std::make_unique<juce::FileChooser> (BAL_TR ("Exporter la cue list"), base.getChildFile (name), "*.csv");
                chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                                      [this, r] (const juce::FileChooser& fc)
                {
                    auto f = fc.getResult();
                    if (f == juce::File()) return;
                    if (! f.hasFileExtension ("csv")) f = f.withFileExtension ("csv");
                    juce::String err;
                    bool ok;
                    if (r == 4)
                    {
                        AudioPlayer tmp (session);   // modèle : en-têtes + une ligne d'exemple
                        auto c = std::make_shared<AudioCue>();
                        c->name = BAL_TR ("Musique d'entrée"); c->file = f.getParentDirectory().getChildFile ("sons/entree.wav");
                        c->fadeOut = 2.0; c->notes = BAL_TR ("Au noir salle");
                        if (! session.getEngines().empty()) c->engineId = session.getEngines().front()->getId();
                        tmp.cues.push_back (c);
                        ok = tmp.exportCsv (f, err);
                    }
                    else ok = session.player->exportCsv (f, err);
                    if (! ok) juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "BAL", BAL_TR ("Écriture impossible : ") + err);
                    else session.notify (BAL_TR ("Cue list exportée : ") + f.getFullPathName());
                });
                return;
            }
            chooser = std::make_unique<juce::FileChooser> (BAL_TR ("Importer une cue list"), base, "*.csv;*.txt;*.tsv");
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [this, replace = r == 2] (const juce::FileChooser& fc)
            {
                const auto f = fc.getResult();
                if (! f.existsAsFile()) return;
                juce::StringArray warnings;
                const int n = session.player->importCsv (f, replace, warnings);
                if (n < 0)
                {
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "BAL", BAL_TR ("Fichier CSV illisible ou sans colonne Nom / Fichier."));
                    return;
                }
                list->update();
                select (nullptr);
                auto msg = juce::String (n) + BAL_TR (" cue(s) importé(s) depuis ") + f.getFileName();
                session.notify (msg);
                if (! warnings.isEmpty())
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, BAL_TR ("Import de la cue list"),
                        msg + "\n\n" + warnings.joinIntoString ("\n").substring (0, 1500));
            });
        });
    }

    void PlayerPanel::addFiles()
    {
        chooser = std::make_unique<juce::FileChooser> (BAL_TR ("Ajouter des fichiers audio"), juce::File(), audioWildcard);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::canSelectMultipleItems, [this] (const juce::FileChooser& fc)
        {
            std::shared_ptr<AudioCue> last;
            const int at = list->getSelected() >= 0 ? list->getSelected() + 1 : -1;
            int k = 0;
            for (auto& f : fc.getResults()) last = session.player->addCue (f, at < 0 ? -1 : at + k++);
            if (last) select (last);
        });
    }

    bool PlayerPanel::isInterestedInFileDrag (const juce::StringArray& files)
    {
        if (liveLocked.load()) return false;
        for (auto& f : files) if (isAudioFile (juce::File (f))) return true;
        return false;
    }

    void PlayerPanel::filesDropped (const juce::StringArray& files, int x, int y)
    {
        if (padArea.contains (x, y)) return;
        std::shared_ptr<AudioCue> last;
        for (auto& f : files) if (isAudioFile (juce::File (f))) last = session.player->addCue (juce::File (f));
        if (last) select (last);
    }

    void PlayerPanel::changeListenerCallback (juce::ChangeBroadcaster*)
    {
        list->update();
        padGrid->syncGrid();
        if (auto c = inspector->getCue())
        {
            if (session.player->findCue (c->id) == nullptr) select (nullptr);
            else inspector->updateTimes();
        }
    }

    void PlayerPanel::timerCallback()
    {
        auto& pl = *session.player;
        const bool playing = pl.getNumPlaying() > 0;
        if (playing || lastPlaying) { list->update(); repaintPads(); inspector->refreshPlayhead(); }
        lastPlaying = playing;
        {
            const auto n = juce::isPositiveAndBelow (pl.standby, (int) pl.cues.size()) ? pl.cues[(size_t) pl.standby]->notes.trim() : juce::String();
            if (n != standbyNote) { standbyNote = n; resized(); repaint(); }
        }
        standbyLabel.setText (juce::isPositiveAndBelow (pl.standby, (int) pl.cues.size())
                                  ? juce::String (pl.standby + 1) + ".  " + pl.cues[(size_t) pl.standby]->name
                                  : (pl.cues.empty() ? juce::String (BAL_TR ("Fin de la liste"))
                                                     : BAL_TR ("Fin de la liste · GO = retour au cue 1")), juce::dontSendNotification);
        standbyLabel.setColour (juce::Label::textColourId, juce::isPositiveAndBelow (pl.standby, (int) pl.cues.size()) ? col::accent : col::dim);
        goBtn.setEnabled (! pl.cues.empty());
    }

    void PlayerPanel::paint (juce::Graphics& g)
    {
        g.fillAll (col::bg);
        panelBg (g, goArea);
        if (! noteArea.isEmpty())   // note du cue en standby, lisible de loin
        {
            g.setColour (col::yellow.withAlpha (0.16f));
            g.fillRoundedRectangle (noteArea.toFloat(), 6.0f);
            g.setColour (col::yellow);
            g.fillRoundedRectangle (noteArea.removeFromLeft (6).toFloat(), 3.0f);
            auto r = noteArea.reduced (14, 4);
            g.setFont (titleFont (13.0f));
            g.setColour (col::yellow.withAlpha (0.8f));
            g.drawText (BAL_TR ("NOTE"), r.removeFromLeft (50), juce::Justification::centredLeft);
            g.setColour (col::text);
            g.setFont (titleFont (juce::jlimit (18.0f, 30.0f, r.getHeight() * 0.62f)));
            g.drawFittedText (standbyNote, r, juce::Justification::centredLeft, 2, 0.8f);
        }
    }

    void PlayerPanel::resized()
    {
        auto r = getLocalBounds().reduced (8);
        juce::Rectangle<int> right;
        if (padWindow == nullptr)
        {
            right = r.removeFromRight (juce::jmin (460, r.getWidth() * 2 / 5));
            r.removeFromRight (10);
        }

        // bandeau GO, comme le programme de Point Vidéo
        goArea = r.removeFromTop (74);
        auto bar = goArea.reduced (10, 9);
        goBtn.setBounds (bar.removeFromLeft (150));
        bar.removeFromLeft (8);
        stopAllBtn.setBounds (bar.removeFromLeft (120));
        bar.removeFromLeft (16);
        // boutons à droite, compacts (icônes seules) si la place manque ; le standby prend le reste
        const int full = 150 + 6 + 72 + 6 + 90 + 6 + 36 + 36 + 10 + 150;
        const bool roomy = bar.getWidth() - full >= 220;
        const bool medium = ! roomy && bar.getWidth() - (150 + 6 + 72 + 6 + 90 + 6 + 72 + 10 + 40) >= 200;
        detachBtn.setBounds (bar.removeFromRight (roomy ? 150 : 40).reduced (0, 10));
        detachBtn.setButtonText (roomy ? (detached ? BAL_TR ("Rattacher") : BAL_TR ("Fenêtre séparée")) : juce::String());
        bar.removeFromRight (10);
        downBtn.setBounds (bar.removeFromRight (36).reduced (0, 10));
        upBtn.setBounds (bar.removeFromRight (36).reduced (0, 10));
        bar.removeFromRight (6);
        removeBtn.setBounds (bar.removeFromRight (roomy || medium ? 90 : 40).reduced (0, 10));
        removeBtn.setButtonText (roomy || medium ? BAL_TR ("Supprimer") : juce::String());
        bar.removeFromRight (6);
        csvBtn.setBounds (bar.removeFromRight (roomy || medium ? 72 : 44).reduced (0, 10));
        csvBtn.setButtonText (roomy || medium ? "CSV" : juce::String());
        bar.removeFromRight (6);
        addBtn.setBounds (bar.removeFromRight (roomy || medium ? 150 : 44).reduced (0, 10));
        addBtn.setButtonText (roomy || medium ? BAL_TR ("Ajouter des sons") : juce::String());
        bar.removeFromRight (10);
        auto info = bar;
        standbyCaption.setBounds (info.removeFromTop (16));
        standbyLabel.setBounds (info);

        noteArea = {};
        if (standbyNote.isNotEmpty())
        {
            r.removeFromTop (6);
            noteArea = r.removeFromTop (standbyNote.containsAnyOf ("\r\n") || standbyNote.length() > 70 ? 64 : 44);
        }
        r.removeFromTop (8);
        inspector->setBounds (r.removeFromBottom (juce::jlimit (330, 430, r.getHeight() * 11 / 20)));
        r.removeFromBottom (8);
        listCaption.setBounds (r.removeFromTop (18));
        list->setBounds (r);

        if (padWindow == nullptr)
        {
            padGrid->setBounds (right);
            padArea = right;
        }
        else padArea = {};
    }
}

namespace bal::ui
{
    bool PlayerPanel::isLiveAllowedAt (juce::Point<int> p) const
    {
        for (auto* c : std::initializer_list<const juce::Component*> { &goBtn, &stopAllBtn, &detachBtn })
            if (screenHit (*c, p)) return true;
        if (list != nullptr && screenHit (*list, p)) return true;
        for (auto* pad : pads) if (pad->isVisible() && screenHit (*pad, p)) return true;
        return inspector != nullptr && inspector->isLiveAllowedAt (p);
    }
}
