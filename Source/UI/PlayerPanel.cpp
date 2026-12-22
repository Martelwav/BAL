#include "PlayerPanel.h"
#include "Shortcuts.h"
#include "LiveLock.h"
#include "../BalBranding.h"
#include "../Core/PluginRunner.h"
#include "AppSettings.h"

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
            setTooltip (BAL_TR ("Clic : place la tête de lecture (pendant la lecture : saut immédiat ; sinon « Écouter » part de là). Glissez les repères E / S, et les poignées carrées en haut pour les fondus d'entrée / de sortie. Double-clic : tout le fichier. Ctrl + molette ou + / − : zoom ; molette : défiler."));
            zoomInBtn.onClick = [this] { zoomAround (viewStart + viewLength() * 0.5, 0.5); };
            zoomOutBtn.onClick = [this] { zoomAround (viewStart + viewLength() * 0.5, 2.0); };
            zoomFitBtn.onClick = [this] { zoom = 1.0; viewStart = 0.0; repaint(); };
            zoomInBtn.setTooltip (BAL_TR ("Zoom avant (Ctrl + molette)"));
            zoomOutBtn.setTooltip (BAL_TR ("Zoom arrière (Ctrl + molette)"));
            zoomFitBtn.setTooltip (BAL_TR ("Afficher tout le fichier"));
            for (auto* b : { &zoomInBtn, &zoomOutBtn, &zoomFitBtn }) addAndMakeVisible (b);
            volBtn.setButtonText (BAL_TR ("Volume"));
            volBtn.setClickingTogglesState (true);
            volBtn.setColour (juce::TextButton::buttonOnColourId, col::yellow);
            volBtn.setTooltip (BAL_TR ("Automation de volume : clic = ajouter un point, glisser = déplacer, double-clic ou clic droit sur un point = supprimer"));
            volBtn.onClick = [this] { repaint(); };
            addAndMakeVisible (volBtn);
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (4, 0).removeFromTop (30).withTrimmedTop (2);
            zoomFitBtn.setBounds (r.removeFromRight (52)); r.removeFromRight (3);
            zoomOutBtn.setBounds (r.removeFromRight (34)); r.removeFromRight (3);
            zoomInBtn.setBounds (r.removeFromRight (34));
            r.removeFromRight (8);
            volBtn.setBounds (r.removeFromRight (90));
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
            cursor = -1.0;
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
            // fondus d'entrée / de sortie dessinés sur la forme d'onde, poignées carrées en haut
            {
                const double endT = cue->outPoint > 0 ? juce::jmin (cue->outPoint, len) : len;
                const float xfi = timeToX (cue->inPoint + cue->fadeIn), xfo = timeToX (endT - cue->fadeOut);
                auto shade = [&] (float xa, float xb, bool rising)
                {
                    if (xb - xa < 0.5f) return;
                    juce::Path p;
                    p.startNewSubPath (xa, area.getY());
                    p.lineTo (xb, area.getY());
                    if (rising) { p.lineTo (xa, area.getBottom()); }
                    else        { p.lineTo (xb, area.getBottom()); }
                    p.closeSubPath();
                    g.setColour (col::bg.withAlpha (0.55f));
                    g.fillPath (p);
                    g.setColour (col::text.withAlpha (0.8f));
                    if (rising) g.drawLine (xa, area.getBottom(), xb, area.getY(), 1.6f);
                    else        g.drawLine (xa, area.getY(), xb, area.getBottom(), 1.6f);
                };
                if (cue->fadeIn > 0.0)  shade (xin, xfi, true);
                if (cue->fadeOut > 0.0) shade (xfo, xout, false);
                auto handle = [&] (float x, bool active)
                {
                    auto h = juce::Rectangle<float> (10.0f, 10.0f).withCentre ({ x, handleY (x) });
                    g.setColour (active ? col::accent : col::text);
                    g.fillRect (h);
                    g.setColour (col::bg);
                    g.drawRect (h, 1.0f);
                };
                if (visible (cue->inPoint + cue->fadeIn)) handle (xfi, dragging == 3);
                if (visible (endT - cue->fadeOut))       handle (xfo, dragging == 4);
                if (dragging == 3 || dragging == 4)
                {
                    g.setColour (col::text);
                    g.setFont (uiFont (11.0f, true));
                    const float x = dragging == 3 ? xfi : xfo;
                    g.drawText (BAL_TR ("fondu ") + juce::String (dragging == 3 ? cue->fadeIn : cue->fadeOut, 2) + " s",
                                juce::Rectangle<int> ((int) x - 60, (int) area.getY() + 12, 120, 14), juce::Justification::centred);
                }
            }
            // curseur d'écoute (hors lecture)
            if (cursor >= 0.0 && visible (cursor) && ! owner.session.player->isPlaying (cue->id))
            {
                g.setColour (col::text.withAlpha (0.8f));
                const float xc = timeToX (cursor);
                for (float y = r.getY(); y < r.getBottom(); y += 6.0f) g.fillRect (xc - 0.75f, y, 1.5f, 3.0f);
            }
            if (visible (cue->inPoint)) marker (xin, col::accent, "E");
            if (visible (cue->outPoint > 0 ? juce::jmin (cue->outPoint, len) : len)) marker (xout, col::red, "S");

            // automation de volume
            const bool volMode = volBtn.getToggleState();
            if (volMode || ! cue->volPoints.empty())
            {
                const auto& pts = cue->volPoints;
                const auto env = envArea();
                if (volMode)
                {
                    g.setColour (col::bg.withAlpha (0.35f));
                    g.fillRect (env);
                    g.setColour (col::yellow.withAlpha (0.25f));
                    const float y0 = dbToY (0.0f);
                    g.drawHorizontalLine ((int) y0, env.getX(), env.getRight());
                    g.setFont (uiFont (10.0f, true));
                    g.drawText ("0 dB", (int) env.getX() + 4, (int) y0 - 12, 40, 11, juce::Justification::left);
                }
                juce::Path p;
                const float step = 2.0f;
                for (float x = env.getX(); x <= env.getRight(); x += step)
                {
                    const float y = dbToY (pts.empty() ? 0.0f : AudioCue::volumeDbAt (pts, xToTime (x)));
                    if (x == env.getX()) p.startNewSubPath (x, y); else p.lineTo (x, y);
                }
                g.setColour (col::yellow.withAlpha (volMode ? 1.0f : 0.55f));
                g.strokePath (p, juce::PathStrokeType (volMode ? 2.0f : 1.4f));
                for (size_t i = 0; i < pts.size(); ++i)
                {
                    const juce::Point<float> c (timeToX (pts[i].t), dbToY (pts[i].db));
                    if (c.x < env.getX() - 6 || c.x > env.getRight() + 6) continue;
                    g.setColour (col::bg);
                    g.fillEllipse (juce::Rectangle<float> (9.0f, 9.0f).withCentre (c));
                    g.setColour ((int) i == volDrag ? col::accent : col::yellow);
                    g.drawEllipse (juce::Rectangle<float> (9.0f, 9.0f).withCentre (c), 2.0f);
                }
                if (volMode && volDrag >= 0 && volDrag < (int) pts.size())
                {
                    const auto& pt = pts[(size_t) volDrag];
                    g.setColour (col::yellow);
                    g.setFont (uiFont (11.0f, true));
                    g.drawText ((pt.db <= AudioCue::volFloorDb + 0.01f ? juce::String ("-inf") : juce::String (pt.db, 1)) + " dB  @ " + formatTime (pt.t),
                                juce::Rectangle<int> ((int) timeToX (pt.t) + 8, (int) dbToY (pt.db) - 16, 140, 14), juce::Justification::left);
                }
            }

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
            if (volBtn.getToggleState()) { volMouseDown (e); return; }
            const double len = thumb.getTotalLength();
            const double endT = cue->outPoint > 0 ? juce::jmin (cue->outPoint, len) : len;
            const float xin = timeToX (cue->inPoint), xout = timeToX (endT);
            const float xfi = timeToX (cue->inPoint + cue->fadeIn), xfo = timeToX (endT - cue->fadeOut);
            // poignées de fondu (carrés en haut de la forme d'onde)
            {
                const float di = e.position.getDistanceFrom ({ xfi, handleY (xfi) }), dfo = e.position.getDistanceFrom ({ xfo, handleY (xfo) });
                if (juce::jmin (di, dfo) <= 10.0f) { dragging = di <= dfo ? 3 : 4; mouseDrag (e); return; }
            }
            // repères E / S : il faut les attraper (drapeau ou trait)
            const float dIn = std::abs (e.position.x - xin), dOut = std::abs (e.position.x - xout);
            if (juce::jmin (dIn, dOut) <= 8.0f || e.mods.isShiftDown())
            {
                dragging = e.mods.isShiftDown() ? 2 : (dIn <= dOut ? 1 : 2);
                mouseDrag (e);
                return;
            }
            // ailleurs : la tête de lecture
            dragging = 5;
            mouseDrag (e);
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (cue != nullptr && volBtn.getToggleState())
            {
                if (volDrag < 0 || volDrag >= (int) cue->volPoints.size()) return;
                auto pts = cue->volPoints;
                const double len = thumb.getTotalLength();
                auto& pt = pts[(size_t) volDrag];
                pt.t = (float) juce::jlimit (0.0, len, xToTime ((float) e.x));
                pt.db = yToDb ((float) e.y);
                // l'ordre des points est conservé : un point ne passe pas devant son voisin
                if (volDrag > 0) pt.t = juce::jmax (pt.t, pts[(size_t) volDrag - 1].t + 0.001f);
                if (volDrag + 1 < (int) pts.size()) pt.t = juce::jmin (pt.t, pts[(size_t) volDrag + 1].t - 0.001f);
                cue->setVolumePoints (pts);
                repaint();
                return;
            }
            if (cue == nullptr || dragging == 0) return;
            const double len = thumb.getTotalLength();
            const double t = juce::jlimit (0.0, len, xToTime ((float) e.x));
            const double out = cue->outPoint > 0 ? cue->outPoint : len;
            if (dragging == 3 || dragging == 4)
            {
                const double dur = juce::jmax (0.0, out - cue->inPoint);
                if (dragging == 3) cue->fadeIn  = juce::jlimit (0.0, juce::jmin (20.0, dur - cue->fadeOut), t - cue->inPoint);
                else               cue->fadeOut = juce::jlimit (0.0, juce::jmin (20.0, dur - cue->fadeIn), out - t);
                if (cue->fadeIn < 0.02) cue->fadeIn = 0.0;
                if (cue->fadeOut < 0.02) cue->fadeOut = 0.0;
                repaint();
                if (onChanged) onChanged();
                return;
            }
            if (dragging == 5)
            {
                cursor = juce::jlimit (cue->inPoint, juce::jmax (cue->inPoint, out - 0.01), t);
                owner.session.player->seekCue (cue->id, cursor);   // en lecture : saut immédiat
                repaint();
                return;
            }
            if (dragging == 1) cue->inPoint = juce::jlimit (0.0, juce::jmax (0.0, out - 0.05), t);
            else cue->outPoint = juce::jlimit (cue->inPoint + 0.05, len, t) >= len - 0.001 ? 0.0 : juce::jlimit (cue->inPoint + 0.05, len, t);
            repaint();
            if (onChanged) onChanged();
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (volDrag >= 0) { volDrag = -1; owner.session.markDirty(); repaint(); return; }
            if (cue != nullptr && dragging == 1) owner.session.player->reload (*cue); // la tête en RAM suit le point d'entrée
            if (cue != nullptr && dragging != 0 && dragging != 5) owner.session.markDirty();
            dragging = 0;
            repaint();
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            if (cue != nullptr && volBtn.getToggleState())
            {
                if (const int i = volPointAt (e.position); i >= 0) removeVolPoint (i);
                return;
            }
            resetPoints();
        }

        /** Position choisie à la souris (temps du fichier), -1 si aucune : « Écouter » part de là. */
        double getCursor() const { return cursor; }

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
        /** Hauteur des poignées de fondu : en haut, sous les boutons zoom / volume quand elles passent dessous. */
        float handleY (float x) const
        {
            const float top = getLocalBounds().toFloat().reduced (2.0f, 14.0f).getY() + 5.0f;
            return x > (float) volBtn.getX() - 8.0f ? (float) volBtn.getBottom() + 8.0f : top;
        }
        juce::Rectangle<float> envArea() const { return getLocalBounds().toFloat().reduced (2.0f, 14.0f).withTrimmedTop (18.0f); }
        static constexpr float envTopDb = 6.0f;
        float dbToY (float db) const
        {
            const auto a = envArea();
            const float n = (juce::jlimit (AudioCue::volFloorDb, envTopDb, db) - AudioCue::volFloorDb) / (envTopDb - AudioCue::volFloorDb);
            return a.getBottom() - n * a.getHeight();
        }
        float yToDb (float y) const
        {
            const auto a = envArea();
            const float n = juce::jlimit (0.0f, 1.0f, (a.getBottom() - y) / juce::jmax (1.0f, a.getHeight()));
            float db = AudioCue::volFloorDb + n * (envTopDb - AudioCue::volFloorDb);
            if (std::abs (db) < 0.6f) db = 0.0f;            // aimant sur 0 dB
            return std::round (db * 10.0f) / 10.0f;
        }
        int volPointAt (juce::Point<float> p) const
        {
            if (cue == nullptr) return -1;
            for (size_t i = 0; i < cue->volPoints.size(); ++i)
                if (juce::Point<float> (timeToX (cue->volPoints[i].t), dbToY (cue->volPoints[i].db)).getDistanceFrom (p) < 8.0f) return (int) i;
            return -1;
        }
        void removeVolPoint (int i)
        {
            auto pts = cue->volPoints;
            if (! juce::isPositiveAndBelow (i, (int) pts.size())) return;
            pts.erase (pts.begin() + i);
            cue->setVolumePoints (pts);
            owner.session.markDirty();
            repaint();
        }
        void volMouseDown (const juce::MouseEvent& e)
        {
            const int i = volPointAt (e.position);
            if (e.mods.isPopupMenu())
            {
                if (i >= 0) { removeVolPoint (i); return; }
                juce::PopupMenu m;
                m.addItem (1, BAL_TR ("Effacer toute l'automation de volume"), ! cue->volPoints.empty());
                m.addItem (2, BAL_TR ("Fondu de sortie sur les 2 dernières secondes"));
                juce::Component::SafePointer<Waveform> sp (this);
                auto c = cue;
                const double len = thumb.getTotalLength();
                m.showMenuAsync ({}, [sp, c, len] (int r)
                {
                    if (sp == nullptr || c == nullptr) return;
                    const double end = c->outPoint > 0 ? c->outPoint : len;
                    if (r == 1) c->setVolumePoints ({});
                    if (r == 2) c->setVolumePoints ({ { (float) juce::jmax (c->inPoint, end - 2.0), 0.0f }, { (float) end, AudioCue::volFloorDb } });
                    if (r > 0) { sp->owner.session.markDirty(); sp->repaint(); }
                });
                return;
            }
            if (i >= 0) { volDrag = i; repaint(); return; }
            // nouveau point sur la courbe à cet endroit (ou à la hauteur cliquée)
            auto pts = cue->volPoints;
            const float t = (float) juce::jlimit (0.0, thumb.getTotalLength(), xToTime (e.position.x));
            if (pts.empty()) pts.push_back ({ 0.0f, 0.0f });   // premier point : la courbe part de 0 dB au début du fichier
            pts.push_back ({ t, yToDb (e.position.y) });
            std::sort (pts.begin(), pts.end(), [] (auto& a, auto& b) { return a.t < b.t; });
            cue->setVolumePoints (pts);
            for (size_t k = 0; k < cue->volPoints.size(); ++k) if (std::abs (cue->volPoints[k].t - t) < 1.0e-6f) volDrag = (int) k;
            owner.session.markDirty();
            repaint();
        }
        juce::TextButton volBtn;
        int volDrag = -1;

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
        int dragging = 0;   // 1 E, 2 S, 3 fondu d'entrée, 4 fondu de sortie, 5 tête de lecture
        double cursor = -1.0;
    };

    //==========================================================================
    class PlayerPanel::CueList : public juce::Component, public juce::DragAndDropTarget, private juce::ListBoxModel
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

        // glisser-déposer interne : pad -> cue list (copie), cue -> cue list (déplacement)
        bool isInterestedInDragSource (const SourceDetails& d) override
        {
            const auto s = d.description.toString();
            return ! liveLocked.load() && (s.startsWith ("pad:") || s.startsWith ("cue:"));
        }
        void itemDragEnter (const SourceDetails& d) override { itemDragMove (d); }
        void itemDragMove (const SourceDetails& d) override
        {
            const auto p = list.getLocalPoint (this, d.localPosition);
            const int ins = juce::jlimit (0, (int) player().cues.size(), list.getInsertionIndexForPosition (p.x, p.y));
            if (ins != dropIndex) { dropIndex = ins; repaint(); }
        }
        void itemDragExit (const SourceDetails&) override { dropIndex = -1; repaint(); }
        void itemDropped (const SourceDetails& d) override
        {
            const auto s = d.description.toString();
            const int ins = dropIndex < 0 ? (int) player().cues.size() : dropIndex;
            dropIndex = -1;
            if (s.startsWith ("pad:"))
            {
                if (auto c = player().copyPadToList (s.fromFirstOccurrenceOf (":", false, false).getIntValue(), ins))
                {
                    update();
                    owner.select (c);
                    list.selectRow (ins);
                }
            }
            else if (s.startsWith ("cue:"))
            {
                const int id = s.fromFirstOccurrenceOf (":", false, false).getIntValue();
                for (int i = 0; i < (int) player().cues.size(); ++i)
                    if (player().cues[(size_t) i]->id == id)
                    {
                        const int to = ins > i ? ins - 1 : ins;
                        if (to != i) player().moveCue (i, to);
                        update();
                        list.selectRow (to);
                        break;
                    }
            }
            repaint();
        }
        void paintOverChildren (juce::Graphics& g) override
        {
            if (dropIndex < 0) return;
            const int y = list.getY() + juce::jlimit (0, list.getHeight() - 2,
                                                      dropIndex < (int) player().cues.size() ? list.getRowPosition (dropIndex, true).getY() : list.getRowPosition ((int) player().cues.size() - 1, true).getBottom());
            g.setColour (col::accent);
            g.fillRoundedRectangle (4.0f, (float) y - 1.5f, (float) getWidth() - 8.0f, 3.0f, 1.5f);
        }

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
        juce::var getDragSourceDescription (const juce::SparseSet<int>& rows) override
        {
            if (liveLocked.load() || rows.isEmpty() || ! juce::isPositiveAndBelow (rows[0], (int) player().cues.size())) return {};
            return "cue:" + juce::String (player().cues[(size_t) rows[0]]->id);
        }
        int dropIndex = -1;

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
            if (c.kind != AudioCue::Kind::file)
            {
                g.setColour (playing ? col::text : col::dim);
                g.setFont (uiFont (13.0f, true));
                const auto t = c.playlistRunning ? juce::String (c.orderPos + 1) + "/" + juce::String ((int) c.order.size())
                                                 : juce::String (c.playlist.size()) + BAL_TR (" titres");
                g.drawText (BAL_TR ("PLAYLIST ") + t, w - 150, 0, 90, h, juce::Justification::centredRight);
            }
            else if (c.media)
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
    //==========================================================================
    // EQ paramétrique 5 bandes + compresseur d'un cue (fenêtre « EQ · Comp »)
    namespace fxdraw
    {
        inline float freqToX (double f, juce::Rectangle<float> r) { return r.getX() + (float) (std::log (f / 20.0) / std::log (1000.0)) * r.getWidth(); }
        inline double xToFreq (float x, juce::Rectangle<float> r) { return 20.0 * std::pow (1000.0, (double) ((x - r.getX()) / r.getWidth())); }
        inline float dbToY (float db, juce::Rectangle<float> r, float range) { return r.getCentreY() - db / range * r.getHeight() * 0.5f; }
        inline void neonStroke (juce::Graphics& g, const juce::Path& p, juce::Colour c, float w = 2.0f)
        {
            g.setColour (c.withAlpha (0.10f)); g.strokePath (p, juce::PathStrokeType (w * 5.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.setColour (c.withAlpha (0.25f)); g.strokePath (p, juce::PathStrokeType (w * 2.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.setColour (c); g.strokePath (p, juce::PathStrokeType (w, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
        inline void panel (juce::Graphics& g, juce::Rectangle<float> r)
        {
            g.setGradientFill (juce::ColourGradient (juce::Colour (0xff10141b), 0, r.getY(), juce::Colour (0xff0b0e13), 0, r.getBottom(), false));
            g.fillRoundedRectangle (r, 6.0f);
            g.setColour (col::neonCyan.withAlpha (0.22f));
            g.drawRoundedRectangle (r, 6.0f, 1.0f);
        }
        inline juce::Colour bandColour (int b)
        {
            static const juce::Colour c[] = { juce::Colour (0xffff5a7a), juce::Colour (0xfff2b53a), juce::Colour (0xff3fe08a), col::neonCyan, col::neonViolet };
            return c[juce::jlimit (0, 4, b)];
        }
    }

    class CueEqGraph : public juce::Component
    {
    public:
        CueEqGraph (std::shared_ptr<AudioCue> c, std::function<void()> changedFn) : cue (std::move (c)), changed (std::move (changedFn)) {}
        int selected = 0;
        std::function<void (int)> onSelect;
        static constexpr float range = 18.0f;

        void paint (juce::Graphics& g) override
        {
            using namespace fxdraw;
            auto r = getLocalBounds().toFloat().reduced (1.0f);
            fxdraw::panel (g, r);
            auto pr = plotArea();
            g.setColour (juce::Colours::white.withAlpha (0.06f));
            for (double f : { 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0 }) g.drawVerticalLine ((int) freqToX (f, pr), pr.getY(), pr.getBottom());
            for (float db : { -12.0f, -6.0f, 6.0f, 12.0f }) g.drawHorizontalLine ((int) dbToY (db, pr, range), pr.getX(), pr.getRight());
            g.setColour (juce::Colours::white.withAlpha (0.14f));
            g.drawHorizontalLine ((int) pr.getCentreY(), pr.getX(), pr.getRight());
            g.setFont (uiFont (10.0f));
            g.setColour (col::faint);
            for (auto [f, t] : { std::pair<double, const char*> { 50.0, "50" }, { 100.0, "100" }, { 200.0, "200" }, { 500.0, "500" }, { 1000.0, "1k" },
                                 { 2000.0, "2k" }, { 5000.0, "5k" }, { 10000.0, "10k" } })
                g.drawText (t, juce::Rectangle<float> (freqToX (f, pr) + 2, pr.getBottom() - 13, 30, 12), juce::Justification::left);
            for (float db : { -12.0f, 12.0f })
                g.drawText ((db > 0 ? "+" : "") + juce::String ((int) db), juce::Rectangle<float> (pr.getX() + 2, dbToY (db, pr, range) - 12, 30, 12), juce::Justification::left);

            const auto& fx = cue->fx;
            const double sr = 48000.0;
            const auto accent = fx.eqOn ? col::neonCyan : col::faint;
            // une courbe fine par bande, puis la courbe totale en néon
            for (int b = 0; b < AudioCue::Processing::numBands; ++b)
            {
                const auto& band = fx.bands[(size_t) b];
                if (! band.on) continue;
                AudioCue::Processing one; one.hpfHz = 20.0f;
                for (auto& x : one.bands) x.on = false;
                one.bands[(size_t) b] = band;
                juce::Path p;
                for (float x = pr.getX(); x <= pr.getRight(); x += 3.0f)
                {
                    const float y = juce::jlimit (pr.getY(), pr.getBottom(), dbToY ((float) one.responseDb (xToFreq (x, pr), sr), pr, range));
                    if (x == pr.getX()) p.startNewSubPath (x, y); else p.lineTo (x, y);
                }
                g.setColour (bandColour (b).withAlpha (fx.eqOn ? (b == selected ? 0.55f : 0.25f) : 0.12f));
                g.strokePath (p, juce::PathStrokeType (1.2f));
            }
            juce::Path p;
            for (float x = pr.getX(); x <= pr.getRight(); x += 2.0f)
            {
                const float y = juce::jlimit (pr.getY(), pr.getBottom(), dbToY ((float) fx.responseDb (xToFreq (x, pr), sr), pr, range));
                if (x == pr.getX()) p.startNewSubPath (x, y); else p.lineTo (x, y);
            }
            {
                juce::Path fill (p);
                fill.lineTo (pr.getRight(), pr.getCentreY()); fill.lineTo (pr.getX(), pr.getCentreY()); fill.closeSubPath();
                g.setGradientFill (juce::ColourGradient (accent.withAlpha (0.20f), 0, pr.getY(), accent.withAlpha (0.02f), 0, pr.getCentreY(), false));
                g.fillPath (fill);
            }
            neonStroke (g, p, accent, 2.0f);

            // passe-haut
            if (fx.hpfHz > 21.0f)
            {
                const float x = freqToX (fx.hpfHz, pr);
                g.setColour (col::faint.withAlpha (0.6f));
                g.drawVerticalLine ((int) x, pr.getY(), pr.getBottom());
                g.setFont (uiFont (10.0f, true));
                g.drawText ("HPF", juce::Rectangle<float> (x + 3, pr.getY() + 2, 30, 12), juce::Justification::left);
            }
            for (int b = 0; b < AudioCue::Processing::numBands; ++b)
            {
                const auto pt = nodePos (b, pr);
                const auto c = fx.bands[(size_t) b].on ? bandColour (b) : col::faint;
                const float rad = b == selected ? 9.0f : 7.0f;
                g.setColour (c.withAlpha (0.22f)); g.fillEllipse (pt.x - rad * 1.8f, pt.y - rad * 1.8f, rad * 3.6f, rad * 3.6f);
                g.setColour (c); g.fillEllipse (pt.x - rad, pt.y - rad, rad * 2, rad * 2);
                if (b == selected) { g.setColour (juce::Colours::white); g.drawEllipse (pt.x - rad, pt.y - rad, rad * 2, rad * 2, 1.5f); }
                g.setColour (juce::Colours::black);
                g.setFont (uiFont (10.0f, true));
                g.drawText (juce::String (b + 1), juce::Rectangle<float> (pt.x - rad, pt.y - rad, rad * 2, rad * 2), juce::Justification::centred);
            }
            g.setColour (col::faint);
            g.setFont (uiFont (10.5f));
            g.drawText (BAL_TR ("glisser : fréquence / gain  ·  molette : largeur (Q)  ·  double-clic : bande on / off"),
                        juce::Rectangle<float> (pr.getX(), r.getY() + 2, pr.getWidth() - 4, 13), juce::Justification::right);
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            drag = hit (e.position);
            if (drag >= 0) select (drag);
        }
        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (drag < 0) return;
            auto pr = plotArea();
            auto& b = cue->fx.bands[(size_t) drag];
            b.freq = (float) juce::jlimit (20.0, 20000.0, fxdraw::xToFreq (e.position.x, pr));
            if (hasGain (b)) b.gainDb = juce::jlimit (-range, range, (pr.getCentreY() - e.position.y) / (pr.getHeight() * 0.5f) * range);
            if (e.mods.isShiftDown() && hasGain (b)) b.gainDb = 0.0f;
            changed();
        }
        void mouseUp (const juce::MouseEvent&) override { drag = -1; }
        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            const int b = hit (e.position);
            if (b < 0) return;
            cue->fx.bands[(size_t) b].on = ! cue->fx.bands[(size_t) b].on;
            select (b);
            changed();
        }
        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
        {
            int b = hit (e.position);
            if (b < 0) b = selected;
            auto& band = cue->fx.bands[(size_t) b];
            band.q = juce::jlimit (0.2f, 12.0f, band.q * (w.deltaY > 0 ? 1.12f : 1.0f / 1.12f));
            select (b);
            changed();
        }

    private:
        static bool hasGain (const AudioCue::Processing::Band& b) { return b.type <= AudioCue::Processing::highShelf; }
        juce::Rectangle<float> plotArea() const { return getLocalBounds().toFloat().reduced (8.0f, 18.0f).withTrimmedBottom (-6.0f); }
        juce::Point<float> nodePos (int b, juce::Rectangle<float> pr) const
        {
            const auto& band = cue->fx.bands[(size_t) b];
            return { fxdraw::freqToX (band.freq, pr), fxdraw::dbToY (hasGain (band) ? band.gainDb : 0.0f, pr, range) };
        }
        int hit (juce::Point<float> p) const
        {
            auto pr = plotArea();
            int best = -1; float bestD = 16.0f;
            for (int b = 0; b < AudioCue::Processing::numBands; ++b)
                if (const float d = p.getDistanceFrom (nodePos (b, pr)); d < bestD) { bestD = d; best = b; }
            return best;
        }
        void select (int b) { selected = b; if (onSelect) onSelect (b); repaint(); }
        std::shared_ptr<AudioCue> cue;
        std::function<void()> changed;
        int drag = -1;
    };

    /** Courbe de transfert du compresseur + point du niveau courant, vumètres entrée / réduction / sortie. */
    class CueCompView : public juce::Component
    {
    public:
        explicit CueCompView (std::shared_ptr<AudioCue> c) : cue (std::move (c)) {}
        float inDb = -100.0f, outDb = -100.0f, grDb = 0.0f, inHold = -100.0f;

        void paint (juce::Graphics& g) override
        {
            using namespace fxdraw;
            auto r = getLocalBounds().toFloat().reduced (1.0f);
            fxdraw::panel (g, r);
            auto area = r.reduced (10.0f, 12.0f);
            auto meters = area.removeFromRight (78.0f);
            area.removeFromRight (8.0f);
            auto pr = area;
            const auto& fx = cue->fx;
            const float lo = -60.0f;
            auto toX = [&] (float db) { return pr.getX() + (db - lo) / -lo * pr.getWidth(); };
            auto toY = [&] (float db) { return pr.getBottom() - (db - lo) / -lo * pr.getHeight(); };
            g.setColour (juce::Colours::white.withAlpha (0.06f));
            for (float d = -48.0f; d < 0.0f; d += 12.0f) { g.drawVerticalLine ((int) toX (d), pr.getY(), pr.getBottom()); g.drawHorizontalLine ((int) toY (d), pr.getX(), pr.getRight()); }
            g.setColour (juce::Colours::white.withAlpha (0.12f));
            g.drawLine (pr.getX(), pr.getBottom(), pr.getRight(), pr.getY(), 1.0f);   // 1:1
            // seuil
            g.setColour (col::accent.withAlpha (0.35f));
            const float tx = toX (fx.threshDb);
            g.drawVerticalLine ((int) tx, pr.getY(), pr.getBottom());
            g.setFont (uiFont (10.0f, true));
            g.drawText (BAL_TR ("SEUIL"), juce::Rectangle<float> (tx + 3, pr.getBottom() - 14, 50, 12), juce::Justification::left);
            const auto accent = fx.compOn ? col::neonViolet : col::faint;
            juce::Path p;
            for (float d = lo; d <= 0.0f; d += 0.5f)
            {
                const float y = juce::jlimit (pr.getY(), pr.getBottom(), toY (fx.compOn ? fx.compOutDb (d) : d));
                if (d == lo) p.startNewSubPath (toX (d), y); else p.lineTo (toX (d), y);
            }
            neonStroke (g, p, accent, 2.0f);
            if (inHold > lo)
            {
                const float x = toX (juce::jmin (0.0f, inHold)), y = juce::jlimit (pr.getY(), pr.getBottom(), toY (fx.compOn ? fx.compOutDb (juce::jmin (0.0f, inHold)) : inHold));
                g.setColour (juce::Colours::white.withAlpha (0.25f)); g.fillEllipse (x - 8, y - 8, 16, 16);
                g.setColour (juce::Colours::white); g.fillEllipse (x - 4, y - 4, 8, 8);
            }
            g.setColour (col::faint);
            g.setFont (uiFont (10.0f));
            g.drawText (BAL_TR ("entrée"), juce::Rectangle<float> (pr.getRight() - 50, pr.getBottom() + 0, 50, 12), juce::Justification::right);
            g.drawText (BAL_TR ("sortie"), juce::Rectangle<float> (pr.getX() + 2, pr.getY(), 50, 12), juce::Justification::left);

            // vumètres néon : entrée, réduction de gain, sortie
            const float w = (meters.getWidth() - 8.0f) / 3.0f;
            auto bar = [&] (juce::Rectangle<float> m, float value01, juce::Colour c, const juce::String& label, const juce::String& val, bool fromTop)
            {
                auto lab = m.removeFromBottom (24.0f);
                g.setColour (juce::Colour (0xff0a0d12)); g.fillRoundedRectangle (m, 3.0f);
                g.setColour (c.withAlpha (0.25f)); g.drawRoundedRectangle (m, 3.0f, 1.0f);
                const float h = m.getHeight() * juce::jlimit (0.0f, 1.0f, value01);
                auto fill = fromTop ? m.withHeight (h) : m.withTrimmedTop (m.getHeight() - h);
                if (h > 0.5f)
                {
                    g.setColour (c.withAlpha (0.18f)); g.fillRoundedRectangle (fill.expanded (2.5f, 0.0f), 3.0f);
                    g.setGradientFill (juce::ColourGradient (c.brighter (0.4f), fill.getCentreX(), fromTop ? fill.getBottom() : fill.getY(),
                                                             c.darker (0.3f), fill.getCentreX(), fromTop ? fill.getY() : fill.getBottom(), false));
                    g.fillRoundedRectangle (fill.reduced (1.5f, 0.0f), 2.0f);
                }
                // graduations
                g.setColour (juce::Colours::white.withAlpha (0.10f));
                for (int k = 1; k < 6; ++k) g.drawHorizontalLine ((int) (m.getY() + m.getHeight() * k / 6.0f), m.getX() + 1, m.getRight() - 1);
                g.setColour (col::dim); g.setFont (uiFont (9.5f, true));
                g.drawText (label, lab.removeFromTop (12.0f), juce::Justification::centred);
                g.setColour (col::text); g.setFont (uiFont (9.5f));
                g.drawText (val, lab, juce::Justification::centred);
            };
            auto dbTxt = [] (float d) { return d <= -99.0f ? juce::String ("-inf") : juce::String (d, 1); };
            const float meterLo = -48.0f;
            auto m1 = meters.removeFromLeft (w); meters.removeFromLeft (4.0f);
            auto m2 = meters.removeFromLeft (w); meters.removeFromLeft (4.0f);
            auto m3 = meters;
            auto levelCol = [] (float d) { return d > -3.0f ? col::red : d > -12.0f ? col::accent : col::neonCyan; };
            bar (m1, (inDb - meterLo) / -meterLo, levelCol (inDb), "IN", dbTxt (inDb), false);
            bar (m2, -grDb / 24.0f, col::neonViolet, "GR", grDb < -0.05f ? juce::String (grDb, 1) : juce::String ("0.0"), true);
            bar (m3, (outDb - meterLo) / -meterLo, levelCol (outDb), "OUT", dbTxt (outDb), false);
        }
    private:
        std::shared_ptr<AudioCue> cue;
    };

    class CueFxComponent : public juce::Component, private juce::Timer
    {
    public:
        CueFxComponent (Session& s, std::shared_ptr<AudioCue> c)
            : session (s), cue (std::move (c)), graph (cue, [this] { bandChanged(); }), comp (cue)
        {
            auto& f = cue->fx;
            addAndMakeVisible (graph);
            addAndMakeVisible (comp);
            graph.onSelect = [this] (int b) { showBand (b); };

            eqOn.setButtonText ("EQ"); compOn.setButtonText (BAL_TR ("COMPRESSEUR"));
            styleToggle (eqOn, col::green); styleToggle (compOn, col::green);
            eqOn.setToggleState (f.eqOn, juce::dontSendNotification);
            compOn.setToggleState (f.compOn, juce::dontSendNotification);
            eqOn.onClick = [this] { cue->fx.eqOn = eqOn.getToggleState(); changedAll(); };
            compOn.onClick = [this] { cue->fx.compOn = compOn.getToggleState(); changedAll(); };
            addAndMakeVisible (eqOn); addAndMakeVisible (compOn);
            resetEq.setButtonText (BAL_TR ("EQ à plat"));
            resetEq.onClick = [this]
            {
                AudioCue::Processing def;
                cue->fx.bands = def.bands; cue->fx.hpfHz = def.hpfHz;
                showBand (graph.selected); hpf.setValue (cue->fx.hpfHz, juce::dontSendNotification);
                changedAll();
            };
            addAndMakeVisible (resetEq);

            // EQ dynamique BAL (DynEQ4) du cue, après l'EQ et le compresseur
            dynOn.setButtonText (BAL_TR ("EQ DYNAMIQUE"));
            styleToggle (dynOn, col::green);
            dynOn.setToggleState (cue->dynEqOn.load(), juce::dontSendNotification);
            dynOn.setTooltip (BAL_TR ("BAL DynEQ4 sur ce cue, après l'EQ et le compresseur"));
            dynOn.onClick = [this]
            {
                if (dynOn.getToggleState()) cue->ensureDynEq (engineRate());
                cue->dynEqOn.store (dynOn.getToggleState());
                session.markDirty();
            };
            dynOpen.setButtonText (BAL_TR ("Ouvrir l'EQ dynamique…"));
            dynOpen.onClick = [this] { openDynEq (cue, session); };
            addAndMakeVisible (dynOn); addAndMakeVisible (dynOpen);

            for (int b = 0; b < AudioCue::Processing::numBands; ++b)
            {
                auto& t = bandBtn[(size_t) b];
                t.setButtonText (juce::String (b + 1));
                t.setClickingTogglesState (false);
                t.onClick = [this, b] { showBand (b); graph.selected = b; graph.repaint(); };
                addAndMakeVisible (t);
            }
            bandOn.setButtonText (BAL_TR ("BANDE ACTIVE"));
            styleToggle (bandOn, col::green);
            bandOn.onClick = [this] { band().on = bandOn.getToggleState(); bandChanged(); };
            addAndMakeVisible (bandOn);
            for (auto t : { BAL_TR ("Cloche"), BAL_TR ("Plateau grave"), BAL_TR ("Plateau aigu"), BAL_TR ("Passe-haut"), BAL_TR ("Passe-bas") })
                type.addItem (t, type.getNumItems() + 1);
            type.onChange = [this] { band().type = type.getSelectedId() - 1; updateKnobState(); bandChanged(); };
            addAndMakeVisible (type);

            knob (freq, lFreq, BAL_TR ("FRÉQUENCE"), 20, 20000, 1000, " Hz", [this] (float x) { band().freq = x; bandChanged(); });
            knob (gain, lGain, "GAIN", -18, 18, 0, " dB", [this] (float x) { band().gainDb = x; bandChanged(); });
            knob (q, lQ, BAL_TR ("LARGEUR (Q)"), 0.2, 12, 1.0, "", [this] (float x) { band().q = x; bandChanged(); });
            knob (hpf, lHpf, BAL_TR ("PASSE-HAUT"), 20, 400, 80, " Hz", [this] (float x) { cue->fx.hpfHz = x; changedAll(); });
            gain.setDoubleClickReturnValue (true, 0.0);
            hpf.setValue (f.hpfHz, juce::dontSendNotification);

            knob (thr, lThr, BAL_TR ("SEUIL"), -50, 0, -18, " dB", [this] (float x) { cue->fx.threshDb = x; changedAll(); });
            knob (ratio, lRatio, "RATIO", 1, 20, 4, ":1", [this] (float x) { cue->fx.ratio = x; changedAll(); });
            knob (att, lAtt, BAL_TR ("ATTAQUE"), 0.1, 100, 10, " ms", [this] (float x) { cue->fx.attackMs = x; changedAll(); });
            knob (rel, lRel, BAL_TR ("RELÂCHE"), 10, 1000, 150, " ms", [this] (float x) { cue->fx.releaseMs = x; changedAll(); });
            knob (knee, lKnee, BAL_TR ("GENOU"), 0, 18, 6, " dB", [this] (float x) { cue->fx.kneeDb = x; changedAll(); });
            knob (mk, lMk, BAL_TR ("GAIN COMP."), 0, 24, 6, " dB", [this] (float x) { cue->fx.makeupDb = x; changedAll(); });
            thr.setValue (f.threshDb, juce::dontSendNotification); ratio.setValue (f.ratio, juce::dontSendNotification);
            att.setValue (f.attackMs, juce::dontSendNotification); rel.setValue (f.releaseMs, juce::dontSendNotification);
            knee.setValue (f.kneeDb, juce::dontSendNotification); mk.setValue (f.makeupDb, juce::dontSendNotification);

            showBand (0);
            setSize (820, 560);
            startTimerHz (30);
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (col::panel);
            drawRackUnit (g, getLocalBounds().toFloat().reduced (2.0f), true, false);
            g.setColour (fxdraw::bandColour (graph.selected));
            auto sel = bandBtn[(size_t) graph.selected].getBounds().toFloat();
            g.drawRoundedRectangle (sel.expanded (2.0f), 4.0f, 1.5f);
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (12);
            auto top = r.removeFromTop (26);
            eqOn.setBounds (top.removeFromLeft (70));
            top.removeFromLeft (8);
            resetEq.setBounds (top.removeFromRight (110));
            top.removeFromRight (16);
            dynOpen.setBounds (top.removeFromRight (190));
            top.removeFromRight (6);
            dynOn.setBounds (top.removeFromRight (160));
            r.removeFromTop (6);
            graph.setBounds (r.removeFromTop (200));
            r.removeFromTop (8);
            auto bandRow = r.removeFromTop (96);
            auto btns = bandRow.removeFromLeft (190);
            {
                auto row1 = btns.removeFromTop (30);
                const int w = row1.getWidth() / AudioCue::Processing::numBands;
                for (auto& b : bandBtn) b.setBounds (row1.removeFromLeft (w).reduced (2));
                btns.removeFromTop (6);
                bandOn.setBounds (btns.removeFromTop (26).reduced (2, 0));
                btns.removeFromTop (6);
                type.setBounds (btns.removeFromTop (26).reduced (2, 0));
            }
            bandRow.removeFromLeft (10);
            const int kw = bandRow.getWidth() / 4;
            for (auto [k, l] : { std::pair<juce::Slider*, juce::Label*> { &freq, &lFreq }, { &gain, &lGain }, { &q, &lQ }, { &hpf, &lHpf } })
            {
                auto a = bandRow.removeFromLeft (kw);
                l->setBounds (a.removeFromTop (14)); k->setBounds (a.reduced (6, 0));
            }
            r.removeFromTop (10);
            compOn.setBounds (r.removeFromTop (26).withWidth (150));
            r.removeFromTop (6);
            comp.setBounds (r.removeFromLeft (360));
            r.removeFromLeft (10);
            const int cw = r.getWidth() / 3, ch = r.getHeight() / 2;
            auto row1 = r.removeFromTop (ch), row2 = r;
            for (auto [k, l] : { std::pair<juce::Slider*, juce::Label*> { &thr, &lThr }, { &ratio, &lRatio }, { &knee, &lKnee } })
            { auto a = row1.removeFromLeft (cw); l->setBounds (a.removeFromTop (14)); k->setBounds (a.reduced (6, 0)); }
            for (auto [k, l] : { std::pair<juce::Slider*, juce::Label*> { &att, &lAtt }, { &rel, &lRel }, { &mk, &lMk } })
            { auto a = row2.removeFromLeft (cw); l->setBounds (a.removeFromTop (14)); k->setBounds (a.reduced (6, 0)); }
        }

        /** Ouvre l'éditeur du DynEQ4 du cue (créé et activé au besoin), dans sa propre fenêtre. */
        static void openDynEq (std::shared_ptr<AudioCue> c, Session& s)
        {
            if (c == nullptr) return;
            auto* e = s.findEngine (c->engineId);
            auto* proc = c->ensureDynEq (e != nullptr ? e->getSampleRate() : 48000.0);
            if (proc == nullptr) return;
            if (! c->dynEqOn.load()) { c->dynEqOn.store (true); s.markDirty(); }
            if (c->dynEqWindow != nullptr) { c->dynEqWindow->toFront (true); return; }
            std::weak_ptr<AudioCue> w (c);
            c->dynEqWindow = std::make_unique<PluginWindow> (BAL_TR ("EQ dynamique · ") + c->name, *proc,
                                                             [w] { if (auto cc = w.lock()) cc->dynEqWindow.reset(); });
        }

    private:
        double engineRate() const
        {
            auto* e = session.findEngine (cue->engineId);
            return e != nullptr ? e->getSampleRate() : 48000.0;
        }
        void knob (juce::Slider& k, juce::Label& l, const juce::String& name, double lo, double hi, double mid, const juce::String& suffix,
                   std::function<void (float)> set)
        {
            k.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
            k.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 70, 16);
            k.setRange (lo, hi, hi - lo > 100 ? 1.0 : 0.1);
            if (mid > lo && mid < hi && std::abs (mid - (lo + hi) * 0.5) > 1.0e-9) k.setSkewFactorFromMidPoint (mid);   // milieu strictement dans les bornes
            k.setTextValueSuffix (suffix);
            k.onValueChange = [&k, set] { set ((float) k.getValue()); };
            k.getProperties().set ("neon", true);
            addAndMakeVisible (k);
            styleCaption (l, name, juce::Justification::centred);
            addAndMakeVisible (l);
        }
        AudioCue::Processing::Band& band() { return cue->fx.bands[(size_t) juce::jlimit (0, AudioCue::Processing::numBands - 1, graph.selected)]; }
        void showBand (int b)
        {
            graph.selected = juce::jlimit (0, AudioCue::Processing::numBands - 1, b);
            const auto& x = band();
            bandOn.setToggleState (x.on, juce::dontSendNotification);
            type.setSelectedId (x.type + 1, juce::dontSendNotification);
            freq.setValue (x.freq, juce::dontSendNotification);
            gain.setValue (x.gainDb, juce::dontSendNotification);
            q.setValue (x.q, juce::dontSendNotification);
            for (int i = 0; i < AudioCue::Processing::numBands; ++i)
            {
                const auto c = fxdraw::bandColour (i);
                bandBtn[(size_t) i].setColour (juce::TextButton::buttonColourId, cue->fx.bands[(size_t) i].on ? c.darker (0.5f) : col::panel2);
                bandBtn[(size_t) i].setColour (juce::TextButton::textColourOffId, cue->fx.bands[(size_t) i].on ? c.brighter (0.6f) : col::faint);
            }
            updateKnobState();
            repaint();
        }
        void updateKnobState() { gain.setEnabled (band().type <= AudioCue::Processing::highShelf); }
        void bandChanged()
        {
            if (! cue->fx.eqOn) { cue->fx.eqOn = true; eqOn.setToggleState (true, juce::dontSendNotification); }   // toucher l'EQ l'active
            showBand (graph.selected);
            changedAll();
        }
        void changedAll() { graph.repaint(); comp.repaint(); session.markDirty(); }
        void timerCallback() override
        {
            const float in = cue->fxInDb.exchange (-100.0f), out = cue->fxOutDb.exchange (-100.0f), gr = cue->fxGrDb.exchange (0.0f);
            comp.inDb = juce::jmax (comp.inDb - 1.2f, in);
            comp.outDb = juce::jmax (comp.outDb - 1.2f, out);
            comp.grDb = juce::jmin (gr, juce::jmin (0.0f, comp.grDb + 0.8f));
            comp.inHold = in > -99.0f ? in : juce::jmax (-100.0f, comp.inHold - 1.2f);
            comp.repaint();
        }

        Session& session;
        std::shared_ptr<AudioCue> cue;
        CueEqGraph graph;
        CueCompView comp;
        std::array<juce::TextButton, AudioCue::Processing::numBands> bandBtn;
        juce::TextButton eqOn, compOn, bandOn, resetEq, dynOn, dynOpen;
        juce::ComboBox type;
        juce::Slider freq, gain, q, hpf, thr, ratio, att, rel, knee, mk;
        juce::Label lFreq, lGain, lQ, lHpf, lThr, lRatio, lAtt, lRel, lKnee, lMk;
    };

    /** Inspecteur d'un cue Playlist : liste de fichiers, mode de lecture, précédent / suivant. */
    class PlaylistBox : public juce::Component,
                        public juce::FileDragAndDropTarget,
                        private juce::ListBoxModel,
                        private juce::Timer
    {
    public:
        explicit PlaylistBox (Session& s) : session (s)
        {
            list.setModel (this);
            list.setRowHeight (22);
            list.setMultipleSelectionEnabled (true);
            list.setColour (juce::ListBox::backgroundColourId, col::field);
            addAndMakeVisible (list);
            modeSel.onChange = [this] (int i)
            {
                if (! cue) return;
                cue->playlistMode = (AudioCue::PlaylistMode) i;
                session.player->playlistChanged (*cue);
            };
            addAndMakeVisible (modeSel);
            for (auto* b : { &addBtn, &removeBtn, &upBtn, &downBtn, &prevBtn, &nextBtn }) addAndMakeVisible (b);
            addBtn.onClick = [this] { chooseFiles(); };
            removeBtn.onClick = [this]
            {
                if (! cue) return;
                auto rows = list.getSelectedRows();
                for (int k = rows.size(); --k >= 0;) cue->playlist.remove (rows[k]);
                list.deselectAllRows();
                changed();
            };
            upBtn.onClick = [this] { move (-1); };
            downBtn.onClick = [this] { move (+1); };
            prevBtn.onClick = [this] { if (cue) session.player->skipTrack (cue->id, -1); };
            nextBtn.onClick = [this] { if (cue) session.player->skipTrack (cue->id, +1); };
            info.setFont (uiFont (13.0f));
            info.setColour (juce::Label::textColourId, col::text);
            info.setJustificationType (juce::Justification::centredLeft);
            addAndMakeVisible (info);
            startTimerHz (2);
        }

        void setCue (std::shared_ptr<AudioCue> c)
        {
            cue = c;
            if (c && c->isPlaylist()) modeSel.setSelected ((int) c->playlistMode);
            list.updateContent();
            resized();
            timerCallback();
            repaint();
        }

        void paint (juce::Graphics& g) override
        {
            auto r = getLocalBounds().toFloat();
            g.setColour (col::field);
            g.fillRoundedRectangle (r, 6.0f);
            g.setColour (dropHover ? col::neonCyan : col::line);
            g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, dropHover ? 2.0f : 1.0f);
            if (cue && cue->isPlaylist() && cue->playlist.isEmpty())
            {
                g.setColour (col::dim);
                g.setFont (uiFont (14.0f));
                g.drawText (BAL_TR ("Glissez ici les fichiers de la playlist (ou « + Fichiers… »)"), list.getBounds().toFloat(), juce::Justification::centred);
            }
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (6);
            auto top = r.removeFromTop (30);
            nextBtn.setBounds (top.removeFromRight (110)); top.removeFromRight (4);
            prevBtn.setBounds (top.removeFromRight (110)); top.removeFromRight (8);
            modeSel.setBounds (top.removeFromLeft (juce::jmin (360, top.getWidth() / 2)));
            top.removeFromLeft (8);
            info.setBounds (top);
            r.removeFromTop (6);
            // boutons empilés, ou en 2 x 2 quand la place manque en hauteur
            const bool grid = r.getHeight() < 4 * 30;
            auto side = r.removeFromRight (grid ? 236 : 120);
            r.removeFromRight (6);
            list.setBounds (r);
            if (grid)
            {
                juce::Component* bs[] = { &addBtn, &removeBtn, &upBtn, &downBtn };
                for (int i = 0; i < 4; ++i)
                    bs[i]->setBounds (side.getX() + (i % 2) * 120, side.getY() + (i / 2) * 30, 116, 26);
            }
            else
                for (auto* b : { &addBtn, &removeBtn, &upBtn, &downBtn }) { b->setBounds (side.removeFromTop (26)); side.removeFromTop (4); }
        }

        bool isInterestedInFileDrag (const juce::StringArray& files) override
        {
            if (! cue || ! cue->isPlaylist() || liveLocked.load()) return false;
            for (auto& f : files) if (isAudioFile (juce::File (f))) return true;
            return false;
        }
        void fileDragEnter (const juce::StringArray&, int, int) override { dropHover = true; repaint(); }
        void fileDragExit (const juce::StringArray&) override            { dropHover = false; repaint(); }
        void filesDropped (const juce::StringArray& files, int, int) override
        {
            dropHover = false;
            if (! cue) return;
            for (auto& f : files) if (isAudioFile (juce::File (f))) cue->playlist.add (juce::File (f));
            changed();
        }

        std::function<void()> onChanged;

    private:
        int getNumRows() override { return cue && cue->isPlaylist() ? cue->playlist.size() : 0; }
        void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool sel) override
        {
            if (! cue || ! juce::isPositiveAndBelow (row, cue->playlist.size())) return;
            const bool current = cue->playlistRunning && cue->currentTrack() == row;
            if (sel) { g.setColour (col::keyHi); g.fillRect (0, 0, w, h); }
            if (current) { g.setColour (col::green.withAlpha (0.25f)); g.fillRect (0, 0, w, h); g.setColour (col::green); g.fillRect (0, 0, 3, h); }
            g.setColour (col::dim);
            g.setFont (uiFont (12.0f));
            g.drawText (juce::String (row + 1), 6, 0, 28, h, juce::Justification::centredLeft);
            g.setColour (cue->playlist[row].existsAsFile() ? (current ? col::green : col::text) : col::red);
            g.setFont (uiFont (13.0f, current));
            g.drawText (cue->playlist[row].getFileNameWithoutExtension(), 36, 0, w - 40, h, juce::Justification::centredLeft, true);
        }

        void timerCallback() override
        {
            if (! cue) return;
            juce::String t;
            if (cue->isPlaylist())
            {
                const int cur = cue->currentTrack();
                t = juce::String (cue->playlist.size()) + BAL_TR (" titre(s)");
                if (cue->playlistRunning && juce::isPositiveAndBelow (cur, cue->playlist.size()))
                    t << BAL_TR ("  ·  en lecture : ") << cue->playlist[cur].getFileNameWithoutExtension()
                      << " (" << juce::String (cue->orderPos + 1) << "/" << juce::String ((int) cue->order.size()) << ")";
                if (cur != lastShown) { lastShown = cur; list.repaint(); }
            }
            if (info.getText() != t) info.setText (t, juce::dontSendNotification);
        }

        void move (int d)
        {
            if (! cue) return;
            const int r = list.getSelectedRow();
            const int to = r + d;
            if (! juce::isPositiveAndBelow (r, cue->playlist.size()) || ! juce::isPositiveAndBelow (to, cue->playlist.size())) return;
            cue->playlist.swap (r, to);
            list.selectRow (to);
            changed();
        }

        void chooseFiles()
        {
            chooser = std::make_unique<juce::FileChooser> (BAL_TR ("Fichiers de la playlist"), juce::File(), audioWildcard);
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::canSelectMultipleItems, [this] (const juce::FileChooser& fc)
            {
                if (! cue) return;
                for (auto& f : fc.getResults()) cue->playlist.add (f);
                changed();
            });
        }

        void changed()
        {
            if (! cue) return;
            session.player->playlistChanged (*cue);
            list.updateContent();
            list.repaint();
            timerCallback();
            repaint();
            if (onChanged) onChanged();
        }

        Session& session;
        std::shared_ptr<AudioCue> cue;
        juce::ListBox list;
        Segmented modeSel { { BAL_TR ("À la suite"), BAL_TR ("Aléatoire (1 fois)"), BAL_TR ("En boucle") } };
        juce::TextButton addBtn { BAL_TR ("+ Fichiers…") }, removeBtn { BAL_TR ("Retirer") }, upBtn { BAL_TR ("Monter") }, downBtn { BAL_TR ("Descendre") },
                         prevBtn { BAL_TR ("|< Précédent") }, nextBtn { BAL_TR ("Suivant >|") };
        juce::Label info;
        std::unique_ptr<juce::FileChooser> chooser;
        bool dropHover = false;
        int lastShown = -2;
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
            wave.onChanged = [this]
            {
                updateTimes(); owner.list->update(); owner.repaintPads();
                if (cue) { fadeIn.setValue (cue->fadeIn, juce::dontSendNotification); fadeOut.setValue (cue->fadeOut, juce::dontSendNotification); }
            };
            addChildComponent (plBox);
            plBox.onChanged = [this] { owner.list->update(); owner.repaintPads(); };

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
            fadeIn.onValueChange = [this] { if (cue) { cue->fadeIn = fadeIn.getValue(); changed(); wave.repaint(); } };
            fadeOut.onValueChange = [this] { if (cue) { cue->fadeOut = fadeOut.getValue(); changed(); wave.repaint(); } };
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
            playBtn.onClick = [this]
            {
                if (! cue) return;
                if (wave.getCursor() >= 0.0 && cue->kind == AudioCue::Kind::file) owner.session.player->playCueFrom (cue->id, wave.getCursor());
                else owner.session.player->playCue (cue->id);
            };
            stopBtn.onClick = [this] { if (cue) owner.session.player->stopCue (cue->id); };
            resetBtn.onClick = [this] { wave.resetPoints(); };
            fxBtn.onClick = [this]
            {
                if (! cue) return;
                juce::CallOutBox::launchAsynchronously (std::make_unique<CueFxComponent> (owner.session, cue), fxBtn.getScreenBounds(), nullptr);
            };
            addAndMakeVisible (fxBtn);
            resetBtn.setTooltip (BAL_TR ("Remet l'entrée au début et la sortie à la fin du fichier"));
            setButtonStyle (playBtn, "go");
            for (auto* c : std::initializer_list<juce::Component*> { &name, &fileBtn, &engine, &outputs, &loop, &follow, &snapshot, &colourBtn, &fileLabel, &playBtn, &stopBtn, &resetBtn })
                addAndMakeVisible (c);
            fileLabel.setColour (juce::Label::textColourId, col::dim);
            fileLabel.setFont (uiFont (12.0f));
            setCue (nullptr);
        }

        bool showsPlaylist() const { return plBox.isVisible(); }
        /** Hauteur sous laquelle l'inspecteur défile (tout reste accessible quand on le réduit). */
        int getNaturalHeight() const { return showsPlaylist() ? 420 : 360; }

        void setCue (std::shared_ptr<AudioCue> c)
        {
            cue = nullptr;
            const bool special = c != nullptr && c->kind != AudioCue::Kind::file;
            wave.setCue (special ? nullptr : c);
            wave.setVisible (! special);
            const bool relayout = plBox.isVisible() != special;
            plBox.setVisible (special);
            plBox.setCue (special ? c : nullptr);
            if (relayout) { resized(); owner.resized(); }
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
            // playlist : pas de fichier unique (ni points d'entrée / sortie, ni boucle) 
            const bool isFile = c->kind == AudioCue::Kind::file;
            for (auto* comp : std::initializer_list<juce::Component*> { &fileBtn, &loop, &resetBtn }) comp->setVisible (isFile);
            if (c->isPlaylist()) fileLabel.setText (BAL_TR ("Playlist : ") + juce::String (c->playlist.size()) + BAL_TR (" fichier(s)"), juce::dontSendNotification);
            lWave.setText (c->isPlaylist() ? BAL_TR ("PLAYLIST · FICHIERS ET MODE DE LECTURE") : BAL_TR ("FORME D'ONDE · POINTS D'ENTRÉE / SORTIE"), juce::dontSendNotification);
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
            if (! cue || ! cue->media || cue->kind != AudioCue::Kind::file) { times.setText ({}, juce::dontSendNotification); return; }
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
            auto top = r.removeFromTop (34);
            const bool tight = top.getWidth() < 700;
            title.setBounds (top.removeFromLeft (tight ? 140 : 190));
            stopBtn.setBounds (top.removeFromRight (tight ? 70 : 90));
            top.removeFromRight (6);
            playBtn.setBounds (top.removeFromRight (tight ? 96 : 120));
            top.removeFromRight (6);
            resetBtn.setBounds (top.removeFromRight (tight ? 120 : 150));
            top.removeFromRight (6);
            fxBtn.setBounds (top.removeFromRight (juce::jlimit (90, 130, top.getWidth())));
            r.removeFromTop (6);
            auto wl = r.removeFromTop (16);
            times.setBounds (wl.removeFromRight (380));
            lWave.setBounds (wl);
            wave.setBounds (r.removeFromTop (juce::jlimit (56, 140, r.getHeight() - 4 * 54 - 8)));
            // playlist : la liste prend toute la hauteur libre (au moins 4 boutons empilés)
            plBox.setBounds (wave.getBounds().withHeight (juce::jmax (wave.getHeight(), 112, r.getHeight() + wave.getHeight() - 4 * 54 - 8)));
            if (plBox.isVisible() && plBox.getBottom() > wave.getBottom()) r.removeFromTop (plBox.getBottom() - wave.getBottom());
            r.removeFromTop (8);

            auto field = [&] (juce::Rectangle<int>& row, int w, juce::Label& l, juce::Component& c)
            {
                auto a = row.removeFromLeft (w);
                row.removeFromLeft (10);
                l.setBounds (a.removeFromTop (16));
                c.setBounds (a.withHeight (34));
            };
            auto row1 = r.removeFromTop (54);
            field (row1, 230, lName, name);
            fileBtn.setBounds (row1.removeFromLeft (120).withTrimmedTop (16).withHeight (34));
            row1.removeFromLeft (10);
            colourBtn.setBounds (row1.removeFromLeft (90).withTrimmedTop (16).withHeight (34));
            row1.removeFromLeft (10);
            loop.setBounds (row1.removeFromLeft (120).withTrimmedTop (16).withHeight (34));
            row1.removeFromLeft (10);
            fileLabel.setBounds (row1.withTrimmedTop (16).withHeight (34));

            auto row2 = r.removeFromTop (54);
            field (row2, 150, lEngine, engine);
            field (row2, 200, lOut, outputs);
            field (row2, 220, lGain, gain);

            auto row3 = r.removeFromTop (54);
            field (row3, 170, lFadeIn, fadeIn);
            field (row3, 170, lFadeOut, fadeOut);
            field (row3, 240, lFollow, follow);

            auto row4 = r.removeFromTop (54);
            field (row4, 240, lSnap, snapshot);
            lNote.setBounds (row4.removeFromTop (16));
            note.setBounds (row4.withHeight (34));
        }

        /** Menu « Assigner » du cue / pad sélectionné (touche, MIDI, OSC), ouvert depuis le bouton néon du lecteur. */
        void showAssignMenu (juce::Component* anchor)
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
            juce::Component::SafePointer<juce::Component> anchorSafe (anchor);
            m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (anchor), [safe, c, anchorSafe] (int r)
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
                else if (r == 2) { session.control->startLearn (t); LearnHighlight::show (anchorSafe != nullptr ? anchorSafe.getComponent() : safe.getComponent(), session); }
                else if (r == 3) { c->hotkey = {}; session.markDirty(); safe->setCue (c); }
                else if (r == 4) session.control->removeMappingsFor (t);
            });
        }

    private:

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
        PlaylistBox plBox { owner.session };
        juce::TextEditor name, note;
        juce::TextButton fileBtn { BAL_TR ("Fichier…") }, colourBtn { BAL_TR ("Couleur") }, playBtn { BAL_TR ("Écouter") }, stopBtn { "Stop" },
                         resetBtn { BAL_TR ("Tout le fichier") }, loop { BAL_TR ("Boucle") };
        IconButton fxBtn { Icon::grid, BAL_TR ("EQ · Comp"), BAL_TR ("EQ paramétrique 5 bandes, compresseur et EQ dynamique BAL de ce cue") };
        juce::ComboBox engine, outputs, follow, snapshot;
        juce::Slider gain, fadeIn, fadeOut;
        std::unique_ptr<juce::FileChooser> chooser;
    };

    //==========================================================================
    class PlayerPanel::Pad : public juce::Component, public juce::FileDragAndDropTarget, public juce::DragAndDropTarget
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
            if (dropHover)
            {
                g.setColour (col::neonCyan.withAlpha (0.18f)); g.fillRoundedRectangle (r, 8.0f);
                g.setColour (col::neonCyan); g.drawRoundedRectangle (r, 8.0f, 2.5f);
            }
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
                if (c->isPlaylist()) g.drawText (juce::String (c->playlist.size()) + BAL_TR (" titres"), r.reduced (10, 8), juce::Justification::bottomRight);
                else if (c->media) g.drawText (formatTime (c->playDuration()), r.reduced (10, 8), juce::Justification::bottomRight);
            }
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu()) { if (! blockedByLiveLock (this)) menu(); return; }
            if (cue() == nullptr) { owner.select (nullptr); if (! blockedByLiveLock (this)) assignFile(); return; }
            startedOnPress = ! owner.session.player->isPlaying (cue()->id);
            owner.session.player->triggerPad (index, true);
            owner.select (cue());
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            // glisser un pad : vers un autre pad (échange) ou vers la cue list (copie)
            if (dragging || liveLocked.load() || cue() == nullptr || e.getDistanceFromDragStart() < 10 || e.mods.isPopupMenu()) return;
            auto* container = juce::DragAndDropContainer::findParentDragContainerFor (this);
            if (container == nullptr) return;
            dragging = true;
            if (startedOnPress && owner.session.player->isPlaying (cue()->id)) owner.session.player->stopCue (cue()->id, false);
            auto img = createComponentSnapshot (getLocalBounds()).rescaled (juce::jmax (1, getWidth() * 3 / 4), juce::jmax (1, getHeight() * 3 / 4));
            container->startDragging ("pad:" + juce::String (index), this, juce::ScaledImage (img), true);
        }
        void mouseUp (const juce::MouseEvent&) override { dragging = false; startedOnPress = false; }

        bool isInterestedInDragSource (const SourceDetails& d) override
        {
            const auto s = d.description.toString();
            return ! liveLocked.load() && (s.startsWith ("cue:") || (s.startsWith ("pad:") && s.fromFirstOccurrenceOf (":", false, false).getIntValue() != index));
        }
        void itemDragEnter (const SourceDetails&) override { dropHover = true; repaint(); }
        void itemDragExit (const SourceDetails&) override { dropHover = false; repaint(); }
        void itemDropped (const SourceDetails& d) override
        {
            dropHover = false;
            const auto s = d.description.toString();
            const int n = s.fromFirstOccurrenceOf (":", false, false).getIntValue();
            auto& pl = *owner.session.player;
            if (s.startsWith ("cue:")) { if (auto c = pl.copyCueToPad (n, index)) owner.select (c); }
            else if (s.startsWith ("pad:")) { pl.swapPads (n, index); owner.select (cue()); }
            owner.repaintPads();
        }

        bool isInterestedInFileDrag (const juce::StringArray& f) override { return ! liveLocked.load() && f.size() > 0 && isAudioFile (juce::File (f[0])); }
        void filesDropped (const juce::StringArray& f, int, int) override
        {
            owner.select (owner.session.player->assignPad (index, juce::File (f[0])));
        }

        bool selected = false;

    private:
        bool dragging = false, startedOnPress = false, dropHover = false;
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
    class PlayerPanel::PadGrid : public juce::Component, public juce::DragAndDropContainer
    {
    public:
        explicit PadGrid (PlayerPanel& o) : owner (o)
        {
            setWantsKeyboardFocus (true);
            styleCaption (caption, "PADS");
            styleCaption (help, BAL_TR ("clic : jouer  ·  clic droit : réglages, learn  ·  glisser un fichier, un cue ou un pad sur un pad"), juce::Justification::centredRight);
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
    /** Poignée entre la cue list et l'inspecteur : glisser pour agrandir / réduire l'inspecteur,
        double-clic = taille automatique. La taille choisie est mémorisée. */
    class PlayerPanel::SplitBar : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        explicit SplitBar (PlayerPanel& p) : owner (p)
        {
            setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
            setTooltip (BAL_TR ("Glisser pour agrandir ou réduire l'inspecteur  ·  double-clic : taille automatique"));
        }
        void paint (juce::Graphics& g) override
        {
            auto r = getLocalBounds().toFloat();
            const bool hot = isMouseOverOrDragging();
            g.setColour ((hot ? col::neonCyan : col::line).withAlpha (hot ? 0.9f : 0.7f));
            g.fillRoundedRectangle (r.withSizeKeepingCentre (r.getWidth() - 16.0f, 2.0f), 1.0f);
            auto grip = r.withSizeKeepingCentre (54.0f, 6.0f);
            g.setColour (hot ? col::neonCyan : col::dim);
            g.fillRoundedRectangle (grip, 3.0f);
        }
        void mouseEnter (const juce::MouseEvent&) override { repaint(); }
        void mouseExit (const juce::MouseEvent&) override { repaint(); }
        void mouseDown (const juce::MouseEvent&) override { startH = owner.inspView.getHeight(); }
        void mouseDrag (const juce::MouseEvent& e) override
        {
            owner.inspectorH = startH - e.getDistanceFromDragStartY();
            owner.resized();
        }
        void mouseUp (const juce::MouseEvent&) override { save(); repaint(); }
        void mouseDoubleClick (const juce::MouseEvent&) override { owner.inspectorH = -1; owner.resized(); save(); }
    private:
        void save()
        {
            AppSettings::get().setValue ("player.inspectorH", owner.inspectorH);
            AppSettings::get().saveIfNeeded();
        }
        PlayerPanel& owner;
        int startH = 0;
    };

    PlayerPanel::PlayerPanel (Session& s) : session (s), goBtn (s, "GO"), pauseBtn (s, "PAUSE"), stopAllBtn (s, BAL_TR ("STOP TOUT")),
          stopListBtn (s, BAL_TR ("STOP LISTE")), stopPadsBtn (s, BAL_TR ("STOP PADS"))
    {
        setWantsKeyboardFocus (true);
        goBtn.target.type = ControlTarget::Type::cueGo;
        stopAllBtn.target.type = ControlTarget::Type::cueStopAll;
        pauseBtn.target.type = ControlTarget::Type::cuePause;
        list = std::make_unique<CueList> (*this);
        inspector = std::make_unique<Inspector> (*this);
        addAndMakeVisible (*list);
        inspView.setViewedComponent (inspector.get(), false);
        inspView.setScrollBarsShown (true, false);
        inspView.setScrollBarThickness (10);
        addAndMakeVisible (inspView);
        padGrid = std::make_unique<PadGrid> (*this);
        addAndMakeVisible (*padGrid);
        for (int i = 0; i < AudioPlayer::numPads; ++i) padGrid->addChildComponent (pads.add (new Pad (*this, i)));
        padGrid->syncGrid();

        setButtonStyle (goBtn, "go");
        goBtn.setTooltip (BAL_TR ("Lance le cue en standby (ou reprend après une pause)  ·  barre d'espace  ·  clic droit : MIDI / OSC learn"));
        goBtn.onClick = [this] { session.player->playOrResume(); };
        setButtonStyle (pauseBtn, "pause");
        pauseBtn.setTooltip (BAL_TR ("Pause / reprise de tous les sons en cours (au même endroit)  ·  F8  ·  clic droit : MIDI / OSC learn"));
        pauseBtn.onClick = [this] { session.player->togglePause(); };
        setButtonStyle (stopAllBtn, "danger");
        stopAllBtn.setTooltip (BAL_TR ("Arrête tous les sons avec un fondu d'1 s  ·  Échap  ·  clic droit : learn"));
        stopAllBtn.onClick = [this] { session.player->stopAll (1.0); };
        // mode avancé : stops séparés pour la cue list et pour les PADS
        stopListBtn.target.type = ControlTarget::Type::cueStopList;
        stopPadsBtn.target.type = ControlTarget::Type::cueStopPads;
        setButtonStyle (stopListBtn, "danger");
        setButtonStyle (stopPadsBtn, "danger");
        stopListBtn.setTooltip (BAL_TR ("Arrête seulement les cues de la liste (fondu d'1 s), les PADS continuent  ·  clic droit : learn"));
        stopPadsBtn.setTooltip (BAL_TR ("Arrête seulement les PADS (fondu d'1 s), la cue list continue  ·  clic droit : learn"));
        stopListBtn.onClick = [this] { session.player->stopList (1.0); };
        stopPadsBtn.onClick = [this] { session.player->stopPads (1.0); };
        const bool adv = AppSettings::advanced();
        addChildComponent (stopListBtn); addChildComponent (stopPadsBtn);
        stopListBtn.setVisible (adv); stopPadsBtn.setVisible (adv);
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
        for (auto* b : std::initializer_list<juce::Component*> { &goBtn, &pauseBtn, &stopAllBtn, &addBtn, &removeBtn, &upBtn, &downBtn, &detachBtn, &csvBtn }) addAndMakeVisible (b);
        upBtn.setTooltip (BAL_TR ("Déplacer le cue sélectionné vers le haut de la liste"));
        downBtn.setTooltip (BAL_TR ("Déplacer le cue sélectionné vers le bas de la liste"));
        // barre d'outils de la cue list : sélection (standby) et Assigner, bien visibles
        selPrevBtn.onClick = [this] { selectRelative (-1); };
        selNextBtn.onClick = [this] { selectRelative (+1); };
        assignTopBtn.onClick = [this]
        {
            if (inspector->getCue() != nullptr) inspector->showAssignMenu (&assignTopBtn);
            else juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "BAL",
                     BAL_TR ("Sélectionnez d'abord un cue de la liste ou un pad, puis cliquez sur ASSIGNER."));
        };
        assignTopBtn.fontSize = 17.0f;
        goStopsTgl.setTooltip (BAL_TR ("Coché (par défaut) : lancer le cue suivant ou précédent arrête en fondu le cue de la liste en cours. Décoché : les cues se superposent. Les PADS ne sont jamais coupés."));
        goStopsTgl.setToggleState (session.player->goStopsPrevious, juce::dontSendNotification);
        goStopsTgl.onClick = [this] { session.player->goStopsPrevious = goStopsTgl.getToggleState(); session.markDirty(); };
        addAndMakeVisible (goStopsTgl);
        for (auto* b : { &selPrevBtn, &selNextBtn, &assignTopBtn }) addAndMakeVisible (b);
        setLearnable (selPrevBtn);
        setLearnable (selNextBtn);
        split = std::make_unique<SplitBar> (*this);
        addAndMakeVisible (*split);
        inspectorH = (int) AppSettings::get().getIntValue ("player.inspectorH", -1);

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
        if (k.isKeyCode (juce::KeyPress::spaceKey)) { session.player->playOrResume(); return true; }
        if (k.isKeyCode (juce::KeyPress::F8Key)) { session.player->togglePause(); return true; }
        if (k.isKeyCode (juce::KeyPress::escapeKey)) { session.player->stopAll (1.0); return true; }
        return false;
    }

    void PlayerPanel::repaintPads() { for (auto* p : pads) p->repaint(); }

    void PlayerPanel::selectRelative (int delta)
    {
        const int n = (int) session.player->cues.size();
        if (n == 0) return;
        int i = list->getSelected();
        if (i < 0) i = juce::jlimit (0, n - 1, session.player->standby) - delta;
        list->selectRow (juce::jlimit (0, n - 1, i + delta));
    }

    void PlayerPanel::select (std::shared_ptr<AudioCue> c)
    {
        inspectedRevision = c != nullptr ? c->revision : 0;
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
        if (AppSettings::advanced())
        {
            juce::PopupMenu m;
            m.addItem (1, BAL_TR ("Fichiers audio (un cue par fichier)…"));
            m.addItem (2, BAL_TR ("Playlist : plusieurs fichiers dans un seul cue…"));
            juce::Component::SafePointer<PlayerPanel> safe (this);
            m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&addBtn), [safe] (int r)
            {
                if (safe == nullptr || r == 0) return;
                if (r == 1) safe->addFilesDirect();
                else safe->addPlaylist();
            });
            return;
        }
        addFilesDirect();
    }

    void PlayerPanel::addPlaylist()
    {
        chooser = std::make_unique<juce::FileChooser> (BAL_TR ("Fichiers de la playlist"), juce::File(), audioWildcard);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::canSelectMultipleItems, [this] (const juce::FileChooser& fc)
        {
            juce::Array<juce::File> files;
            for (auto& f : fc.getResults()) files.add (f);
            const int at = list->getSelected() >= 0 ? list->getSelected() + 1 : -1;
            select (session.player->addPlaylistCue (files, at));   // liste vide permise : on y déposera les fichiers
        });
    }

    void PlayerPanel::addFilesDirect()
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
            const auto now = session.player->findCue (c->id);
            if (now == nullptr) select (nullptr);
            else if (now != c || c->revision != inspectedRevision) { inspectedRevision = now->revision; select (now); }   // annulation, rechargement
            else inspector->updateTimes();
        }
    }

    void PlayerPanel::timerCallback()
    {
        auto& pl = *session.player;
        if (goStopsTgl.getToggleState() != pl.goStopsPrevious) goStopsTgl.setToggleState (pl.goStopsPrevious, juce::dontSendNotification);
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
        const bool paused = pl.isPaused();
        pauseBtn.setButtonText (paused ? BAL_TR ("REPRENDRE") : juce::String ("PAUSE"));
        if ((bool) pauseBtn.getProperties()["paused"] != paused)
        {
            pauseBtn.getProperties().set ("paused", paused);
            pauseBtn.setColour (juce::TextButton::buttonColourId, paused ? col::yellow : col::panel2);
            pauseBtn.repaint();
        }
        pauseBtn.setEnabled (paused || pl.getNumPlaying() > 0);
    }

    void PlayerPanel::paint (juce::Graphics& g)
    {
        g.fillAll (col::bg);
        panelBg (g, goArea);
        if (! noteArea.isEmpty())   // note du cue en standby, lisible de loin
        {
            auto note = noteArea;
            g.setColour (col::yellow.withAlpha (0.16f));
            g.fillRoundedRectangle (noteArea.toFloat(), 6.0f);
            g.setColour (col::yellow);
            g.fillRoundedRectangle (note.removeFromLeft (6).toFloat(), 3.0f);
            auto r = note.reduced (14, 4);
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
        pauseBtn.setBounds (bar.removeFromLeft (120));
        bar.removeFromLeft (8);
        stopAllBtn.setBounds (bar.removeFromLeft (120));
        if (stopListBtn.isVisible())
        {
            bar.removeFromLeft (6);
            auto st = bar.removeFromLeft (104);
            stopListBtn.setBounds (st.removeFromTop (st.getHeight() / 2 - 2));
            st.removeFromTop (4);
            stopPadsBtn.setBounds (st);
        }
        bar.removeFromLeft (16);
        detachBtn.setBounds (bar.removeFromRight (bar.getWidth() >= 420 ? 150 : 40).reduced (0, 10));
        detachBtn.setButtonText (detachBtn.getWidth() > 60 ? (detached ? BAL_TR ("Rattacher") : BAL_TR ("Fenêtre séparée")) : juce::String());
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

        // barre d'outils de la cue list : CUE PRÉC. / CUE SUIV. / ASSIGNER (néon), puis l'édition
        toolArea = r.removeFromTop (48);
        {
            auto t = toolArea;
            const bool wide = t.getWidth() >= 760, mid = t.getWidth() >= 560;
            const int selW = wide ? 132 : mid ? 112 : 52;
            selPrevBtn.setButtonText (mid ? BAL_TR ("CUE PRÉC.") : juce::String());
            selNextBtn.setButtonText (mid ? BAL_TR ("CUE SUIV.") : juce::String());
            selPrevBtn.setBounds (t.removeFromLeft (selW));
            t.removeFromLeft (4);
            selNextBtn.setBounds (t.removeFromLeft (selW));
            t.removeFromLeft (10);
            assignTopBtn.setBounds (t.removeFromLeft (mid ? 150 : 56));
            assignTopBtn.setButtonText (mid ? BAL_TR ("ASSIGNER") : juce::String());
            t.removeFromLeft (12);
            auto ed = t.reduced (0, 6);
            downBtn.setBounds (ed.removeFromRight (36));
            upBtn.setBounds (ed.removeFromRight (36));
            ed.removeFromRight (6);
            const bool labels = ed.getWidth() >= 330;
            removeBtn.setBounds (ed.removeFromRight (labels ? 90 : 40));
            removeBtn.setButtonText (labels ? BAL_TR ("Supprimer") : juce::String());
            ed.removeFromRight (6);
            csvBtn.setBounds (ed.removeFromRight (labels ? 66 : 40));
            csvBtn.setButtonText (labels ? "CSV" : juce::String());
            ed.removeFromRight (6);
            addBtn.setBounds (ed.removeFromRight (juce::jmin (labels ? 150 : 44, ed.getWidth())));
            addBtn.setButtonText (labels ? BAL_TR ("Ajouter des sons") : juce::String());
        }
        r.removeFromTop (6);

        // inspecteur redimensionnable (poignée), défilant s'il est plus petit que son contenu
        const int natural = inspector->getNaturalHeight();
        const int autoH = juce::jlimit (inspector->showsPlaylist() ? 450 : 380, 500, r.getHeight() * 12 / 20);
        const int maxH = juce::jmax (140, r.getHeight() - 18 - 10 - 70);
        const int ih = juce::jlimit (140, maxH, inspectorH > 0 ? inspectorH : autoH);
        inspView.setBounds (r.removeFromBottom (ih));
        split->setBounds (r.removeFromBottom (12));
        const bool scroll = natural > ih;
        inspector->setSize (inspView.getWidth() - (scroll ? inspView.getScrollBarThickness() : 0), juce::jmax (ih, natural));
        auto capRow = r.removeFromTop (22);
        goStopsTgl.setBounds (capRow.removeFromRight (juce::jmin (300, capRow.getWidth() / 2)));
        listCaption.setBounds (capRow.withTrimmedTop (4));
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
        for (auto* c : std::initializer_list<const juce::Component*> { &goBtn, &pauseBtn, &stopAllBtn, &stopListBtn, &stopPadsBtn, &detachBtn, &selPrevBtn, &selNextBtn })
            if (c->isVisible() && screenHit (*c, p)) return true;
        if (list != nullptr && screenHit (*list, p)) return true;
        for (auto* pad : pads) if (pad->isVisible() && screenHit (*pad, p)) return true;
        return inspector != nullptr && inspector->isLiveAllowedAt (p);
    }
}
