#pragma once

#include "UiCommon.h"

namespace bal::ui
{
    /** Habillage « Point Vidéo » : ardoise, touches de console, ambre, voyants, polices Barlow. */
    class BalLookAndFeel : public juce::LookAndFeel_V4
    {
    public:
        BalLookAndFeel();
        /** Réapplique la palette (après changement de thème). */
        void applyColours();

        juce::Typeface::Ptr getTypefaceForFont (const juce::Font&) override;
        void drawRotarySlider (juce::Graphics&, int x, int y, int w, int h, float pos,
                               float startAngle, float endAngle, juce::Slider&) override;
        void drawLinearSlider (juce::Graphics&, int x, int y, int w, int h, float pos, float minPos, float maxPos,
                               juce::Slider::SliderStyle, juce::Slider&) override;
        void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour& bg, bool highlighted, bool down) override;
        void drawButtonText (juce::Graphics&, juce::TextButton&, bool highlighted, bool down) override;
        juce::Font getTextButtonFont (juce::TextButton&, int buttonHeight) override;
        juce::Font getPopupMenuFont() override;
        juce::Font getComboBoxFont (juce::ComboBox&) override;
        juce::Font getLabelFont (juce::Label&) override;
        void drawComboBox (juce::Graphics&, int w, int h, bool down, int bx, int by, int bw, int bh, juce::ComboBox&) override;
        void drawTabButton (juce::TabBarButton&, juce::Graphics&, bool over, bool down) override;
        void drawTabAreaBehindFrontButton (juce::TabbedButtonBar&, juce::Graphics&, int w, int h) override;
        int getTabButtonBestWidth (juce::TabBarButton&, int tabDepth) override;
        void drawTickBox (juce::Graphics&, juce::Component&, float x, float y, float w, float h,
                          bool ticked, bool enabled, bool over, bool down) override;
        void drawTooltip (juce::Graphics&, const juce::String& text, int w, int h) override;
    };
}
