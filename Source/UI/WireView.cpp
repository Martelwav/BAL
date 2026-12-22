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
        for (auto& s : rack->getSlots()) sig << s->getId() << "@" << (juce::pointer_sized_int) s.get() << ":" << s->lane.load() << ":" << (int) s->bypass.load() << ":" << s->sourcesToString() << ";";
        for (auto& a : rack->outSources) sig << "o" << a.load();
        if (auto* e = session.findEngineExact (rack->getInputEngineId())) sig << session.getPlannedChannelNames (*e, false).size();
        if (auto* e = session.findEngine (rack->engineId)) sig << "/" << session.getPlannedChannelNames (*e, true).size();
        return sig;
    }

    void WireView::timerCallback()
    {
        const auto sig = signature();
        if (sig != lastSig && ! dragFrom && portFrom.elem < -2 && boxDrag == nullptr) { layout(); repaint(); }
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
        slotOrder = slots;
        elems.clear();
        float x = 320.0f;
        const float cy = top + h * 0.5f, bw = 132.0f, bh = 46.0f, gap = 30.0f;
        chainIn = { 300.0f, cy };
        for (size_t i = 0; i < slots.size();)
        {
            if (slots[i]->lane.load() <= 0)
            {
                Box b { slots[i], { x, cy - bh * 0.5f, bw, bh }, 0, (int) elems.size() };
                Elem el { i, i + 1, false, b.area.getCentre().withX (b.area.getX()), b.area.getCentre().withX (b.area.getRight()), b.area.getY(), slots[i]->getId() };
                elems.push_back (el);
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
            Elem el { i, j, true, { split, cy }, { split + groupW, cy }, cy, slots[i]->getId() };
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
                    Box b { slots[k], { lx, ly - bh * 0.5f, bw, bh }, L, (int) elems.size() };
                    chainWires.push_back ({ lp, b.area.getCentre().withX (b.area.getX()), laneColour (L) });
                    lp = b.area.getCentre().withX (b.area.getRight());
                    el.top = juce::jmin (el.top, b.area.getY());
                    boxes.push_back (b);
                    lx += bw + gap;
                }
                chainWires.push_back ({ lp, { split + groupW, cy }, laneColour (L) });
                ++li;
            }
            elems.push_back (el);
            x = split + groupW + gap;
            i = j;
        }
        chainOut = { x + 10.0f, cy };

        column (Kind::rackOut, chainOut.x + 50.0f, R, rackNames, {});
        column (Kind::physOut, chainOut.x + 190.0f, nOut, outNames, "Out ");
        idealWidth = (int) (chainOut.x + 330.0f);
        if (portFrom.elem >= (int) elems.size()) portFrom = {};   // rack modifié pendant un glisser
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

        // entrées des éléments : câblage par défaut (élément précédent) ou patch libre
        const int ne = (int) elems.size();
        int arcIndex = 0;
        for (int e = 0; e <= ne; ++e)
        {
            const auto& src = e < ne ? slotOrder[elems[(size_t) e].first]->sources : rack->outSources;
            const auto to = e < ne ? elems[(size_t) e].in : chainOut;
            bool custom = false, drawn = false;
            for (auto& a : src)
            {
                const int id = a.load();
                if (id == 0) continue;
                custom = true;
                const int se = elemOfSourceId (id);
                if (se < -1 || se >= e) continue;   // source invalide ou en aval : ignorée par le moteur
                drawn = true;
                const auto from = se == -1 ? chainIn : elems[(size_t) se].out;
                if (se == e - 1) { drawWire (g, from, to, col::accent, 2.6f); continue; }
                float minTop = to.y - 23.0f;
                for (int k = se + 1; k < e; ++k) minTop = juce::jmin (minTop, elems[(size_t) k].top);
                const float y = minTop - 24.0f - 12.0f * (float) (arcIndex++ % 6);
                juce::Path p;
                p.startNewSubPath (from);
                p.cubicTo (from.x + 28.0f, from.y, from.x + 10.0f, y, from.x + 40.0f, y);
                p.lineTo (to.x - 40.0f, y);
                p.cubicTo (to.x - 10.0f, y, to.x - 28.0f, to.y, to.x, to.y);
                g.setColour (col::accent.withAlpha (0.18f));
                g.strokePath (p, juce::PathStrokeType (7.0f));
                g.setColour (col::accent);
                g.strokePath (p, juce::PathStrokeType (2.2f));
            }
            if (! custom || ! drawn)
                drawWire (g, e == 0 ? chainIn : elems[(size_t) e - 1].out, to, custom ? col::red.withAlpha (0.5f) : col::neonBlue, 2.6f);
        }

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

        // ports de patch de la chaîne
        auto port = [&] (juce::Point<float> p, bool input, bool custom)
        {
            const auto r = juce::Rectangle<float> (11.0f, 11.0f).withCentre (p);
            g.setColour (col::bg);
            g.fillEllipse (r);
            g.setColour (input ? (custom ? col::accent : col::neonCyan) : col::neonViolet);
            g.drawEllipse (r, 2.0f);
        };
        port (chainIn, false, false);
        port (chainOut, true, [&] { for (auto& a : rack->outSources) if (a.load() != 0) return true; return false; }());
        for (auto& el : elems)
        {
            port (el.in, true, slotOrder[el.first]->hasCustomSources());
            port (el.out, false, false);
        }

        if (dragFrom) drawWire (g, dragFrom->pos, dragPos, col::accent, 2.0f);
        if (portFrom.elem > -3) drawWire (g, portPos (portFrom), dragPos, col::accent, 2.0f);
        if (boxDrag != nullptr && boxMoved)
        {
            const auto r = boxDragArea.withCentre (dragPos);
            g.setColour (col::rackFace.withAlpha (0.85f));
            g.fillRoundedRectangle (r, 7.0f);
            g.setColour (col::accent);
            g.drawRoundedRectangle (r, 7.0f, 2.0f);
            g.setColour (col::text);
            g.setFont (uiFont (13.0f, true));
            g.drawFittedText (boxDrag->getName(), r.reduced (8, 4).toNearestInt(), juce::Justification::centredLeft, 1, 0.8f);
            for (auto& b : boxes)
                if (b.slot != boxDrag && b.area.contains (dragPos))
                {
                    g.setColour (col::accent.withAlpha (0.25f));
                    g.fillRoundedRectangle (b.area.expanded (4.0f), 9.0f);
                    g.setColour (col::accent);
                    g.setFont (uiFont (11.0f, true));
                    g.drawText (BAL_TR ("empiler en parallèle"), b.area.translated (0, b.area.getHeight() + 2).withHeight (14).toNearestInt(), juce::Justification::centred);
                }
        }

        g.setColour (col::faint);
        g.setFont (uiFont (11.0f));
        g.drawText (BAL_TR ("Glissez un nœud ou un port ● vers un autre pour brancher (re-glisser = débrancher, clic droit = défaut)  ·  plugin : clic = éditeur, glisser sur un autre = parallèle, glisser dans le vide = série"),
                    getLocalBounds().removeFromBottom (22).reduced (16, 0), juce::Justification::centredLeft);
    }


    const WireView::Node* WireView::nodeAt (juce::Point<float> p) const
    {
        for (auto& n : nodes) if (n.pos.getDistanceFrom (p) < 12.0f) return &n;
        return nullptr;
    }

    WireView::Port WireView::portAt (juce::Point<float> p) const
    {
        if (chainIn.getDistanceFrom (p) < 10.0f)  return { -1, false };
        if (chainOut.getDistanceFrom (p) < 10.0f) return { -2, true };
        for (size_t e = 0; e < elems.size(); ++e)
        {
            if (elems[e].in.getDistanceFrom (p) < 9.0f)  return { (int) e, true };
            if (elems[e].out.getDistanceFrom (p) < 9.0f) return { (int) e, false };
        }
        return {};
    }

    juce::Point<float> WireView::portPos (Port pt) const
    {
        if (pt.elem == -1) return chainIn;
        if (pt.elem == -2) return chainOut;
        if (juce::isPositiveAndBelow (pt.elem, (int) elems.size()))
            return pt.isInput ? elems[(size_t) pt.elem].in : elems[(size_t) pt.elem].out;
        return {};
    }

    int WireView::elemOfSourceId (int id) const
    {
        if (id == -1) return -1;
        for (size_t e = 0; e < elems.size(); ++e)
            for (size_t k = elems[e].first; k < elems[e].last; ++k)
                if (slotOrder[k]->getId() == id) return (int) e;
        return -3;
    }

    void WireView::normalizeGroups()
    {
        // un groupe réduit à une seule branche redevient une suite de plugins en série
        auto sl = rack->getSlots();
        for (size_t i = 0; i < sl.size();)
        {
            if (sl[i]->lane.load() <= 0) { ++i; continue; }
            size_t j = i; bool used[5] {}; int n = 0;
            while (j < sl.size() && sl[j]->lane.load() > 0) { auto& u = used[juce::jlimit (1, 4, sl[j]->lane.load())]; if (! u) { u = true; ++n; } ++j; }
            if (n == 1)
                for (size_t k = i; k < j; ++k)
                {
                    sl[k]->lane.store (0);
                    if (k > i) for (auto& x : sl[k]->sources) x.store (0);
                }
            i = j;
        }
    }

    void WireView::changed()
    {
        session.markDirty();
        session.sendChangeMessage();
        layout();
        repaint();
    }

    void WireView::togglePatch (Port a, Port b)
    {
        // a = sortie (source), b = entrée (destination)
        if (a.isInput) std::swap (a, b);
        if (a.isInput || ! b.isInput) return;
        const int dst = b.elem == -2 ? (int) elems.size() : b.elem;
        if (a.elem != -1 && a.elem >= dst) return;   // pas de retour en arrière (pas de boucle)
        const int id = sourceIdOf (a.elem);

        auto toggleIn = [&] (std::array<std::atomic<int>, PluginSlot::maxSources>& src)
        {
            for (auto& x : src) if (x.load() == id) { x.store (0); return; }
            for (auto& x : src) if (x.load() == 0) { x.store (id); return; }
            src[PluginSlot::maxSources - 1].store (id);   // plein : remplace la dernière
        };
        rack->ensureRoutingBuffers();
        if (b.elem == -2) toggleIn (rack->outSources);
        else
        {
            const auto& el = elems[(size_t) b.elem];
            toggleIn (slotOrder[el.first]->sources);
            const auto str = slotOrder[el.first]->sourcesToString();
            for (size_t k = el.first + 1; k < el.last; ++k) slotOrder[k]->sourcesFromString (str);
        }
        changed();
    }

    void WireView::resetInput (int e)
    {
        if (e == -2) { for (auto& x : rack->outSources) x.store (0); }
        else if (juce::isPositiveAndBelow (e, (int) elems.size()))
            for (size_t k = elems[(size_t) e].first; k < elems[(size_t) e].last; ++k)
                for (auto& x : slotOrder[k]->sources) x.store (0);
        changed();
    }

    void WireView::stackOnto (std::shared_ptr<PluginSlot> d, std::shared_ptr<PluginSlot> t)
    {
        auto indexOf = [this] (const std::shared_ptr<PluginSlot>& s)
        {
            auto sl = rack->getSlots();
            for (size_t i = 0; i < sl.size(); ++i) if (sl[i] == s) return (int) i;
            return -1;
        };
        int di = indexOf (d), ti = indexOf (t);
        if (di < 0 || ti < 0 || di == ti) return;

        // place le plugin glissé juste après la cible
        rack->moveSlot (di, di < ti ? ti : ti + 1);
        ti = indexOf (t); di = indexOf (d);
        auto sl = rack->getSlots();

        // groupe qui contiendra cible + plugin glissé : voisins déjà en branche de part et d'autre
        int a = ti, b = di;
        while (a > 0 && sl[(size_t) a - 1]->lane.load() > 0) --a;
        while (b + 1 < (int) sl.size() && sl[(size_t) b + 1]->lane.load() > 0) ++b;
        bool used[5] {};
        for (int k = a; k <= b; ++k)
            if (k != di && (k != ti || t->lane.load() > 0)) used[juce::jlimit (0, 4, sl[(size_t) k]->lane.load())] = true;

        auto freeLane = [&]
        {
            for (int L = 1; L <= 4; ++L) if (! used[L]) { used[L] = true; return L; }
            return 0;
        };
        if (t->lane.load() <= 0)
        {
            const int lt = freeLane();
            if (lt == 0) { changed(); return; }
            t->lane.store (lt);
        }
        int ld = freeLane();
        if (ld == 0) ld = t->lane.load();   // plus de branche libre : à la suite de la cible dans sa branche
        d->lane.store (ld);
        // entrée du groupe : garde le patch éventuel de la cible
        d->sourcesFromString (t->sourcesToString());
        normalizeGroups();
        changed();
    }

    void WireView::moveToSerial (std::shared_ptr<PluginSlot> d, float x)
    {
        auto sl = rack->getSlots();
        int di = -1;
        for (size_t i = 0; i < sl.size(); ++i) if (sl[i] == d) di = (int) i;
        if (di < 0) return;
        int ins = 0;
        for (auto& el : elems)
            if (x > (el.in.x + el.out.x) * 0.5f) ins = (int) el.last;
        if (di < ins) --ins;
        d->lane.store (0);
        for (auto& s : d->sources) s.store (0);
        rack->moveSlot (di, ins);
        normalizeGroups();
        changed();
    }

    void WireView::mouseDown (const juce::MouseEvent& e)
    {
        const auto p = e.position;
        downPos = dragPos = p;
        boxMoved = false;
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
            dragFrom = *n;
            return;
        }
        if (const auto pt = portAt (p); pt.elem > -3)
        {
            if (e.mods.isPopupMenu()) { if (pt.isInput) resetInput (pt.elem); return; }
            portFrom = pt;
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
                    m.addItem (11, BAL_TR ("Entrée par défaut (retirer les patchs)"), b.slot->hasCustomSources());
                    auto slot = b.slot;
                    juce::Component::SafePointer<WireView> safe (this);
                    m.showMenuAsync ({}, [slot, safe] (int r)
                    {
                        if (r >= 1 && r <= 5) slot->lane.store (r - 1);
                        if (r == 10) slot->bypass.store (! slot->bypass.load());
                        if (r == 11) for (auto& x : slot->sources) x.store (0);
                        if (safe != nullptr && r > 0) safe->changed();
                    });
                }
                else
                {
                    boxDrag = b.slot;
                    boxDragArea = b.area;
                }
                return;
            }
    }

    void WireView::mouseDrag (const juce::MouseEvent& e)
    {
        dragPos = e.position;
        if (boxDrag != nullptr && dragPos.getDistanceFrom (downPos) > 6.0f) boxMoved = true;
        if (dragFrom || portFrom.elem > -3 || boxMoved) repaint();
    }

    void WireView::mouseUp (const juce::MouseEvent& e)
    {
        if (boxDrag != nullptr)
        {
            auto d = std::move (boxDrag);
            boxDrag = nullptr;
            if (! boxMoved) { d->showEditor (true); repaint(); return; }
            boxMoved = false;
            for (auto& b : boxes)
                if (b.slot != d && b.area.contains (e.position)) { stackOnto (d, b.slot); return; }
            for (auto& b : boxes)
                if (b.slot == d && b.area.contains (e.position)) { repaint(); return; }   // lâché sur place
            moveToSerial (d, e.position.x);
            return;
        }
        if (portFrom.elem > -3)
        {
            const auto from = portFrom;
            portFrom = {};
            if (const auto to = portAt (e.position); to.elem > -3 && to.isInput != from.isInput) togglePatch (from, to);
            else repaint();
            return;
        }
        if (! dragFrom) return;
        if (auto* to = nodeAt (e.position))
        {
            auto connect = [&] (const Node* a, const Node* b)
            {
                if (a->kind == Kind::physIn && b->kind == Kind::rackIn)   rack->inputMap[(size_t) b->index].store (a->index);
                if (a->kind == Kind::rackOut && b->kind == Kind::physOut && b->index < 64)   // ajoute une sortie (plusieurs possibles)
                    rack->setOutputMask (a->index, rack->getOutputMask (a->index) ^ ((juce::uint64) 1 << b->index));
            };
            connect (&*dragFrom, to);
            connect (to, &*dragFrom);
            session.markDirty();
            session.sendChangeMessage();
        }
        dragFrom.reset();
        repaint();
    }
}
