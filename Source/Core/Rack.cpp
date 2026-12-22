#include "Rack.h"
#include "PluginManager.h"

namespace bal
{
    Rack::Rack (int i) : id (i > 0 ? i : nextObjectId())
    {
        if (i > 0) bumpObjectIdAbove (i);
        for (int c = 0; c < maxRackChannels; ++c)
        {
            inputMap[(size_t) c].store (c < 2 ? c : -1);
            outputMap[(size_t) c].store (c < 2 ? c : -1);
            extraOutputs[(size_t) c].store (0);
        }
    }

    Rack::~Rack() = default;

    Rack::ScopedSuspend::ScopedSuspend (Rack& r) : rack (r)
    {
        rack.suspendCount.fetch_add (1);
        rack.slots.waitForReaders (500);   // attend la fin du bloc en cours (sans jamais bloquer l'audio)
    }

    Rack::ScopedSuspend::~ScopedSuspend() { rack.suspendCount.fetch_sub (1); }

    void Rack::panic()
    {
        const ScopedSuspend ss (*this);
        for (auto& s : getSlots())
            for (int i = 0; auto* r = s->getRunner (i); ++i)
                r->flushTails();
    }

    void Rack::setNumChannels (int n, PluginManager& pm)
    {
        n = juce::jlimit (1, maxRackChannels, n);
        if (n == numChannels) return;
        ScopedSuspend suspend (*this);
        numChannels = n;
        for (auto& s : getSlots())
        {
            juce::String err;
            s->reload (pm, numChannels, sampleRate, blockSize, err);
        }
    }

    void Rack::processGroup (const std::vector<std::shared_ptr<PluginSlot>>& sl, size_t i, size_t j, juce::AudioBuffer<float>& buf,
                             int R, int n, bool soloActive, double blockSeconds, bool pdc, int group)
    {
        int laneLat[maxLanes] {}; bool used[maxLanes] {};
        for (size_t k = i; k < j; ++k)
        {
            const int L = juce::jlimit (1, maxLanes, sl[k]->lane.load (std::memory_order_relaxed)) - 1;
            used[L] = true;
            if (! sl[k]->bypass.load (std::memory_order_relaxed)) laneLat[L] += sl[k]->getLatencySamples();
        }
        int maxLat = 0;
        for (int L = 0; L < maxLanes; ++L) if (used[L]) maxLat = juce::jmax (maxLat, laneLat[L]);

        for (int c = 0; c < R; ++c) { groupIn.copyFrom (c, 0, buf, c, 0, n); laneSum.clear (c, 0, n); }
        for (int L = 0; L < maxLanes; ++L)
        {
            if (! used[L]) continue;
            for (int c = 0; c < R; ++c) laneBuf.copyFrom (c, 0, groupIn, c, 0, n);
            for (size_t k = i; k < j; ++k)
                if (juce::jlimit (1, maxLanes, sl[k]->lane.load (std::memory_order_relaxed)) - 1 == L)
                    runSlot (*sl[k], laneBuf, R, n, soloActive, blockSeconds, pdc);
            if (pdc && group < maxGroups && maxLat - laneLat[L] > 0)
                laneDelays[(size_t) group][(size_t) L].process (laneBuf, R, n, maxLat - laneLat[L]);
            for (int c = 0; c < R; ++c) laneSum.addFrom (c, 0, laneBuf, c, 0, n);
        }
        for (int c = 0; c < R; ++c) buf.copyFrom (c, 0, laneSum, c, 0, n);
    }

    bool Rack::hasCustomRouting() const
    {
        for (auto& a : outSources) if (a.load (std::memory_order_relaxed) != 0) return true;
        const RcuList<PluginSlot>::ReadScope list (slots);
        for (auto& sl : *list) if (sl->hasCustomSources()) return true;
        return false;
    }

    juce::String Rack::outSourcesToString() const
    {
        juce::StringArray os;
        for (auto& a : outSources) if (const int x = a.load(); x != 0) os.add (juce::String (x));
        return os.joinIntoString (",");
    }

    void Rack::outSourcesFromString (const juce::String& s)
    {
        const auto os = juce::StringArray::fromTokens (s, ",", "");
        for (int k = 0; k < PluginSlot::maxSources; ++k) outSources[(size_t) k].store (k < os.size() ? os[k].getIntValue() : 0);
    }

    void Rack::ensureRoutingBuffers()
    {
        if (routingReady.load() && (int) elemOut.size() == maxRoutedElements && rackIn.getNumSamples() >= blockSize) return;
        ScopedSuspend suspend (*this);
        routingReady.store (false);
        rackIn.setSize (maxRackChannels, juce::jmax (16, blockSize.load()));
        elemOut.resize ((size_t) maxRoutedElements);
        for (auto& b : elemOut) b.setSize (maxRackChannels, juce::jmax (16, blockSize.load()));
        routingReady.store (true);
    }

    void Rack::prepare (double sr, int block)
    {
        ScopedSuspend suspend (*this);
        sampleRate = sr;
        blockSize = juce::jlimit (16, maxBlockSize, block);
        buffer.setSize (maxRackChannels, blockSize);
        groupIn.setSize (maxRackChannels, blockSize);
        laneBuf.setSize (maxRackChannels, blockSize);
        laneSum.setSize (maxRackChannels, blockSize);
        for (auto& g : laneDelays) for (auto& d : g) d.prepare (maxRackChannels);
        if (routingReady.load() || hasCustomRouting())
        {
            rackIn.setSize (maxRackChannels, blockSize);
            elemOut.resize ((size_t) maxRoutedElements);
            for (auto& b : elemOut) b.setSize (maxRackChannels, blockSize);
            routingReady.store (true);
        }
        inGain.reset (sr, 0.02);  inGain.setCurrentAndTargetValue (dbToGain (inGainDb.load()));
        outGain.reset (sr, 0.02); outGain.setCurrentAndTargetValue (mute.load() ? 0.0f : dbToGain (outGainDb.load()));
        for (auto& s : getSlots())
        {
            for (int i = 0; s->getRunner (i) != nullptr; ++i)
                s->getRunner (i)->prepare (sr, blockSize);
            s->prepare (sr, blockSize, numChannels);
        }
        prepared.store (true);
    }

    void Rack::process (const float* const* in, int numIn, float* const* out, int numOut, int n, const RemoteInputs* remote)
    {
        // Le périphérique peut livrer des blocs plus grands que prévu (changement de buffer en cours,
        // pilotes à taille variable) : on découpe au lieu de couper le son.
        const int chunk = juce::jmax (1, blockSize.load (std::memory_order_relaxed));
        if (n <= chunk) { processChunk (in, numIn, out, numOut, n, remote); return; }

        const float* inP[64]; float* outP[64];
        const float* const* remP[RemoteInputs::maxSources];
        const float* remBuf[RemoteInputs::maxSources][32];
        RemoteInputs rem;
        const int nIn = juce::jmin (numIn, 64), nOut = juce::jmin (numOut, 64);
        for (int off = 0; off < n; off += chunk)
        {
            const int len = juce::jmin (chunk, n - off);
            for (int c = 0; c < nIn; ++c)  inP[c]  = in[c]  != nullptr ? in[c] + off : nullptr;
            for (int c = 0; c < nOut; ++c) outP[c] = out[c] != nullptr ? out[c] + off : nullptr;
            const RemoteInputs* rp = nullptr;
            if (remote != nullptr)
            {
                rem = *remote;
                for (int k = 0; k < rem.count; ++k)
                {
                    for (int c = 0; c < juce::jmin (32, rem.numChannels[k]); ++c) remBuf[k][c] = remote->channels[k][c] + off;
                    remP[k] = remBuf[k];
                    rem.channels[k] = remP[k];
                }
                rp = &rem;
            }
            processChunk (inP, nIn, outP, nOut, len, rp);
        }
    }

    void Rack::runSlot (PluginSlot& s, juce::AudioBuffer<float>& buf, int R, int n, bool soloActive, double blockSeconds, bool pdc)
    {
        const auto t0 = juce::Time::getHighResolutionTicks();
        s.process (buf, R, n, soloActive, pdc);
        s.pushCpu ((float) (juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0) / blockSeconds));
    }

    void Rack::processChunk (const float* const* in, int numIn, float* const* out, int numOut, int n, const RemoteInputs* remote)
    {
        // Tout le bloc se fait sous la protection de lecture : prepare() / setNumChannels() (thread message)
        // attendent qu'aucun bloc ne soit en cours avant de réallouer les tampons, et le rack se tait
        // pendant qu'ils travaillent (un bloc de silence plutôt qu'un accès à une mémoire libérée).
        const RcuList<PluginSlot>::ReadScope list (slots);
        if (suspendCount.load (std::memory_order_seq_cst) != 0 || ! prepared.load (std::memory_order_acquire)) return;
        const int R = numChannels.load (std::memory_order_relaxed);
        if (n > buffer.getNumSamples() || R > buffer.getNumChannels() || R <= 0) return;

        // Source des entrées : ce moteur, ou un autre moteur via son pont d'horloge
        const int inEng = inputEngineId.load (std::memory_order_relaxed);
        if (inEng != 0 && inEng != engineId)
        {
            in = nullptr; numIn = 0;
            if (remote != nullptr)
                for (int k = 0; k < remote->count; ++k)
                    if (remote->engineIds[k] == inEng) { in = remote->channels[k]; numIn = remote->numChannels[k]; break; }
        }

        for (int c = 0; c < R; ++c)
        {
            const int src = inputMap[(size_t) c].load (std::memory_order_relaxed);
            if (in != nullptr && src >= 0 && src < numIn && in[src] != nullptr) buffer.copyFrom (c, 0, in[src], n);
            else buffer.clear (c, 0, n);
            if (! allFinite (buffer.getReadPointer (c), n)) buffer.clear (c, 0, n);   // signal invalide : silence sur ce bloc
        }

        inGain.setTargetValue (dbToGain (inGainDb.load (std::memory_order_relaxed)));
        if (inGain.isSmoothing() || std::abs (inGain.getTargetValue() - 1.0f) > 1.0e-6f)
            for (int i = 0; i < n; ++i) { const float g = inGain.getNextValue(); for (int c = 0; c < R; ++c) buffer.getWritePointer (c)[i] *= g; }
        for (int c = 0; c < R; ++c) inMeters[c].push (buffer.getReadPointer (c), n);

        // Chaîne de plugins : lecture sans verrou de la version publiée
        {
            if (numChannels.load (std::memory_order_relaxed) == R)
            {
                const auto& sl = *list;
                const bool pdc = delayCompensation.load (std::memory_order_relaxed);
                bool soloActive = false;
                for (auto& s : sl) soloActive |= s->solo.load (std::memory_order_relaxed);
                const double blockSeconds = n / juce::jmax (1.0, sampleRate);
                const auto chainStart = juce::Time::getHighResolutionTicks();

                bool routed = false;
                if (routingReady.load (std::memory_order_acquire))
                {
                    for (auto& a : outSources) routed |= a.load (std::memory_order_relaxed) != 0;
                    for (auto& x : sl) routed |= x->hasCustomSources();
                }
                if (routed)
                {
                    // Patch libre : chaque élément (plugin en série ou groupe parallèle) lit la somme de ses sources
                    struct Elem { size_t first, last; };
                    Elem elems[maxRoutedElements];
                    int ne = 0;
                    bool fits = true;
                    for (size_t i = 0; i < sl.size();)
                    {
                        size_t j = i + 1;
                        if (sl[i]->lane.load (std::memory_order_relaxed) > 0)
                            while (j < sl.size() && sl[j]->lane.load (std::memory_order_relaxed) > 0) ++j;
                        if (ne >= maxRoutedElements) { fits = false; break; }
                        elems[ne++] = { i, j };
                        i = j;
                    }
                    if (fits)
                    {
                        for (int c = 0; c < R; ++c) rackIn.copyFrom (c, 0, buffer, c, 0, n);
                        auto elemOfSlot = [&] (int slotId, int before) -> int
                        {
                            for (int e = 0; e < before; ++e)
                                for (size_t k = elems[e].first; k < elems[e].last; ++k)
                                    if (sl[k]->getId() == slotId) return e;
                            return -2;
                        };
                        // somme des sources dans dst ; faux si aucune source valide (=> comportement normal)
                        auto gather = [&] (const std::array<std::atomic<int>, PluginSlot::maxSources>& src, int before, juce::AudioBuffer<float>& dst) -> bool
                        {
                            bool any = false;
                            for (auto& a : src)
                            {
                                const int id = a.load (std::memory_order_relaxed);
                                if (id == 0) continue;
                                const juce::AudioBuffer<float>* from = nullptr;
                                if (id == -1) from = &rackIn;
                                else if (const int e = elemOfSlot (id, before); e >= 0) from = &elemOut[(size_t) e];
                                if (from == nullptr) continue;
                                for (int c = 0; c < R; ++c)
                                {
                                    if (any) dst.addFrom (c, 0, *from, c, 0, n);
                                    else dst.copyFrom (c, 0, *from, c, 0, n);
                                }
                                any = true;
                            }
                            return any;
                        };
                        int group = 0;
                        for (int e = 0; e < ne; ++e)
                        {
                            auto& dst = elemOut[(size_t) e];
                            auto& first = *sl[elems[e].first];
                            if (! (first.hasCustomSources() && gather (first.sources, e, dst)))
                            {
                                const auto& prev = e == 0 ? rackIn : elemOut[(size_t) e - 1];
                                for (int c = 0; c < R; ++c) dst.copyFrom (c, 0, prev, c, 0, n);
                            }
                            if (elems[e].last - elems[e].first == 1 && first.lane.load (std::memory_order_relaxed) <= 0)
                                runSlot (first, dst, R, n, soloActive, blockSeconds, pdc);
                            else
                                processGroup (sl, elems[e].first, elems[e].last, dst, R, n, soloActive, blockSeconds, pdc, group++);
                        }
                        bool customOut = false;
                        for (auto& a : outSources) customOut |= a.load (std::memory_order_relaxed) != 0;
                        if (! (customOut && gather (outSources, ne, buffer)))
                        {
                            const auto& last = ne == 0 ? rackIn : elemOut[(size_t) ne - 1];
                            for (int c = 0; c < R; ++c) buffer.copyFrom (c, 0, last, c, 0, n);
                        }
                    }
                    else
                    {
                        int group = 0;
                        for (size_t i = 0; i < sl.size();)
                        {
                            if (sl[i]->lane.load (std::memory_order_relaxed) <= 0) { runSlot (*sl[i], buffer, R, n, soloActive, blockSeconds, pdc); ++i; continue; }
                            size_t j = i;
                            while (j < sl.size() && sl[j]->lane.load (std::memory_order_relaxed) > 0) ++j;
                            processGroup (sl, i, j, buffer, R, n, soloActive, blockSeconds, pdc, group++);
                            i = j;
                        }
                    }
                }
                else
                {
                    int group = 0;
                    for (size_t i = 0; i < sl.size();)
                    {
                        if (sl[i]->lane.load (std::memory_order_relaxed) <= 0)
                        {
                            runSlot (*sl[i], buffer, R, n, soloActive, blockSeconds, pdc);
                            ++i; continue;
                        }
                        // groupe parallèle : slots consécutifs avec une branche (A, B, C, D)
                        size_t j = i;
                        while (j < sl.size() && sl[j]->lane.load (std::memory_order_relaxed) > 0) ++j;
                        processGroup (sl, i, j, buffer, R, n, soloActive, blockSeconds, pdc, group++);
                        i = j;
                    }
                }

                const float load = (float) (juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - chainStart) / blockSeconds);
                const float old = cpuLoad.load (std::memory_order_relaxed);
                cpuLoad.store (load > old ? 0.5f * (old + load) : 0.97f * old + 0.03f * load, std::memory_order_relaxed);
            }
        }

        outGain.setTargetValue (mute.load (std::memory_order_relaxed) ? 0.0f : dbToGain (outGainDb.load (std::memory_order_relaxed)));
        if (outGain.isSmoothing() || std::abs (outGain.getTargetValue() - 1.0f) > 1.0e-6f)
            for (int i = 0; i < n; ++i) { const float g = outGain.getNextValue(); for (int c = 0; c < R; ++c) buffer.getWritePointer (c)[i] *= g; }

        for (int c = 0; c < R; ++c)
        {
            outMeters[c].push (buffer.getReadPointer (c), n);
            const int dst = outputMap[(size_t) c].load (std::memory_order_relaxed);
            if (dst >= 0 && dst < numOut && out[dst] != nullptr)
                juce::FloatVectorOperations::add (out[dst], buffer.getReadPointer (c), n);
            if (auto extra = extraOutputs[(size_t) c].load (std::memory_order_relaxed))
                for (int o = 0; o < juce::jmin (numOut, 64); ++o)
                    if ((extra >> o) & 1u && o != dst && out[o] != nullptr)
                        juce::FloatVectorOperations::add (out[o], buffer.getReadPointer (c), n);
        }
    }

    //==========================================================================
    std::vector<std::shared_ptr<PluginSlot>> Rack::getSlots() const { return slots.get(); }

    std::shared_ptr<PluginSlot> Rack::getSlot (int index) const
    {
        auto l = slots.get();
        return juce::isPositiveAndBelow (index, (int) l.size()) ? l[(size_t) index] : nullptr;
    }

    std::shared_ptr<PluginSlot> Rack::findSlotById (int slotId) const
    {
        for (auto& s : slots.get()) if (s->getId() == slotId) return s;
        return nullptr;
    }

    int Rack::indexOfSlot (int slotId) const
    {
        auto l = slots.get();
        for (size_t i = 0; i < l.size(); ++i) if (l[i]->getId() == slotId) return (int) i;
        return -1;
    }

    int Rack::getNumSlots() const { return (int) slots.get().size(); }

    void Rack::insertSlot (int index, std::shared_ptr<PluginSlot> slot)
    {
        slots.modify ([&] (auto& l)
        {
            const int i = juce::jlimit (0, (int) l.size(), index < 0 ? (int) l.size() : index);
            l.insert (l.begin() + i, std::move (slot));
        });
    }

    std::shared_ptr<PluginSlot> Rack::removeSlot (int index)
    {
        std::shared_ptr<PluginSlot> removed;
        slots.modify ([&] (auto& l)
        {
            if (! juce::isPositiveAndBelow (index, (int) l.size())) return;
            removed = l[(size_t) index];
            l.erase (l.begin() + index);
        });
        return removed;
    }

    void Rack::moveSlot (int from, int to)
    {
        slots.modify ([&] (auto& l)
        {
            if (! juce::isPositiveAndBelow (from, (int) l.size())) return;
            to = juce::jlimit (0, (int) l.size() - 1, to);
            auto s = l[(size_t) from];
            l.erase (l.begin() + from);
            l.insert (l.begin() + to, s);
        });
    }

    void Rack::replaceSlot (int index, std::shared_ptr<PluginSlot> slot)
    {
        slots.modify ([&] (auto& l)
        {
            if (juce::isPositiveAndBelow (index, (int) l.size())) l[(size_t) index] = std::move (slot);
        });
    }

    int Rack::getTotalLatencySamples() const
    {
        auto l = slots.get();
        int total = 0;
        for (size_t i = 0; i < l.size();)
        {
            if (l[i]->lane.load() <= 0)
            {
                if (! l[i]->bypass.load()) total += l[i]->getLatencySamples();
                ++i; continue;
            }
            int laneLat[maxLanes] {};
            size_t j = i;
            for (; j < l.size() && l[j]->lane.load() > 0; ++j)
                if (! l[j]->bypass.load()) laneLat[juce::jlimit (1, maxLanes, l[j]->lane.load()) - 1] += l[j]->getLatencySamples();
            total += *std::max_element (laneLat, laneLat + maxLanes);
            i = j;
        }
        return total + bridgeLatency.load();
    }

    //==========================================================================
    juce::ValueTree Rack::toValueTree (bool includeState) const
    {
        juce::ValueTree v ("RACK");
        v.setProperty ("id", id, nullptr);
        v.setProperty ("name", name, nullptr);
        v.setProperty ("engine", engineId.load(), nullptr);
        v.setProperty ("channels", numChannels.load(), nullptr);
        v.setProperty ("inGain", inGainDb.load(), nullptr);
        v.setProperty ("outGain", outGainDb.load(), nullptr);
        v.setProperty ("mute", mute.load(), nullptr);
        v.setProperty ("pdc", delayCompensation.load(), nullptr);
        juce::StringArray ins, outs;
        for (int c = 0; c < maxRackChannels; ++c) { ins.add (juce::String (inputMap[(size_t) c].load())); outs.add (juce::String (outputMap[(size_t) c].load())); }
        v.setProperty ("inputs", ins.joinIntoString (","), nullptr);
        v.setProperty ("outputs", outs.joinIntoString (","), nullptr);
        {
            juce::StringArray ex;
            for (int c = 0; c < maxRackChannels; ++c) ex.add (juce::String::toHexString ((juce::int64) extraOutputs[(size_t) c].load()));
            v.setProperty ("extraOutputs", ex.joinIntoString (","), nullptr);
        }
        if (const auto os = outSourcesToString(); os.isNotEmpty()) v.setProperty ("outSources", os, nullptr);
        for (auto& s : getSlots()) v.appendChild (s->toValueTree (includeState), nullptr);
        return v;
    }

    std::shared_ptr<Rack> Rack::fromValueTree (const juce::ValueTree& v, PluginManager& pm,
                                               double sr, int block, juce::StringArray& errors)
    {
        auto r = std::make_shared<Rack> ((int) v.getProperty ("id", 0));
        r->name = v.getProperty ("name", "Rack").toString();
        r->engineId = (int) v.getProperty ("engine", 0);
        r->numChannels = juce::jlimit (1, maxRackChannels, (int) v.getProperty ("channels", 2));
        r->inGainDb.store ((float) v.getProperty ("inGain", 0.0f));
        r->outGainDb.store ((float) v.getProperty ("outGain", 0.0f));
        r->mute.store ((bool) v.getProperty ("mute", false));
        // 1.8 : un rack = un moteur (entrées et sorties). L'ancien « entrées d'un autre moteur » est ramené au moteur du rack.
        r->inputEngineId.store (0);
        r->hadSeparateInputEngine = (int) v.getProperty ("inputEngine", 0) != 0 && (int) v.getProperty ("inputEngine", 0) != r->engineId;
        r->delayCompensation.store ((bool) v.getProperty ("pdc", false));
        auto ins = juce::StringArray::fromTokens (v["inputs"].toString(), ",", "");
        auto outs = juce::StringArray::fromTokens (v["outputs"].toString(), ",", "");
        for (int c = 0; c < maxRackChannels; ++c)
        {
            if (c < ins.size())  r->inputMap[(size_t) c].store (ins[c].getIntValue());
            if (c < outs.size()) r->outputMap[(size_t) c].store (outs[c].getIntValue());
            const auto ex = juce::StringArray::fromTokens (v["extraOutputs"].toString(), ",", "");
            if (c < ex.size()) r->extraOutputs[(size_t) c].store ((juce::uint64) ex[c].getHexValue64());
        }
        r->outSourcesFromString (v["outSources"].toString());
        r->prepare (sr, block);
        for (auto sv : v)
        {
            if (! sv.hasType ("SLOT")) continue;
            juce::String err;
            auto slot = PluginSlot::fromValueTree (sv, pm, r->numChannels, sr, block, err);
            if (err.isNotEmpty()) errors.add (r->name + " : " + err);
            r->insertSlot (-1, slot);
        }
        if (r->hasCustomRouting()) r->ensureRoutingBuffers();   // patch libre actif dès l'ouverture
        return r;
    }
}
