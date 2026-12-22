#pragma once

#include "UiCommon.h"

namespace bal::ui
{
    /** Vue « câblage » d'un rack : entrées physiques -> canaux du rack -> chaîne (série / branches
        parallèles) -> canaux de sortie -> sorties physiques, reliés par des fils.

        - glisser d'une entrée physique vers un canal d'entrée du rack : patch ;
        - glisser d'un canal de sortie du rack vers une sortie physique : patch ;
        - clic droit sur un canal du rack : débrancher ;
        - clic sur un plugin : son éditeur ; clic droit : série / branche A, B, C, D ;
        - glisser un plugin sur un autre : empilés en parallèle (branches) ; glisser dans le vide
          de la chaîne : remis en série à cet endroit ;
        - glisser d'un port de sortie (●  droite d'un plugin / d'un groupe, ou entrée de chaîne) vers
          un port d'entrée (gauche d'un plugin / d'un groupe, ou sortie de chaîne) : patch libre
          (sauter un ou plusieurs plugins, plusieurs sources = somme ; re-glisser = débrancher) ;
          clic droit sur un port d'entrée : retour au câblage par défaut. */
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
        struct Box { std::shared_ptr<PluginSlot> slot; juce::Rectangle<float> area; int lane = 0; int elem = 0; };
        /** Élément de la chaîne : un plugin en série ou un groupe parallèle (plage [first, last[ des slots). */
        struct Elem { size_t first = 0, last = 0; bool group = false; juce::Point<float> in, out; float top = 0; int id = 0; };
        const Node* nodeAt (juce::Point<float> p) const;
        /** Port sous la souris : >= 0 élément, -1 entrée de chaîne (sortie seulement), -2 sortie de chaîne (entrée seulement). */
        struct Port { int elem = -3; bool isInput = false; };
        Port portAt (juce::Point<float> p) const;
        juce::Point<float> portPos (Port) const;
        int sourceIdOf (int elem) const { return elem == -1 ? -1 : elems[(size_t) elem].id; }
        int elemOfSourceId (int id) const;
        void togglePatch (Port from, Port to);
        void resetInput (int elem);
        void stackOnto (std::shared_ptr<PluginSlot> dragged, std::shared_ptr<PluginSlot> target);
        void moveToSerial (std::shared_ptr<PluginSlot> dragged, float x);
        void normalizeGroups();
        void changed();

        Session& session;
        std::shared_ptr<Rack> rack;
        std::vector<Node> nodes;
        std::vector<Box> boxes;
        // points d'entrée / sortie de la chaîne (bus)
        juce::Point<float> chainIn, chainOut;
        struct Segment { juce::Point<float> a, b; juce::Colour c; };
        std::vector<Segment> chainWires;
        int idealWidth = 900;
        std::vector<Elem> elems;
        std::vector<std::shared_ptr<PluginSlot>> slotOrder;
        std::optional<Node> dragFrom;   // copie : la liste est refaite dès que le rack change
        Port portFrom;
        std::shared_ptr<PluginSlot> boxDrag;
        juce::Rectangle<float> boxDragArea;
        bool boxMoved = false;
        juce::Point<float> dragPos, downPos;
        juce::String lastSig;
    };
}
