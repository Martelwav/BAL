#include "BalLookAndFeel.h"
#include "LiveLock.h"
#include "BalFonts.h"
#include "../BalBranding.h"

namespace bal::ui
{
    //==========================================================================
    namespace
    {
        struct Typefaces
        {
            juce::Typeface::Ptr sc400, sc500, sc600, c600, c700;
            Typefaces()
            {
                auto load = [] (const char* data, int size) { return juce::Typeface::createSystemTypefaceFor (data, (size_t) size); };
                sc400 = load (BalFonts::BarlowSemiCondensed_400_ttf, BalFonts::BarlowSemiCondensed_400_ttfSize);
                sc500 = load (BalFonts::BarlowSemiCondensed_500_ttf, BalFonts::BarlowSemiCondensed_500_ttfSize);
                sc600 = load (BalFonts::BarlowSemiCondensed_600_ttf, BalFonts::BarlowSemiCondensed_600_ttfSize);
                c600  = load (BalFonts::BarlowCondensed_600_ttf, BalFonts::BarlowCondensed_600_ttfSize);
                c700  = load (BalFonts::BarlowCondensed_700_ttf, BalFonts::BarlowCondensed_700_ttfSize);
            }
            static Typefaces& get() { static Typefaces t; return t; }
        };
    }

    juce::Font uiFont (float size, bool bold)      { return juce::Font (juce::FontOptions (size * textScale, bold ? juce::Font::bold : juce::Font::plain)); }
    juce::Font titleFont (float size)              { return juce::Font (juce::FontOptions ("Barlow Condensed", size * textScale, juce::Font::bold)); }
    juce::Font monoFont (float size)               { return juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), size * textScale, juce::Font::bold)); }

    //==========================================================================
    void drawIcon (juce::Graphics& g, Icon icon, juce::Rectangle<float> r, juce::Colour c)
    {
        const float s = juce::jmin (r.getWidth(), r.getHeight());
        auto b = r.withSizeKeepingCentre (s, s);
        const float x = b.getX(), y = b.getY();
        juce::Path p;
        g.setColour (c);
        auto tri = [&] (float x1, float y1, float x2, float y2, float x3, float y3) { p.addTriangle (x + x1 * s, y + y1 * s, x + x2 * s, y + y2 * s, x + x3 * s, y + y3 * s); };
        switch (icon)
        {
            case Icon::play:    tri (0.22f, 0.12f, 0.22f, 0.88f, 0.86f, 0.5f); break;
            case Icon::stop:    p.addRoundedRectangle (x + 0.2f * s, y + 0.2f * s, 0.6f * s, 0.6f * s, 0.06f * s); break;
            case Icon::toStart: p.addRectangle (x + 0.16f * s, y + 0.18f * s, 0.12f * s, 0.64f * s); tri (0.84f, 0.18f, 0.84f, 0.82f, 0.3f, 0.5f); break;
            case Icon::prev:    tri (0.8f, 0.15f, 0.8f, 0.85f, 0.2f, 0.5f); break;
            case Icon::next:    tri (0.2f, 0.15f, 0.2f, 0.85f, 0.8f, 0.5f); break;
            case Icon::up:      tri (0.15f, 0.72f, 0.85f, 0.72f, 0.5f, 0.25f); break;
            case Icon::down:    tri (0.15f, 0.28f, 0.85f, 0.28f, 0.5f, 0.75f); break;
            case Icon::chevron: tri (0.25f, 0.38f, 0.75f, 0.38f, 0.5f, 0.66f); break;
            case Icon::menu:
                for (int i = 0; i < 3; ++i) p.addRoundedRectangle (x + 0.15f * s, y + (0.22f + i * 0.25f) * s, 0.7f * s, 0.1f * s, 0.05f * s);
                break;
            case Icon::plus:
                p.addRectangle (x + 0.44f * s, y + 0.18f * s, 0.12f * s, 0.64f * s);
                p.addRectangle (x + 0.18f * s, y + 0.44f * s, 0.64f * s, 0.12f * s);
                break;
            case Icon::window:
            {
                g.drawRoundedRectangle (x + 0.12f * s, y + 0.3f * s, 0.56f * s, 0.5f * s, 0.06f * s, 0.08f * s);
                juce::Path a; a.startNewSubPath (x + 0.45f * s, y + 0.55f * s); a.lineTo (x + 0.86f * s, y + 0.14f * s);
                g.strokePath (a, juce::PathStrokeType (0.08f * s));
                tri (0.58f, 0.12f, 0.9f, 0.12f, 0.9f, 0.44f);
                break;
            }
            case Icon::attach:
            {
                g.drawRoundedRectangle (x + 0.12f * s, y + 0.18f * s, 0.76f * s, 0.64f * s, 0.06f * s, 0.08f * s);
                p.addRectangle (x + 0.12f * s, y + 0.18f * s, 0.76f * s, 0.14f * s);
                break;
            }
            case Icon::loop:
            {
                juce::Path a;
                a.addCentredArc (x + 0.5f * s, y + 0.5f * s, 0.32f * s, 0.32f * s, 0.0f, 0.6f, 5.6f, true);
                g.strokePath (a, juce::PathStrokeType (0.1f * s));
                tri (0.72f, 0.06f, 0.88f, 0.34f, 0.58f, 0.32f);
                break;
            }
            case Icon::follow:      // fin -> suivant
                p.addRectangle (x + 0.2f * s, y + 0.15f * s, 0.1f * s, 0.45f * s);
                p.addRectangle (x + 0.2f * s, y + 0.52f * s, 0.4f * s, 0.1f * s);
                tri (0.58f, 0.36f, 0.58f, 0.78f, 0.86f, 0.57f);
                break;
            case Icon::cont:        // part avec le suivant
                p.addRectangle (x + 0.12f * s, y + 0.45f * s, 0.5f * s, 0.1f * s);
                tri (0.58f, 0.26f, 0.58f, 0.74f, 0.9f, 0.5f);
                break;
            case Icon::close:
            {
                juce::Path a;
                a.startNewSubPath (x + 0.25f * s, y + 0.25f * s); a.lineTo (x + 0.75f * s, y + 0.75f * s);
                a.startNewSubPath (x + 0.75f * s, y + 0.25f * s); a.lineTo (x + 0.25f * s, y + 0.75f * s);
                g.strokePath (a, juce::PathStrokeType (0.11f * s, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
                break;
            }
            case Icon::editors:     // fenêtres en cascade
                for (int i = 0; i < 3; ++i)
                {
                    const float o = 0.14f * (float) i;
                    g.setColour (c.withAlpha (0.45f + 0.27f * (float) i));
                    g.drawRoundedRectangle (x + (0.08f + o) * s, y + (0.1f + o) * s, 0.55f * s, 0.45f * s, 0.05f * s, 0.07f * s);
                }
                g.setColour (c);
                break;
            case Icon::wires:
            {
                juce::Path a;
                a.startNewSubPath (x + 0.15f * s, y + 0.25f * s);
                a.cubicTo (x + 0.5f * s, y + 0.25f * s, x + 0.5f * s, y + 0.75f * s, x + 0.85f * s, y + 0.75f * s);
                a.startNewSubPath (x + 0.15f * s, y + 0.75f * s);
                a.cubicTo (x + 0.5f * s, y + 0.75f * s, x + 0.5f * s, y + 0.25f * s, x + 0.85f * s, y + 0.25f * s);
                g.strokePath (a, juce::PathStrokeType (0.08f * s));
                for (auto [px, py] : { std::pair<float, float> { 0.15f, 0.25f }, { 0.15f, 0.75f }, { 0.85f, 0.25f }, { 0.85f, 0.75f } })
                    p.addEllipse (x + (px - 0.08f) * s, y + (py - 0.08f) * s, 0.16f * s, 0.16f * s);
                break;
            }
            case Icon::speakerOff:
            {
                p.addRectangle (x + 0.1f * s, y + 0.38f * s, 0.16f * s, 0.24f * s);
                tri (0.24f, 0.38f, 0.5f, 0.14f, 0.5f, 0.86f);
                tri (0.24f, 0.62f, 0.24f, 0.38f, 0.5f, 0.86f);
                juce::Path a;
                a.startNewSubPath (x + 0.62f * s, y + 0.36f * s); a.lineTo (x + 0.9f * s, y + 0.64f * s);
                a.startNewSubPath (x + 0.9f * s, y + 0.36f * s); a.lineTo (x + 0.62f * s, y + 0.64f * s);
                g.strokePath (a, juce::PathStrokeType (0.09f * s, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
                break;
            }
            case Icon::parallel:
            {
                juce::Path a;
                a.startNewSubPath (x + 0.1f * s, y + 0.5f * s); a.lineTo (x + 0.3f * s, y + 0.5f * s);
                a.cubicTo (x + 0.4f * s, y + 0.5f * s, x + 0.35f * s, y + 0.22f * s, x + 0.5f * s, y + 0.22f * s);
                a.lineTo (x + 0.62f * s, y + 0.22f * s);
                a.startNewSubPath (x + 0.3f * s, y + 0.5f * s);
                a.cubicTo (x + 0.4f * s, y + 0.5f * s, x + 0.35f * s, y + 0.78f * s, x + 0.5f * s, y + 0.78f * s);
                a.lineTo (x + 0.62f * s, y + 0.78f * s);
                a.startNewSubPath (x + 0.62f * s, y + 0.22f * s);
                a.cubicTo (x + 0.78f * s, y + 0.22f * s, x + 0.72f * s, y + 0.5f * s, x + 0.9f * s, y + 0.5f * s);
                a.startNewSubPath (x + 0.62f * s, y + 0.78f * s);
                a.cubicTo (x + 0.78f * s, y + 0.78f * s, x + 0.72f * s, y + 0.5f * s, x + 0.9f * s, y + 0.5f * s);
                g.strokePath (a, juce::PathStrokeType (0.08f * s));
                break;
            }
            case Icon::keyboard:
                g.drawRoundedRectangle (x + 0.08f * s, y + 0.25f * s, 0.84f * s, 0.5f * s, 0.06f * s, 0.07f * s);
                for (int i = 0; i < 4; ++i) p.addRectangle (x + (0.17f + i * 0.18f) * s, y + 0.36f * s, 0.1f * s, 0.09f * s);
                p.addRectangle (x + 0.27f * s, y + 0.56f * s, 0.46f * s, 0.08f * s);
                break;
            case Icon::assign:      // cible
                g.drawEllipse (x + 0.15f * s, y + 0.15f * s, 0.7f * s, 0.7f * s, 0.08f * s);
                p.addEllipse (x + 0.38f * s, y + 0.38f * s, 0.24f * s, 0.24f * s);
                break;
            case Icon::grid:
                for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j)
                    p.addRectangle (x + (0.14f + i * 0.26f) * s, y + (0.14f + j * 0.26f) * s, 0.2f * s, 0.2f * s);
                break;
            case Icon::sun:
                p.addEllipse (x + 0.32f * s, y + 0.32f * s, 0.36f * s, 0.36f * s);
                for (int i = 0; i < 8; ++i)
                {
                    const float a = (float) i * juce::MathConstants<float>::twoPi / 8.0f;
                    juce::Path ray; ray.startNewSubPath (x + (0.5f + 0.27f * std::cos (a)) * s, y + (0.5f + 0.27f * std::sin (a)) * s);
                    ray.lineTo (x + (0.5f + 0.42f * std::cos (a)) * s, y + (0.5f + 0.42f * std::sin (a)) * s);
                    g.strokePath (ray, juce::PathStrokeType (0.07f * s, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
                }
                break;
            case Icon::none: break;
        }
        g.fillPath (p);
    }

    void drawRackUnit (juce::Graphics& g, juce::Rectangle<float> r, bool active, bool highlight)
    {
        const float rad = 9.0f;
        g.setGradientFill (juce::ColourGradient (col::rackFace.brighter (0.06f), 0, r.getY(), col::rackFace.darker (0.25f), 0, r.getBottom(), false));
        g.fillRoundedRectangle (r, rad);
        // halo + contour néon
        const float a = active ? 1.0f : 0.35f;
        for (int i = 3; i >= 1; --i)
        {
            g.setGradientFill (neonGradient (r, a * (highlight ? 0.16f : 0.08f) / (float) i));
            g.drawRoundedRectangle (r.reduced (0.5f), rad, 1.0f + 2.5f * (float) i);
        }
        g.setGradientFill (neonGradient (r, a * (highlight ? 1.0f : 0.8f)));
        g.drawRoundedRectangle (r.reduced (0.5f), rad, highlight ? 2.0f : 1.4f);
        // vis
        for (auto p : { r.getTopLeft() + juce::Point<float> (8, 8), r.getTopRight() + juce::Point<float> (-8, 8),
                        r.getBottomLeft() + juce::Point<float> (8, -8), r.getBottomRight() + juce::Point<float> (-8, -8) })
        {
            g.setColour (juce::Colours::black.withAlpha (0.6f));
            g.fillEllipse (juce::Rectangle<float> (6.0f, 6.0f).withCentre (p));
            g.setColour (col::neonBlue.withAlpha (0.55f * a));
            g.drawEllipse (juce::Rectangle<float> (6.0f, 6.0f).withCentre (p), 1.0f);
        }
    }

    void drawNeonPulse (juce::Graphics& g, juce::Rectangle<float> r, float alpha)
    {
        juce::Path p;
        const float cy = r.getCentreY(), h = r.getHeight() * 0.45f;
        p.startNewSubPath (r.getX(), cy);
        for (float x = 0.0f; x <= 1.0f; x += 0.005f)
        {
            // battement stylisé : petite ondulation, grand pic, rebond, retour au calme
            const float u = (x - 0.5f) * 9.0f;
            const float y = std::sin (u * 2.2f) * std::exp (-u * u * 0.18f) * (std::abs (u) < 1.2f ? 1.0f : 0.45f);
            p.lineTo (r.getX() + x * r.getWidth(), cy - y * h);
        }
        for (int i = 3; i >= 1; --i)
        {
            g.setGradientFill (neonGradient (r, alpha * 0.25f / (float) i));
            g.strokePath (p, juce::PathStrokeType (1.5f + 3.0f * (float) i, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
        g.setGradientFill (neonGradient (r, alpha));
        g.strokePath (p, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    void drawLogo (juce::Graphics& g, juce::Rectangle<float> r)
    {
        static const juce::Image logo = juce::ImageCache::getFromMemory (BalFonts::logo_128_png, BalFonts::logo_128_pngSize);
        if (logo.isValid())
        {
            g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
            g.drawImage (logo, r, juce::RectanglePlacement::centred);
            return;
        }
        const float s = juce::jmin (r.getWidth(), r.getHeight());
        auto b = r.withSizeKeepingCentre (s, s);
        g.setColour (juce::Colour (0xff1e2330));
        g.fillRoundedRectangle (b, s * 0.22f);
        g.setColour (juce::Colour (0xff3a4258));
        g.drawRoundedRectangle (b.reduced (0.75f), s * 0.22f, 1.5f);
        g.setColour (juce::Colour (0xfff0f3fa));
        g.setFont (titleFont (s * 0.56f));
        g.setFont (titleFont (s * 0.5f));
        g.drawText ("BAL", b.withTrimmedRight (s * 0.22f).withTrimmedLeft (s * 0.04f).translated (0, s * 0.02f), juce::Justification::centred);
        g.setColour (col::red);
        const float d = s * 0.14f;
        g.fillEllipse (b.getRight() - s * 0.17f - d / 2, b.getBottom() - s * 0.31f - d / 2, d, d);
    }

    void IconButton::paintButton (juce::Graphics& g, bool over, bool down)
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        const auto style = getProperties()["style"].toString();
        auto base = style == "go" ? col::green : style == "primary" ? col::accent : style == "danger" ? col::red.darker (0.25f) : col::panel2;
        if (getToggleState() && style.isEmpty()) base = col::keyHi;
        if (! isEnabled()) base = base.withMultipliedAlpha (0.4f);
        if (style == "neon")
        {
            g.setGradientFill (neonGradient (r, over ? 0.4f : 0.25f));
            g.fillRoundedRectangle (r.expanded (2.0f), 7.0f);
            g.setGradientFill (neonGradient (r, isEnabled() ? (over ? 1.0f : 0.9f) : 0.4f));
            g.fillRoundedRectangle (r.translated (0, down ? 1.0f : 0.0f), 5.0f);
        }
        else
        {
            const bool lit = getToggleState() && getClickingTogglesState() && style.isEmpty();
            if (lit)   // interrupteur actif (compensation, câblage, boucle…) : liseré ambre permanent + halo
            {
                g.setColour (col::accent.withAlpha (0.25f));
                g.fillRoundedRectangle (r.expanded (2.5f), 7.0f);
                base = col::accent.withMultipliedBrightness (0.35f).withSaturation (0.5f);
            }
            g.setGradientFill (juce::ColourGradient (base.brighter (over ? 0.12f : 0.05f), 0, r.getY(), base.darker (0.06f), 0, r.getBottom(), false));
            g.fillRoundedRectangle (r.translated (0, down ? 1.0f : 0.0f), 5.0f);
            g.setColour (lit ? col::accent : over ? col::accent : col::line);
            g.drawRoundedRectangle (r, 5.0f, lit ? 2.0f : 1.0f);
        }
        const auto ink = style == "primary" ? col::amberInk : style == "neon" ? juce::Colour (0xff0b0a1a) : style == "go" ? juce::Colour (0xff06210f) : (iconColour.isTransparent() ? col::text : iconColour);
        auto content = r.reduced (6, 4);
        const auto text = getButtonText();
        if (text.isEmpty()) { drawIcon (g, icon, content.withSizeKeepingCentre (juce::jmin (18.0f, content.getHeight()), juce::jmin (18.0f, content.getHeight())), ink); return; }
        const float ic = juce::jmin (16.0f, content.getHeight());
        const auto f = uiFont (juce::jmin (14.0f, r.getHeight() * 0.42f), true);
        const float tw = textWidth (f, text);
        const float total = (icon != Icon::none ? ic + 6.0f : 0.0f) + tw;
        float xx = content.getCentreX() - total / 2.0f;
        if (icon != Icon::none) { drawIcon (g, icon, { xx, content.getCentreY() - ic / 2.0f, ic, ic }, ink); xx += ic + 6.0f; }
        g.setColour (ink);
        g.setFont (f);
        g.drawText (text, juce::Rectangle<float> (xx, r.getY(), tw + 4.0f, r.getHeight()), juce::Justification::centredLeft);
    }

    void Segmented::paint (juce::Graphics& g)
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (col::field);
        g.fillRoundedRectangle (r, 8.0f);
        g.setColour (col::line);
        g.drawRoundedRectangle (r, 8.0f, 1.0f);
        const float w = (r.getWidth() - 4.0f) / (float) juce::jmax (1, labels.size());
        for (int i = 0; i < labels.size(); ++i)
        {
            auto seg = juce::Rectangle<float> (r.getX() + 2.0f + w * i, r.getY() + 2.0f, w, r.getHeight() - 4.0f);
            if (i == selected)
            {
                g.setColour (col::keyHi);
                g.fillRoundedRectangle (seg, 6.0f);
                g.setColour (col::accent);
                g.fillRect (seg.removeFromBottom (2.0f).reduced (6.0f, 0));
            }
            g.setColour (i == selected ? col::text : col::dim);
            g.setFont (uiFont (15.0f, true));
            auto cell = juce::Rectangle<float> (r.getX() + 2.0f + w * i, r.getY(), w, r.getHeight());
            if (drawIcon)
            {
                const float tw = textWidth (g.getCurrentFont(), labels[i]);
                const float ih = cell.getHeight() * 0.62f, iw = ih * 1.3f, gap = 7.0f;
                const float x = cell.getCentreX() - (iw + gap + tw) / 2.0f;
                drawIcon (g, i, { x, cell.getCentreY() - ih / 2.0f, iw, ih });
                g.setColour (i == selected ? col::text : col::dim);
                g.drawText (labels[i], juce::Rectangle<float> (x + iw + gap, cell.getY(), tw + 4.0f, cell.getHeight()), juce::Justification::centredLeft);
            }
            else g.drawText (labels[i], cell, juce::Justification::centred);
        }
    }

    //==========================================================================
    BalLookAndFeel::BalLookAndFeel() { applyColours(); }

    void BalLookAndFeel::applyColours()
    {
        auto scheme = daylightMode ? juce::LookAndFeel_V4::getLightColourScheme() : juce::LookAndFeel_V4::getDarkColourScheme();
        scheme.setUIColour (ColourScheme::windowBackground, col::bg);
        scheme.setUIColour (ColourScheme::widgetBackground, col::panel2);
        scheme.setUIColour (ColourScheme::menuBackground, col::panel);
        scheme.setUIColour (ColourScheme::outline, col::line);
        scheme.setUIColour (ColourScheme::defaultText, col::text);
        scheme.setUIColour (ColourScheme::defaultFill, col::accent);
        scheme.setUIColour (ColourScheme::highlightedText, col::amberInk);
        scheme.setUIColour (ColourScheme::highlightedFill, col::accent);
        scheme.setUIColour (ColourScheme::menuText, col::text);
        setColourScheme (scheme);

        setColour (juce::Slider::rotarySliderFillColourId, col::accent);
        setColour (juce::Slider::rotarySliderOutlineColourId, col::line);
        setColour (juce::Slider::trackColourId, col::accent);
        setColour (juce::Slider::backgroundColourId, col::field);
        setColour (juce::Slider::thumbColourId, col::text);
        setColour (juce::Slider::textBoxTextColourId, col::text);
        setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
        setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        setColour (juce::TextButton::buttonColourId, col::panel2);
        setColour (juce::TextButton::buttonOnColourId, col::accent);
        setColour (juce::TextButton::textColourOffId, col::text);
        setColour (juce::TextButton::textColourOnId, col::text);
        setColour (juce::ComboBox::backgroundColourId, col::field);
        setColour (juce::ComboBox::outlineColourId, col::line);
        setColour (juce::ComboBox::arrowColourId, col::dim);
        setColour (juce::ListBox::backgroundColourId, col::row);
        setColour (juce::TabbedComponent::backgroundColourId, col::bg);
        setColour (juce::TabbedComponent::outlineColourId, col::line);
        setColour (juce::TabbedButtonBar::tabOutlineColourId, col::line);
        setColour (juce::ResizableWindow::backgroundColourId, col::bg);
        setColour (juce::DocumentWindow::textColourId, col::text);
        setColour (juce::Label::textColourId, col::text);
        setColour (juce::TextEditor::backgroundColourId, col::field);
        setColour (juce::TextEditor::outlineColourId, col::line);
        setColour (juce::TextEditor::focusedOutlineColourId, col::accent);
        setColour (juce::TextEditor::highlightColourId, col::accent.withAlpha (0.4f));
        setColour (juce::CaretComponent::caretColourId, col::accent);
        setColour (juce::PopupMenu::backgroundColourId, col::panel);
        setColour (juce::PopupMenu::highlightedBackgroundColourId, col::accent);
        setColour (juce::PopupMenu::highlightedTextColourId, col::amberInk);
        setColour (juce::PopupMenu::headerTextColourId, col::dim);
        setColour (juce::ToggleButton::tickColourId, col::accent);
        setColour (juce::ToggleButton::tickDisabledColourId, col::faint);
        setColour (juce::ScrollBar::thumbColourId, col::keyHi);
        setColour (juce::TooltipWindow::backgroundColourId, col::panel2);
        setColour (juce::TooltipWindow::outlineColourId, col::accent);
        setColour (juce::AlertWindow::backgroundColourId, col::panel);
    }

    juce::Typeface::Ptr BalLookAndFeel::getTypefaceForFont (const juce::Font& f)
    {
        auto& t = Typefaces::get();
        const auto name = f.getTypefaceName();
        if (name == "Barlow Condensed")
            return f.isBold() ? t.c700 : t.c600;
        if (name == juce::Font::getDefaultSansSerifFontName() || name == "Barlow Semi Condensed")
            return f.isBold() ? t.sc600 : t.sc500;
        return juce::LookAndFeel_V4::getTypefaceForFont (f);
    }

    void BalLookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos,
                                           float a0, float a1, juce::Slider& s)
    {
        auto r = juce::Rectangle<float> ((float) x, (float) y, (float) w, (float) h).reduced (3);
        const float size = juce::jmin (r.getWidth(), r.getHeight());
        auto c = r.withSizeKeepingCentre (size, size);
        const float radius = size * 0.5f, thick = juce::jmax (2.5f, radius * 0.13f);
        const float angle = a0 + pos * (a1 - a0);

        juce::Path track;
        track.addCentredArc (c.getCentreX(), c.getCentreY(), radius - thick, radius - thick, 0, a0, a1, true);
        g.setColour (col::field);
        g.strokePath (track, juce::PathStrokeType (thick, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        const bool bipolar = s.getMinimum() < 0 && s.getMaximum() > 0;
        const float from = bipolar ? a0 + (float) s.valueToProportionOfLength (0.0) * (a1 - a0) : a0;
        juce::Path val;
        val.addCentredArc (c.getCentreX(), c.getCentreY(), radius - thick, radius - thick, 0, juce::jmin (from, angle), juce::jmax (from, angle), true);
        if ((bool) s.getProperties()["neon"] && s.isEnabled())
        {
            g.setGradientFill (neonGradient (c, 0.25f));
            g.strokePath (val, juce::PathStrokeType (thick * 2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.setGradientFill (neonGradient (c));
        }
        else g.setColour (s.isEnabled() ? s.findColour (juce::Slider::rotarySliderFillColourId) : col::faint);
        g.strokePath (val, juce::PathStrokeType (thick, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        // capuchon type touche de console
        auto cap = c.reduced (thick * 2.1f);
        g.setGradientFill (juce::ColourGradient (col::keyHi, cap.getX(), cap.getY(), col::panel2.darker (0.15f), cap.getX(), cap.getBottom(), false));
        g.fillEllipse (cap);
        g.setColour (col::line);
        g.drawEllipse (cap, 1.0f);
        juce::Path needle;
        needle.addRoundedRectangle (-1.3f, -(cap.getWidth() * 0.5f - 2.0f), 2.6f, cap.getWidth() * 0.32f, 1.3f);
        g.setColour (col::text);
        g.fillPath (needle, juce::AffineTransform::rotation (angle).translated (c.getCentreX(), c.getCentreY()));
    }

    void BalLookAndFeel::drawLinearSlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float, float,
                                           juce::Slider::SliderStyle style, juce::Slider& s)
    {
        if (style != juce::Slider::LinearHorizontal)
        {
            juce::LookAndFeel_V4::drawLinearSlider (g, x, y, w, h, pos, 0, 0, style, s);
            return;
        }
        auto r = juce::Rectangle<float> ((float) x, (float) y, (float) w, (float) h);
        auto track = r.withSizeKeepingCentre (r.getWidth(), 5.0f);
        g.setColour (col::field);
        g.fillRoundedRectangle (track, 2.5f);
        g.setColour (col::line);
        g.drawRoundedRectangle (track, 2.5f, 1.0f);
        if ((bool) s.getProperties()["neon"] && s.isEnabled()) g.setGradientFill (neonGradient (track));
        else g.setColour (s.isEnabled() ? col::accent : col::faint);
        g.fillRoundedRectangle (track.withRight (pos), 2.5f);
        g.setColour (col::text);
        g.fillEllipse (juce::Rectangle<float> (13.0f, 13.0f).withCentre ({ pos, track.getCentreY() }));
    }

    void BalLookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&,
                                               bool over, bool down)
    {
        auto r = b.getLocalBounds().toFloat().reduced (0.5f);
        const auto style = b.getProperties()["style"].toString();
        juce::Colour base = b.isColourSpecified (juce::TextButton::buttonColourId) ? b.findColour (juce::TextButton::buttonColourId) : col::panel2;
        if (style == "neon")
        {
            g.setGradientFill (neonGradient (r, 0.3f));
            g.fillRoundedRectangle (r.expanded (2.0f), 7.0f);
            g.setGradientFill (neonGradient (r, b.isEnabled() ? (over ? 1.0f : 0.9f) : 0.4f));
            g.fillRoundedRectangle (r.translated (0, down ? 1.0f : 0.0f), 5.0f);
            return;
        }
        if (style == "primary") base = col::accent;
        else if (style == "go") base = col::green;
        else if (style == "danger") base = col::red.darker (0.2f);

        const bool on = b.getToggleState() && b.getClickingTogglesState();
        const bool narrow = b.getWidth() < 66;
        if (on && narrow) base = b.findColour (juce::TextButton::buttonOnColourId);
        else if (on) base = col::keyHi;
        if (! b.isEnabled()) base = base.withMultipliedAlpha (0.45f);

        g.setGradientFill (juce::ColourGradient (base.brighter (over ? 0.12f : 0.05f), 0, r.getY(), base.darker (0.06f), 0, r.getBottom(), false));
        g.fillRoundedRectangle (r.translated (0, down ? 1.0f : 0.0f), 5.0f);
        g.setColour (over && b.isEnabled() ? col::accent : (on && ! narrow ? b.findColour (juce::TextButton::buttonOnColourId).withAlpha (0.6f) : col::line));
        g.drawRoundedRectangle (r, 5.0f, 1.0f);

        if (b.getClickingTogglesState() && ! narrow)
        {
            // voyant
            const auto led = juce::Rectangle<float> (8.0f, 8.0f).withCentre ({ r.getX() + 12.0f, r.getCentreY() });
            const auto c = b.findColour (juce::TextButton::buttonOnColourId);
            if (on)
            {
                g.setColour (c.withAlpha (0.35f));
                g.fillEllipse (led.expanded (3.0f));
            }
            g.setColour (on ? c : col::faint.withAlpha (0.55f));
            g.fillEllipse (led);
        }
    }

    void BalLookAndFeel::drawButtonText (juce::Graphics& g, juce::TextButton& b, bool, bool)
    {
        const auto style = b.getProperties()["style"].toString();
        const bool on = b.getToggleState() && b.getClickingTogglesState();
        const bool narrow = b.getWidth() < 66;
        juce::Colour ink = col::text;
        if (style == "primary") ink = col::amberInk;
        else if (style == "neon") ink = juce::Colour (0xff0b0a1a);
        else if (style == "go") ink = juce::Colour (0xff06210f);
        else if (style == "pause" && b.getProperties()["paused"]) ink = col::amberInk;
        else if (on && narrow) ink = b.findColour (juce::TextButton::buttonOnColourId).getPerceivedBrightness() > 0.55f ? col::amberInk : juce::Colours::white;
        if (! b.isEnabled()) ink = ink.withMultipliedAlpha (0.5f);
        g.setColour (ink);
        g.setFont (getTextButtonFont (b, b.getHeight()));
        auto r = b.getLocalBounds().reduced (4, 2);
        if (b.getClickingTogglesState() && ! narrow) r.removeFromLeft (14);
        g.drawFittedText (b.getButtonText(), r, juce::Justification::centred, 2, 0.8f);
    }

    juce::Font BalLookAndFeel::getTextButtonFont (juce::TextButton& b, int h)
    {
        const auto style = b.getProperties()["style"].toString();
        if ((style == "go" || style == "danger" || style == "pause") && h >= 44) return titleFont (juce::jmin (30.0f, h * 0.42f));
        return uiFont (juce::jmin (b.getWidth() < 56 ? 13.5f : 16.0f, h * 0.55f), true);
    }

    juce::Font BalLookAndFeel::getPopupMenuFont()          { return uiFont (16.0f); }
    juce::Font BalLookAndFeel::getComboBoxFont (juce::ComboBox&) { return uiFont (15.0f); }
    juce::Font BalLookAndFeel::getLabelFont (juce::Label& l) { return l.getFont(); }

    void BalLookAndFeel::drawComboBox (juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& box)
    {
        auto r = juce::Rectangle<float> (0, 0, (float) w, (float) h).reduced (0.5f);
        g.setColour (box.findColour (juce::ComboBox::backgroundColourId));
        g.fillRoundedRectangle (r, 4.0f);
        g.setColour (box.hasKeyboardFocus (true) ? col::accent : col::line);
        g.drawRoundedRectangle (r, 4.0f, 1.0f);
        drawIcon (g, Icon::chevron, juce::Rectangle<float> ((float) w - 20.0f, 0, 14.0f, (float) h), box.isEnabled() ? col::dim : col::faint);
    }

    void BalLookAndFeel::drawTabButton (juce::TabBarButton& b, juce::Graphics& g, bool over, bool)
    {
        auto r = b.getLocalBounds().toFloat();
        const bool front = b.isFrontTab();
        if (front || over)
        {
            g.setColour (front ? col::panel : col::panel.withAlpha (0.5f));
            g.fillRect (r);
        }
        if (front)
        {
            g.setColour (col::accent);
            g.fillRect (r.removeFromBottom (2.0f).reduced (8.0f, 0));
        }
        g.setColour (front ? col::text : col::dim);
        g.setFont (uiFont (15.0f, true));
        g.drawText (b.getButtonText(), b.getLocalBounds(), juce::Justification::centred);
    }

    void BalLookAndFeel::drawTabAreaBehindFrontButton (juce::TabbedButtonBar& bar, juce::Graphics& g, int w, int h)
    {
        juce::ignoreUnused (bar);
        g.setColour (col::line);
        g.fillRect (0, h - 1, w, 1);
    }

    int BalLookAndFeel::getTabButtonBestWidth (juce::TabBarButton& b, int depth)
    {
        return juce::roundToInt (textWidth (uiFont (14.0f, true), b.getButtonText())) + depth;
    }

    void BalLookAndFeel::drawTickBox (juce::Graphics& g, juce::Component& c, float x, float y, float w, float h,
                                      bool ticked, bool enabled, bool, bool)
    {
        auto r = juce::Rectangle<float> (x, y, w, h).reduced (1.0f);
        g.setColour (ticked ? col::accent : col::field);
        g.fillRoundedRectangle (r, 3.0f);
        g.setColour (ticked ? col::accent : col::line);
        g.drawRoundedRectangle (r, 3.0f, 1.0f);
        if (ticked)
        {
            juce::Path tick;
            tick.startNewSubPath (r.getX() + r.getWidth() * 0.22f, r.getCentreY());
            tick.lineTo (r.getX() + r.getWidth() * 0.42f, r.getBottom() - r.getHeight() * 0.25f);
            tick.lineTo (r.getRight() - r.getWidth() * 0.2f, r.getY() + r.getHeight() * 0.25f);
            g.setColour (enabled ? col::amberInk : col::faint);
            g.strokePath (tick, juce::PathStrokeType (2.0f));
        }
        juce::ignoreUnused (c);
    }

    void BalLookAndFeel::drawTooltip (juce::Graphics& g, const juce::String& text, int w, int h)
    {
        g.setColour (col::panel2);
        g.fillRoundedRectangle (0, 0, (float) w, (float) h, 4.0f);
        g.setColour (col::line);
        g.drawRoundedRectangle (0.5f, 0.5f, (float) w - 1, (float) h - 1, 4.0f, 1.0f);
        g.setColour (col::text);
        g.setFont (uiFont (14.0f));
        g.drawFittedText (text, juce::Rectangle<int> (w, h).reduced (8, 4), juce::Justification::centredLeft, 6);
    }
}

//==============================================================================
namespace bal::ui
{
    bool isTargetMapped (Session& session, const ControlTarget& t)
    {
        for (auto& m : session.control->midiMappings) if (m.target == t) return true;
        for (auto& m : session.control->oscMappings) if (m.target == t) return true;
        for (auto& m : session.control->keyMappings) if (m.target == t) return true;
        return false;
    }

    void showTargetMenu (Session& session, const ControlTarget& t, juce::Component* anchor)
    {
        if (blockedByLiveLock (anchor)) return;
        juce::PopupMenu m;
        m.addSectionHeader (session.describeTarget (t));
        m.addItem (1, BAL_TR ("Learn : touche, MIDI ou OSC"));
        for (auto& mm : session.control->midiMappings)
            if (mm.target == t) m.addItem (-1, "   MIDI : " + mm.describeSource(), false);
        for (auto& om : session.control->oscMappings)
            if (om.target == t) m.addItem (-1, "   OSC : " + om.address, false);
        if (const auto keys = session.control->describeKeysFor (t); keys.isNotEmpty())
            m.addItem (-1, BAL_TR ("   Touche : ") + keys, false);
        m.addItem (2, BAL_TR ("Supprimer les mappings"), isTargetMapped (session, t));
        if (! t.isTrigger())
        {
            m.addSeparator();
            m.addItem (3, BAL_TR ("Ajouter un point d'automation (position timecode actuelle)"));
        }

        juce::Component::SafePointer<juce::Component> safe (anchor);
        branding::addToMenu (m);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (anchor), [&session, t, safe] (int r)
        {
            if (r == 1) { session.control->startLearn (t); LearnHighlight::show (safe.getComponent(), session); }
            else if (r == 2) session.control->removeMappingsFor (t);
            else if (r == 3)
            {
                const juce::ScopedLock sl (session.automation->lock);
                auto* lane = session.automation->findLane (t);
                if (lane == nullptr)
                {
                    session.automation->lanes.push_back ({});
                    lane = &session.automation->lanes.back();
                    lane->target = t;
                }
                lane->addPoint (session.timecode.getPositionSeconds(), session.getTargetValue (t));
                session.markDirty();
            }
            if (safe != nullptr) safe->repaint();
        });
    }
}
