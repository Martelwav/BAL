#pragma once

#include "BalCommon.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <BalFonts.h>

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

    /** Baguette dessinée (l'emoji 🥖 ne s'affiche pas partout) : pour « Français ». */
    inline void drawBaguette (juce::Graphics& g, juce::Rectangle<float> r)
    {
        const float len = juce::jmin (r.getWidth(), r.getHeight() * 2.2f), th = len * 0.24f;
        const auto c = r.getCentre();
        const auto t = juce::AffineTransform::rotation (-0.45f).translated (c.x, c.y);
        juce::Path body;
        body.addRoundedRectangle (-len / 2, -th / 2, len, th, th / 2);
        g.setColour (juce::Colour (0xffd9963f));
        g.fillPath (body, t);
        g.setColour (juce::Colour (0xff8a5420));
        g.strokePath (body, juce::PathStrokeType (juce::jmax (0.8f, th * 0.09f)), t);
        // grignes (entailles)
        g.setColour (juce::Colour (0xfff3d79a));
        for (int i = -1; i <= 1; ++i)
        {
            juce::Path cut;
            const float x = (float) i * len * 0.24f;
            cut.startNewSubPath (x - th * 0.30f, th * 0.18f);
            cut.lineTo (x + th * 0.30f, -th * 0.18f);
            g.strokePath (cut, juce::PathStrokeType (juce::jmax (1.0f, th * 0.16f), juce::PathStrokeType::curved, juce::PathStrokeType::rounded), t);
        }
    }

    /** Petit drapeau britannique (pour « English »). */
    inline void drawUkFlag (juce::Graphics& g, juce::Rectangle<float> area)
    {
        auto r = area.withSizeKeepingCentre (juce::jmin (area.getWidth(), area.getHeight() * 1.6f), juce::jmin (area.getHeight(), area.getWidth() / 1.6f) * 0.8f);
        juce::Path clip; clip.addRoundedRectangle (r, 1.5f);
        g.saveState();
        g.reduceClipRegion (clip);
        g.setColour (juce::Colour (0xff012169)); g.fillRect (r);
        const float w = r.getHeight() * 0.22f;
        g.setColour (juce::Colours::white);
        g.drawLine ({ r.getTopLeft(), r.getBottomRight() }, w);
        g.drawLine ({ r.getBottomLeft(), r.getTopRight() }, w);
        g.setColour (juce::Colour (0xffc8102e));
        g.drawLine ({ r.getTopLeft(), r.getBottomRight() }, w * 0.4f);
        g.drawLine ({ r.getBottomLeft(), r.getTopRight() }, w * 0.4f);
        g.setColour (juce::Colours::white);
        g.fillRect (r.withSizeKeepingCentre (r.getWidth(), w * 1.5f));
        g.fillRect (r.withSizeKeepingCentre (w * 1.5f, r.getHeight()));
        g.setColour (juce::Colour (0xffc8102e));
        g.fillRect (r.withSizeKeepingCentre (r.getWidth(), w * 0.85f));
        g.fillRect (r.withSizeKeepingCentre (w * 0.85f, r.getHeight()));
        g.restoreState();
    }

    /** Téléphone (bouton télécommande). */
    inline void drawPhone (juce::Graphics& g, juce::Rectangle<float> area, juce::Colour c)
    {
        const float h = area.getHeight(), w = h * 0.58f;
        auto r = area.withSizeKeepingCentre (w, h);
        g.setColour (c);
        g.drawRoundedRectangle (r.reduced (0.8f), w * 0.18f, juce::jmax (1.2f, h * 0.09f));
        g.fillRect (r.withSizeKeepingCentre (w * 0.32f, h * 0.06f).withY (r.getY() + h * 0.12f));
        g.fillEllipse (r.getCentreX() - h * 0.05f, r.getBottom() - h * 0.2f, h * 0.1f, h * 0.1f);
        // ondes
        juce::Path wv;
        for (int i = 1; i <= 2; ++i)
        {
            const float rad = h * 0.18f * (float) i;
            wv.addCentredArc (r.getRight() + h * 0.05f, r.getY() + h * 0.18f, rad, rad, 0.0f, 0.35f, 1.2f, true);
        }
        g.strokePath (wv, juce::PathStrokeType (juce::jmax (1.0f, h * 0.07f), juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    /** Logo French AV (blanc sur transparent), teinté avec la couleur donnée. */
    inline const juce::Image& favMark()
    {
        static juce::Image img = juce::ImageCache::getFromMemory (BalFonts::fav_mark_png, BalFonts::fav_mark_pngSize);
        return img;
    }

    /** « made by [logo FAV] » discret, aligné à droite dans `area`. */
    inline void drawFavSignature (juce::Graphics& g, juce::Rectangle<float> area, juce::Colour colour, float fontSize = 12.0f)
    {
        const auto& img = favMark();
        const float lh = juce::jmin (area.getHeight() - 6.0f, fontSize * 1.35f);
        const float lw = img.isValid() ? lh * (float) img.getWidth() / (float) juce::jmax (1, img.getHeight()) : 0.0f;
        const juce::Font f (juce::FontOptions (fontSize, juce::Font::italic));
        juce::GlyphArrangement ga;
        ga.addLineOfText (f, "made by", 0, 0);
        const float tw = ga.getBoundingBox (0, -1, true).getWidth();
        float x = area.getRight() - lw - 6.0f - tw;
        g.setColour (colour);
        g.setFont (f);
        g.drawText ("made by", juce::Rectangle<float> (x, area.getY(), tw + 2.0f, area.getHeight()), juce::Justification::centredLeft);
        if (img.isValid())
            g.drawImage (img, juce::Rectangle<float> (x + tw + 6.0f, area.getCentreY() - lh / 2.0f, lw, lh),
                         juce::RectanglePlacement::centred, true);   // teinté par la couleur courante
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
