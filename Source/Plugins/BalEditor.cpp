#include "BalProcessor.h"
#include "../BalBranding.h"

namespace bal
{
    namespace
    {
        const juce::Colour bg (0xff0f1218), panel (0xff171c24), accent (0xff3fd8f2), text (0xffe9edf3),
                           violet (0xffb45cff), amber (0xfff2b53a);

        /** Couleur d'accent d'un groupe (bandes d'EQ, sections) : palette néon. */
        juce::Colour groupColour (int i)
        {
            const juce::uint32 c[] = { 0xff3fd8f2, 0xffb45cff, 0xfff2b53a, 0xff2fbf6c, 0xffff5fa2, 0xff6a8cff, 0xfff08a3a, 0xff3fe0b0 };
            return juce::Colour (c[(size_t) i % 8]);
        }

        /** Habillage « vrai plugin » : potards néon avec halo, interrupteurs à LED, listes sombres. */
        class PluginLnF : public juce::LookAndFeel_V4
        {
        public:
            PluginLnF()
            {
                setColour (juce::Slider::textBoxTextColourId, text);
                setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
                setColour (juce::ComboBox::backgroundColourId, juce::Colour (0xff0b0e13));
                setColour (juce::ComboBox::outlineColourId, juce::Colour (0xff2a3240));
                setColour (juce::ComboBox::textColourId, text);
                setColour (juce::ComboBox::arrowColourId, accent);
                setColour (juce::PopupMenu::backgroundColourId, panel);
                setColour (juce::PopupMenu::highlightedBackgroundColourId, accent.withAlpha (0.3f));
                setColour (juce::Label::textColourId, text);
                setColour (juce::TextButton::textColourOffId, text.withAlpha (0.8f));
                setColour (juce::TextButton::textColourOnId, juce::Colours::white);
            }

            juce::Typeface::Ptr getTypefaceForFont (const juce::Font& f) override
            {
                auto& def = juce::LookAndFeel::getDefaultLookAndFeel();
                if (&def != this) return def.getTypefaceForFont (f);   // polices Barlow de BAL
                return LookAndFeel_V4::getTypefaceForFont (f);
            }

            void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float a0, float a1, juce::Slider& s) override
            {
                const auto c = s.findColour (juce::Slider::rotarySliderFillColourId);
                auto b = juce::Rectangle<float> ((float) x, (float) y, (float) w, (float) h).reduced (4.0f);
                const float rad = juce::jmin (b.getWidth(), b.getHeight()) * 0.5f;
                const auto ctr = b.getCentre();
                const float angle = a0 + pos * (a1 - a0);
                const float track = juce::jmax (3.0f, rad * 0.16f);

                // anneau de fond
                juce::Path bgArc;
                bgArc.addCentredArc (ctr.x, ctr.y, rad - track, rad - track, 0, a0, a1, true);
                g.setColour (juce::Colour (0xff232a35));
                g.strokePath (bgArc, juce::PathStrokeType (track, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

                // arc de valeur (depuis le centre pour les réglages bipolaires) avec halo
                const bool bipolar = s.getMinimum() < 0.0 && s.getMaximum() > 0.0;
                const float from = bipolar ? a0 + (float) ((0.0 - s.getMinimum()) / (s.getMaximum() - s.getMinimum())) * (a1 - a0) : a0;
                juce::Path val;
                val.addCentredArc (ctr.x, ctr.y, rad - track, rad - track, 0, juce::jmin (from, angle), juce::jmax (from, angle), true);
                g.setColour (c.withAlpha (0.22f));
                g.strokePath (val, juce::PathStrokeType (track * 2.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
                g.setGradientFill (juce::ColourGradient (c.brighter (0.3f), ctr.x - rad, ctr.y - rad, c.darker (0.1f), ctr.x + rad, ctr.y + rad, false));
                g.strokePath (val, juce::PathStrokeType (track, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

                // bouton central bombé
                const float kr = rad - track * 2.3f;
                g.setGradientFill (juce::ColourGradient (juce::Colour (0xff3a4352), ctr.x, ctr.y - kr, juce::Colour (0xff161a21), ctr.x, ctr.y + kr, false));
                g.fillEllipse (juce::Rectangle<float> (kr * 2, kr * 2).withCentre (ctr));
                g.setColour (juce::Colours::black.withAlpha (0.6f));
                g.drawEllipse (juce::Rectangle<float> (kr * 2, kr * 2).withCentre (ctr), 1.0f);
                // index lumineux
                const auto tip = ctr.getPointOnCircumference (kr * 0.78f, angle);
                const auto base = ctr.getPointOnCircumference (kr * 0.25f, angle);
                g.setColour (c.withAlpha (0.35f));
                g.drawLine ({ base, tip }, 5.0f);
                g.setColour (juce::Colours::white);
                g.drawLine ({ base, tip }, 2.0f);
            }

            void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down) override
            {
                auto r = b.getLocalBounds().toFloat().reduced (1.5f);
                const bool on = b.getToggleState();
                const bool danger = b.getProperties()["danger"];
                const auto c = danger ? juce::Colour (0xffff3b3b) : b.findColour (juce::TextButton::buttonOnColourId);
                // allumé : fond teinté de la couleur du groupe ; éteint : neutre
                g.setGradientFill (juce::ColourGradient ((on ? c.withMultipliedBrightness (0.45f).withSaturation (0.6f) : juce::Colour (0xff1b212b)).brighter (over ? 0.08f : 0.0f),
                                                         0, r.getY(), juce::Colour (on ? 0xff161c25 : 0xff12161d), 0, r.getBottom(), false));
                g.fillRoundedRectangle (r.translated (0, down ? 1.0f : 0.0f), 5.0f);
                g.setColour (on ? c : juce::Colour (0xff2a3240));
                g.drawRoundedRectangle (r, 5.0f, on ? 1.6f : 1.0f);
                // LED bien visible : verte allumée (avec halo), sombre éteinte
                const juce::Colour ledOn (danger ? 0xffff4040 : 0xff3cff7a);
                auto led = juce::Rectangle<float> (10.0f, 10.0f).withCentre ({ r.getX() + 12.0f, r.getCentreY() });
                if (on)
                {
                    g.setColour (ledOn.withAlpha (0.18f)); g.fillEllipse (led.expanded (6.0f));
                    g.setColour (ledOn.withAlpha (0.35f)); g.fillEllipse (led.expanded (3.0f));
                    g.setGradientFill (juce::ColourGradient (juce::Colours::white, led.getCentreX() - 2, led.getCentreY() - 2, ledOn, led.getRight(), led.getBottom(), true));
                }
                else g.setColour (juce::Colour (0xff1e2a22));
                g.fillEllipse (led);
                g.setColour (juce::Colours::black.withAlpha (0.6f));
                g.drawEllipse (led, 1.0f);
            }

            void drawButtonText (juce::Graphics& g, juce::TextButton& b, bool, bool) override
            {
                const bool on = b.getToggleState();
                auto t = b.getButtonText().toUpperCase();
                if (t == "ON" || t == "OFF") t = on ? "ON" : "OFF";
                g.setColour (on ? juce::Colours::white : text.withAlpha (0.55f));
                g.setFont (juce::FontOptions (12.5f, juce::Font::bold));
                g.drawFittedText (t, b.getLocalBounds().withTrimmedLeft (20), juce::Justification::centred, 1);
            }

            void drawComboBox (juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& cb) override
            {
                auto r = juce::Rectangle<float> (0, 0, (float) w, (float) h).reduced (1.0f);
                g.setColour (cb.findColour (juce::ComboBox::backgroundColourId));
                g.fillRoundedRectangle (r, 4.0f);
                g.setColour (cb.findColour (juce::ComboBox::outlineColourId));
                g.drawRoundedRectangle (r, 4.0f, 1.0f);
                juce::Path arrow;
                const float ax = (float) w - 12.0f, ay = (float) h * 0.5f;
                arrow.addTriangle (ax - 4, ay - 2, ax + 4, ay - 2, ax, ay + 3);
                g.setColour (accent);
                g.fillPath (arrow);
            }

            juce::Font getComboBoxFont (juce::ComboBox&) override { return juce::FontOptions (12.5f); }
            juce::Font getLabelFont (juce::Label& l) override     { return l.getFont(); }
        };

        PluginLnF& pluginLnF() { static PluginLnF l; return l; }

        class DisplayComponent : public juce::Component
        {
        public:
            explicit DisplayComponent (BalProcessor& p) : proc (p) {}
            void paint (juce::Graphics& g) override { proc.paintDisplay (g, getLocalBounds().toFloat()); }
            void mouseDown (const juce::MouseEvent& e) override { proc.displayMouse (e, getLocalBounds().toFloat(), true); }
            void mouseDrag (const juce::MouseEvent& e) override { proc.displayMouse (e, getLocalBounds().toFloat(), false); }
            void mouseDoubleClick (const juce::MouseEvent& e) override { proc.displayDoubleClick (e, getLocalBounds().toFloat()); }
        private:
            BalProcessor& proc;
        };

        /** Une cellule de contrôle : potard, liste déroulante ou interrupteur selon le type de paramètre. */
        class ControlCell : public juce::Component
        {
        public:
            ControlCell (APVTS& state, juce::RangedAudioParameter& param, juce::Colour colour)
            {
                setColour (juce::Slider::rotarySliderFillColourId, colour);
                setColour (juce::TextButton::buttonOnColourId, colour);
                const auto id = param.paramID;
                label.setText (shortName (param.getName (32)).toUpperCase(), juce::dontSendNotification);
                label.setJustificationType (juce::Justification::centred);
                label.setFont (juce::FontOptions (10.5f, juce::Font::bold));
                label.setColour (juce::Label::textColourId, text.withAlpha (0.6f));
                addAndMakeVisible (label);

                if (dynamic_cast<juce::AudioParameterBool*> (&param) != nullptr)
                {
                    button = std::make_unique<juce::TextButton> (shortName (param.getName (32)));
                    button->setClickingTogglesState (true);
                    if (id == "kill")
                    {
                        button->getProperties().set ("danger", true);
                        button->setTooltip (BAL_TR ("KILL THEM ALL : coupe tous les départs de larsen avec des filtres plus larges et plus profonds, "
                                                                    "sans protéger les notes. Le timbre est sacrifié (voix plus creuse)."));
                    }

                    addAndMakeVisible (*button);
                    buttonAtt = std::make_unique<APVTS::ButtonAttachment> (state, id, *button);
                    label.setVisible (false);
                }
                else if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (&param))
                {
                    combo = std::make_unique<juce::ComboBox>();
                    combo->addItemList (choice->choices, 1);
                    addAndMakeVisible (*combo);
                    comboAtt = std::make_unique<APVTS::ComboBoxAttachment> (state, id, *combo);
                }
                else
                {
                    slider = std::make_unique<juce::Slider> (juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow);
                    slider->setTextBoxStyle (juce::Slider::TextBoxBelow, false, 74, 16);
                    slider->setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
                    addAndMakeVisible (*slider);
                    sliderAtt = std::make_unique<APVTS::SliderAttachment> (state, id, *slider);
                    slider->setDoubleClickReturnValue (true, param.convertFrom0to1 (param.getDefaultValue()));
                }
            }

            static juce::String shortName (juce::String n)
            {
                // "B3 Freq" -> "Freq" : le groupe porte déjà le numéro de bande
                if (n.length() > 3 && (n[0] == 'B' || n[0] == 'D') && juce::CharacterFunctions::isDigit (n[1]) && n[2] == ' ')
                    return n.substring (3);
                return n;
            }

            bool isOnSwitch() const { return button != nullptr && button->getButtonText().equalsIgnoreCase ("on"); }
            bool isSwitchOn() const { return button != nullptr && button->getToggleState(); }

            void resized() override
            {
                auto r = getLocalBounds().reduced (2);
                if (button) { button->setBounds (r.withSizeKeepingCentre (r.getWidth(), 24)); return; }
                label.setBounds (r.removeFromTop (14));
                if (combo) combo->setBounds (r.withSizeKeepingCentre (r.getWidth(), 22));
                if (slider) slider->setBounds (r);
            }

        private:
            juce::Label label;
            std::unique_ptr<juce::Slider> slider;
            std::unique_ptr<juce::ComboBox> combo;
            std::unique_ptr<juce::TextButton> button;
            std::unique_ptr<APVTS::SliderAttachment> sliderAtt;
            std::unique_ptr<APVTS::ComboBoxAttachment> comboAtt;
            std::unique_ptr<APVTS::ButtonAttachment> buttonAtt;
        };
    }

    //==========================================================================
    class BalEditor : public juce::AudioProcessorEditor, private juce::Timer
    {
    public:
        explicit BalEditor (BalProcessor& p) : AudioProcessorEditor (p), proc (p)
        {
            setOpaque (true);
            setLookAndFeel (&pluginLnF());
            if (proc.hasAnalyzer())
            {
                rtaBtn.setClickingTogglesState (true);
                rtaBtn.setToggleState (proc.isAnalyzerOn(), juce::dontSendNotification);
                rtaBtn.setColour (juce::TextButton::buttonOnColourId, accent);
                rtaBtn.onClick = [this] { proc.setAnalyzerOn (rtaBtn.getToggleState()); };
                rtaBtn.setTooltip (BAL_TR ("Analyseur de spectre temps réel (n'ajoute aucune latence)"));
                addAndMakeVisible (rtaBtn);
            }
            if (proc.getDisplayHeight() > 0)
            {
                display = std::make_unique<DisplayComponent> (proc);
                addAndMakeVisible (*display);
            }

            const int rowsPer = proc.getEditorRowsPerColumn();
            for (auto* grp : proc.getParameterTree().getSubgroups (false))
            {
                Group g;
                g.title = grp->getName();
                for (auto* ap : grp->getParameters (false))
                    if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (ap))
                    {
                        auto cell = std::make_unique<ControlCell> (proc.apvts, *rp, groupColour ((int) groups.size()));
                        addAndMakeVisible (*cell);
                        g.cells.push_back (std::move (cell));
                    }
                g.columns = juce::jmax (1, ((int) g.cells.size() + rowsPer - 1) / rowsPer);
                groups.push_back (std::move (g));
            }

            if (display != nullptr) rtaBtn.toFront (false);
            int cols = 0, rows = 0;
            for (auto& g : groups) { cols += g.columns; rows = juce::jmax (rows, juce::jmin ((int) g.cells.size(), rowsPer)); }
            const int grW = proc.showsGainReduction() ? 34 : 0;
            const int w = juce::jmax (460, cols * cellW + (int) groups.size() * 8 + 20 + grW + 30);
            const int h = headerH + (display ? proc.getDisplayHeight() + 8 : 0) + 22 + rows * cellH + 12 + footerH;
            setSize (w, h);
            startTimerHz (30);
        }

        ~BalEditor() override
        {
            stopTimer();
            setLookAndFeel (nullptr);
            // JUCE n'accepte qu'un éditeur actif par processeur : sans ceci, il croit l'ancien toujours ouvert
            // et refuse d'en recréer un (on n'avait alors plus que la vue générique des paramètres)
            proc.editorBeingDeleted (this);
        }

        void paint (juce::Graphics& g) override
        {
            g.setGradientFill (juce::ColourGradient (juce::Colour (0xff141922), 0, 0, bg, 0, (float) getHeight(), false));
            g.fillAll();
            auto r = getLocalBounds();
            auto head = r.removeFromTop (headerH).toFloat();

            // en-tête : badge BAL, nom, catégorie, vumètres
            g.setGradientFill (juce::ColourGradient (juce::Colour (0xff1c2330), 0, 0, juce::Colour (0xff121720), 0, head.getBottom(), false));
            g.fillRect (head);
            g.setGradientFill (juce::ColourGradient (accent, 0, 0, violet, head.getRight(), 0, false));
            g.fillRect (head.removeFromBottom (2.0f));
            auto badge = juce::Rectangle<float> (12.0f, 10.0f, 40.0f, headerH - 22.0f);
            g.setColour (juce::Colour (0xff0b0e13));
            g.fillRoundedRectangle (badge, 5.0f);
            g.setGradientFill (juce::ColourGradient (accent, badge.getX(), badge.getY(), violet, badge.getRight(), badge.getBottom(), false));
            g.drawRoundedRectangle (badge, 5.0f, 1.3f);
            g.setColour (juce::Colours::white);
            g.setFont (juce::FontOptions ("Barlow Condensed", 15.0f, juce::Font::bold));
            g.drawText ("BAL", badge, juce::Justification::centred);
            auto nm = proc.getName().fromFirstOccurrenceOf ("BAL ", false, false);
            if (nm.isEmpty()) nm = proc.getName();
            g.setFont (juce::FontOptions ("Barlow Condensed", 24.0f, juce::Font::bold));
            g.drawText (nm.toUpperCase(), juce::Rectangle<float> (62.0f, 4.0f, 300.0f, 26.0f), juce::Justification::centredLeft);
            g.setColour (text.withAlpha (0.45f));
            g.setFont (juce::FontOptions (11.0f));
            g.drawText (BAL_TR ("La Boîte A Live  ·  faible latence"), juce::Rectangle<float> (63.0f, 28.0f, 300.0f, 14.0f), juce::Justification::centredLeft);

            auto mr = getLocalBounds().removeFromTop (headerH).removeFromRight (150).reduced (12, 12);
            drawHMeter (g, mr.removeFromTop (mr.getHeight() / 2).reduced (0, 2), inLevel, "IN");
            drawHMeter (g, mr.reduced (0, 2), outLevel, "OUT");

            int gi = 0;
            for (auto& grp : groups)
            {
                const auto a = grp.area.toFloat();
                const auto gc = groupColour (gi++);
                g.setGradientFill (juce::ColourGradient (juce::Colour (0xff1a202a), 0, a.getY(), juce::Colour (0xff12161d), 0, a.getBottom(), false));
                g.fillRoundedRectangle (a, 8.0f);
                g.setColour (juce::Colour (0xff262e3a));
                g.drawRoundedRectangle (a, 8.0f, 1.0f);
                g.setColour (gc);
                g.fillRoundedRectangle (a.getX() + 10.0f, a.getY() + 4.0f, a.getWidth() - 20.0f, 2.5f, 1.2f);
                g.setColour (text.withAlpha (0.8f));
                g.setFont (juce::FontOptions (11.5f, juce::Font::bold));
                g.drawText (grp.title.toUpperCase(), grp.area.withHeight (22).withTrimmedTop (6), juce::Justification::centred);
            }

            if (display)
            {
                g.setColour (juce::Colours::black.withAlpha (0.35f));
                g.fillRoundedRectangle (display->getBounds().toFloat().expanded (2.0f), 8.0f);
            }

            branding::draw (g, getLocalBounds().removeFromBottom (footerH).toFloat().reduced (10, 0), juce::Justification::centredRight);

            if (proc.showsGainReduction())
            {
                auto gr = grArea.toFloat();
                g.setColour (juce::Colour (0xff12161d));
                g.fillRoundedRectangle (gr, 6.0f);
                g.setColour (juce::Colour (0xff262e3a));
                g.drawRoundedRectangle (gr, 6.0f, 1.0f);
                auto bar = gr.reduced (8, 0).withTop (gr.getY() + 20).withBottom (gr.getBottom() - 8);
                const float h = juce::jlimit (0.0f, 1.0f, -grLevel / 30.0f) * bar.getHeight();
                g.setGradientFill (juce::ColourGradient (juce::Colour (0xffff5a52), 0, bar.getY(), amber, 0, bar.getY() + bar.getHeight() * 0.5f, false));
                g.fillRoundedRectangle (bar.withHeight (h), 2.0f);
                g.setColour (text.withAlpha (0.7f));
                g.setFont (juce::FontOptions (10.0f, juce::Font::bold));
                g.drawText ("GR", gr.withHeight (18), juce::Justification::centred);
                g.setFont (juce::FontOptions (9.0f));
                g.drawText (juce::String (grLevel, 1), gr.withTop (gr.getBottom() - 16), juce::Justification::centred);
            }
        }

        void paintOverChildren (juce::Graphics& g) override
        {
            // groupe dont l'interrupteur ON est coupé : voile sombre, on voit tout de suite ce qui est actif
            for (auto& grp : groups)
                for (auto& cell : grp.cells)
                    if (cell->isOnSwitch() && ! cell->isSwitchOn())
                    {
                        auto a = grp.area.toFloat().withTrimmedTop ((float) (cell->getBottom() - grp.area.getY()));
                        g.setColour (juce::Colour (0xff0f1218).withAlpha (0.55f));
                        g.fillRoundedRectangle (a, 8.0f);
                    }
        }

        void resized() override
        {
            auto r = getLocalBounds();
            r.removeFromBottom (footerH);
            r.removeFromTop (headerH);
            if (display)
            {
                display->setBounds (r.removeFromTop (proc.getDisplayHeight()).reduced (10, 6));
                rtaBtn.setBounds (display->getRight() - 70, display->getY() + 6, 62, 22);
            }
            r.removeFromTop (4);
            r.reduce (8, 4);
            if (proc.showsGainReduction()) grArea = r.removeFromRight (34);
            const int rowsPer = proc.getEditorRowsPerColumn();
            for (auto& grp : groups)
            {
                auto area = r.removeFromLeft (grp.columns * cellW);
                r.removeFromLeft (8);
                grp.area = area;
                auto inner = area.withTrimmedTop (20);
                for (size_t i = 0; i < grp.cells.size(); ++i)
                {
                    const int col = (int) i / rowsPer, row = (int) i % rowsPer;
                    grp.cells[i]->setBounds (inner.getX() + col * cellW, inner.getY() + row * cellH, cellW, cellH);
                }
            }
        }

    private:
        static constexpr int headerH = 50, cellW = 88, cellH = 86, footerH = 20;

        void drawHMeter (juce::Graphics& g, juce::Rectangle<int> r, float level, const char* label)
        {
            auto rf = r.toFloat();
            g.setColour (juce::Colour (0xff0b0e13));
            g.fillRoundedRectangle (rf, 2.0f);
            const float db = gainToDb (level);
            const float w = juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f) * rf.getWidth();
            juce::ColourGradient grad (accent, rf.getX(), 0, juce::Colour (0xffff5a52), rf.getRight(), 0, false);
            grad.addColour (0.7, violet);
            g.setGradientFill (grad);
            g.fillRoundedRectangle (rf.withWidth (w), 2.0f);
            g.setColour (text.withAlpha (0.6f));
            g.setFont (juce::FontOptions (9.5f, juce::Font::bold));
            g.drawText (label, r.translated (-30, 0).withWidth (27), juce::Justification::centredRight);
        }

        void timerCallback() override
        {
            inLevel = juce::jmax (proc.inMeter.readAndDecay (0.0f), inLevel * 0.8f);
            outLevel = juce::jmax (proc.outMeter.readAndDecay (0.0f), outLevel * 0.8f);
            const float gr = proc.grMeter.readAndReset();
            grLevel = juce::jmin (gr, grLevel * 0.85f);
            if (display) display->repaint();
            repaint (0, 0, getWidth(), headerH);
            {
                int sig = 0;
                for (auto& grp : groups) for (auto& c : grp.cells) sig = sig * 2 + (c->isOnSwitch() && c->isSwitchOn() ? 1 : 0);
                if (sig != lastOnSig) { lastOnSig = sig; repaint(); }
            }
            if (proc.showsGainReduction()) repaint (grArea);
        }

        struct Group
        {
            juce::String title;
            std::vector<std::unique_ptr<ControlCell>> cells;
            int columns = 1;
            juce::Rectangle<int> area;
        };

        BalProcessor& proc;
        std::unique_ptr<DisplayComponent> display;
        juce::TextButton rtaBtn { "RTA" };
        std::vector<Group> groups;
        juce::Rectangle<int> grArea;
        float inLevel = 0, outLevel = 0, grLevel = 0;
        int lastOnSig = -1;
    };

    juce::AudioProcessorEditor* BalProcessor::createEditor() { return new BalEditor (*this); }
}
