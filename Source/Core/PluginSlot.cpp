#include "PluginSlot.h"
#include "PluginManager.h"

namespace bal
{
    static juce::String routingToString (const std::vector<PluginSlot::Routing>& rt)
    {
        juce::StringArray parts;
        for (auto& r : rt)
        {
            juce::StringArray ins, outs;
            for (auto v : r.inMap) ins.add (juce::String (v));
            for (auto v : r.outMask) outs.add (juce::String ((juce::int64) v));
            parts.add (ins.joinIntoString (",") + "/" + outs.joinIntoString (","));
        }
        return parts.joinIntoString (";");
    }

    static std::vector<PluginSlot::Routing> routingFromString (const juce::String& s)
    {
        std::vector<PluginSlot::Routing> out;
        for (auto& part : juce::StringArray::fromTokens (s, ";", ""))
        {
            PluginSlot::Routing r;
            auto ins = juce::StringArray::fromTokens (part.upToFirstOccurrenceOf ("/", false, false), ",", "");
            auto outs = juce::StringArray::fromTokens (part.fromFirstOccurrenceOf ("/", false, false), ",", "");
            for (int i = 0; i < juce::jmin (ins.size(), maxPluginChannels); ++i) r.inMap[(size_t) i] = ins[i].getIntValue();
            for (int i = 0; i < juce::jmin (outs.size(), maxPluginChannels); ++i) r.outMask[(size_t) i] = (juce::uint32) outs[i].getLargeIntValue();
            out.push_back (r);
        }
        return out;
    }

    PluginSlot::PluginSlot (int i) : id (i > 0 ? i : nextObjectId())
    {
        if (i > 0) bumpObjectIdAbove (i);
    }

    PluginSlot::~PluginSlot()
    {
        listeners.call ([this] (Listener& l) { l.pluginAboutToUnload (*this); });
        // dernier propriétaire sur un autre thread (automation, télécommande) : un plugin et son éditeur
        // ne se détruisent que sur le thread message
        auto* mm = juce::MessageManager::getInstanceWithoutCreating();
        if (! runners.empty() && mm != nullptr && ! mm->isThisTheMessageThread())
        {
            auto keep = std::make_shared<std::vector<std::unique_ptr<PluginRunner>>> (std::move (runners));
            juce::MessageManager::callAsync ([keep] { keep->clear(); });
        }
        runners.clear();
    }

    void PluginSlot::resetRunners()
    {
        for (auto& r : runners) { r->prepare (sampleRate, maxBlock); r->flushTails(); }
        invalidOutput.store (false);
    }

    juce::String PluginSlot::getName() const
    {
        if (userLabel.isNotEmpty()) return userLabel;
        if (runners.empty()) return description.name.isEmpty() ? juce::String (BAL_TR ("(vide)")) : description.name + BAL_TR (" (manquant)");
        return runners.front()->getName();
    }

    bool PluginSlot::load (PluginManager& pm, const juce::PluginDescription& desc, bool sb,
                           int rackChannels, double sr, int block, juce::String& error)
    {
        // les nouvelles instances sont créées avant de toucher aux anciennes : si le chargement échoue,
        // le plugin en place continue de fonctionner
        std::vector<std::unique_ptr<PluginRunner>> fresh;

        int requested = rackChannels;
        if (channelMode == ChannelMode::forceStereo) requested = 2;
        if (channelMode == ChannelMode::dualMono && rackChannels == 2) requested = 1;

        auto first = pm.createRunner (desc, sb, requested, sr, block, error);
        if (first == nullptr) return false;

        bool dual = channelMode == ChannelMode::dualMono && rackChannels == 2;
        if (channelMode == ChannelMode::automatic && rackChannels == 2
            && first->getNumInputs() <= 1 && first->getNumOutputs() <= 1)
            dual = true; // plugin mono dans un rack stéréo : deux instances liées

        const auto placement = runners.empty() ? juce::String() : runners.front()->getWindowPlacement();
        fresh.push_back (std::move (first));
        if (dual)
        {
            auto second = pm.createRunner (desc, sb, 1, sr, block, error);
            if (second != nullptr)
            {
                second->setState (fresh.front()->getState());
                fresh.push_back (std::move (second));
            }
        }
        if (placement.isNotEmpty()) fresh.front()->setWindowPlacement (placement);

        description = desc;
        sandboxed = sb;
        missing = {};
        dualMonoCache.clear();
        listeners.call ([this] (Listener& l) { l.pluginAboutToUnload (*this); });
        {
            const juce::ScopedLock sl (runnersLock);
            std::swap (runners, fresh);
        }
        fresh.clear();      // anciennes instances
        invalidOutput.store (false);

        if (routingMode == RoutingMode::automatic || routing.size() != runners.size())
            computeAutoRouting (rackChannels);
        prepare (sr, block, rackChannels);
        return true;
    }

    bool PluginSlot::reload (PluginManager& pm, int rackChannels, double sr, int block, juce::String& error)
    {
        std::vector<juce::MemoryBlock> states;
        for (auto& r : runners) states.push_back (r->getState());
        const bool wasShowing = isEditorShowing();
        if (! load (pm, description, sandboxed, rackChannels, sr, block, error))
        {
            if (! runners.empty() && routingMode == RoutingMode::automatic) computeAutoRouting (rackChannels);   // l'ancien reste, à la nouvelle largeur
            return false;
        }
        for (size_t i = 0; i < runners.size(); ++i)
            if (! states.empty()) runners[i]->setState (states[juce::jmin (i, states.size() - 1)]);
        if (wasShowing) showEditor (true);
        return true;
    }

    void PluginSlot::prepare (double sr, int block, int rackChannels)
    {
        juce::ignoreUnused (rackChannels);
        sampleRate = sr;
        maxBlock = juce::jmin (block, maxBlockSize);
        scratch.setSize (maxPluginChannels, maxBlock);
        dry.setSize (maxRackChannels, maxBlock);
        acc.setSize (maxRackChannels, maxBlock);
        dryDelay.setSize (maxRackChannels, 16384);
        dryDelay.clear();
        dryDelayPos = 0;
        inGain.reset (sr, 0.02);   inGain.setCurrentAndTargetValue (dbToGain (inGainDb.load()));
        outGain.reset (sr, 0.02);  outGain.setCurrentAndTargetValue (mute.load() ? 0.0f : dbToGain (outGainDb.load()));
        mixSmooth.reset (sr, 0.03); mixSmooth.setCurrentAndTargetValue (mix.load());
    }

    void PluginSlot::computeAutoRouting (int R)
    {
        const juce::SpinLock::ScopedLockType sl (routingLock);
        routing.assign (runners.size(), Routing());
        if (runners.empty()) return;

        if (runners.size() == 2)
        {
            routing[0].inMap[0] = 0; routing[0].outMask[0] = 1u;
            routing[1].inMap[0] = 1; routing[1].outMask[0] = 2u;
            return;
        }

        const int in = runners[0]->getNumInputs(), out = runners[0]->getNumOutputs();
        const juce::uint32 allBits = (1u << R) - 1u;
        auto& rt = routing[0];
        const int mainIn = juce::jmax (R, 2);

        for (int i = 0; i < juce::jmin (in, maxPluginChannels); ++i)
        {
            if (in == 1 && R > 1)       rt.inMap[0] = sumOfAll;
            else if (i < R)             rt.inMap[(size_t) i] = i;
            else if (R == 1 && i < 2)   rt.inMap[(size_t) i] = 0;
            else if (i >= mainIn)       rt.inMap[(size_t) i] = none;   // sidechain non alimenté
            else                        rt.inMap[(size_t) i] = none;
        }
        for (int j = 0; j < juce::jmin (out, maxPluginChannels); ++j)
        {
            if (out == 1)               rt.outMask[0] = allBits;
            else if (j < R)             rt.outMask[(size_t) j] = 1u << j;
            else if (R == 1 && j < 2)   rt.outMask[(size_t) j] = 1u;   // stéréo -> mono : moyenne L/R
            else                        rt.outMask[(size_t) j] = 0;
        }
    }

    void PluginSlot::setCustomRouting (const std::vector<Routing>& r)
    {
        const juce::SpinLock::ScopedLockType sl (routingLock);
        if (r.size() == runners.size())
        {
            routing = r;
            routingMode = RoutingMode::custom;
        }
    }

    void PluginSlot::applyRouting (const juce::ValueTree& v, int rackChannels)
    {
        if (runners.empty()) return;
        if ((RoutingMode) (int) v.getProperty ("routingMode", 0) == RoutingMode::custom)
            if (auto rt = routingFromString (v["routing"].toString()); rt.size() == runners.size()) { setCustomRouting (rt); return; }
        if (routingMode == RoutingMode::automatic) return;
        routingMode = RoutingMode::automatic;
        computeAutoRouting (rackChannels);
    }

    void PluginSlot::process (juce::AudioBuffer<float>& rack, int R, int n, bool soloActive, bool compensateDry)
    {
        // Gain d'entrée
        inGain.setTargetValue (dbToGain (inGainDb.load (std::memory_order_relaxed)));
        if (inGain.isSmoothing() || std::abs (inGain.getTargetValue() - 1.0f) > 1.0e-6f)
        {
            for (int i = 0; i < n; ++i)
            {
                const float g = inGain.getNextValue();
                for (int c = 0; c < R; ++c) rack.getWritePointer (c)[i] *= g;
            }
        }
        for (int c = 0; c < juce::jmin (R, 2); ++c) inMeter.push (rack.getReadPointer (c), n);

        const bool active = ! runners.empty() && ! invalidOutput.load (std::memory_order_relaxed) && ! bypass.load (std::memory_order_relaxed)
                            && ! (soloActive && ! solo.load (std::memory_order_relaxed));

        if (active && n <= maxBlock)
        {
            const juce::SpinLock::ScopedTryLockType tl (routingLock);
            if (tl.isLocked() && routing.size() == runners.size())
            {
                for (int c = 0; c < R; ++c)
                {
                    dry.copyFrom (c, 0, rack, c, 0, n);
                    acc.clear (c, 0, n);
                    accCount[(size_t) c] = 0;
                }

                bool ok = true;
                for (size_t k = 0; k < runners.size() && ok; ++k)
                {
                    auto& r = *runners[k];
                    const auto& rt = routing[k];
                    const int in = juce::jmin (r.getNumInputs(), maxPluginChannels);
                    const int out = juce::jmin (r.getNumOutputs(), maxPluginChannels);
                    const int nPC = juce::jmax (1, juce::jmax (in, out));

                    for (int i = 0; i < nPC; ++i)
                    {
                        const int src = i < in ? rt.inMap[(size_t) i] : none;
                        if (src == sumOfAll)
                        {
                            scratch.copyFrom (i, 0, dry, 0, 0, n);
                            for (int c = 1; c < R; ++c) scratch.addFrom (i, 0, dry, c, 0, n);
                            scratch.applyGain (i, 0, n, 1.0f / (float) R);
                        }
                        else if (src >= 0 && src < R) scratch.copyFrom (i, 0, dry, src, 0, n);
                        else scratch.clear (i, 0, n);
                    }

                    midi.clear();
                    if (! r.process (scratch.getArrayOfWritePointers(), nPC, n, midi)) { ok = false; break; }
                    // un seul NaN empoisonnerait tous les filtres en aval jusqu'à la carte son : plugin court-circuité
                    for (int j = 0; j < out && ok; ++j) ok = allFinite (scratch.getReadPointer (j), n);
                    if (! ok) { invalidOutput.store (true); break; }

                    for (int j = 0; j < out; ++j)
                    {
                        const auto mask = rt.outMask[(size_t) j];
                        if (mask == 0) continue;
                        for (int c = 0; c < R; ++c)
                            if (mask & (1u << c)) { acc.addFrom (c, 0, scratch, j, 0, n); ++accCount[(size_t) c]; }
                    }
                }

                if (ok)
                {
                    mixSmooth.setTargetValue (mix.load (std::memory_order_relaxed));
                    // compensation : le signal sec est retardé de la latence du plugin (dry/wet en phase)
                    const int lat = compensateDry ? juce::jlimit (0, 16384 - 1 - n, getLatencySamples()) : 0;
                    if (compensateDry)
                    {
                        const int size = dryDelay.getNumSamples();
                        for (int c = 0; c < R; ++c)
                        {
                            auto* dl = dryDelay.getWritePointer (c);
                            auto* x = dry.getWritePointer (c);
                            int w = dryDelayPos;
                            for (int i = 0; i < n; ++i)
                            {
                                dl[w] = x[i];
                                int rp = w - lat; if (rp < 0) rp += size;
                                x[i] = dl[rp];
                                if (++w == size) w = 0;
                            }
                        }
                        dryDelayPos = (dryDelayPos + n) % size;
                    }
                    const bool smoothing = mixSmooth.isSmoothing();
                    const float m = mixSmooth.getTargetValue();
                    for (int c = 0; c < R; ++c)
                    {
                        if (accCount[(size_t) c] == 0) continue;   // canal non routé : reste sec
                        const float norm = 1.0f / (float) accCount[(size_t) c];
                        auto* d = rack.getWritePointer (c);
                        const auto* w = acc.getReadPointer (c);
                        const auto* s = dry.getReadPointer (c);
                        if (! smoothing && m >= 0.9999f)
                            for (int i = 0; i < n; ++i) d[i] = w[i] * norm;
                        else
                        {
                            auto ms = mixSmooth; // même trajectoire pour chaque canal
                            for (int i = 0; i < n; ++i)
                            {
                                const float mm = smoothing ? ms.getNextValue() : m;
                                d[i] = s[i] * (1.0f - mm) + w[i] * norm * mm;
                            }
                        }
                    }
                    if (smoothing) mixSmooth.skip (n);
                }
                else
                {
                    strapped.store (true, std::memory_order_relaxed); // plugin en défaut : le signal sec passe
                }
            }
        }

        // Gain de sortie / mute (fondu de 20 ms)
        outGain.setTargetValue (mute.load (std::memory_order_relaxed) ? 0.0f : dbToGain (outGainDb.load (std::memory_order_relaxed)));
        if (outGain.isSmoothing() || std::abs (outGain.getTargetValue() - 1.0f) > 1.0e-6f)
        {
            for (int i = 0; i < n; ++i)
            {
                const float g = outGain.getNextValue();
                for (int c = 0; c < R; ++c) rack.getWritePointer (c)[i] *= g;
            }
        }
        for (int c = 0; c < juce::jmin (R, 2); ++c) outMeter.push (rack.getReadPointer (c), n);
    }

    //==========================================================================
    int PluginSlot::getLatencySamples() const       { return runners.empty() ? 0 : runners.front()->getLatencySamples(); }
    int PluginSlot::getNumPluginInputs() const      { return runners.empty() ? 0 : runners.front()->getNumInputs(); }
    int PluginSlot::getNumPluginOutputs() const     { return runners.empty() ? 0 : runners.front()->getNumOutputs(); }

    RunnerStatus PluginSlot::getStatus() const
    {
        for (auto& r : runners)
            if (r->getStatus() != RunnerStatus::ok) return r->getStatus();
        return runners.empty() ? RunnerStatus::failed : RunnerStatus::ok;
    }

    juce::String PluginSlot::getStatusText() const
    {
        if (runners.empty()) return description.name.isNotEmpty() ? BAL_TR ("Plugin introuvable") : juce::String();
        return runners.front()->getStatusText();
    }

    int PluginSlot::getNumParameters() const        { return runners.empty() ? 0 : runners.front()->getNumParameters(); }
    juce::String PluginSlot::getParameterName (int i) const  { return runners.empty() ? juce::String() : runners.front()->getParameterName (i); }
    float PluginSlot::getParameterValue (int i) const        { return runners.empty() ? 0.0f : runners.front()->getParameterValue (i); }
    juce::String PluginSlot::getParameterText (int i) const  { return runners.empty() ? juce::String() : runners.front()->getParameterText (i); }

    void PluginSlot::setParameterValue (int i, float v)
    {
        const juce::ScopedLock sl (runnersLock);   // appelé aussi par le thread d'automation
        for (auto& r : runners) r->setParameterValue (i, v);
    }

    void PluginSlot::showEditor (bool show)
    {
        if (! runners.empty()) runners.front()->showEditor (show);
    }

    void PluginSlot::syncDualMono()
    {
        if (runners.size() < 2) return;
        auto& a = *runners[0];
        auto& b = *runners[1];
        const int np = a.getNumParameters();
        if ((int) dualMonoCache.size() != np)
        {
            dualMonoCache.assign ((size_t) np, -1.0f);
        }
        for (int i = 0; i < np; ++i)
        {
            const float v = a.getParameterValue (i);
            if (v != dualMonoCache[(size_t) i])
            {
                if (dualMonoCache[(size_t) i] >= 0.0f && std::abs (b.getParameterValue (i) - v) > 1.0e-6f)
                    b.setParameterValue (i, v);
                dualMonoCache[(size_t) i] = v;
            }
        }
    }

    bool PluginSlot::isEditorShowing() const
    {
        return ! runners.empty() && runners.front()->isEditorShowing();
    }

    //==========================================================================
    juce::ValueTree PluginSlot::toValueTree (bool includeState) const
    {
        juce::ValueTree v ("SLOT");
        v.setProperty ("id", id, nullptr);
        if (auto xml = description.createXml()) v.setProperty ("desc", xml->toString (juce::XmlElement::TextFormat().singleLine()), nullptr);
        v.setProperty ("sandbox", sandboxed, nullptr);
        v.setProperty ("bypass", bypass.load(), nullptr);
        v.setProperty ("mute", mute.load(), nullptr);
        v.setProperty ("solo", solo.load(), nullptr);
        v.setProperty ("lane", lane.load(), nullptr);
        if (hasCustomSources()) v.setProperty ("sources", sourcesToString(), nullptr);
        v.setProperty ("inGain", inGainDb.load(), nullptr);
        v.setProperty ("outGain", outGainDb.load(), nullptr);
        v.setProperty ("mix", mix.load(), nullptr);
        v.setProperty ("channelMode", (int) channelMode, nullptr);
        v.setProperty ("routingMode", (int) routingMode, nullptr);
        v.setProperty ("label", userLabel, nullptr);
        if (! runners.empty() && runners.front() != nullptr && runners.front()->getWindowPlacement().isNotEmpty())
            v.setProperty ("window", runners.front()->getWindowPlacement(), nullptr);
        if (routingMode == RoutingMode::custom) v.setProperty ("routing", routingToString (routing), nullptr);
        if (runners.empty() && missing.isValid())
        {
            // plugin absent de cette machine : tout ce qu'on ne peut pas interpréter est conservé
            for (auto p : { "routing", "window", "routingMode" })
                if (missing.hasProperty (p)) v.setProperty (p, missing[p], nullptr);
            if (includeState)
                for (auto s : missing) if (s.hasType ("STATE")) v.appendChild (s.createCopy(), nullptr);
        }

        if (includeState)
            for (auto& r : runners)
            {
                juce::ValueTree s ("STATE");
                s.setProperty ("data", r->getState().toBase64Encoding(), nullptr);
                v.appendChild (s, nullptr);
            }
        return v;
    }

    juce::String PluginSlot::sourcesToString() const
    {
        juce::StringArray a;
        for (auto& x : sources) if (const int v = x.load(); v != 0) a.add (juce::String (v));
        return a.joinIntoString (",");
    }

    void PluginSlot::sourcesFromString (const juce::String& str)
    {
        const auto a = juce::StringArray::fromTokens (str, ",", "");
        int k = 0;
        for (auto& x : sources) x.store (0);
        for (auto& t : a)
            if (const int v = t.trim().getIntValue(); v != 0 && k < maxSources) sources[(size_t) k++].store (v);
    }

    void PluginSlot::applySettings (const juce::ValueTree& v)
    {
        bypass.store ((bool) v.getProperty ("bypass", false));
        lane.store (juce::jlimit (0, 4, (int) v.getProperty ("lane", 0)));
        sourcesFromString (v.getProperty ("sources", "").toString());
        mute.store ((bool) v.getProperty ("mute", false));
        solo.store ((bool) v.getProperty ("solo", false));
        inGainDb.store ((float) v.getProperty ("inGain", 0.0f));
        outGainDb.store ((float) v.getProperty ("outGain", 0.0f));
        mix.store ((float) v.getProperty ("mix", 1.0f));
        if (v.hasProperty ("label")) userLabel = v["label"].toString();
    }

    void PluginSlot::applyPluginState (const juce::ValueTree& v)
    {
        if (runners.empty() && missing.isValid() && v.getChildWithName ("STATE").isValid())
        {
            while (missing.getChildWithName ("STATE").isValid()) missing.removeChild (missing.getChildWithName ("STATE"), nullptr);
            for (auto s : v) if (s.hasType ("STATE")) missing.appendChild (s.createCopy(), nullptr);
            return;
        }
        int i = 0;
        for (auto s : v)
        {
            if (! s.hasType ("STATE")) continue;
            juce::MemoryBlock mb;
            if (mb.fromBase64Encoding (s["data"].toString()) && i < (int) runners.size())
                runners[(size_t) i]->setState (mb);
            ++i;
        }
        // une seule instance sauvegardée mais deux chargées (dual mono) : on duplique
        if (i == 1 && runners.size() == 2)
            runners[1]->setState (runners[0]->getState());
    }

    std::shared_ptr<PluginSlot> PluginSlot::fromValueTree (const juce::ValueTree& v, PluginManager& pm,
                                                           int rackChannels, double sr, int block, juce::String& error)
    {
        auto slot = std::make_shared<PluginSlot> ((int) v.getProperty ("id", 0));
        slot->channelMode = (ChannelMode) (int) v.getProperty ("channelMode", 0);
        slot->routingMode = (RoutingMode) (int) v.getProperty ("routingMode", 0);
        slot->applySettings (v);
        juce::PluginDescription desc;
        if (auto xml = juce::parseXML (v["desc"].toString())) desc.loadFromXml (*xml);
        slot->description = desc;
        slot->sandboxed = (bool) v.getProperty ("sandbox", false);

        // Le plugin a-t-il été déplacé / re-scanné ? On cherche par identifiant puis par nom.
        juce::PluginDescription found;
        if (! pm.findDescription (desc.createIdentifierString(), found))
            for (auto& d : pm.getAllPlugins())
                if (d.name == desc.name && d.pluginFormatName == desc.pluginFormatName) { found = d; break; }

        if (found.name.isNotEmpty() && slot->load (pm, found, slot->sandboxed, rackChannels, sr, block, error))
        {
            if (slot->routingMode == RoutingMode::custom)
            {
                auto rt = routingFromString (v["routing"].toString());
                if (rt.size() == slot->runners.size()) slot->routing = rt;
                else slot->routingMode = RoutingMode::automatic;
            }
            slot->applyPluginState (v);
            if (v.hasProperty ("window")) slot->runners.front()->setWindowPlacement (v["window"].toString());
        }
        else
        {
            slot->missing = v.createCopy();
            if (error.isEmpty()) error = BAL_TR ("Plugin introuvable : ") + desc.name;
        }

        slot->prepare (sr, block, rackChannels);
        return slot;
    }
}
