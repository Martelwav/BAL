#pragma once

#include "BalCommon.h"
#include <juce_gui_basics/juce_gui_basics.h>

/*  Signature « made by French AV 🇫🇷 ».
    Le drapeau est dessiné (les emojis ne s'affichent pas de façon fiable dans JUCE selon les systèmes). */
namespace bal::branding
{
    inline const juce::String text { "made by French AV" };

    inline void drawFlag (juce::Graphics& g, juce::Rectangle<float> r)
    {
        const float w = r.getWidth() / 3.0f;
        juce::Path clip;
        clip.addRoundedRectangle (r, 1.5f);
        g.saveState();
        g.reduceClipRegion (clip);
        g.setColour (juce::Colour (0xff0055a4)); g.fillRect (r.withWidth (w));
        g.setColour (juce::Colours::white);      g.fillRect (r.withX (r.getX() + w).withWidth (w));
        g.setColour (juce::Colour (0xffef4135)); g.fillRect (r.withX (r.getX() + 2 * w).withWidth (w));
        g.restoreState();
    }

    /** Dessine « made by French AV » suivi du drapeau, aligné dans `area`. */
    inline void draw (juce::Graphics& g, juce::Rectangle<float> area, juce::Justification just,
                      juce::Colour colour = juce::Colour (0xff8a919c), float fontSize = 11.0f)
    {
        const juce::Font f (juce::FontOptions (fontSize, juce::Font::italic));
        juce::GlyphArrangement ga;
        ga.addLineOfText (f, text, 0, 0);
        const float tw = ga.getBoundingBox (0, -1, true).getWidth();
        const float fh = fontSize * 0.72f, fw = fh * 1.5f, gap = 5.0f;
        const float total = tw + gap + fw;
        float x = area.getX();
        if (just.testFlags (juce::Justification::horizontallyCentred)) x = area.getCentreX() - total / 2.0f;
        else if (just.testFlags (juce::Justification::right)) x = area.getRight() - total;
        g.setColour (colour);
        g.setFont (f);
        g.drawText (text, juce::Rectangle<float> (x, area.getY(), tw + 2.0f, area.getHeight()), juce::Justification::centredLeft);
        drawFlag (g, juce::Rectangle<float> (x + tw + gap, area.getCentreY() - fh / 2.0f, fw, fh));
    }

    /** Élément de menu non cliquable portant la signature. */
    class MenuItem : public juce::PopupMenu::CustomComponent
    {
    public:
        MenuItem() : juce::PopupMenu::CustomComponent (false) {}
        void getIdealSize (int& w, int& h) override { w = 170; h = 22; }
        void paint (juce::Graphics& g) override
        {
            draw (g, getLocalBounds().toFloat().reduced (8, 0), juce::Justification::centredRight);
        }
    };

    constexpr int menuItemId = 0x7fff0f4a;

    /** Ajoute la signature en bas d'un menu. */
    inline void addToMenu (juce::PopupMenu& m)
    {
        m.addSeparator();
        m.addCustomItem (menuItemId, std::make_unique<MenuItem>(), nullptr, text);
    }
}
