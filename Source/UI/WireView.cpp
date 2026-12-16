#include "WireView.h"

namespace bal::ui
{
    namespace
    {
        juce::Colour laneColour (int lane)
        {
            switch (lane)
            {
                case 1:  return col::neonCyan;
                case 2:  return col::neonViolet;
                case 3:  return col::accent;
                case 4:  return col::green;
                default: return col::neonBlue;
            }
        }

        void drawWire (juce::Graphics& g, juce::Point<float> a, juce::Point<float> b, juce::Colour c, float thick = 2.0f)
        {
            juce::Path p;
            p.startNewSubPath (a);
            const float dx = juce::jmax (30.0f, (b.x - a.x) * 0.5f);
            p.cubicTo (a.x + dx, a.y, b.x - dx, b.y, b.x, b.y);
            g.setColour (c.withAlpha (0.18f));
            g.strokePath (p, juce::PathStrokeType (thick + 5.0f));
            g.setColour (c);
            g.strokePath (p, juce::PathStrokeType (thick));
        }
    }

    WireView::WireView (Session& s, std::shared_ptr<Rack> r) : session (s), rack (std::move (r))
    {
        startTimerHz (5);
        layout();
    }

    juce::String WireView::signature() const
    {
        juce::String sig;
        sig << rack->getNumChannels() << "|" << rack->getInputEngineId() << "|";
        for (int c = 0; c < rack->getNumChannels(); ++c) sig << rack->inputMap[(size_t) c].load() << "," << (juce::int64) rack->getOutputMask (c) << ";";
        for (auto& s : rack->getSlots()) sig << s->getId() << "@" << (juce::pointer_sized_int) s.get() << ":" << s->lane.load() << ":" << (int) s->bypass.load() << ";";
        if (auto* e = session.findEngineExact (rack->getInputEngineId())) sig << session.getPlannedChannelNames (*e, false).size();
        if (auto* e = session.findEngine (rack->engineId)) sig << "/" << session.getPlannedChannelNames (*e, true).size();
        return sig;
    }

    void WireView::timerCallback()
    {
        const auto sig = signature();
        if (sig != lastSig) { layout(); repaint(); }
    }

    void WireView::layout()
    {
        lastSig = signature();
        nodes.clear(); boxes.clear(); chainWires.clear();
        const int R = rack->getNumChannels();
        auto* inEngine = session.findEngineExact (rack->getInputEngineId());
        if (inEngine == nullptr) inEngine = session.findEngine (rack->engineId);
        auto* outEngine = session.findEngine (rack->engineId);
        const auto inNames = inEngine ? session.getPlannedChannelNames (*inEngine, false) : juce::StringArray();
        const auto outNames = outEngine ? session.getPlannedChannelNames (*outEngine, true) : juce::StringArray();
        const int nIn = juce::jmin (16, inNames.size()), nOut = juce::jmin (16, outNames.size());

        const float top = 46.0f, h = (float) juce::jmax (300, getHeight()) - top - 20.0f;
        auto column = [&] (Kind k, float x, int count, const juce::StringArray& names, const juce::String& prefix)
        {
            for (int i = 0; i < count; ++i)
            {
                const float y = top + h * ((float) i + 0.5f) / (float) juce::jmax (1, count);
                nodes.push_back ({ k, i, { x, y }, names.isEmpty() ? prefix + juce::String (i + 1) : names[i] });
            }
        };
        juce::StringArray rackNames;
        for (int c = 0; c < R; ++c) rackNames.add (R == 1 ? "Mono" : R == 2 ? (c == 0 ? "L" : "R") : juce::String (c + 1));

        column (Kind::physIn, 120.0f, nIn, inNames, "In ");
        column (Kind::rackIn, 260.0f, R, rackNames, {});

        // chaîne
        auto slots = rack->getSlots();
        float x = 320.0f;
        const float cy = top + h * 0.5f, bw = 132.0f, bh = 46.0f, gap = 30.0f;
        chainIn = { 300.0f, cy };
        juce::Point<float> prev = chainIn;
        for (size_t i = 0; i < slots.size();)
        {
            if (slots[i]->lane.load() <= 0)
            {
                Box b { slots[i], { x, cy - bh * 0.5f, bw, bh }, 0 };
                chainWires.push_back ({ prev, b.area.getCentre().withX (b.area.getX()), col::neonBlue });
                prev = b.area.getCentre().withX (b.area.getRight());
                boxes.push_back (b);
                x += bw + gap;
                ++i;
                continue;
            }
            size_t j = i;
            int lanesUsed[5] {}; int laneCount = 0;
            while (j < slots.size() && slots[j]->lane.load() > 0)
            {
                const int L = juce::jlimit (1, 4, slots[j]->lane.load());
                if (lanesUsed[L] == 0) ++laneCount;
                ++lanesUsed[L]; ++j;
            }
            int maxLen = 0; for (int L = 1; L <= 4; ++L) maxLen = juce::jmax (maxLen, lanesUsed[L]);
            const float split = x, groupW = (float) maxLen * (bw + gap) + 30.0f;
            int li = 0;
            for (int L = 1; L <= 4; ++L)
            {
                if (lanesUsed[L] == 0) continue;
                const float ly = cy + ((float) li - (laneCount - 1) * 0.5f) * (bh + 26.0f);
                float lx = split + 30.0f;
                juce::Point<float> lp { split, cy };
                for (size_t k = i; k < j; ++k)
                {
                    if (juce::jlimit (1, 4, slots[k]->lane.load()) != L) continue;
                    Box b { slots[k], { lx, ly - bh * 0.5f, bw, bh }, L };
                    chainWires.push_back ({ lp, b.area.getCentre().withX (b.area.getX()), laneColour (L) });
                    lp = b.area.getCentre().withX (b.area.getRight());
                    boxes.push_back (b);
                    lx += bw + gap;
                }
                chainWires.push_back ({ lp, { split + groupW, cy }, laneColour (L) });
                ++li;
            }
            chainWires.push_back ({ prev, { split, cy }, col::neonBlue });
            prev = { split + groupW, cy };
            x = split + groupW + gap;
            i = j;
        }
        chainOut = { x + 10.0f, cy };
        chainWires.push_back ({ prev, chainOut, col::neonBlue });

        column (Kind::rackOut, chainOut.x + 50.0f, R, rackNames, {});
        column (Kind::physOut, chainOut.x + 190.0f, nOut, outNames, "Out ");
        idealWidth = (int) (chainOut.x + 330.0f);
    }

    void WireView::paint (juce::Graphics& g)
    {
        g.fillAll (col::bg);
        auto area = getLocalBounds().toFloat().reduced (4.0f);
        drawRackUnit (g, area, true, false);

        g.setFont (uiFont (11.0f, true));
        g.setColour (col::dim);
        const float capY = 16.0f;
        g.drawText (BAL_TR ("ENTRÉES PHYSIQUES"), 40, (int) capY, 170, 14, juce::Justification::centred);
        g.drawText ("RACK", 220, (int) capY, 80, 14, juce::Justification::centred);
        g.drawText (BAL_TR ("CHAÎNE (série · branches parallèles)"), (int) chainIn.x, (int) capY, (int) (chainOut.x - chainIn.x), 14, juce::Justification::centred);
        g.drawText ("RACK", (int) chainOut.x + 10, (int) capY, 80, 14, juce::Justification::centred);
        g.drawText (BAL_TR ("SORTIES PHYSIQUES"), (int) chainOut.x + 120, (int) capY, 170, 14, juce::Justification::centred);

        // fils de patch
        for (auto& n : nodes)
        {
            if (n.kind == Kind::rackIn)
            {
                const int src = rack->inputMap[(size_t) n.index].load();
                for (auto& m : nodes) if (m.kind == Kind::physIn && m.index == src) drawWire (g, m.pos, n.pos, col::neonCyan);
                drawWire (g, n.pos, chainIn, col::neonBlue.withAlpha (0.8f), 1.6f);
            }
            if (n.kind == Kind::rackOut)
            {
                const auto mask = rack->getOutputMask (n.index);
                for (auto& m : nodes) if (m.kind == Kind::physOut && m.index < 64 && ((mask >> m.index) & 1u)) drawWire (g, n.pos, m.pos, col::neonViolet);
                drawWire (g, chainOut, n.pos, col::neonBlue.withAlpha (0.8f), 1.6f);
            }
        }
        for (auto& w : chainWires) drawWire (g, w.a, w.b, w.c, 2.6f);

        // plugins
        for (auto& b : boxes)
        {
            const bool byp = b.slot->bypass.load(), mute = b.slot->mute.load();
            g.setColour (col::rackFace);
            g.fillRoundedRectangle (b.area, 7.0f);
            g.setColour (mute ? col::red : byp ? col::yellow.withAlpha (0.7f) : laneColour (b.lane));
            g.drawRoundedRectangle (b.area, 7.0f, 1.6f);
            g.setColour (byp ? col::dim : col::text);
            g.setFont (uiFont (13.0f, true));
            g.drawFittedText (b.slot->getName(), b.area.reduced (8, 4).toNearestInt().withTrimmedBottom (14), juce::Justification::centredLeft, 1, 0.8f);
            g.setFont (uiFont (10.5f));
            g.setColour (col::dim);
            juce::String sub = b.lane > 0 ? BAL_TR ("branche ") + juce::String::charToString ((juce::juce_wchar) ('A' + b.lane - 1)) : juce::String (BAL_TR ("série"));
            if (byp) sub << BAL_TR (" · BYPASS");
            if (mute) sub << BAL_TR (" · MUTE");
            g.drawText (sub, b.area.reduced (8, 4).withTrimmedTop (b.area.getHeight() - 20), juce::Justification::centredLeft);
        }

        // nœuds
        for (auto& n : nodes)
        {
            const bool phys = n.kind == Kind::physIn || n.kind == Kind::physOut;
            const auto c = n.kind == Kind::physIn || n.kind == Kind::rackIn ? col::neonCyan : col::neonViolet;
            g.setColour (col::bg);
            g.fillEllipse (juce::Rectangle<float> (14.0f, 14.0f).withCentre (n.pos));
            g.setColour (c);
            g.drawEllipse (juce::Rectangle<float> (14.0f, 14.0f).withCentre (n.pos), 2.0f);
            g.setColour (col::text);
            g.setFont (uiFont (11.5f, ! phys));
            if (n.kind == Kind::physIn)
                g.drawFittedText (n.label, (int) n.pos.x - 112, (int) n.pos.y - 8, 100, 16, juce::Justification::centredRight, 1, 0.7f);
            else if (n.kind == Kind::physOut)
                g.drawFittedText (n.label, (int) n.pos.x + 12, (int) n.pos.y - 8, 120, 16, juce::Justification::centredLeft, 1, 0.7f);
            else
                g.drawText (n.label, (int) n.pos.x - 30, (int) n.pos.y - 24, 60, 14, juce::Justification::centred);
        }

        if (dragFrom != nullptr) drawWire (g, dragFrom->pos, dragPos, col::accent, 2.0f);

        g.setColour (col::faint);
        g.setFont (uiFont (11.0f));
        g.drawText (BAL_TR ("Glissez pour brancher (une sortie de rack peut aller vers plusieurs sorties ; re-glisser = débrancher)  ·  clic droit sur un nœud : débrancher  ·  plugin : clic = éditeur, clic droit = série / branche"),
                    getLocalBounds().removeFromBottom (22).reduced (16, 0), juce::Justification::centredLeft);
    }

    const WireView::Node* WireView::nodeAt (juce::Point<float> p) const
    {
        for (auto& n : nodes) if (n.pos.getDistanceFrom (p) < 12.0f) return &n;
        return nullptr;
    }

    void WireView::mouseDown (const juce::MouseEvent& e)
    {
        const auto p = e.position;
        if (auto* n = nodeAt (p))
        {
            if (e.mods.isPopupMenu())
            {
                if (n->kind == Kind::rackIn)  rack->inputMap[(size_t) n->index].store (-1);
                if (n->kind == Kind::rackOut) rack->setOutputMask (n->index, 0);
                if (n->kind == Kind::physOut)   // débranche cette sortie de tous les canaux
                    for (int c = 0; c < rack->getNumChannels(); ++c)
                        rack->setOutputMask (c, rack->getOutputMask (c) & ~((juce::uint64) 1 << juce::jlimit (0, 63, n->index)));
                session.markDirty(); session.sendChangeMessage(); repaint();
                return;
            }
            dragFrom = n; dragPos = p;
            return;
        }
        for (auto& b : boxes)
            if (b.area.contains (p))
            {
                if (e.mods.isPopupMenu())
                {
                    juce::PopupMenu m;
                    m.addSectionHeader (b.slot->getName());
                    m.addItem (1, BAL_TR ("En série"), true, b.slot->lane.load() == 0);
                    for (int L = 1; L <= 4; ++L)
                        m.addItem (1 + L, BAL_TR ("Branche parallèle ") + juce::String::charToString ((juce::juce_wchar) ('A' + L - 1)), true, b.slot->lane.load() == L);
                    m.addSeparator();
                    m.addItem (10, "Bypass", true, b.slot->bypass.load());
                    auto slot = b.slot;
                    juce::Component::SafePointer<WireView> safe (this);
                    m.showMenuAsync ({}, [slot, safe] (int r)
                    {
                        if (r >= 1 && r <= 5) slot->lane.store (r - 1);
                        if (r == 10) slot->bypass.store (! slot->bypass.load());
                        if (safe != nullptr) { safe->session.markDirty(); safe->layout(); safe->repaint(); }
                    });
                }
                else b.slot->showEditor (true);
                return;
            }
    }

    void WireView::mouseDrag (const juce::MouseEvent& e)
    {
        if (dragFrom != nullptr) { dragPos = e.position; repaint(); }
    }

    void WireView::mouseUp (const juce::MouseEvent& e)
    {
        if (dragFrom == nullptr) return;
        if (auto* to = nodeAt (e.position))
        {
            auto connect = [&] (const Node* a, const Node* b)
            {
                if (a->kind == Kind::physIn && b->kind == Kind::rackIn)   rack->inputMap[(size_t) b->index].store (a->index);
                if (a->kind == Kind::rackOut && b->kind == Kind::physOut && b->index < 64)   // ajoute une sortie (plusieurs possibles)
                    rack->setOutputMask (a->index, rack->getOutputMask (a->index) ^ ((juce::uint64) 1 << b->index));
            };
            connect (dragFrom, to);
            connect (to, dragFrom);
            session.markDirty();
            session.sendChangeMessage();
        }
        dragFrom = nullptr;
        repaint();
    }
}
