#include "MultitrackPanel.h"
#include "LiveLock.h"

namespace bal::ui
{
    namespace
    {
        juce::String clock (double s)
        {
            s = juce::jmax (0.0, s);
            const int h = (int) (s / 3600.0), m = (int) (s / 60.0) % 60;
            const double sec = s - h * 3600.0 - m * 60.0;
            return juce::String::formatted ("%02d:%02d:%04.1f", h, m, sec);
        }
    }

    //==========================================================================
    class MultitrackPanel::TrackRow : public juce::Component
    {
    public:
        TrackRow (MultitrackPanel& o, int i) : owner (o), index (i)
        {
            auto& t = track();
            arm.setButtonText ("REC");
            styleToggle (arm, col::red);
            arm.setToggleState (t.armed, juce::dontSendNotification);
            arm.onClick = [this] { track().armed = arm.getToggleState(); owner.session.markDirty(); repaint(); };
            arm.setTooltip (BAL_TR ("Armer la piste pour l'enregistrement"));
            name.setText (t.name, false);
            name.setFont (uiFont (14.0f, true));
            name.setTextToShowWhenEmpty (owner.mt.defaultTrackName (i), col::faint);
            name.onTextChange = [this] { track().name = name.getText(); owner.session.markDirty(); };
            name.setTooltip (BAL_TR ("Nom de la piste : il est inscrit dans le fichier WAV et dans son nom"));
            if (auto& a = owner.mt.assigned[(size_t) i]; a.file != juce::File())
                name.setTooltip (BAL_TR ("Fichier glissé : ") + a.file.getFullPathName()
                                 + (a.channel > 0 ? BAL_TR (" (canal ") + juce::String (a.channel + 1) + ")" : juce::String()));
            mute.setButtonText ("M"); solo.setButtonText ("S");
            styleToggle (mute, col::red); styleToggle (solo, col::yellow);
            mute.onClick = [this] { track().mute = mute.getToggleState(); };
            solo.onClick = [this] { track().solo = solo.getToggleState(); };
            mute.setTooltip (BAL_TR ("Mute en lecture")); solo.setTooltip (BAL_TR ("Solo en lecture"));
            input.onChange = [this] { track().input = input.getSelectedId() - 1; owner.session.markDirty(); };
            output.onChange = [this]
            {
                const int id = output.getSelectedId();
                if (id <= 0 || id >= multiId) return;
                track().output = id - 1;
                track().extraOutputs.store (0);     // choix d'une seule sortie : les sorties de la grille sont retirées
                // une sortie = une seule piste : les autres pistes qui l'utilisaient la perdent
                bool stolen = false;
                for (int u = 0; u < owner.mt.getNumTracks(); ++u)
                    if (u != index && owner.mt.tracks[(size_t) u].hasOutput (id - 1)) stolen = true;
                owner.mt.releaseOutputFromOthers (index, id - 1);
                owner.session.markDirty();
                if (stolen)
                {
                    juce::Component::SafePointer<MultitrackPanel> sp (&owner);
                    juce::MessageManager::callAsync ([sp] { if (sp != nullptr) sp->rebuildRows(); });
                }
            };
            input.setTooltip (BAL_TR ("Entrée de la carte son enregistrée sur cette piste"));
            output.setTooltip (BAL_TR ("Sortie de la carte son vers laquelle la piste est renvoyée en lecture (retour console)"));
            for (auto* c : std::initializer_list<juce::Component*> { &arm, &name, &input, &output, &mute, &solo }) addAndMakeVisible (c);
            for (auto* b : { &arm, &mute, &solo }) setLearnable (*b);
        }

        MultitrackRecorder::Track& track() { return owner.mt.tracks[(size_t) index]; }
        void mouseDown (const juce::MouseEvent&) override
        {
            // clic sur la ligne : sa forme d'onde s'affiche au-dessus (re-clic : toutes les pistes)
            owner.mt.selectTrack (owner.mt.getSelectedTrack() == index ? -1 : index);
            owner.repaint();
        }
        bool isLiveAllowedAt (juce::Point<int> p) const { return screenHit (mute, p) || screenHit (solo, p); }

        void fillChannels (const juce::StringArray& ins, const juce::StringArray& outs)
        {
            auto fill = [] (juce::ComboBox& cb, const juce::StringArray& names, const juce::String& prefix, int sel)
            {
                cb.clear (juce::dontSendNotification);
                const int n = juce::jmax (names.size(), sel + 1, 2);
                for (int k = 0; k < juce::jmin (n, 64); ++k)
                    cb.addItem (prefix + juce::String (k + 1) + (k < names.size() ? "  " + names[k] : juce::String()), k + 1);
                cb.setSelectedId (sel + 1, juce::dontSendNotification);
            };
            fill (input, ins, "In ", track().input);
            fill (output, outs, "Out ", track().output);
            if (track().numOutputs() > 1)
            {
                juce::StringArray list;
                for (int k = 0; k < 64; ++k) if (track().hasOutput (k)) list.add (juce::String (k + 1));
                output.addItem ("Out " + list.joinIntoString (" + ") + BAL_TR ("  (grille)"), multiId);
                output.setSelectedId (multiId, juce::dontSendNotification);
            }
        }
        static constexpr int multiId = 5000;

        void sync()
        {
            auto& t = track();
            if (! name.hasKeyboardFocus (true) && name.getText() != t.name) name.setText (t.name, false);
            arm.setToggleState (t.armed, juce::dontSendNotification);
            mute.setToggleState (t.mute, juce::dontSendNotification);
            solo.setToggleState (t.solo, juce::dontSendNotification);
        }

        void updateMeter()
        {
            const float l = track().level.exchange (0.0f);
            level = juce::jmax (l, level * 0.82f);
            repaint (meterArea);
        }

        void paint (juce::Graphics& g) override
        {
            auto r = getLocalBounds().toFloat().reduced (2.0f, 1.0f);
            const bool recording = owner.mt.getState() == MultitrackRecorder::State::recording && track().armed;
            g.setColour (index % 2 ? col::row : col::panel);
            g.fillRoundedRectangle (r, 5.0f);
            if (owner.mt.getSelectedTrack() == index)
            {
                g.setColour (col::neonCyan.withAlpha (0.10f)); g.fillRoundedRectangle (r, 5.0f);
                g.setColour (col::neonCyan); g.drawRoundedRectangle (r.reduced (0.5f), 5.0f, 1.5f);
            }
            if (recording) { g.setColour (col::red.withAlpha (0.12f)); g.fillRoundedRectangle (r, 5.0f); }
            g.setColour (col::dim);
            g.setFont (monoFont (14.0f));
            g.drawText (juce::String (index + 1).paddedLeft ('0', 2), getLocalBounds().removeFromLeft (40), juce::Justification::centred);
            g.setColour (col::faint);
            g.setFont (uiFont (13.0f));
            g.drawText (BAL_TR ("›"), arrowArea, juce::Justification::centred);

            // vumètre horizontal
            auto m = meterArea.toFloat().reduced (0.0f, 8.0f);
            g.setColour (juce::Colours::black.withAlpha (0.55f));
            g.fillRoundedRectangle (m, 2.0f);
            const float db = gainToDb (level);
            const float w = juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f) * m.getWidth();
            juce::ColourGradient grad (col::neonCyan, m.getX(), 0, col::red, m.getRight(), 0, false);
            grad.addColour (0.75, col::neonViolet);
            g.setGradientFill (grad);
            g.fillRoundedRectangle (m.withWidth (w), 2.0f);
            if (db > -1.0f) { g.setColour (col::red); g.fillRect (m.withLeft (m.getRight() - 4.0f)); }
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (4, 3);
            r.removeFromLeft (38);
            arm.setBounds (r.removeFromLeft (52).reduced (2, 1));
            r.removeFromLeft (6);
            name.setBounds (r.removeFromLeft (juce::jmax (180, r.getWidth() / 4)).reduced (0, 1));
            r.removeFromLeft (8);
            input.setBounds (r.removeFromLeft (170).reduced (0, 1));
            arrowArea = r.removeFromLeft (22);
            output.setBounds (r.removeFromLeft (170).reduced (0, 1));
            r.removeFromLeft (10);
            solo.setBounds (r.removeFromRight (34).reduced (1, 1));
            mute.setBounds (r.removeFromRight (34).reduced (1, 1));
            r.removeFromRight (10);
            meterArea = r;
        }

    private:
        MultitrackPanel& owner;
        const int index;
        juce::TextButton arm, mute, solo;
        juce::TextEditor name;
        juce::ComboBox input, output;
        juce::Rectangle<int> meterArea, arrowArea;
        float level = 0.0f;
    };

    //==========================================================================
    /** Grille de patch du multipiste : pistes en lignes, canaux de la carte en colonnes.
        ENTRÉES : un canal par piste (enregistrement). SORTIES : autant de sorties que voulu par piste (lecture). */
    class MultitrackPatchGrid : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        MultitrackPatchGrid (Session& s, MultitrackRecorder& m, std::function<void()> onChange) : session (s), mt (m), onChanged (std::move (onChange))
        {
            auto* e = session.findEngine (mt.engineId);
            ins = e ? session.getPlannedChannelNames (*e, false) : juce::StringArray();
            outs = e ? session.getPlannedChannelNames (*e, true) : juce::StringArray();
            inBtn.setButtonText (BAL_TR ("ENTRÉES (REC)"));
            outBtn.setButtonText (BAL_TR ("SORTIES (LECTURE)"));
            for (auto* b : { &inBtn, &outBtn })
            {
                b->setClickingTogglesState (true);
                b->setRadioGroupId (77);
                addAndMakeVisible (b);
            }
            outBtn.setToggleState (true, juce::dontSendNotification);
            inBtn.onClick = outBtn.onClick = [this] { outputs = outBtn.getToggleState(); updateSize(); repaint(); };
            clearBtn.setButtonText (BAL_TR ("Tout débrancher"));
            diagBtn.setButtonText (BAL_TR ("Diagonale 1 → 1"));
            clearBtn.onClick = [this]
            {
                for (int t = 0; t < mt.getNumTracks(); ++t)
                {
                    auto& tr = mt.tracks[(size_t) t];
                    if (outputs) { tr.output = -1; tr.extraOutputs.store (0); } else tr.input = -1;
                }
                changed();
            };
            diagBtn.onClick = [this]
            {
                for (int t = 0; t < mt.getNumTracks(); ++t)
                {
                    auto& tr = mt.tracks[(size_t) t];
                    if (outputs) { tr.output = t; tr.extraOutputs.store (0); } else tr.input = t;
                }
                changed();
            };
            addAndMakeVisible (clearBtn); addAndMakeVisible (diagBtn);
            setTooltip (BAL_TR ("Clic : brancher / débrancher  ·  glisser : peindre plusieurs cases  ·  SORTIES : une piste peut aller vers plusieurs sorties, mais une sortie ne reçoit qu'une piste"));
            updateSize();
        }

        void updateSize()
        {
            const int cols = numCols();
            setSize (juce::jlimit (680, 1500, labelW + cols * cell + 16), juce::jlimit (240, 860, topH + mt.getNumTracks() * cell + 16));
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (8).removeFromTop (28);
            inBtn.setBounds (r.removeFromLeft (150)); r.removeFromLeft (4);
            outBtn.setBounds (r.removeFromLeft (170));
            diagBtn.setBounds (r.removeFromRight (150)); r.removeFromRight (4);
            clearBtn.setBounds (r.removeFromRight (140));
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (col::panel);
            const int cols = numCols(), rowsN = mt.getNumTracks();
            const auto& names = outputs ? outs : ins;
            g.setFont (uiFont (10.5f, true));
            for (int c = 0; c < cols; ++c)
            {
                const auto r = cellRect (-1, c);
                g.setColour (col::dim);
                g.drawText (juce::String (c + 1), r.withY (topH - 34).withHeight (14), juce::Justification::centred);
                if (c < names.size())
                {
                    juce::Graphics::ScopedSaveState ss (g);
                    g.addTransform (juce::AffineTransform::rotation (-juce::MathConstants<float>::halfPi, (float) r.getCentreX(), (float) topH - 22.0f));
                    g.setColour (col::faint);
                    g.drawText (names[c], r.getCentreX() + 2, topH - 29, 60, 14, juce::Justification::left);
                }
            }
            for (int t = 0; t < rowsN; ++t)
            {
                auto& tr = mt.tracks[(size_t) t];
                const auto rr = juce::Rectangle<int> (8, topH + t * cell, labelW - 12, cell);
                g.setColour (t == hoverRow ? col::accent : col::text);
                g.setFont (uiFont (12.0f, true));
                g.drawFittedText (juce::String (t + 1) + ". " + (tr.name.isNotEmpty() ? tr.name : mt.defaultTrackName (t)), rr, juce::Justification::centredLeft, 1, 0.7f);
                for (int c = 0; c < cols; ++c)
                {
                    const auto r = cellRect (t, c).toFloat().reduced (1.5f);
                    const bool on = outputs ? tr.hasOutput (c) : tr.input == c;
                    g.setColour ((t + c) % 2 ? col::field : col::row);
                    if (t == hoverRow || c == hoverCol) g.setColour (col::row.brighter (0.08f));
                    g.fillRoundedRectangle (r, 3.0f);
                    if (on)
                    {
                        const auto cc = outputs ? col::neonViolet : col::neonCyan;
                        g.setColour (cc.withAlpha (0.3f)); g.fillRoundedRectangle (r.expanded (1.0f), 4.0f);
                        g.setColour (cc); g.fillEllipse (r.reduced (r.getWidth() * 0.22f));
                    }
                }
            }
        }

        void mouseMove (const juce::MouseEvent& e) override
        {
            const auto h = hit (e.getPosition());
            if (h.x != hoverRow || h.y != hoverCol) { hoverRow = h.x; hoverCol = h.y; repaint(); }
        }
        void mouseExit (const juce::MouseEvent&) override { hoverRow = hoverCol = -1; repaint(); }

        void mouseDown (const juce::MouseEvent& e) override
        {
            const auto h = hit (e.getPosition());
            if (h.x < 0 || h.y < 0) { paintState = -1; return; }
            auto& tr = mt.tracks[(size_t) h.x];
            const bool on = outputs ? tr.hasOutput (h.y) : tr.input == h.y;
            paintState = on ? 0 : 1;
            apply (h.x, h.y);
            last = h;
        }
        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (paintState < 0) return;
            const auto h = hit (e.getPosition());
            if (h.x < 0 || h.y < 0 || h == last) return;
            last = h;
            apply (h.x, h.y);
        }

    private:
        int numCols() const { return juce::jlimit (2, 64, juce::jmax ((outputs ? outs : ins).size(), mt.getNumTracks())); }
        juce::Rectangle<int> cellRect (int row, int col) const { return { labelW + col * cell, topH + juce::jmax (0, row) * cell, cell, cell }; }
        juce::Point<int> hit (juce::Point<int> p) const
        {
            const int c = (p.x - labelW) / cell, t = (p.y - topH) / cell;
            if (p.x < labelW || p.y < topH || c >= numCols() || t >= mt.getNumTracks()) return { -1, -1 };
            return { t, c };
        }
        void apply (int t, int c)
        {
            auto& tr = mt.tracks[(size_t) t];
            if (outputs)
            {
                if (tr.hasOutput (c) != (paintState == 1)) tr.toggleOutput (c);
                if (paintState == 1) mt.releaseOutputFromOthers (t, c);   // une sortie = une seule piste
            }
            else tr.input = paintState == 1 ? c : (tr.input == c ? -1 : tr.input);
            changed();
        }
        void changed() { session.markDirty(); if (onChanged) onChanged(); repaint(); }

        Session& session;
        MultitrackRecorder& mt;
        std::function<void()> onChanged;
        juce::StringArray ins, outs;
        juce::TextButton inBtn, outBtn, clearBtn, diagBtn;
        bool outputs = true;
        int paintState = -1, hoverRow = -1, hoverCol = -1;
        juce::Point<int> last { -1, -1 };
        static constexpr int cell = 22, labelW = 190, topH = 110;
    };

    //==========================================================================
    /** Timeline de la prise : aperçu global, règle, tête de lecture, boucle et marqueurs. */
    class MultitrackPanel::TakeTimeline : public juce::Component
    {
    public:
        explicit TakeTimeline (MultitrackRecorder& m) : mt (m) { setWantsKeyboardFocus (false); }

        double length() const
        {
            return juce::jmax (1.0, mt.getTakeLengthSeconds(), (double) mt.getOverview().size() / MultitrackRecorder::overviewRate,
                               (double) mt.getTrackOverview().size() / MultitrackRecorder::trackOverviewRate);
        }
        float timeToX (double t) const { return area().getX() + (float) ((t - viewStart) / viewLen()) * area().getWidth(); }
        double xToTime (float x) const { return viewStart + (x - area().getX()) / juce::jmax (1.0f, area().getWidth()) * viewLen(); }
        double viewLen() const { return zoomLen > 0.0 ? juce::jmin (zoomLen, length()) : length(); }
        juce::Rectangle<float> area() const { return getLocalBounds().toFloat().reduced (8.0f, 0.0f).withTrimmedTop (18.0f).withTrimmedBottom (4.0f); }

        void paint (juce::Graphics& g) override
        {
            g.setColour (col::field);
            g.fillRoundedRectangle (getLocalBounds().toFloat(), 6.0f);
            auto a = area();
            const double len = length();
            // règle
            g.setFont (uiFont (10.5f));
            const double vl = viewLen();
            double step = 1.0;
            for (double s : { 1.0, 2.0, 5.0, 10.0, 15.0, 30.0, 60.0, 120.0, 300.0, 600.0, 900.0, 1800.0 }) { step = s; if (vl / s <= 12.0) break; }
            for (double t = std::floor (viewStart / step) * step; t <= viewStart + vl; t += step)
            {
                const float x = timeToX (t);
                if (x < a.getX() - 1) continue;
                g.setColour (col::line);
                g.drawVerticalLine ((int) x, a.getY(), a.getBottom());
                g.setColour (col::dim);
                const int m = (int) (t / 60.0), sec = (int) t % 60;
                g.drawText (juce::String::formatted ("%d:%02d", m, sec), (int) x + 3, 2, 60, 14, juce::Justification::left);
            }
            // boucle
            if (mt.getLoopEnd() > mt.getLoopStart())
            {
                const float x1 = timeToX (mt.getLoopStart()), x2 = timeToX (mt.getLoopEnd());
                g.setColour ((mt.isLoopEnabled() ? col::green : col::dim).withAlpha (0.16f));
                g.fillRect (juce::Rectangle<float> (x1, a.getY(), x2 - x1, a.getHeight()));
                g.setColour (mt.isLoopEnabled() ? col::green : col::dim);
                g.fillRect (juce::Rectangle<float> (x1, 0.0f, x2 - x1, 4.0f));
                g.drawVerticalLine ((int) x1, a.getY(), a.getBottom());
                g.drawVerticalLine ((int) x2, a.getY(), a.getBottom());
            }
            if (dragSel) { g.setColour (col::accent.withAlpha (0.2f)); g.fillRect (juce::Rectangle<float> (juce::jmin (selA, selB), a.getY(), std::abs (selB - selA), a.getHeight())); }
            // aperçu (forme d'onde globale, miroir)
            const int selTrack = mt.getSelectedTrack();
            const auto& ov = selTrack >= 0 ? mt.getTrackOverview() : mt.getOverview();
            if (selTrack >= 0)
            {
                int ch = 0;
                const auto f = mt.fileForTrack (selTrack, ch);
                auto name = mt.tracks[(size_t) selTrack].name.isNotEmpty() ? mt.tracks[(size_t) selTrack].name : mt.defaultTrackName (selTrack);
                g.setFont (uiFont (11.5f, true));
                g.setColour (col::neonCyan);
                g.drawText (BAL_TR ("Piste ") + juce::String (selTrack + 1) + " : " + name
                              + (f.existsAsFile() ? "  ·  " + f.getFileName() + (ch > 0 ? BAL_TR (" (canal ") + juce::String (ch + 1) + ")" : juce::String()) : BAL_TR ("  ·  aucun fichier")),
                            getLocalBounds().removeFromTop (16).withTrimmedRight (10), juce::Justification::right);
            }
            const double ovRate = selTrack >= 0 ? MultitrackRecorder::trackOverviewRate : MultitrackRecorder::overviewRate;
            if (! ov.empty())
            {
                juce::Path p;
                const float cy = a.getCentreY(), hh = a.getHeight() * 0.48f;
                for (float x = a.getX(); x <= a.getRight(); x += 1.0f)
                {
                    const double t0 = xToTime (x), t1 = xToTime (x + 1.0f);
                    const auto i0 = (size_t) juce::jmax (0.0, t0 * ovRate);
                    const auto i1 = (size_t) juce::jmax ((double) i0 + 1, t1 * ovRate);
                    float pk = 0.0f;
                    for (size_t i = i0; i < i1 && i < ov.size(); ++i) pk = juce::jmax (pk, ov[i]);
                    const float hgt = juce::jmin (1.0f, std::sqrt (pk)) * hh;
                    p.addRectangle (x, cy - hgt, 1.0f, juce::jmax (1.0f, hgt * 2.0f));
                }
                g.setGradientFill (juce::ColourGradient (col::neonCyan.withAlpha (0.8f), 0, a.getY(), col::neonViolet.withAlpha (0.8f), 0, a.getBottom(), false));
                g.fillPath (p);
            }
            else
            {
                const bool computing = (selTrack >= 0 && ! mt.isTrackOverviewReady() && mt.fileForTrackExists (selTrack)) || (selTrack < 0 && mt.isOverviewBuilding());
                if (computing)
                {
                    // message bien visible : la forme d'onde n'est pas encore calculée
                    const auto box = a.withSizeKeepingCentre (juce::jmin (a.getWidth() - 20.0f, 520.0f), 34.0f);
                    g.setColour (col::yellow.withAlpha (0.14f));
                    g.fillRoundedRectangle (box, 6.0f);
                    g.setColour (col::yellow);
                    g.drawRoundedRectangle (box, 6.0f, 1.2f);
                    const int dots = (int) (juce::Time::getMillisecondCounter() / 350) % 4;
                    g.setFont (uiFont (14.0f, true));
                    g.drawText (BAL_TR ("Forme d'onde en cours de calcul, patientez") + juce::String::repeatedString (".", dots),
                                box.toNearestInt(), juce::Justification::centred);
                }
                else
                {
                    g.setColour (col::faint);
                    g.setFont (uiFont (13.0f));
                    g.drawText (selTrack >= 0 ? BAL_TR ("Piste vide : aucun fichier à lire sur cette piste")
                                              : BAL_TR ("Enregistrez ou relisez une prise : sa forme d'onde s'affiche ici"),
                                a.toNearestInt(), juce::Justification::centred);
                }
            }
            if (zoomLen > 0.0)
            {
                g.setColour (col::accent);
                g.setFont (uiFont (10.5f, true));
                g.drawText (BAL_TR ("zoom : ") + (viewLen() < 10.0 ? juce::String (viewLen(), 2) : juce::String (juce::roundToInt (viewLen()))) + " s",
                            getLocalBounds().removeFromBottom (14).withTrimmedLeft (12), juce::Justification::left);
                const float bw = (float) getWidth() - 16.0f, L = (float) length();
                g.fillRect (8.0f + (float) viewStart / L * bw, (float) getHeight() - 3.0f, juce::jmax (4.0f, (float) viewLen() / L * bw), 2.0f);
            }
            // marqueurs
            g.setFont (uiFont (11.0f, true));
            for (auto& m : mt.markers)
            {
                const float x = timeToX (m.time);
                if (x < a.getX() || x > a.getRight()) continue;
                g.setColour (col::accent);
                g.drawVerticalLine ((int) x, a.getY(), a.getBottom());
                juce::Path flag; flag.addTriangle (x, a.getY(), x + 9, a.getY() + 5, x, a.getY() + 10);
                g.fillPath (flag);
                g.drawText (m.name, (int) x + 3, (int) a.getY() + 11, 140, 13, juce::Justification::left);
            }
            // tête de lecture
            if (mt.getState() != MultitrackRecorder::State::stopped || mt.getPositionSeconds() > 0 || mt.getStartPointSeconds() > 0)
            {
                const float x = timeToX (mt.getPositionSeconds());
                g.setColour (mt.getState() == MultitrackRecorder::State::recording ? col::red : col::text);
                g.fillRect (x - 1.0f, 0.0f, 2.0f, (float) getHeight());
            }
            juce::ignoreUnused (len);
        }

        int markerAt (float x) const
        {
            for (size_t i = 0; i < mt.markers.size(); ++i) if (std::abs (timeToX (mt.markers[i].time) - x) < 6.0f) return (int) i;
            return -1;
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            dragMarker = markerAt (e.position.x);
            if (e.mods.isPopupMenu() && dragMarker >= 0)
            {
                const int i = dragMarker; dragMarker = -1;
                juce::PopupMenu m;
                m.addSectionHeader (mt.markers[(size_t) i].name);
                m.addItem (1, BAL_TR ("Renommer…"));
                m.addItem (2, BAL_TR ("Supprimer"));
                m.showMenuAsync ({}, [this, i] (int r)
                {
                    if (! juce::isPositiveAndBelow (i, (int) mt.markers.size())) return;
                    if (r == 1) rename (i);
                    if (r == 2) { mt.markers.erase (mt.markers.begin() + i); mt.saveMarkers(); repaint(); }
                });
                return;
            }
            if (e.mods.isShiftDown() || e.position.y > getHeight() * 0.5f)
            {
                dragSel = true; selA = selB = e.position.x;   // moitié basse (ou Maj) : choisir une boucle
                return;
            }
            if (dragMarker < 0) locateTo (xToTime (e.position.x));
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (dragMarker >= 0)
            {
                mt.markers[(size_t) dragMarker].time = juce::jlimit (0.0, length(), xToTime (e.position.x));
                repaint();
            }
            else if (dragSel) { selB = e.position.x; repaint(); }
            else locateTo (xToTime (e.position.x));
        }

        void mouseUp (const juce::MouseEvent& e) override
        {
            if (dragMarker >= 0)
            {
                if (e.getDistanceFromDragStart() < 3) locateTo (mt.markers[(size_t) dragMarker].time);
                std::sort (mt.markers.begin(), mt.markers.end(), [] (auto& a, auto& b) { return a.time < b.time; });
                mt.saveMarkers();
                dragMarker = -1;
            }
            if (dragSel)
            {
                dragSel = false;
                if (std::abs (selB - selA) > 4.0f) mt.setLoop (xToTime (juce::jmin (selA, selB)), xToTime (juce::jmax (selA, selB)), true);
                mt.saveMarkers();
                repaint();
            }
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            const int i = markerAt (e.position.x);
            if (i >= 0) rename (i);
        }

        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
        {
            if (e.mods.isCommandDown() || e.mods.isCtrlDown())
            {
                const double anchor = xToTime (e.position.x);
                zoomLen = juce::jlimit (0.25, length(), viewLen() * (w.deltaY > 0 ? 0.75 : 1.33));
                viewStart = juce::jlimit (0.0, juce::jmax (0.0, length() - zoomLen), anchor - (e.position.x - area().getX()) / area().getWidth() * zoomLen);
            }
            else viewStart = juce::jlimit (0.0, juce::jmax (0.0, length() - viewLen()), viewStart - (w.deltaY + w.deltaX) * viewLen() * 0.2);
            repaint();
        }

        /** Zoom (boutons + / −) centré sur le curseur ; factor < 1 : zoom avant. 0 : toute la prise. */
        void zoomBy (double factor)
        {
            if (factor <= 0.0) { zoomLen = 0.0; viewStart = 0.0; repaint(); return; }
            const double centre = mt.getState() == MultitrackRecorder::State::stopped && mt.getStartPointSeconds() <= 0.0
                                    ? viewStart + viewLen() * 0.5 : mt.getPositionSeconds();
            zoomLen = juce::jlimit (0.25, length(), viewLen() * factor);
            if (zoomLen >= length() - 1.0e-6) zoomLen = 0.0;
            viewStart = juce::jlimit (0.0, juce::jmax (0.0, length() - viewLen()), centre - viewLen() * 0.5);
            repaint();
        }
        double getZoomLen() const { return zoomLen; }

        void follow()
        {
            const double pos = mt.getPositionSeconds();
            if (zoomLen > 0.0 && (pos < viewStart || pos > viewStart + viewLen() * 0.95)) viewStart = juce::jmax (0.0, pos - viewLen() * 0.05);
            repaint();
        }

    private:
        void locateTo (double t)
        {
            t = juce::jlimit (0.0, length(), t);
            if (mt.getState() == MultitrackRecorder::State::playing) mt.locate (t);
            else if (mt.getState() == MultitrackRecorder::State::stopped) mt.locate (t);   // départ de la prochaine lecture
            repaint();
        }
        void rename (int i)
        {
            auto* w = new juce::AlertWindow (BAL_TR ("Marqueur"), BAL_TR ("Nom du marqueur"), juce::MessageBoxIconType::NoIcon);
            w->addTextEditor ("name", mt.markers[(size_t) i].name);
            w->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
            w->addButton (BAL_TR ("Annuler"), 0, juce::KeyPress (juce::KeyPress::escapeKey));
            w->enterModalState (true, juce::ModalCallbackFunction::create ([this, w, i] (int r)
            {
                if (r == 1 && juce::isPositiveAndBelow (i, (int) mt.markers.size())) { mt.markers[(size_t) i].name = w->getTextEditorContents ("name"); mt.saveMarkers(); repaint(); }
            }), true);
        }

        MultitrackRecorder& mt;
        double viewStart = 0.0, zoomLen = 0.0;
        int dragMarker = -1;
        bool dragSel = false;
        float selA = 0, selB = 0;
    };

    //==========================================================================
    MultitrackPanel::MultitrackPanel (Session& s) : session (s), mt (*s.multitrack)
    {
        setButtonStyle (recBtn, "danger");
        setButtonStyle (playBtn, "go");
        recBtn.onClick = [this] { record(); };
        playBtn.onClick = [this] { playOrStop(); };
        stopBtn.onClick = [this] { stop(); };
        folderBtn.onClick = [this] { chooseFolder(); };
        revealBtn.onClick = [this]
        {
            auto f = mt.getCurrentTake().exists() ? mt.getCurrentTake() : mt.folder;
            if (! f.exists()) f.createDirectory();
            f.revealToUser();
        };
        for (auto* b : std::initializer_list<juce::Component*> { &recBtn, &playBtn, &stopBtn, &folderBtn, &revealBtn }) addAndMakeVisible (b);
        for (auto* b : { &recBtn, &playBtn, &stopBtn }) setLearnable (*b);

        counter.setFont (monoFont (30.0f));
        counter.setJustificationType (juce::Justification::centred);
        counter.setColour (juce::Label::textColourId, col::yellow);
        addAndMakeVisible (counter);
        takeInfo.setFont (uiFont (12.5f));
        takeInfo.setColour (juce::Label::textColourId, col::dim);
        takeInfo.setJustificationType (juce::Justification::centred);
        addAndMakeVisible (takeInfo);
        diskLabel.setFont (uiFont (12.0f));
        diskLabel.setColour (juce::Label::textColourId, col::dim);
        diskLabel.setJustificationType (juce::Justification::centredRight);
        addAndMakeVisible (diskLabel);

        styleCaption (cEngine, BAL_TR ("MOTEUR AUDIO")); styleCaption (cTracks, BAL_TR ("NOMBRE DE PISTES")); styleCaption (cFormat, "FORMAT WAV");
        styleCaption (cTake, BAL_TR ("NOM DE LA PRISE")); styleCaption (cTakes, BAL_TR ("PRISE À RELIRE"));
        styleCaption (listCaption, BAL_TR ("PISTES"));
        listCaption.setTooltip (BAL_TR ("Glissez des fichiers audio ou un dossier sur les pistes pour relire un multipiste déjà enregistré"));
        dropHint.setText (BAL_TR ("Glissez ici des fichiers audio ou un dossier pour relire un multipiste existant"), juce::dontSendNotification);
        dropHint.setFont (uiFont (13.0f));
        dropHint.setColour (juce::Label::textColourId, col::dim);
        dropHint.setMinimumHorizontalScale (0.7f);
        addAndMakeVisible (dropHint);
        styleCaption (hdrName, BAL_TR ("NOM (inscrit dans le WAV)"));
        styleCaption (hdrIn, BAL_TR ("ENTRÉE CARTE SON (REC)"));
        styleCaption (hdrOut, BAL_TR ("SORTIE CARTE SON (LECTURE)"));
        styleCaption (hdrLevel, BAL_TR ("NIVEAU"));
        for (auto* l : { &cEngine, &cTracks, &cFormat, &cTake, &cTakes, &listCaption, &hdrName, &hdrIn, &hdrOut, &hdrLevel }) addAndMakeVisible (l);
        timeline = std::make_unique<TakeTimeline> (mt);
        addAndMakeVisible (*timeline);
        loopBtn.setClickingTogglesState (true);
        loopBtn.onClick = [this]
        {
            if (mt.getLoopEnd() <= mt.getLoopStart())
            {
                loopBtn.setToggleState (false, juce::dontSendNotification);
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, BAL_TR ("Boucle"), BAL_TR ("Glissez dans la moitié basse de la timeline pour choisir la portion à boucler."));
                return;
            }
            mt.setLoop (mt.getLoopStart(), mt.getLoopEnd(), loopBtn.getToggleState());
            mt.saveMarkers();
        };
        markerBtn.onClick = [this] { mt.addMarker (mt.getPositionSeconds()); timeline->repaint(); };
        prevMarkerBtn.onClick = [this] { gotoMarker (-1); };
        nextMarkerBtn.onClick = [this] { gotoMarker (1); };
        toStartBtn.onClick = [this] { mt.locate (0.0); };
        for (auto* b : { &loopBtn, &markerBtn, &prevMarkerBtn, &nextMarkerBtn, &toStartBtn })
        {
            addAndMakeVisible (b);
            setLearnable (*b);
        }
        zoomInBtn.onClick = [this] { timeline->zoomBy (0.5); };
        zoomOutBtn.onClick = [this] { timeline->zoomBy (2.0); };
        zoomFitBtn.onClick = [this] { timeline->zoomBy (0.0); };
        zoomInBtn.setTooltip (BAL_TR ("Zoom avant sur la forme d'onde (Ctrl + molette)"));
        zoomOutBtn.setTooltip (BAL_TR ("Zoom arrière (Ctrl + molette)"));
        zoomFitBtn.setTooltip (BAL_TR ("Afficher toute la prise"));
        for (auto* b : { &zoomInBtn, &zoomOutBtn, &zoomFitBtn }) addAndMakeVisible (b);
        gridBtn.onClick = [this] { showPatchGrid(); };
        resetBtn.onClick = [this] { resetMultitrack(); };
        addAndMakeVisible (gridBtn); addAndMakeVisible (resetBtn);
        setWantsKeyboardFocus (true);

        for (int n = 1; n <= MultitrackRecorder::maxTracks; ++n) tracksBox.addItem (juce::String (n) + (n == 1 ? BAL_TR (" piste") : BAL_TR (" pistes")), n);
        tracksBox.setSelectedId (mt.getNumTracks(), juce::dontSendNotification);
        tracksBox.onChange = [this] { mt.setNumTracks (tracksBox.getSelectedId()); session.markDirty(); rebuildRows(); };
        formatBox.addItem (BAL_TR ("WAV 24 bits"), 24);
        formatBox.addItem (BAL_TR ("WAV 32 bits flottant"), 32);
        formatBox.setSelectedId (mt.bitDepth, juce::dontSendNotification);
        formatBox.onChange = [this] { mt.bitDepth = formatBox.getSelectedId(); session.markDirty(); };
        engineBox.onChange = [this]
        {
            auto e = session.getEngines();
            const int i = engineBox.getSelectedItemIndex();
            if (juce::isPositiveAndBelow (i, (int) e.size())) { mt.stop(); mt.engineId = e[(size_t) i]->getId(); session.markDirty(); rebuildRows(); }
        };
        takeName.setText (mt.takeName, false);
        takeName.setTextToShowWhenEmpty (BAL_TR ("ex. Balance groupe"), col::faint);
        takeName.onTextChange = [this] { mt.takeName = takeName.getText(); session.markDirty(); };
        takesBox.setTextWhenNothingSelected (BAL_TR ("(aucune prise)"));
        takesBox.onChange = [this]
        {
            if (takesBox.getSelectedId() == assignedItemId)
            {
                if (mt.getState() == MultitrackRecorder::State::stopped)
                    takeInfo.setText (BAL_TR ("Fichiers glissés-déposés : ") + juce::String (mt.numAssignedFiles()) + BAL_TR (" pistes"), juce::dontSendNotification);
                return;
            }
            const int i = takesBox.getSelectedId() - 1;
            if (juce::isPositiveAndBelow (i, takes.size()) && mt.getState() == MultitrackRecorder::State::stopped)
                takeInfo.setText (BAL_TR ("Prise : ") + takes[i].getFileName() + juce::String::fromUTF8 ("  ·  ") + juce::String (MultitrackRecorder::takeFiles (takes[i]).size()) + BAL_TR (" pistes"),
                                  juce::dontSendNotification);
        };
        for (auto* c : std::initializer_list<juce::Component*> { &engineBox, &tracksBox, &formatBox, &takeName, &takesBox }) addAndMakeVisible (c);

        armAll.onClick = [this] { for (int i = 0; i < mt.getNumTracks(); ++i) mt.tracks[(size_t) i].armed = true; for (auto* r : rows) r->sync(); };
        armNone.onClick = [this] { for (int i = 0; i < mt.getNumTracks(); ++i) mt.tracks[(size_t) i].armed = false; for (auto* r : rows) r->sync(); };
        inputsSeq.onClick = [this] { for (int i = 0; i < mt.getNumTracks(); ++i) { mt.tracks[(size_t) i].input = i; mt.tracks[(size_t) i].output = i; } rebuildRows(); };
        namesFromTake.onClick = [this]
        {
            const int i = takesBox.getSelectedId() - 1;
            if (juce::isPositiveAndBelow (i, takes.size())) { mt.loadNamesFromTake (takes[i]); rebuildRows(); }
        };
        inputsSeq.setTooltip (BAL_TR ("Piste N = entrée N et destination N"));
        namesFromTake.setTooltip (BAL_TR ("Reprendre les noms de piste inscrits dans les fichiers de la prise sélectionnée"));
        for (auto* b : { &armAll, &armNone, &inputsSeq, &namesFromTake }) addAndMakeVisible (b);

        viewport.setViewedComponent (&rowsHolder, false);
        viewport.setScrollBarsShown (true, false);
        addAndMakeVisible (viewport);

        mt.addChangeListener (this);
        session.addChangeListener (this);
        refreshEngines();
        refreshTakes();
        rebuildRows();
        startTimerHz (25);
    }

    MultitrackPanel::~MultitrackPanel()
    {
        mt.removeChangeListener (this);
        session.removeChangeListener (this);
    }

    void MultitrackPanel::refreshEngines()
    {
        engineBox.clear (juce::dontSendNotification);
        int i = 0;
        for (auto* e : session.getEngines())
        {
            engineBox.addItem (e->name, ++i);
            if (e->getId() == mt.engineId) engineBox.setSelectedId (i, juce::dontSendNotification);
        }
    }

    void MultitrackPanel::refreshTakes()
    {
        const auto previous = takesBox.getText();
        const bool wasAssigned = takesBox.getSelectedId() == assignedItemId;
        takes = mt.listTakes();
        takesBox.clear (juce::dontSendNotification);
        if (mt.hasAssignedFiles())
        {
            takesBox.addItem (BAL_TR ("Fichiers glissés-déposés (") + juce::String (mt.numAssignedFiles()) + BAL_TR (" pistes)"), assignedItemId);
            if (! takes.isEmpty()) takesBox.addSeparator();
        }
        for (int i = 0; i < takes.size(); ++i) takesBox.addItem (takes[i].getFileName(), i + 1);
        if (mt.hasAssignedFiles() && (wasAssigned || mt.isPlayingAssigned() || takes.isEmpty()))
        {
            takesBox.setSelectedId (assignedItemId, juce::sendNotificationSync);
            return;
        }
        int sel = 0;
        for (int i = 0; i < takes.size(); ++i)
            if (takes[i] == mt.getLastRecordedTake() || takes[i].getFileName() == previous) { sel = i; if (takes[i] == mt.getLastRecordedTake()) break; }
        if (! takes.isEmpty()) takesBox.setSelectedId (sel + 1, juce::sendNotificationSync);
    }

    void MultitrackPanel::showPatchGrid()
    {
        juce::Component::SafePointer<MultitrackPanel> sp (this);
        auto grid = std::make_unique<MultitrackPatchGrid> (session, mt, [sp] { if (sp != nullptr) sp->rebuildRows(); });
        auto* vp = new juce::Viewport();
        const int w = juce::jmin (grid->getWidth() + 14, 1500), h = juce::jmin (grid->getHeight() + 14, 860);
        vp->setViewedComponent (grid.release(), true);
        vp->setSize (w, h);
        juce::DialogWindow::LaunchOptions o;
        o.content.setOwned (vp);
        o.dialogTitle = BAL_TR ("Multipiste : grille de patch");
        o.dialogBackgroundColour = col::panel;
        o.escapeKeyTriggersCloseButton = true;
        o.useNativeTitleBar = true;
        o.resizable = true;
        o.componentToCentreAround = this;
        o.launchAsync();
    }

    void MultitrackPanel::resetMultitrack()
    {
        juce::Component::SafePointer<MultitrackPanel> sp (this);
        juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, BAL_TR ("Réinitialiser le multipiste"),
            BAL_TR ("Revenir à l'état d'origine : 32 pistes « Piste n », entrées et sorties 1 → 1, fichiers glissés retirés, boucle et marqueurs effacés, curseur au début.\n\nLes fichiers déjà enregistrés sur le disque ne sont pas effacés."),
            BAL_TR ("Réinitialiser"), BAL_TR ("Annuler"), nullptr,
            juce::ModalCallbackFunction::create ([sp] (int ok)
            {
                if (ok != 1 || sp == nullptr) return;
                sp->mt.resetToDefaults();
                sp->session.markDirty();
                sp->takeName.setText ({}, false);
                sp->timeline->zoomBy (0.0);
                sp->rebuildRows();
                sp->refreshTakes();
                sp->updateTransport();
            }));
    }

    void MultitrackPanel::rebuildRows()
    {
        rows.clear();
        auto* e = session.findEngine (mt.engineId);
        const auto ins = e ? session.getPlannedChannelNames (*e, false) : juce::StringArray();
        const auto outs = e ? session.getPlannedChannelNames (*e, true) : juce::StringArray();
        for (int i = 0; i < mt.getNumTracks(); ++i)
        {
            auto* r = rows.add (new TrackRow (*this, i));
            r->fillChannels (ins, outs);
            rowsHolder.addAndMakeVisible (r);
        }
        tracksBox.setSelectedId (mt.getNumTracks(), juce::dontSendNotification);
        resized();
    }

    void MultitrackPanel::chooseFolder()
    {
        chooser = std::make_unique<juce::FileChooser> (BAL_TR ("Dossier des prises multipistes"), mt.folder);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [this] (const juce::FileChooser& fc)
        {
            const auto f = fc.getResult();
            if (f == juce::File()) return;
            mt.folder = f;
            session.markDirty();
            refreshTakes();
        });
    }

    //==========================================================================
    void MultitrackPanel::record()
    {
        if (mt.getState() == MultitrackRecorder::State::recording) { stop(); return; }
        juce::String err;
        if (! mt.startRecording (err))
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, BAL_TR ("Multipiste"), err);
        updateTransport();
    }

    void MultitrackPanel::playOrStop()
    {
        if (mt.getState() != MultitrackRecorder::State::stopped) { stop(); return; }
        if (takesBox.getSelectedId() == assignedItemId)
        {
            juce::String err;
            if (! mt.startPlaybackAssigned (err))
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, BAL_TR ("Multipiste"), err);
            rebuildRows();
            updateTransport();
            return;
        }
        const int i = takesBox.getSelectedId() - 1;
        if (! juce::isPositiveAndBelow (i, takes.size()))
        {
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, BAL_TR ("Multipiste"), BAL_TR ("Enregistrez d'abord une prise, choisissez le dossier des prises, ou glissez des fichiers audio sur les pistes."));
            return;
        }
        juce::String err;
        if (! mt.startPlayback (takes[i], err))
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, BAL_TR ("Multipiste"), err);
        rebuildRows();   // noms relus depuis les fichiers
        updateTransport();
    }

    void MultitrackPanel::stop()
    {
        const bool wasRec = mt.getState() == MultitrackRecorder::State::recording;
        mt.stop();
        if (wasRec) refreshTakes();
        updateTransport();
    }

    void MultitrackPanel::updateTransport()
    {
        const auto st = mt.getState();
        recBtn.setToggleState (st == MultitrackRecorder::State::recording, juce::dontSendNotification);
        playBtn.setToggleState (st == MultitrackRecorder::State::playing, juce::dontSendNotification);
        recBtn.setButtonText (st == MultitrackRecorder::State::recording ? BAL_TR ("EN REC") : juce::String ("REC"));
        for (auto* c : std::initializer_list<juce::Component*> { &engineBox, &tracksBox, &formatBox, &takeName, &folderBtn, &takesBox })
            c->setEnabled (st == MultitrackRecorder::State::stopped);
        loopBtn.setToggleState (mt.isLoopEnabled(), juce::dontSendNotification);
        repaint (transportArea);
    }

    void MultitrackPanel::changeListenerCallback (juce::ChangeBroadcaster* b)
    {
        if (b == &mt) { updateTransport(); timeline->repaint(); if (mt.getState() == MultitrackRecorder::State::stopped) refreshTakes(); return; }
        if (engineBox.getNumItems() != (int) session.getEngines().size()) refreshEngines();
    }

    void MultitrackPanel::timerCallback()
    {
        const auto st = mt.getState();
        if (++blinkCount >= 12) { blinkCount = 0; blink = ! blink; if (st == MultitrackRecorder::State::recording) repaint(); }
        for (auto* r : rows) r->updateMeter();
        if (st != MultitrackRecorder::State::stopped || timeline->isMouseButtonDown()) timeline->follow();
        else if ((mt.getSelectedTrack() >= 0 && ! mt.isTrackOverviewReady()) || mt.isOverviewBuilding()) timeline->repaint();   // message « calcul en cours »
        const double pos = mt.getPositionSeconds(), len = mt.getTakeLengthSeconds();
        if (st == MultitrackRecorder::State::playing)
        {
            counter.setText (clock (pos) + "  /  " + clock (len), juce::dontSendNotification);
            counter.setColour (juce::Label::textColourId, col::green);
        }
        else if (st == MultitrackRecorder::State::recording)
        {
            counter.setText (clock (pos), juce::dontSendNotification);
            counter.setColour (juce::Label::textColourId, col::red);
            takeInfo.setText (BAL_TR ("Enregistrement : ") + mt.getCurrentTake().getFileName()
                              + (mt.droppedBlocks.load() > 0 ? BAL_TR ("   ·   DISQUE TROP LENT : ") + juce::String (mt.droppedBlocks.load()) + BAL_TR (" blocs perdus") : juce::String()),
                              juce::dontSendNotification);
        }
        else
        {
            counter.setText (clock (mt.getPositionSeconds()), juce::dontSendNotification);
            counter.setColour (juce::Label::textColourId, col::yellow);
        }
        if (mt.lastError.isNotEmpty() && st == MultitrackRecorder::State::playing) takeInfo.setText (mt.lastError, juce::dontSendNotification);

        // espace disque : durée d'enregistrement restante pour les pistes armées
        if (blinkCount == 0)
        {
            int armed = 0;
            for (int i = 0; i < mt.getNumTracks(); ++i) armed += mt.tracks[(size_t) i].armed ? 1 : 0;
            auto* e = session.findEngine (mt.engineId);
            const double sr = e ? juce::jmax (8000.0, e->getSampleRate()) : 48000.0;
            const double bytesPerSec = juce::jmax (1, armed) * sr * (mt.bitDepth / 8.0);
            const double freeBytes = (double) mt.getFreeDiskBytes();
            diskLabel.setText (juce::String (freeBytes / 1.0e9, 1) + BAL_TR (" Go libres  ·  env. ") + juce::String ((int) (freeBytes / bytesPerSec / 60.0))
                               + BAL_TR (" min avec ") + juce::String (armed) + BAL_TR (" pistes armées  ·  ") + mt.folder.getFullPathName(), juce::dontSendNotification);
        }
    }

    //==========================================================================
    void MultitrackPanel::paint (juce::Graphics& g)
    {
        auto t = transportArea.toFloat();
        g.setColour (col::panel);
        g.fillRoundedRectangle (t, 8.0f);
        g.setColour (mt.getState() == MultitrackRecorder::State::recording && blink ? col::red : col::line);
        g.drawRoundedRectangle (t.reduced (0.5f), 8.0f, mt.getState() == MultitrackRecorder::State::recording ? 2.0f : 1.0f);

        auto list = viewport.getBounds().toFloat().expanded (4.0f, 4.0f);
        g.setColour (col::bg.darker (0.1f));
        g.fillRoundedRectangle (list, 6.0f);
    }

    int MultitrackPanel::trackAt (int y) const
    {
        if (rows.isEmpty()) return 0;
        const int yy = y - viewport.getY() + viewport.getViewPositionY();
        if (y < viewport.getY()) return 0;
        for (int i = 0; i < rows.size(); ++i)
            if (yy < rows[i]->getBottom()) return i;
        return rows.size();   // sous la dernière piste : on ajoute à la suite
    }

    bool MultitrackPanel::isInterestedInFileDrag (const juce::StringArray& files)
    {
        if (liveLocked.load()) return false;
        for (auto& f : files)
            if (juce::File (f).isDirectory() || MultitrackRecorder::isAudioFile (juce::File (f))) return true;
        return false;
    }

    void MultitrackPanel::fileDragMove (const juce::StringArray&, int, int y)
    {
        const int t = trackAt (y);
        if (t != dropTrack) { dropTrack = t; repaint(); }
    }

    void MultitrackPanel::filesDropped (const juce::StringArray& files, int, int y)
    {
        const int first = trackAt (y);
        dropTrack = -2;
        if (mt.getState() == MultitrackRecorder::State::recording)
        {
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, BAL_TR ("Multipiste"), BAL_TR ("Arrêtez l'enregistrement avant de glisser des fichiers."));
            repaint();
            return;
        }
        const bool wasPlaying = mt.getState() == MultitrackRecorder::State::playing;
        mt.stop();
        // une nouvelle série commence vide, sauf si on complète des fichiers déjà glissés
        if (takesBox.getSelectedId() != assignedItemId) mt.clearAssignedFiles();
        juce::StringArray skipped;
        const int n = mt.assignFiles (files, first, skipped);
        session.markDirty();
        rebuildRows();
        refreshTakes();
        takesBox.setSelectedId (assignedItemId, juce::sendNotificationSync);
        if (n > 0 && wasPlaying) playOrStop();
        updateTransport();
        if (! skipped.isEmpty())
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, BAL_TR ("Multipiste"),
                BAL_TR ("Fichiers ignorés (illisibles ou au-delà de 64 pistes) :\n") + skipped.joinIntoString ("\n"));
        repaint();
    }

    void MultitrackPanel::paintOverChildren (juce::Graphics& g)
    {
        if (dropTrack >= -1)
        {
            // glisser en cours : liseré sur la liste et repère de la piste de départ
            auto list = viewport.getBounds().toFloat().expanded (3.0f);
            g.setColour (col::accent.withAlpha (0.12f));
            g.fillRoundedRectangle (list, 6.0f);
            g.setColour (col::accent);
            g.drawRoundedRectangle (list, 6.0f, 2.5f);
            int yLine = viewport.getY();
            if (juce::isPositiveAndBelow (dropTrack, rows.size()))
                yLine = viewport.getY() + rows[dropTrack]->getY() - viewport.getViewPositionY();
            else if (! rows.isEmpty())
                yLine = viewport.getY() + rows.getLast()->getBottom() - viewport.getViewPositionY();
            yLine = juce::jlimit (viewport.getY(), viewport.getBottom() - 2, yLine);
            g.fillRect (viewport.getX(), yLine - 1, viewport.getWidth(), 3);
            g.setFont (uiFont (15.0f, true));
            const auto msg = BAL_TR ("Déposer : fichiers à partir de la piste ") + juce::String (juce::jmin (dropTrack, MultitrackRecorder::maxTracks - 1) + 1);
            auto tag = juce::Rectangle<int> (viewport.getX() + 8, juce::jmin (yLine + 4, viewport.getBottom() - 28), 420, 24);
            g.setColour (col::bg.withAlpha (0.9f)); g.fillRoundedRectangle (tag.toFloat(), 5.0f);
            g.setColour (col::accent); g.drawText (msg, tag.reduced (8, 0), juce::Justification::centredLeft);
        }

        // pastille d'enregistrement sur le bouton REC (clignote pendant l'enregistrement)
        auto rb = recBtn.getBounds().toFloat();
        const bool on = mt.getState() == MultitrackRecorder::State::recording;
        g.setColour (on && blink ? juce::Colours::white : juce::Colour (0xffffd0cc));
        g.fillEllipse (juce::Rectangle<float> (16.0f, 16.0f).withCentre ({ rb.getX() + 30.0f, rb.getCentreY() }));
    }

    void MultitrackPanel::resized()
    {
        auto r = getLocalBounds().reduced (4);
        transportArea = r.removeFromTop (138);
        auto t = transportArea.reduced (14, 12);

        // ligne 1 : transport + compteur
        auto row1 = t.removeFromTop (58);
        recBtn.setBounds (row1.removeFromLeft (150).reduced (0, 2));
        row1.removeFromLeft (8);
        playBtn.setBounds (row1.removeFromLeft (150).reduced (0, 2));
        row1.removeFromLeft (8);
        stopBtn.setBounds (row1.removeFromLeft (110).reduced (0, 2));
        row1.removeFromLeft (16);
        auto right = row1.removeFromRight (juce::jmin (560, row1.getWidth() / 2));
        auto tk = right.removeFromLeft (right.getWidth() - 200);
        cTakes.setBounds (tk.removeFromTop (14));
        takesBox.setBounds (tk.removeFromTop (30));
        right.removeFromLeft (8);
        folderBtn.setBounds (right.removeFromLeft (96).withTrimmedTop (14).withHeight (30));
        right.removeFromLeft (4);
        revealBtn.setBounds (right.withTrimmedTop (14).withHeight (30));
        auto cc = row1;
        counter.setBounds (cc.removeFromTop (36));
        takeInfo.setBounds (cc);

        t.removeFromTop (8);

        // ligne 2 : réglages
        auto row2 = t;
        auto field = [&] (int w, juce::Label& l, juce::Component& c)
        {
            auto a = row2.removeFromLeft (w);
            row2.removeFromLeft (12);
            l.setBounds (a.removeFromTop (14));
            c.setBounds (a.withHeight (30));
        };
        field (170, cEngine, engineBox);
        field (130, cTracks, tracksBox);
        field (170, cFormat, formatBox);
        field (240, cTake, takeName);

        r.removeFromTop (8);
        auto tlRow = r.removeFromTop (150);
        auto tlButtons = tlRow.removeFromLeft (128);
        loopBtn.setBounds (tlButtons.removeFromTop (36).reduced (0, 2));
        markerBtn.setBounds (tlButtons.removeFromTop (36).reduced (0, 2));
        auto nav = tlButtons.removeFromTop (36).reduced (0, 2);
        const int nw = nav.getWidth() / 3;
        toStartBtn.setBounds (nav.removeFromLeft (nw).reduced (1, 0));
        prevMarkerBtn.setBounds (nav.removeFromLeft (nw).reduced (1, 0));
        nextMarkerBtn.setBounds (nav.reduced (1, 0));
        {
            auto z = tlButtons.removeFromTop (36).reduced (0, 2);
            const int zw = z.getWidth() / 3;
            zoomOutBtn.setBounds (z.removeFromLeft (zw).reduced (1, 0));
            zoomInBtn.setBounds (z.removeFromLeft (zw).reduced (1, 0));
            zoomFitBtn.setBounds (z.reduced (1, 0));
        }
        tlRow.removeFromLeft (8);
        timeline->setBounds (tlRow);
        r.removeFromTop (8);
        auto bar = r.removeFromTop (30);
        listCaption.setBounds (bar.removeFromLeft (80));
        resetBtn.setBounds (bar.removeFromRight (140).reduced (2, 2)); bar.removeFromRight (2);
        gridBtn.setBounds (bar.removeFromRight (160).reduced (2, 2)); bar.removeFromRight (6);
        for (auto* b : { &namesFromTake, &inputsSeq, &armNone, &armAll }) { b->setBounds (bar.removeFromRight (130).reduced (2, 2)); bar.removeFromRight (2); }
        dropHint.setBounds (bar.reduced (8, 0));
        diskLabel.setBounds (r.removeFromBottom (20));
        {
            // en-têtes alignés sur les colonnes des pistes
            auto h = r.removeFromTop (16).reduced (8, 0);
            h.removeFromLeft (4 + 38 + 52 + 6);
            const int nameW = juce::jmax (180, (h.getWidth() - 8) / 4);
            hdrName.setBounds (h.removeFromLeft (nameW)); h.removeFromLeft (8);
            hdrIn.setBounds (h.removeFromLeft (170)); h.removeFromLeft (22);
            hdrOut.setBounds (h.removeFromLeft (190)); h.removeFromLeft (8);
            hdrLevel.setBounds (h.removeFromLeft (100));
        }
        r.removeFromBottom (4);
        viewport.setBounds (r.reduced (4));
        const int rowH = 36;
        rowsHolder.setSize (viewport.getWidth() - viewport.getScrollBarThickness(), rows.size() * rowH);
        for (int i = 0; i < rows.size(); ++i) rows[i]->setBounds (0, i * rowH, rowsHolder.getWidth(), rowH);
    }
}

namespace bal::ui
{
    bool MultitrackPanel::isLiveAllowedAt (juce::Point<int> p) const
    {
        for (auto* c : std::initializer_list<const juce::Component*> { &recBtn, &playBtn, &stopBtn, &takesBox, &revealBtn, timeline.get(),
                                                                      &loopBtn, &markerBtn, &prevMarkerBtn, &nextMarkerBtn, &toStartBtn,
                                                                      &zoomInBtn, &zoomOutBtn, &zoomFitBtn })
            if (c != nullptr && screenHit (*c, p)) return true;
        for (auto* r : rows) if (r->isLiveAllowedAt (p)) return true;
        return screenHit (const_cast<juce::Viewport&> (viewport).getVerticalScrollBar(), p);
    }

    void MultitrackPanel::gotoMarker (int dir)
    {
        const double pos = mt.getPositionSeconds();
        if (dir < 0)
        {
            for (auto it = mt.markers.rbegin(); it != mt.markers.rend(); ++it)
                if (it->time < pos - 0.5) { mt.locate (it->time); return; }
            mt.locate (0.0);
        }
        else
            for (auto& m : mt.markers) if (m.time > pos + 0.05) { mt.locate (m.time); return; }
    }

    bool MultitrackPanel::keyPressed (const juce::KeyPress& k)
    {
        if (k.getTextCharacter() == 'm' || k.getTextCharacter() == 'M') { mt.addMarker (mt.getPositionSeconds()); timeline->repaint(); return true; }
        if (k.isKeyCode (juce::KeyPress::spaceKey)) { playOrStop(); return true; }
        if (k == juce::KeyPress (juce::KeyPress::leftKey, juce::ModifierKeys::altModifier, 0))  { gotoMarker (-1); return true; }
        if (k == juce::KeyPress (juce::KeyPress::rightKey, juce::ModifierKeys::altModifier, 0)) { gotoMarker (1); return true; }
        return false;
    }
}
