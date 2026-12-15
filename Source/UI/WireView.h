#pragma once

#include "UiCommon.h"

namespace bal::ui
{
    /** Vue « câblage » d'un rack : entrées physiques -> canaux du rack -> chaîne (série / branches
        parallèles) -> canaux de sortie -> sorties physiques, reliés par des fils.

        - glisser d'une entrée physique vers un canal d'entrée du rack : patch ;
        - glisser d'un canal de sortie du rack vers une sortie physique : patch ;
        - clic droit sur un canal du rack : débrancher ;
        - clic sur un plugin : son éditeur ; clic droit : série / branche A, B, C, D. */
    class WireView : public juce::Component, private juce::Timer
    {
    public:
        WireView (Session& s, std::shared_ptr<Rack> r);
        void paint (juce::Graphics&) override;
        void resized() override { layout(); }
        void mouseDown (const juce::MouseEvent&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override;
        int getIdealWidth() const { return idealWidth; }

    private:
        void timerCallback() override;
        void layout();
        juce::String signature() const;

        enum class Kind { physIn, rackIn, rackOut, physOut };
        struct Node { Kind kind; int index; juce::Point<float> pos; juce::String label; };
        struct Box { std::shared_ptr<PluginSlot> slot; juce::Rectangle<float> area; int lane = 0; };
        const Node* nodeAt (juce::Point<float> p) const;

        Session& session;
        std::shared_ptr<Rack> rack;
        std::vector<Node> nodes;
        std::vector<Box> boxes;
        // points d'entrée / sortie de la chaîne (bus)
        juce::Point<float> chainIn, chainOut;
        struct Segment { juce::Point<float> a, b; juce::Colour c; };
        std::vector<Segment> chainWires;
        int idealWidth = 900;
        const Node* dragFrom = nullptr;
        juce::Point<float> dragPos;
        juce::String lastSig;
    };
}
