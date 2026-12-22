#pragma once

#include "UiCommon.h"

namespace bal::ui
{
    /** Tranche verticale représentant un plugin de la chaîne. */
    class SlotStrip : public juce::Component,
                      public juce::DragAndDropTarget,
                      private PluginSlot::Listener
    {
    public:
        SlotStrip (Session& s, std::shared_ptr<Rack> rack, std::shared_ptr<PluginSlot> slot);
        ~SlotStrip() override;

        void refresh();   // appelé à 30 Hz
        int getSlotId() const { return slot->getId(); }
        /** Mode LIVE : BYPASS, MUTE et ouverture de l'éditeur restent disponibles. */
        bool isLiveAllowedAt (juce::Point<int> p) const { return screenHit (bypassBtn, p) || screenHit (muteBtn, p) || screenHit (editBtn, p); }

        void paint (juce::Graphics&) override;
        void resized() override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override;
        void mouseMove (const juce::MouseEvent&) override;

        /** Largeur voulue : tranche seule, ou tranche + éditeur intégré (tirer le bord droit). */
        int getPreferredWidth() const { return stripWidth + embedWidth; }
        std::function<void()> onWidthChanged;
        void setEmbedded (bool shouldEmbed);
        bool isEmbedded() const { return embedded != nullptr || embedWidth > 0; }

        bool isInterestedInDragSource (const SourceDetails&) override;
        void itemDragEnter (const SourceDetails&) override { dropHighlight = true; repaint(); }
        void itemDragExit (const SourceDetails&) override  { dropHighlight = false; repaint(); }
        void itemDropped (const SourceDetails&) override;

        static constexpr int stripWidth = 148;

    private:
        void pluginAboutToUnload (PluginSlot&) override;
        void showMenu();
        void showRoutingEditor();
        void showParameters();
        void confirmRemove();
        void updateEmbeddedEditor();
        bool onEdge (juce::Point<int> p) const { return canEmbedInRack() && p.x >= stripWidth - 10 + embedWidth && p.x <= stripWidth + embedWidth; }
        /** Intégration dans le rack : plugins BAL toujours ; plugins tiers seulement si leur éditeur est redimensionnable
            (vérifié à l'ouverture). Jamais en sandbox (l'éditeur est dans un autre process). */
        bool canEmbedInRack() const;
        int maxEmbedWidth() const;
        bool thirdPartyRefused = false;
        juce::Rectangle<int> perfArea;
        float shownCpu = 0.0f;
        int shownLat = 0;
        void paintOverChildren (juce::Graphics&) override;
        juce::Rectangle<int> headerArea() const { return { 0, 0, getWidth(), 52 }; }

        Session& session;
        std::shared_ptr<Rack> rack;
        std::shared_ptr<PluginSlot> slot;

        TargetButton bypassBtn, muteBtn, soloBtn;
        juce::TextButton editBtn { BAL_TR ("Éditeur") };
        IconButton removeBtn { Icon::close, {}, BAL_TR ("Retirer ce plugin de la chaîne (avec confirmation)") };
        IconButton menuBtn { Icon::chevron, {}, BAL_TR ("Options : sandbox, mono / stéréo, routing, paramètres, remplacer, supprimer") };
        TargetSlider inGain, outGain, mix;
        juce::Label inLbl, outLbl, mixLbl;
        Meter inMeter, outMeter;
        juce::String statusText;
        juce::Colour statusColour;
        bool dropHighlight = false, strapFlash = false, dragStarted = false;
        int strapTicks = 0;
        int embedWidth = 0, dragStartWidth = 0;
        bool resizingEdge = false;
        std::unique_ptr<juce::AudioProcessorEditor> embedded;
        void retryRealEditor (int attemptsLeft);
        juce::Label embedNote;
    };

    /** Bouton "+" en fin de chaîne. */
    class AddSlotButton : public juce::Component, public juce::DragAndDropTarget
    {
    public:
        AddSlotButton (Session& s, std::shared_ptr<Rack> r) : session (s), rack (std::move (r)) {}
        void paint (juce::Graphics&) override;
        void mouseUp (const juce::MouseEvent&) override;
        bool isInterestedInDragSource (const SourceDetails& d) override { return d.description.toString().startsWith ("slot:"); }
        void itemDropped (const SourceDetails& d) override;
        static void showInsertMenu (Session& session, std::shared_ptr<Rack> rack, int index, juce::Component* anchor);
    private:
        Session& session;
        std::shared_ptr<Rack> rack;
    };
}
