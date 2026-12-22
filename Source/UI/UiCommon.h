#pragma once

#include "../Core/Session.h"

namespace bal::ui
{
    /** Palette « Point Vidéo » : ardoise, touches de console, ambre et rouge antenne. */
    namespace col
    {
        inline juce::Colour bg       { 0xff12161d };   // --rack
        inline juce::Colour panel    { 0xff1a2029 };   // --panel
        inline juce::Colour row      { 0xff161b23 };   // --row
        inline juce::Colour panel2   { 0xff222a35 };   // --key (touche)
        inline juce::Colour keyHi    { 0xff2a3441 };   // --key-hi
        inline juce::Colour field    { 0xff10141a };   // --field
        inline juce::Colour line     { 0xff29313d };   // --line
        inline juce::Colour text     { 0xffe9edf3 };
        inline juce::Colour dim      { 0xff8e98a7 };
        inline juce::Colour faint    { 0xff5d6676 };
        inline juce::Colour accent   { 0xfff2b53a };   // --amber
        inline juce::Colour amberInk { 0xff241a05 };
        inline juce::Colour green    { 0xff2fbf6c };   // --go
        inline juce::Colour yellow   { 0xfff2b53a };
        inline juce::Colour orange   { 0xfff08a3a };
        inline juce::Colour red      { 0xffe2433f };   // --pgm
        inline juce::Colour blue     { 0xff5aa9e6 };
        inline juce::Colour learn    { 0xffb36bff };
        // néon du logo (rack d'effets)
        inline juce::Colour neonCyan   { 0xff3fd8f2 };
        inline juce::Colour neonBlue   { 0xff6a8cff };
        inline juce::Colour neonViolet { 0xffb45cff };
        inline juce::Colour rackFace   { 0xff171b22 };
    }

    /** Mode « daylight » (affichage clair, lisible en plein jour / régie éclairée) ou sombre. */
    inline bool daylightMode = false;
    inline float textScale = 1.0f;
    inline void applyTheme (bool daylight)
    {
        daylightMode = daylight;
        using C = juce::Colour;
        if (daylight)
        {
            col::bg = C (0xffe9edf2); col::panel = C (0xfff8f9fb); col::row = C (0xfff1f4f7); col::panel2 = C (0xffdfe5ec);
            col::keyHi = C (0xffd1d9e3); col::field = C (0xffffffff); col::line = C (0xffc3ccd8); col::text = C (0xff151b23);
            col::dim = C (0xff566170); col::faint = C (0xff8792a1); col::accent = C (0xffe0a018); col::amberInk = C (0xff241a05);
            col::green = C (0xff1f9d55); col::yellow = C (0xffd99a12); col::orange = C (0xffdb6f1c); col::red = C (0xffd5302c);
            col::blue = C (0xff2f7fc4); col::learn = C (0xff8a45e0);
            col::neonCyan = C (0xff0aa3c4); col::neonBlue = C (0xff4766e8); col::neonViolet = C (0xff8b3fe0); col::rackFace = C (0xfffcfdfe);
        }
        else
        {
            col::bg = C (0xff12161d); col::panel = C (0xff1a2029); col::row = C (0xff161b23); col::panel2 = C (0xff222a35);
            col::keyHi = C (0xff2a3441); col::field = C (0xff10141a); col::line = C (0xff29313d); col::text = C (0xffe9edf3);
            col::dim = C (0xff8e98a7); col::faint = C (0xff5d6676); col::accent = C (0xfff2b53a); col::amberInk = C (0xff241a05);
            col::green = C (0xff2fbf6c); col::yellow = C (0xfff2b53a); col::orange = C (0xfff08a3a); col::red = C (0xffe2433f);
            col::blue = C (0xff5aa9e6); col::learn = C (0xffb36bff);
            col::neonCyan = C (0xff3fd8f2); col::neonBlue = C (0xff6a8cff); col::neonViolet = C (0xffb45cff); col::rackFace = C (0xff171b22);
        }
    }
    /** Reconstruit l'interface (après changement de thème / taille de texte). Fourni par la fenêtre principale. */
    inline std::function<void()> rebuildUi;

    /** Le point écran p est-il sur ce composant (visible) ? */
    inline bool screenHit (const juce::Component& c, juce::Point<int> p) { return c.isShowing() && c.getScreenBounds().contains (p); }

    /** Dégradé néon cyan -> violet du logo. */
    inline juce::ColourGradient neonGradient (juce::Rectangle<float> r, float alpha = 1.0f)
    {
        juce::ColourGradient g (col::neonCyan.withMultipliedAlpha (alpha), r.getX(), r.getY(),
                                col::neonViolet.withMultipliedAlpha (alpha), r.getRight(), r.getBottom(), false);
        g.addColour (0.5, col::neonBlue.withMultipliedAlpha (alpha));
        return g;
    }

    /** Unité de rack façon logo : face sombre, contour néon lumineux, vis aux coins. */
    void drawRackUnit (juce::Graphics& g, juce::Rectangle<float> r, bool active, bool highlight = false);
    /** Pulsation (motif du logo) en filigrane. */
    void drawNeonPulse (juce::Graphics& g, juce::Rectangle<float> r, float alpha);

    /** Polices Barlow intégrées (OFL). */
    juce::Font uiFont (float size, bool bold = false);
    juce::Font titleFont (float size);       // Barlow Condensed 700
    juce::Font monoFont (float size);

    /** Largeur d'un texte (compatible JUCE 7 et 8). */
    inline float textWidth (const juce::Font& f, const juce::String& t)
    {
       #if JUCE_MAJOR_VERSION >= 8
        return juce::GlyphArrangement::getStringWidth (f, t);
       #else
        return f.getStringWidthFloat (t);
       #endif
    }

    /** Style d'un bouton : primaire (ambre), GO (vert), danger (rouge). */
    inline void setButtonStyle (juce::Button& b, const char* style) { b.getProperties().set ("style", style); }

    /** Icônes vectorielles (les polices ne contiennent pas ces symboles). */
    enum class Icon { none, play, stop, toStart, menu, up, down, prev, next, window, attach, chevron, plus, loop, follow, cont,
                      close, editors, wires, speakerOff, parallel, keyboard, assign, grid, sun };
    void drawIcon (juce::Graphics& g, Icon icon, juce::Rectangle<float> r, juce::Colour c);

    /** Logo BAL : touche de console avec le point rouge (comme le « PV » de Point Vidéo). */
    void drawLogo (juce::Graphics& g, juce::Rectangle<float> r);

    /** Bouton avec icône et libellé (ex. transport : ▶ LECTURE). */
    class IconButton : public juce::Button
    {
    public:
        IconButton (Icon i, const juce::String& label = {}, const juce::String& tooltip = {})
            : juce::Button (label), icon (i) { setTooltip (tooltip.isNotEmpty() ? tooltip : label); }
        Icon icon;
        juce::Colour iconColour {};   // transparent = couleur du texte du thème
        void paintButton (juce::Graphics& g, bool over, bool down) override;
    };

    /** Rend un bouton (ou un sélecteur segmenté) assignable en mode LEARN. À réserver aux commandes de jeu :
        les boutons d'édition, de fenêtre ou de réglage restent hors LEARN. TargetButton / TargetSlider le sont d'office. */
    inline void setLearnable (juce::Component& c)
    {
        c.getProperties().set ("learnable", true);
        // libellé figé : celui affiché peut changer (REC -> EN REC, texte masqué si la fenêtre est étroite) sans perdre l'assignation
        if (auto* b = dynamic_cast<juce::Button*> (&c)) c.getProperties().set ("learnLabel", b->getButtonText().trim());
    }
    inline bool isLearnable (const juce::Component& c) { return (bool) c.getProperties()["learnable"]; }

    /** Bouton « néon » BAL : liseré cyan → violet lumineux, très visible (Assigner, LEARN, flèches de cue).
        `lit` = état actif : fond néon plein qui pulse (ex. LEARN enclenché). */
    class NeonButton : public juce::Button, private juce::Timer
    {
    public:
        NeonButton (Icon i, const juce::String& label, const juce::String& tooltip = {})
            : juce::Button (label), icon (i) { setTooltip (tooltip.isNotEmpty() ? tooltip : label); }
        Icon icon;
        float fontSize = 15.0f;
        void setLit (bool b)
        {
            if (b == lit) return;
            lit = b;
            if (lit) startTimerHz (30); else { stopTimer(); phase = 0; }
            repaint();
        }
        bool isLit() const { return lit; }
        void paintButton (juce::Graphics& g, bool over, bool down) override
        {
            auto r = getLocalBounds().toFloat().reduced (3.0f);
            const float pulse = lit ? 0.65f + 0.35f * std::sin ((float) phase * 0.21f) : 1.0f;
            for (int k = 3; k >= 1; --k)   // halo
            {
                g.setGradientFill (neonGradient (r, (lit ? 0.22f : (over ? 0.16f : 0.09f)) * pulse / (float) k));
                g.fillRoundedRectangle (r.expanded (1.6f * (float) k), 8.0f + (float) k);
            }
            if (lit)
            {
                g.setGradientFill (neonGradient (r, 0.55f + 0.4f * pulse));
                g.fillRoundedRectangle (r.translated (0, down ? 1.0f : 0.0f), 7.0f);
            }
            else
            {
                g.setColour (col::panel2.brighter (over ? 0.12f : 0.0f));
                g.fillRoundedRectangle (r.translated (0, down ? 1.0f : 0.0f), 7.0f);
            }
            g.setGradientFill (neonGradient (r, isEnabled() ? 1.0f : 0.35f));
            juce::Path p; p.addRoundedRectangle (r, 7.0f);
            g.strokePath (p, juce::PathStrokeType (lit ? 2.5f : 2.0f));
            const auto ink = lit ? juce::Colour (0xff0b0a1a) : (isEnabled() ? col::text : col::dim);
            auto content = r.reduced (8.0f, 4.0f);
            const auto text = getButtonText();
            if (text.isEmpty())
            {
                if (icon != Icon::none) drawIcon (g, icon, content.withSizeKeepingCentre (juce::jmin (content.getWidth(), content.getHeight()), juce::jmin (content.getWidth(), content.getHeight())), lit ? ink : col::neonCyan);
                return;
            }
            g.setFont (titleFont (fontSize));
            const float tw = juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), text);
            const float iw = icon != Icon::none ? juce::jmin (content.getHeight() * 0.8f, 22.0f) : 0.0f;
            const float total = juce::jmin (content.getWidth(), tw + (iw > 0 ? iw + 7.0f : 0.0f));
            auto a = content.withSizeKeepingCentre (total, content.getHeight());
            if (iw > 0) { drawIcon (g, icon, a.removeFromLeft (iw).withSizeKeepingCentre (iw, iw), lit ? ink : col::neonCyan); a.removeFromLeft (7.0f); }
            g.setColour (ink);
            g.drawFittedText (text, a.toNearestInt(), juce::Justification::centredLeft, 1, 0.8f);
        }
    private:
        void timerCallback() override { ++phase; repaint(); }
        bool lit = false;
        int phase = 0;
    };

    /** Sélecteur segmenté (comme Liste / Pads dans Point Vidéo). */
    class Segmented : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        explicit Segmented (juce::StringArray items) : labels (std::move (items)) {}
        std::function<void (int)> onChange;
        int getSelected() const { return selected; }
        int getNumItems() const { return labels.size(); }
        juce::String getItemLabel (int i) const { return labels[i]; }
        void setSelected (int i, bool notify = false) { selected = i; repaint(); if (notify && onChange) onChange (i); }
        void paint (juce::Graphics&) override;
        /** Icône optionnelle devant le libellé du segment i (drapeau, baguette…). */
        std::function<void (juce::Graphics&, int, juce::Rectangle<float>)> drawIcon;
        void mouseDown (const juce::MouseEvent& e) override
        {
            const int i = juce::jlimit (0, labels.size() - 1, e.x * labels.size() / juce::jmax (1, getWidth()));
            if (i != selected) setSelected (i, true);
        }
    private:
        juce::StringArray labels;
        int selected = 0;
    };

    /** Bouton texte précédé d'une icône dessinée (télécommande, langue…). */
    class DrawnIconButton : public juce::TextButton
    {
    public:
        using juce::TextButton::TextButton;
        std::function<void (juce::Graphics&, juce::Rectangle<float>, juce::Colour)> drawIcon;
        float fontSize = 14.0f;
        void paintButton (juce::Graphics& g, bool over, bool down) override
        {
            getLookAndFeel().drawButtonBackground (g, *this, findColour (getToggleState() ? buttonOnColourId : buttonColourId), over, down);
            auto r = getLocalBounds().toFloat().reduced (8.0f, 4.0f);
            const auto f = uiFont (fontSize, true);
            const float tw = textWidth (f, getButtonText());
            const float ih = r.getHeight(), iw = drawIcon ? ih * 1.25f : 0.0f, gap = drawIcon ? 7.0f : 0.0f;
            const float x = juce::jmax (r.getX(), r.getCentreX() - (iw + gap + tw) / 2.0f);
            const auto ink = findColour (getToggleState() ? textColourOnId : textColourOffId).withMultipliedAlpha (isEnabled() ? 1.0f : 0.5f);
            if (drawIcon) drawIcon (g, { x, r.getY(), iw, ih }, ink);
            g.setColour (ink);
            g.setFont (f);
            g.drawText (getButtonText(), juce::Rectangle<float> (x + iw + gap, r.getY(), r.getRight() - (x + iw + gap), ih), juce::Justification::centredLeft, true);
        }
    };

    /** Petit libellé de section (majuscules, gris), comme les labels de Point Vidéo. */
    inline void styleCaption (juce::Label& l, const juce::String& text, juce::Justification j = juce::Justification::centredLeft)
    {
        l.setText (text, juce::dontSendNotification);
        l.setFont (uiFont (11.0f, true));
        l.setColour (juce::Label::textColourId, col::dim);
        l.setJustificationType (j);
        l.setInterceptsMouseClicks (false, false);
    }

    /** Menu contextuel commun à toutes les commandes pilotables : learn, suppression du mapping, automation. */
    void showTargetMenu (Session& session, const ControlTarget& target, juce::Component* anchor);
    bool isTargetMapped (Session& session, const ControlTarget& target);

    /** Bouton pilotable (clic droit = learn). */
    class TargetButton : public juce::TextButton
    {
    public:
        TargetButton (Session& s, const juce::String& text) : juce::TextButton (text), session (s) {}
        ControlTarget target;
        void mouseDown (const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu() && target.isValid()) { showTargetMenu (session, target, this); return; }
            juce::TextButton::mouseDown (e);
        }
        void mouseUp (const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu()) return;
            juce::TextButton::mouseUp (e);
        }
        void paintOverChildren (juce::Graphics& g) override
        {
            if (target.isValid() && isTargetMapped (session, target))
            {
                g.setColour (col::learn);
                g.fillEllipse ((float) getWidth() - 7.0f, 2.0f, 5.0f, 5.0f);
            }
        }
    private:
        Session& session;
    };

    /** Potard pilotable (clic droit = learn). */
    /** Gros bouton MUTE de rack : impossible à rater (rouge plein + halo quand le rack est coupé). */
    class BigMuteButton : public TargetButton
    {
    public:
        explicit BigMuteButton (Session& s) : TargetButton (s, "MUTE") { setClickingTogglesState (true); }
        void paintButton (juce::Graphics& g, bool over, bool down) override
        {
            auto r = getLocalBounds().toFloat().reduced (3.0f);
            const bool on = getToggleState();
            if (on)
            {
                for (int i = 3; i >= 1; --i)
                {
                    g.setColour (juce::Colour (0xffe2433f).withAlpha (0.12f / (float) i));
                    g.fillRoundedRectangle (r.expanded (2.5f * (float) i), 10.0f);
                }
                g.setGradientFill (juce::ColourGradient (juce::Colour (0xffff5a52), 0, r.getY(), juce::Colour (0xffb8231f), 0, r.getBottom(), false));
            }
            else
                g.setGradientFill (juce::ColourGradient (juce::Colour (0xff2a3441).brighter (over ? 0.1f : 0.0f), 0, r.getY(), juce::Colour (0xff1d242e), 0, r.getBottom(), false));
            g.fillRoundedRectangle (r.translated (0, down ? 1.0f : 0.0f), 8.0f);
            g.setColour (on ? juce::Colour (0xffff8a84) : juce::Colour (0xffe2433f).withAlpha (over ? 0.9f : 0.6f));
            g.drawRoundedRectangle (r, 8.0f, on ? 2.0f : 1.5f);
            auto ic = r.removeFromLeft (r.getHeight() * 0.62f).reduced (r.getHeight() * 0.12f);
            drawIcon (g, Icon::speakerOff, ic.translated (6.0f, 0.0f), on ? juce::Colours::white : juce::Colour (0xffe2433f));
            g.setColour (on ? juce::Colours::white : juce::Colour (0xffe9edf3));
            g.setFont (juce::FontOptions (r.getHeight() * 0.36f, juce::Font::bold));
            g.drawFittedText (on ? BAL_TR ("MUTÉ") : juce::String ("MUTE"), r.toNearestInt(), juce::Justification::centred, 1);
        }
    };

    class TargetSlider : public juce::Slider
    {
    public:
        explicit TargetSlider (Session& s) : session (s)
        {
            setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
            setTextBoxStyle (juce::Slider::TextBoxBelow, false, 60, 14);
            setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        }
        ControlTarget target;
        void mouseDown (const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu() && target.isValid()) { showTargetMenu (session, target, this); return; }
            juce::Slider::mouseDown (e);
        }
        void paintOverChildren (juce::Graphics& g) override
        {
            if (target.isValid() && isTargetMapped (session, target))
            {
                g.setColour (col::learn);
                g.fillEllipse ((float) getWidth() - 7.0f, 2.0f, 5.0f, 5.0f);
            }
        }
    private:
        Session& session;
    };

    /** VU-mètre vertical à crête, valeur lue via un callback. */
    class Meter : public juce::Component
    {
    public:
        std::function<float()> source;
        void update()
        {
            const float v = source ? source() : 0.0f;
            level = juce::jmax (v, level * 0.82f);
            if (v > peakHold) { peakHold = v; holdTicks = 30; }
            else if (--holdTicks < 0) peakHold *= 0.95f;
            repaint();
        }
        bool neon = false;
        void paint (juce::Graphics& g) override
        {
            auto r = getLocalBounds().toFloat();
            g.setColour (juce::Colours::black.withAlpha (0.6f));
            g.fillRoundedRectangle (r, 2.0f);
            auto toY = [&] (float lin) { return r.getBottom() - juce::jlimit (0.0f, 1.0f, (gainToDb (lin) + 60.0f) / 66.0f) * r.getHeight(); };
            const float y = toY (level);
            juce::ColourGradient grad (col::red, r.getX(), r.getY(), neon ? col::neonCyan : col::green, r.getX(), r.getBottom(), false);
            grad.addColour (0.08, neon ? col::neonViolet : col::accent);
            grad.addColour (0.3, neon ? col::neonBlue : col::green);
            g.setGradientFill (grad);
            g.fillRect (r.withTop (y));
            g.setColour (gainToDb (peakHold) > -0.5f ? col::red : col::text.withAlpha (0.8f));
            g.fillRect (r.getX(), toY (peakHold), r.getWidth(), 1.5f);
        }
    private:
        float level = 0, peakHold = 0;
        int holdTicks = 0;
    };

    /** Bouton bascule : voyant (LED) de la couleur donnée quand il est actif. */
    inline void styleToggle (juce::TextButton& b, juce::Colour on)
    {
        b.setClickingTogglesState (true);
        b.setColour (juce::TextButton::buttonOnColourId, on);
        b.setColour (juce::TextButton::buttonColourId, col::panel2);
        b.setColour (juce::TextButton::textColourOnId, col::text);
        b.setColour (juce::TextButton::textColourOffId, col::text);
    }
    /** Contour clignotant autour du réglage en attente de MIDI / OSC learn.
        Posé sur la fenêtre qui contient le réglage (jamais coupé), il suit le réglage et disparaît
        dès que l'apprentissage est fini ou annulé. */
    class LearnHighlight : public juce::Component, private juce::Timer
    {
    public:
        static void show (juce::Component* target, Session& s)
        {
            current().deleteAndZero();
            if (target == nullptr || ! s.control->isLearning()) return;
            auto* top = target->getTopLevelComponent();
            if (top == nullptr) return;
            auto* h = new LearnHighlight (target, s);
            top->addAndMakeVisible (h);
            h->setAlwaysOnTop (true);
            h->follow();
            current() = h;
        }
        void paint (juce::Graphics& g) override
        {
            const float a = 0.75f + 0.25f * std::sin ((float) phase * 0.25f);
            auto r = getLocalBounds().toFloat().reduced (2.0f, 2.0f);
            r.removeFromTop (16.0f);
            g.setColour (col::yellow.withAlpha (0.25f * a));
            g.drawRoundedRectangle (r.expanded (1.5f), 7.0f, 5.0f);
            g.setColour (col::yellow.withAlpha (a));
            g.drawRoundedRectangle (r, 6.0f, 2.5f);
            auto tag = getLocalBounds().toFloat().removeFromTop (15.0f).withWidth (juce::jmin ((float) getWidth(), 96.0f));
            g.setColour (col::yellow);
            g.fillRoundedRectangle (tag, 3.0f);
            g.setColour (juce::Colours::black);
            g.setFont (titleFont (10.0f));
            g.drawText ("LEARN...", tag, juce::Justification::centred);
        }
    private:
        LearnHighlight (juce::Component* t, Session& s) : target (t), session (s), learnt (s.control->getLearnTarget())
        {
            setInterceptsMouseClicks (false, false);
            startTimerHz (30);
        }
        static juce::Component::SafePointer<LearnHighlight>& current()
        {
            static juce::Component::SafePointer<LearnHighlight> c;
            return c;
        }
        void follow()
        {
            auto* top = getParentComponent();
            if (target == nullptr || top == nullptr || ! target->isShowing()) { setVisible (false); return; }
            setVisible (true);
            const auto t = top->getLocalArea (target, target->getLocalBounds());
            setBounds (t.expanded (5).withTop (t.getY() - 21));
        }
        void timerCallback() override
        {
            ++phase;
            if (target == nullptr || ! session.control->isLearning() || ! (session.control->getLearnTarget() == learnt))
            {
                stopTimer();
                juce::MessageManager::callAsync ([sp = juce::Component::SafePointer<LearnHighlight> (this)] { if (sp != nullptr) delete sp.getComponent(); });
                return;
            }
            follow();
            repaint();
        }
        juce::Component::SafePointer<juce::Component> target;
        Session& session;
        ControlTarget learnt;
        int phase = 0;
    };
}
