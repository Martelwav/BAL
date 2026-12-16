#pragma once

#include "SlotStrip.h"

namespace bal::ui
{
    /** En-tête du rack : nom, largeur, moteur, routing E/S physiques, gains, mute. */
    class RackHeader : public juce::Component
    {
    public:
        RackHeader (Session& s, std::shared_ptr<Rack> r);
        std::function<void (bool)> onWireView;
        std::function<void()> onOpenAllEditors;
        void setWireViewShown (bool b) { wireBtn.setToggleState (b, juce::dontSendNotification); }
        /** Mode LIVE : MUTE et volumes du rack, ouverture des éditeurs / vue câblage. */
        bool isLiveAllowedAt (juce::Point<int> p) const
        {
            return screenHit (muteBtn, p) || screenHit (inGain, p) || screenHit (outGain, p) || screenHit (editorsBtn, p) || screenHit (wireBtn, p);
        }
        void refresh();
        void rebuildIo();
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
        std::vector<int> shownIds;
        static constexpr int headerH = 136;
        std::unique_ptr<juce::Component> wireView;
        juce::Viewport wireViewport;
        bool showWires = false;
        void setWireView (bool b);
        void openAllEditors();
    };
}
