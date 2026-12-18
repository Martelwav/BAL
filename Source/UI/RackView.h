#pragma once

#include "SlotStrip.h"

namespace bal::ui
{
    /** Tuiles de performance d'un rack : latence chaîne, latence entrée › sortie, CPU du rack, CPU système. */
    class PerfTiles : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        struct Tile { juce::String caption, value; float fill = -1.0f; juce::Colour colour; };
        std::vector<Tile> tiles;
        void set (std::vector<Tile> t)
        {
            bool same = t.size() == tiles.size();
            for (size_t i = 0; same && i < t.size(); ++i) same = t[i].value == tiles[i].value && std::abs (t[i].fill - tiles[i].fill) < 0.005f;
            if (! same) { tiles = std::move (t); repaint(); }
        }
        void paint (juce::Graphics& g) override
        {
            if (tiles.empty()) return;
            const int n = (int) tiles.size(), gap = 6;
            const int w = (getWidth() - gap * (n - 1)) / n;
            for (int i = 0; i < n; ++i)
            {
                auto& t = tiles[(size_t) i];
                auto r = juce::Rectangle<int> (i * (w + gap), 0, w, getHeight()).toFloat();
                g.setColour (col::panel2.withAlpha (0.9f));
                g.fillRoundedRectangle (r, 5.0f);
                g.setColour (t.colour.withAlpha (0.55f));
                g.drawRoundedRectangle (r.reduced (0.5f), 5.0f, 1.0f);
                auto in = r.reduced (7.0f, 3.0f);
                g.setColour (col::dim);
                g.setFont (titleFont (10.0f));
                g.drawText (t.caption, in.removeFromTop (12.0f), juce::Justification::centredLeft);
                if (t.fill >= 0.0f)
                {
                    auto bar = in.removeFromBottom (4.0f);
                    g.setColour (col::bg);
                    g.fillRoundedRectangle (bar, 2.0f);
                    g.setColour (t.colour);
                    g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * juce::jlimit (0.0f, 1.0f, t.fill)), 2.0f);
                    in.removeFromBottom (1.0f);
                }
                g.setColour (t.colour);
                g.setFont (titleFont (juce::jmin (17.0f, in.getHeight())));
                g.drawText (t.value, in, juce::Justification::centredLeft);
            }
        }
        static juce::Colour loadColour (float v) { return v > 0.7f ? col::red : v > 0.45f ? col::orange : col::green; }
    };

    /** En-tête du rack : nom, largeur, moteur, routing E/S physiques, gains, mute. */
    class RackHeader : public juce::Component
    {
    public:
        RackHeader (Session& s, std::shared_ptr<Rack> r);
        std::function<void (bool)> onWireView;
        std::function<void()> onOpenAllEditors;
        void setWireViewShown (bool b) { wireBtn.setToggleState (b, juce::dontSendNotification); }
        /** Ouvre la saisie du nom du rack. */
        void startRename()             { nameEdit.showEditor(); }
        /** Mode LIVE : MUTE et volumes du rack, ouverture des éditeurs / vue câblage. */
        bool isLiveAllowedAt (juce::Point<int> p) const
        {
            return screenHit (muteBtn, p) || screenHit (inGain, p) || screenHit (outGain, p) || screenHit (editorsBtn, p) || screenHit (wireBtn, p);
        }
        void refresh();
        void rebuildIo();
        void rebuildInEngines();
        bool mixDevices = false;
        void paint (juce::Graphics&) override;
        void resized() override;

    private:
        Session& session;
        std::shared_ptr<Rack> rack;
        juce::Label nameEdit;
        juce::ComboBox channels, engineBox, inEngineBox;
        juce::OwnedArray<juce::ComboBox> inputs;
        juce::OwnedArray<juce::TextButton> outputs;     // menu à cases : plusieurs sorties par canal
        void showOutputMenu (int channel);
        juce::String describeOutputs (int channel) const;
        TargetSlider inGain, outGain;
        BigMuteButton muteBtn;
        IconButton addPluginBtn { Icon::plus, BAL_TR ("Ajouter un plugin") },
                   editorsBtn { Icon::editors, {}, BAL_TR ("Ouvrir d'un coup les fenêtres de tous les plugins de la chaîne") },
                   wireBtn { Icon::wires, {}, BAL_TR ("Vue câblage : entrées, chaîne (série / parallèle) et sorties reliées par des fils") },
                   pdcBtn { Icon::parallel, {}, BAL_TR ("Compensation de latence (désactivée par défaut) : aligne les branches parallèles et le dry/wet sur la latence des plugins") };
        juce::Label info, cIn, cOut, cInGain, cOutGain, cMeterIn, cMeterOut, cFormat;
        PerfTiles perf;
        Meter inMeters[2], outMeters[2];
    };

    /** Vue d'un rack : en-tête + tranches des plugins (défilement horizontal, glisser-déposer). */
    class RackView : public juce::Component,
                     public juce::DragAndDropContainer,
                     public juce::FileDragAndDropTarget
    {
    public:
        bool isInterestedInFileDrag (const juce::StringArray& f) override;
        void filesDropped (const juce::StringArray& f, int x, int y) override;
        explicit RackView (Session& s);
        void setRack (std::shared_ptr<Rack> r);
        std::shared_ptr<Rack> getRack() const { return rack; }
        void refresh();        // 30 Hz
        void toggleWireView()        { setWireView (! showWires); }
        void startRename()           { if (header != nullptr) header->startRename(); }
        bool isLiveAllowedAt (juce::Point<int> p) const
        {
            if (header != nullptr && header->isLiveAllowedAt (p)) return true;
            for (auto* s : strips) if (s->isLiveAllowedAt (p)) return true;
            if (screenHit (const_cast<juce::Viewport&> (viewport).getHorizontalScrollBar(), p)) return true;
            if (screenHit (const_cast<juce::Viewport&> (wireViewport).getHorizontalScrollBar(), p)) return true;
            return false;
        }
        void openAllEditorsPublic()  { openAllEditors(); }
        void paint (juce::Graphics&) override;
        void resized() override;

    private:
        void rebuildStrips();

        Session& session;
        std::shared_ptr<Rack> rack;
        std::unique_ptr<RackHeader> header;
        juce::Viewport viewport;
        juce::Component stripHolder;
        juce::OwnedArray<SlotStrip> strips;
        std::unique_ptr<AddSlotButton> addButton;
        std::vector<const void*> shownIds;
        static constexpr int headerH = 136;
        std::unique_ptr<juce::Component> wireView;
        juce::Viewport wireViewport;
        bool showWires = false;
        void setWireView (bool b);
        void openAllEditors();
    };
}
