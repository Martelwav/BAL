#pragma once

#include "UiCommon.h"
#include <typeinfo>

namespace bal::ui
{
    /** Mode LEARN global : les commandes de jeu (réglages pilotables, et boutons marqués par setLearnable)
        deviennent assignables à une touche du clavier, un contrôleur MIDI ou une commande OSC.
        Les boutons qui n'ont pas de cible dédiée sont repérés par un identifiant stable
        (chemin dans l'interface + libellé), dont l'empreinte sert d'index à ControlTarget::uiButton. */
    namespace learn
    {
        inline juce::String labelOf (juce::Component* c)
        {
            if (auto* b = dynamic_cast<juce::Button*> (c))
            {
                if (const auto fixed = b->getProperties()["learnLabel"].toString(); fixed.isNotEmpty()) return fixed;
                if (b->getButtonText().trim().isNotEmpty()) return b->getButtonText().trim();
                if (b->getTooltip().isNotEmpty()) return b->getTooltip().upToFirstOccurrenceOf ("  ·", false, false).trim();
            }
            if (auto* t = dynamic_cast<juce::SettableTooltipClient*> (c))
                if (t->getTooltip().isNotEmpty()) return t->getTooltip().upToFirstOccurrenceOf ("  ·", false, false).trim();
            return c->getName();
        }

        /** Identifiant stable d'un bouton : classes des parents (avec rang parmi les frères de même classe)
            + libellé. `segment` : index d'un élément de sélecteur segmenté (onglets…). */
        inline juce::String idFor (juce::Component* c, int segment = -1)
        {
            juce::StringArray path;
            for (auto* p = c; p != nullptr; p = p->getParentComponent())
            {
                juce::String part = p->getComponentID().isNotEmpty() ? p->getComponentID() : juce::String (typeid (*p).name());
                if (auto* parent = p->getParentComponent())
                {
                    int rank = 0;
                    for (auto* sib : parent->getChildren())
                    {
                        if (sib == p) break;
                        if (typeid (*sib) == typeid (*p)) ++rank;
                    }
                    if (rank > 0) part << "#" << rank;
                }
                path.insert (0, part);
            }
            juce::String label = labelOf (c);
            if (auto* s = dynamic_cast<Segmented*> (c); s != nullptr && segment >= 0)
                label = s->getItemLabel (segment);
            return path.joinIntoString ("/") + "|" + label + (segment >= 0 ? "#" + juce::String (segment) : juce::String());
        }

        inline int hashOf (const juce::String& id) { return id.hashCode() & 0x7fffffff; }

        /** Ce que l'on peut assigner sous un point : cible dédiée (TargetButton / TargetSlider) ou bouton d'interface. */
        struct Pick
        {
            juce::Component* comp = nullptr;
            ControlTarget target;
            juce::String uiId;
            bool clearOnly = false;   // bouton hors LEARN mais assigné par une ancienne version : on peut seulement l'effacer
        };

        inline bool isMapped (Session& s, const ControlTarget& t)
        {
            if (isTargetMapped (s, t)) return true;
            for (auto& k : s.control->keyMappings) if (k.target == t) return true;
            return false;
        }

        inline Pick pickUiButton (Session& session, juce::Component* c, int segment = -1)
        {
            Pick k { c, {}, idFor (c, segment) };
            k.target.type = ControlTarget::Type::uiButton;
            k.target.index = hashOf (k.uiId);
            k.clearOnly = ! isLearnable (*c);
            if (k.clearOnly && ! isMapped (session, k.target)) return {};
            return k;
        }

        inline Pick pickFrom (Session& session, juce::Component* c, juce::Point<int> posInC)
        {
            for (auto* p = c; p != nullptr; p = p->getParentComponent())
            {
                if (auto* tb = dynamic_cast<TargetButton*> (p); tb != nullptr && tb->target.isValid()) return { p, tb->target, {} };
                if (auto* ts = dynamic_cast<TargetSlider*> (p); ts != nullptr && ts->target.isValid()) return { p, ts->target, {} };
                if (auto* s = dynamic_cast<Segmented*> (p); s != nullptr && s->getNumItems() > 0)
                {
                    const auto local = s->getLocalPoint (c, posInC);
                    const int i = juce::jlimit (0, s->getNumItems() - 1, local.x * s->getNumItems() / juce::jmax (1, s->getWidth()));
                    return pickUiButton (session, p, i);
                }
                if (dynamic_cast<juce::Button*> (p) != nullptr) return pickUiButton (session, p);
            }
            return {};
        }

        /** Parcourt les fenêtres de BAL et déclenche le bouton dont l'empreinte correspond. */
        inline bool trigger (int hash)
        {
            std::function<bool (juce::Component*)> visit = [&] (juce::Component* c) -> bool
            {
                if (auto* s = dynamic_cast<Segmented*> (c))
                {
                    for (int i = 0; i < s->getNumItems(); ++i)
                        if (hashOf (idFor (c, i)) == hash) { s->setSelected (i, true); return true; }
                }
                else if (auto* b = dynamic_cast<juce::Button*> (c))
                {
                    if (hashOf (idFor (c)) == hash)
                    {
                        if (b->isEnabled()) b->triggerClick();
                        return true;
                    }
                }
                for (auto* ch : c->getChildren())
                    if (visit (ch)) return true;
                return false;
            };
            auto& d = juce::Desktop::getInstance();
            for (int i = 0; i < d.getNumComponents(); ++i)
                if (auto* top = d.getComponent (i))
                    if (visit (top)) return true;
            return false;
        }
    }

    /** Calque transparent posé sur une fenêtre pendant le mode LEARN : contour néon qui pulse,
        bandeau d'explication, survol des éléments assignables, clic = choisir l'élément à assigner. */
    class LearnOverlay : public juce::Component, private juce::Timer
    {
    public:
        LearnOverlay (Session& s, std::function<bool (juce::Point<int>)> passThroughFn)
            : session (s), passThrough (std::move (passThroughFn))
        {
            setAlwaysOnTop (true);
            startTimerHz (30);
        }

        bool hitTest (int x, int y) override
        {
            if (probing) return false;
            return ! (passThrough && passThrough ({ x, y }));
        }

        void paint (juce::Graphics& g) override
        {
            const float pulse = 0.6f + 0.4f * std::sin ((float) phase * 0.18f);
            auto r = getLocalBounds().toFloat();
            g.setGradientFill (neonGradient (r, 0.9f * pulse));
            juce::Path frame; frame.addRoundedRectangle (r.reduced (2.0f), 6.0f);
            g.strokePath (frame, juce::PathStrokeType (4.0f));
            g.setGradientFill (neonGradient (r, 0.25f * pulse));
            juce::Path halo; halo.addRoundedRectangle (r.reduced (7.0f), 8.0f);
            g.strokePath (halo, juce::PathStrokeType (6.0f));

            // éléments déjà assignés : pastille violette
            for (auto& m : mapped)
            {
                g.setColour (col::neonViolet.withAlpha (0.35f));
                g.drawRoundedRectangle (m.toFloat().expanded (2.0f), 5.0f, 1.5f);
                g.setColour (col::neonViolet);
                g.fillEllipse ((float) m.getRight() - 6.0f, (float) m.getY() - 3.0f, 9.0f, 9.0f);
            }
            // survol
            if (! hoverRect.isEmpty())
            {
                g.setColour (col::neonCyan.withAlpha (0.18f));
                g.fillRoundedRectangle (hoverRect.toFloat().expanded (3.0f), 6.0f);
                g.setColour (col::neonCyan);
                g.drawRoundedRectangle (hoverRect.toFloat().expanded (3.0f), 6.0f, 2.0f);
            }

            // bandeau
            juce::String msg;
            if (session.control->isLearning())
                msg = BAL_TR ("En attente : ") + session.describeTarget (session.control->getLearnTarget())
                      + BAL_TR ("  →  appuyez sur une touche, bougez un contrôleur MIDI ou envoyez un OSC");
            else if (session.control->lastLearnMessage.isNotEmpty() && ! session.control->lastLearnMessage.startsWith ("Learn"))
                msg = juce::String::fromUTF8 ("✓ ") + session.control->lastLearnMessage + BAL_TR ("   ·   cliquez un autre bouton, ou LEARN pour terminer");
            else
                msg = BAL_TR ("LEARN : cliquez un bouton ou un réglage, puis appuyez sur une touche / un contrôleur MIDI / un OSC   ·   clic droit : effacer   ·   Échap : terminer");
            g.setFont (titleFont (17.0f));
            const float w = juce::jmin (r.getWidth() - 40.0f, juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), msg) + 40.0f);
            auto pill = juce::Rectangle<float> (w, 32.0f).withCentre ({ r.getCentreX(), r.getBottom() - 30.0f });
            g.setColour (juce::Colour (0xf00b0a1a));
            g.fillRoundedRectangle (pill, 16.0f);
            g.setGradientFill (neonGradient (pill, 1.0f));
            juce::Path pp; pp.addRoundedRectangle (pill, 16.0f);
            g.strokePath (pp, juce::PathStrokeType (2.0f));
            g.setColour (juce::Colours::white);
            g.drawFittedText (msg, pill.reduced (16.0f, 2.0f).toNearestInt(), juce::Justification::centred, 1, 0.7f);
        }

        void mouseMove (const juce::MouseEvent& e) override
        {
            const auto k = pickAt (e.getPosition());
            hoverRect = k.comp != nullptr ? getLocalArea (k.comp, k.comp->getLocalBounds()) : juce::Rectangle<int>();
            repaint();
        }
        void mouseExit (const juce::MouseEvent&) override { hoverRect = {}; repaint(); }

        void mouseDown (const juce::MouseEvent& e) override
        {
            const auto k = pickAt (e.getPosition());
            if (k.comp == nullptr) return;
            if (k.uiId.isNotEmpty()) session.control->uiButtonNames[k.target.index] = k.uiId;
            if (e.mods.isPopupMenu())
            {
                if (learn::isMapped (session, k.target)) { session.control->removeMappingsFor (k.target); session.markDirty(); }
                refreshMapped();
                return;
            }
            if (k.clearOnly) return;
            session.control->startLearn (k.target);
            LearnHighlight::show (k.comp, session);
        }

        void refreshMapped()
        {
            mapped.clear();
            auto* parent = getParentComponent();
            if (parent == nullptr) return;
            std::function<void (juce::Component*)> visit = [&] (juce::Component* c)
            {
                if (c == this || ! c->isShowing()) return;
                ControlTarget t;
                if (auto* tb = dynamic_cast<TargetButton*> (c)) t = tb->target;
                else if (auto* ts = dynamic_cast<TargetSlider*> (c)) t = ts->target;
                else if (dynamic_cast<juce::Button*> (c) != nullptr) { t.type = ControlTarget::Type::uiButton; t.index = learn::hashOf (learn::idFor (c)); }
                if (t.isValid() && learn::isMapped (session, t))
                    mapped.add (getLocalArea (c, c->getLocalBounds()));
                if (auto* s = dynamic_cast<Segmented*> (c))
                    for (int i = 0; i < s->getNumItems(); ++i)
                    {
                        ControlTarget st; st.type = ControlTarget::Type::uiButton; st.index = learn::hashOf (learn::idFor (c, i));
                        if (learn::isMapped (session, st))
                        {
                            auto a = getLocalArea (c, c->getLocalBounds());
                            const int w = a.getWidth() / s->getNumItems();
                            mapped.add (a.withX (a.getX() + i * w).withWidth (w));
                        }
                    }
                for (auto* ch : c->getChildren()) visit (ch);
            };
            visit (parent);
        }

    private:
        learn::Pick pickAt (juce::Point<int> p)
        {
            auto* parent = getParentComponent();
            if (parent == nullptr) return {};
            probing = true;
            const auto pp = parent->getLocalPoint (this, p);
            auto* c = parent->getComponentAt (pp);
            probing = false;
            if (c == nullptr || c == parent) return {};
            return learn::pickFrom (session, c, c->getLocalPoint (parent, pp));
        }

        void timerCallback() override
        {
            ++phase;
            if (phase % 15 == 0) refreshMapped();
            repaint();
        }

        Session& session;
        std::function<bool (juce::Point<int>)> passThrough;
        bool probing = false;
        int phase = 0;
        juce::Rectangle<int> hoverRect;
        juce::Array<juce::Rectangle<int>> mapped;
    };
}
