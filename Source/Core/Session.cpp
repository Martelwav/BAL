#include "Session.h"

namespace bal
{
    namespace
    {
        juce::String targetKey (const ControlTarget& t)
        {
            return juce::String ((int) t.type) + ":" + juce::String (t.rackId) + ":" + juce::String (t.slotId) + ":" + juce::String (t.param);
        }
    }

    class Session::EditorPoller : public juce::Timer
    {
    public:
        explicit EditorPoller (Session& s) : session (s) { startTimerHz (40); }
        void timerCallback() override { session.pollEditorMovements(); }
        Session& session;
    };

    Session::Session (PluginManager& pm) : pluginManager (pm)
    {
        control = std::make_unique<ControlRouter> (*this);
        automation = std::make_unique<AutomationPlayer> (*this);
        player = std::make_unique<AudioPlayer> (*this);
        multitrack = std::make_unique<MultitrackRecorder> (*this);
        remote = std::make_unique<RemoteServer> (*this);
        editorPoller = std::make_unique<EditorPoller> (*this);
        startTimerHz (10);
    }

    Session::~Session()
    {
        stopTimer();
        remote.reset();   // avant tout le reste : plus aucune requête réseau ne touche la session
        editorPoller.reset();
        for (auto& e : engines) { e->inputTap.store (nullptr); e->outputSource.store (nullptr); e->inputStage.store (nullptr); }
        multitrack.reset();
        player.reset();
        automation.reset();
        control.reset();
        {
            const juce::ScopedLock sl (racksLock);
            racks.clear();
        }
        engines.clear();
    }

    //==========================================================================
    AudioEngine* Session::addEngine (const juce::String& name, const juce::XmlElement* deviceState, int id)
    {
        auto e = std::make_unique<AudioEngine> (id);
        e->name = name;
        e->initialise (deviceState);
        e->inputTap.store (&timecode);
        e->outputSource.store (player.get());
        e->inputStage.store (multitrack.get());
        if (engines.empty() && multitrack) multitrack->engineId = e->getId();
        engines.push_back (std::move (e));
        markDirty();
        sendChangeMessage();
        return engines.back().get();
    }

    void Session::removeEngine (int engineId)
    {
        if (engines.size() <= 1) return; // il faut au moins un moteur
        for (auto& r : getAllRacksOrdered())
            if (r->engineId == engineId) removeRack (r->getId());
        for (auto& r : getAllRacksOrdered())
            if (r->inputEngineId.load() == engineId) r->inputEngineId.store (0);
        for (auto& e : engines) { e->outBridges.modify ([] (auto& l) { l.clear(); }); e->inBridges.modify ([] (auto& l) { l.clear(); }); }
        engines.erase (std::remove_if (engines.begin(), engines.end(), [&] (auto& e) { return e->getId() == engineId; }), engines.end());
        if (multitrack->engineId == engineId && ! engines.empty()) multitrack->engineId = engines.front()->getId();
        for (auto& c : player->cues) if (c->engineId == engineId) c->engineId = engines.front()->getId();
        for (auto& p : player->pads) if (p && p->engineId == engineId) p->engineId = engines.front()->getId();
        rebuildBridges();
        markDirty();
        sendChangeMessage();
    }

    AudioEngine* Session::findEngine (int engineId) const
    {
        for (auto& e : engines) if (e->getId() == engineId) return e.get();
        return engines.empty() ? nullptr : engines.front().get();
    }

    AudioEngine* Session::findEngineExact (int engineId) const
    {
        for (auto& e : engines) if (e->getId() == engineId) return e.get();
        return nullptr;
    }

    void Session::setRackInputEngine (int rackId, int inputEngineId)
    {
        if (auto r = findRack (rackId))
        {
            r->inputEngineId.store (inputEngineId == r->engineId ? 0 : inputEngineId);
            rebuildBridges();
            markDirty();
            sendChangeMessage();
        }
    }

    juce::String Session::computeBridgeSignature() const
    {
        juce::String sig;
        for (auto& e : engines)
            sig << e->getId() << ":" << e->getSampleRate() << ":" << e->getDeviceBlockSize() << ":" << e->getNumInputChannels() << ";";
        for (auto& r : getAllRacksOrdered())
            if (r->inputEngineId.load() != 0) sig << "r" << r->engineId << "<" << r->inputEngineId.load() << ";";
        return sig;
    }

    void Session::rebuildBridges()
    {
        bridgeSignature = computeBridgeSignature();
        std::vector<std::pair<int, int>> pairs;   // (source, destination)
        for (auto& r : getAllRacksOrdered())
        {
            const int src = r->inputEngineId.load();
            r->bridgeLatency.store (0);
            if (src == 0 || src == r->engineId || findEngineExact (src) == nullptr || findEngineExact (r->engineId) == nullptr) continue;
            const std::pair<int, int> p { src, r->engineId };
            if (std::find (pairs.begin(), pairs.end(), p) == pairs.end()) pairs.push_back (p);
        }
        std::map<int, std::vector<std::shared_ptr<ClockBridge>>> outs, ins;
        std::map<std::pair<int, int>, int> latencies;
        for (auto& [src, dst] : pairs)
        {
            auto* es = findEngineExact (src);
            auto* ed = findEngineExact (dst);
            auto b = std::make_shared<ClockBridge> (src, dst, juce::jmax (1, es->getNumInputChannels()),
                                                    es->getSampleRate(), ed->getSampleRate(),
                                                    juce::jmax (16, es->getDeviceBlockSize()), juce::jmax (16, ed->getDeviceBlockSize()));
            latencies[{ src, dst }] = b->getLatencySamples();
            outs[src].push_back (b);
            ins[dst].push_back (b);
        }
        for (auto& e : engines)
        {
            auto o = outs[e->getId()], i = ins[e->getId()];
            e->outBridges.modify ([&] (auto& l) { l = o; });
            e->inBridges.modify ([&] (auto& l) { l = i; });
        }
        for (auto& r : getAllRacksOrdered())
        {
            auto it = latencies.find ({ r->inputEngineId.load(), r->engineId });
            if (it != latencies.end()) r->bridgeLatency.store (it->second);
        }
    }

    bool Session::engineHasSplitDevices (int engineId) const
    {
        if (auto* e = findEngineExact (engineId))
        {
            auto setup = e->getDeviceManager().getAudioDeviceSetup();
            return setup.inputDeviceName.isNotEmpty() && setup.outputDeviceName.isNotEmpty()
                   && setup.inputDeviceName != setup.outputDeviceName
                   && ! setup.inputChannels.isZero() && ! setup.outputChannels.isZero();
        }
        return false;
    }

    bool Session::splitEngineDevices (int engineId, juce::String& message)
    {
        auto* e = findEngineExact (engineId);
        if (e == nullptr || ! engineHasSplitDevices (engineId)) return false;
        auto& dm = e->getDeviceManager();
        const auto type = dm.getCurrentAudioDeviceType();
        const auto setup = dm.getAudioDeviceSetup();

        // nouveau moteur : entrée seule
        auto* in = addEngine (e->name + BAL_TR (" · entrée"));
        in->getDeviceManager().setCurrentAudioDeviceType (type, true);
        auto inSetup = setup;
        inSetup.outputDeviceName = {};
        inSetup.outputChannels.clear();
        inSetup.useDefaultOutputChannels = false;
        auto err1 = in->getDeviceManager().setAudioDeviceSetup (inSetup, true);

        // moteur d'origine : sortie seule
        auto outSetup = setup;
        outSetup.inputDeviceName = {};
        outSetup.inputChannels.clear();
        outSetup.useDefaultInputChannels = false;
        auto err2 = dm.setAudioDeviceSetup (outSetup, true);

        for (auto& r : getAllRacksOrdered())
            if (r->engineId == engineId && r->inputEngineId.load() == 0) r->inputEngineId.store (in->getId());
        rebuildBridges();
        markDirty();
        sendChangeMessage();
        message = err1.isNotEmpty() || err2.isNotEmpty() ? (err1 + " " + err2).trim()
                                                         : BAL_TR ("Entrée et sortie séparées en deux moteurs, synchronisés par pont d'horloge.");
        return err1.isEmpty() && err2.isEmpty();
    }

    std::vector<AudioEngine*> Session::getEngines() const
    {
        std::vector<AudioEngine*> v;
        for (auto& e : engines) v.push_back (e.get());
        return v;
    }

    //==========================================================================
    std::shared_ptr<Rack> Session::addRack (int engineId, const juce::String& name, int channels)
    {
        auto* engine = findEngine (engineId);
        if (engine == nullptr) return nullptr;
        auto r = std::make_shared<Rack>();
        r->name = name;
        r->setNumChannels (channels, pluginManager);
        // entrées / sorties par défaut : canaux consécutifs libres
        int used = 0;
        for (auto& other : getAllRacksOrdered())
            if (other->engineId == engine->getId()) used += other->getNumChannels();
        const int nIn = juce::jmax (1, engine->getNumInputChannels()), nOut = juce::jmax (1, engine->getNumOutputChannels());
        for (int c = 0; c < maxRackChannels; ++c)
        {
            r->inputMap[(size_t) c].store (c < channels ? (used + c) % nIn : -1);
            r->outputMap[(size_t) c].store (c < channels ? (used + c) % nOut : -1);
        }
        // un nouveau rack démarre MUTÉ : on ne risque pas de larsen en le créant en plein spectacle
        r->mute.store (true);
        r->prepare (engine->getSampleRate(), engine->getBlockSize());
        engine->addRack (r);
        {
            const juce::ScopedLock sl (racksLock);
            racks.push_back (r);
        }
        markDirty();
        sendChangeMessage();
        return r;
    }

    void Session::addExistingRack (std::shared_ptr<Rack> r)
    {
        if (auto* engine = findEngine (r->engineId))
        {
            engine->addRack (r);
            const juce::ScopedLock sl (racksLock);
            racks.push_back (r);
        }
    }

    void Session::removeRack (int rackId)
    {
        std::shared_ptr<Rack> r = findRack (rackId);
        if (r == nullptr) return;
        for (auto& s : r->getSlots())
        {
            control->removeMappingsForSlot (s->getId());
            automation->removeTargetsForSlot (s->getId());
        }
        control->removeMappingsForRack (rackId);
        automation->removeTargetsForRack (rackId);
        for (auto& e : engines) e->removeRack (rackId);
        {
            const juce::ScopedLock sl (racksLock);
            racks.erase (std::remove (racks.begin(), racks.end(), r), racks.end());
        }
        markDirty();
        sendChangeMessage();
    }

    void Session::moveRack (int rackId, int newIndex)
    {
        const juce::ScopedLock sl (racksLock);
        auto it = std::find_if (racks.begin(), racks.end(), [&] (auto& r) { return r->getId() == rackId; });
        if (it == racks.end()) return;
        auto r = *it;
        racks.erase (it);
        newIndex = juce::jlimit (0, (int) racks.size(), newIndex);
        racks.insert (racks.begin() + newIndex, r);
        markDirty();
    }

    std::vector<std::shared_ptr<Rack>> Session::getAllRacksOrdered() const
    {
        const juce::ScopedLock sl (racksLock);
        return racks;
    }

    std::shared_ptr<Rack> Session::findRack (int rackId) const
    {
        const juce::ScopedLock sl (racksLock);
        for (auto& r : racks) if (r->getId() == rackId) return r;
        return nullptr;
    }

    std::shared_ptr<Rack> Session::getRackAtPosition (int index) const
    {
        const juce::ScopedLock sl (racksLock);
        return juce::isPositiveAndBelow (index, (int) racks.size()) ? racks[(size_t) index] : nullptr;
    }

    std::shared_ptr<PluginSlot> Session::findSlot (int slotId, std::shared_ptr<Rack>* rackOut) const
    {
        for (auto& r : getAllRacksOrdered())
            if (auto s = r->findSlotById (slotId))
            {
                if (rackOut) *rackOut = r;
                return s;
            }
        return nullptr;
    }

    std::shared_ptr<PluginSlot> Session::insertPlugin (int rackId, int index, const juce::PluginDescription& desc,
                                                       bool sandbox, juce::String& error)
    {
        auto r = findRack (rackId);
        if (r == nullptr) { error = BAL_TR ("Rack introuvable"); return nullptr; }
        auto slot = std::make_shared<PluginSlot>();
        if (! slot->load (pluginManager, desc, sandbox, r->getNumChannels(), r->getSampleRate(), r->getBlockSize(), error))
            return nullptr;
        r->insertSlot (index, slot);
        markDirty();
        sendChangeMessage();
        return slot;
    }

    void Session::removePlugin (int rackId, int slotId)
    {
        auto r = findRack (rackId);
        if (r == nullptr) return;
        control->removeMappingsForSlot (slotId);
        automation->removeTargetsForSlot (slotId);
        auto removed = r->removeSlot (r->indexOfSlot (slotId));
        if (removed) removed->showEditor (false);
        removed.reset();
        markDirty();
        sendChangeMessage();
    }

    bool Session::reloadSlot (int rackId, int slotId, bool sandbox, PluginSlot::ChannelMode mode, juce::String& error)
    {
        auto r = findRack (rackId);
        if (r == nullptr) return false;
        const int idx = r->indexOfSlot (slotId);
        auto old = r->getSlot (idx);
        if (old == nullptr || ! old->isLoaded()) return false;

        // On construit le nouveau slot à côté puis on remplace atomiquement (pas de coupure)
        auto v = old->toValueTree (true);
        v.setProperty ("sandbox", sandbox, nullptr);
        v.setProperty ("channelMode", (int) mode, nullptr);
        if (mode != old->channelMode) v.setProperty ("routingMode", 0, nullptr);
        const bool wasShowing = old->isEditorShowing();
        old->showEditor (false);

        juce::String err;
        auto fresh = PluginSlot::fromValueTree (v, pluginManager, r->getNumChannels(), r->getSampleRate(), r->getBlockSize(), err);
        if (! fresh->isLoaded()) { error = err; if (wasShowing) old->showEditor (true); return false; }
        r->replaceSlot (idx, fresh);
        if (wasShowing) fresh->showEditor (true);
        markDirty();
        sendChangeMessage();
        return true;
    }

    //==========================================================================
    void Session::setTargetValue (const ControlTarget& t, float v, ChangeSource source)
    {
        using T = ControlTarget::Type;
        if (! std::isfinite (v)) return;   // valeur invalide reçue d'une surface OSC
        v = juce::jlimit (0.0f, 1.0f, v);
        const bool on = v >= 0.5f;

        switch (t.type)
        {
            case T::slotParam: case T::slotBypass: case T::slotMute: case T::slotSolo:
            case T::slotInGain: case T::slotOutGain: case T::slotMix:
            {
                auto s = findSlot (t.slotId);
                if (s == nullptr) return;
                if (t.type == T::slotParam)        s->setParameterValue (t.param, v);
                else if (t.type == T::slotBypass)  s->bypass.store (on);
                else if (t.type == T::slotMute)    s->mute.store (on);
                else if (t.type == T::slotSolo)    s->solo.store (on);
                else if (t.type == T::slotInGain)  s->inGainDb.store (ControlTarget::normToGainDb (v));
                else if (t.type == T::slotOutGain) s->outGainDb.store (ControlTarget::normToGainDb (v));
                else if (t.type == T::slotMix)     s->mix.store (v);
                break;
            }
            case T::rackMute: case T::rackInGain: case T::rackOutGain:
            {
                auto r = findRack (t.rackId);
                if (r == nullptr) return;
                if (t.type == T::rackMute) r->mute.store (on);
                else if (t.type == T::rackInGain) r->inGainDb.store (ControlTarget::normToGainDb (v));
                else r->outGainDb.store (ControlTarget::normToGainDb (v));
                break;
            }
            case T::snapshotRecall: case T::snapshotNext: case T::snapshotPrev:
            {
                auto doIt = [this, t]
                {
                    if (t.type == T::snapshotRecall) recallSnapshot (t.index);
                    else if (! snapshots.empty())
                    {
                        const int n = (int) snapshots.size();
                        const int next = t.type == T::snapshotNext ? juce::jmin (n - 1, currentSnapshot + 1)
                                                                   : juce::jmax (0, currentSnapshot - 1);
                        recallSnapshot (next);
                    }
                };
                if (juce::MessageManager::getInstance()->isThisTheMessageThread()) doIt();
                else juce::MessageManager::callAsync ([doIt, alive = std::weak_ptr<int> (aliveToken)] { if (! alive.expired()) doIt(); });
                return;
            }
            case T::panic:
            {
                if (juce::MessageManager::getInstance()->isThisTheMessageThread()) panic();
                else juce::MessageManager::callAsync ([this, alive = std::weak_ptr<int> (aliveToken)] { if (! alive.expired()) panic(); });
                return;
            }
            case T::cueGo: case T::cueStopAll: case T::padTrigger: case T::cuePlay: case T::cuePause:
            case T::cueStopList: case T::cueStopPads:
            {
                auto doIt = [this, t, on]
                {
                    if (t.type == T::cueGo) player->playOrResume();
                    else if (t.type == T::cuePause) player->togglePause();
                    else if (t.type == T::cueStopAll) player->stopAll (1.0);
                    else if (t.type == T::cueStopList) player->stopList (1.0);
                    else if (t.type == T::cueStopPads) player->stopPads (1.0);
                    else if (t.type == T::padTrigger) player->triggerPad (t.index, on);
                    else if (juce::isPositiveAndBelow (t.index, (int) player->cues.size())) player->playListCue (player->cues[(size_t) t.index]->id);
                };
                if (juce::MessageManager::getInstance()->isThisTheMessageThread()) doIt();
                else juce::MessageManager::callAsync ([doIt, alive = std::weak_ptr<int> (aliveToken)] { if (! alive.expired()) doIt(); });
                return;
            }
            case T::transportPlay: timecode.play(); return;
            case T::transportStop: timecode.stop(); return;
            case T::uiButton:
                if (juce::MessageManager::getInstance()->isThisTheMessageThread()) { if (control->onUiButton) control->onUiButton (t.index); }
                else juce::MessageManager::callAsync ([this, idx = t.index, alive = std::weak_ptr<int> (aliveToken)]
                     { if (! alive.expired() && control->onUiButton) control->onUiButton (idx); });
                return;
            case T::none: return;
        }

        if (source == ChangeSource::ui || source == ChangeSource::controller)
        {
            {
                const juce::ScopedLock sl (touchLock);
                touchTimes[targetKey (t)] = juce::Time::getMillisecondCounterHiRes();
            }
            if (automation != nullptr) automation->targetChanged (t, v);
            markDirty();
        }
    }

    float Session::getTargetValue (const ControlTarget& t) const
    {
        using T = ControlTarget::Type;
        switch (t.type)
        {
            case T::slotParam: case T::slotBypass: case T::slotMute: case T::slotSolo:
            case T::slotInGain: case T::slotOutGain: case T::slotMix:
            {
                auto s = findSlot (t.slotId);
                if (s == nullptr) return 0.0f;
                if (t.type == T::slotParam)   return s->getParameterValue (t.param);
                if (t.type == T::slotBypass)  return s->bypass.load() ? 1.0f : 0.0f;
                if (t.type == T::slotMute)    return s->mute.load() ? 1.0f : 0.0f;
                if (t.type == T::slotSolo)    return s->solo.load() ? 1.0f : 0.0f;
                if (t.type == T::slotInGain)  return ControlTarget::gainDbToNorm (s->inGainDb.load());
                if (t.type == T::slotOutGain) return ControlTarget::gainDbToNorm (s->outGainDb.load());
                return s->mix.load();
            }
            case T::rackMute: case T::rackInGain: case T::rackOutGain:
            {
                auto r = findRack (t.rackId);
                if (r == nullptr) return 0.0f;
                if (t.type == T::rackMute) return r->mute.load() ? 1.0f : 0.0f;
                return ControlTarget::gainDbToNorm (t.type == T::rackInGain ? r->inGainDb.load() : r->outGainDb.load());
            }
            case T::snapshotRecall: return currentSnapshot == t.index ? 1.0f : 0.0f;
            case T::transportPlay:  return timecode.isRunning() ? 1.0f : 0.0f;
            case T::transportStop:  return timecode.isRunning() ? 0.0f : 1.0f;
            case T::padTrigger:
                if (juce::isPositiveAndBelow (t.index, AudioPlayer::numPads) && player->pads[(size_t) t.index])
                    return player->isPlaying (player->pads[(size_t) t.index]->id) ? 1.0f : 0.0f;
                return 0.0f;
            case T::cuePause:       return player->isPaused() ? 1.0f : 0.0f;
            case T::cueGo: case T::cueStopAll: case T::cuePlay: case T::panic: case T::cueStopList: case T::cueStopPads:
            case T::snapshotNext: case T::snapshotPrev: case T::uiButton: case T::none: break;
        }
        return 0.0f;
    }

    juce::String Session::describeTarget (const ControlTarget& t) const
    {
        using T = ControlTarget::Type;
        std::shared_ptr<Rack> rack;
        auto slot = t.slotId != 0 ? findSlot (t.slotId, &rack) : nullptr;
        if (rack == nullptr && t.rackId != 0) rack = findRack (t.rackId);
        const auto rn = rack ? rack->name : juce::String ("?");
        const auto sn = slot ? slot->getName() : juce::String ("?");
        switch (t.type)
        {
            case T::slotParam:   return rn + BAL_TR (" › ") + sn + BAL_TR (" › ") + (slot ? slot->getParameterName (t.param) : juce::String (t.param));
            case T::slotBypass:  return rn + BAL_TR (" › ") + sn + BAL_TR (" › Bypass");
            case T::slotMute:    return rn + BAL_TR (" › ") + sn + BAL_TR (" › Mute");
            case T::slotSolo:    return rn + BAL_TR (" › ") + sn + BAL_TR (" › Solo");
            case T::slotInGain:  return rn + BAL_TR (" › ") + sn + BAL_TR (" › Gain entrée");
            case T::slotOutGain: return rn + BAL_TR (" › ") + sn + BAL_TR (" › Gain sortie");
            case T::slotMix:     return rn + BAL_TR (" › ") + sn + BAL_TR (" › Mix");
            case T::rackMute:    return rn + BAL_TR (" › Mute");
            case T::rackInGain:  return rn + BAL_TR (" › Gain entrée");
            case T::rackOutGain: return rn + BAL_TR (" › Gain sortie");
            case T::snapshotRecall: return "Snapshot " + juce::String (t.index + 1)
                                           + (juce::isPositiveAndBelow (t.index, (int) snapshots.size()) ? " (" + snapshots[(size_t) t.index].name + ")" : juce::String());
            case T::snapshotNext: return BAL_TR ("Snapshot suivant");
            case T::snapshotPrev: return BAL_TR ("Snapshot précédent");
            case T::transportPlay: return BAL_TR ("Transport : lecture");
            case T::transportStop: return BAL_TR ("Transport : stop");
            case T::cueGo:       return BAL_TR ("Lecteur : GO / lecture (reprend après pause)");
            case T::cueStopAll:  return BAL_TR ("Lecteur : stop tout (fondu)");
            case T::cueStopList: return BAL_TR ("Lecteur : stop de la cue list (fondu)");
            case T::cueStopPads: return BAL_TR ("Lecteur : stop des PADS (fondu)");
            case T::cuePause:    return BAL_TR ("Lecteur : pause / reprise");
            case T::padTrigger:  return "Pad " + juce::String (t.index + 1)
                                        + (juce::isPositiveAndBelow (t.index, AudioPlayer::numPads) && player->pads[(size_t) t.index] ? " (" + player->pads[(size_t) t.index]->name + ")" : juce::String());
            case T::cuePlay:     return BAL_TR ("Cue audio ") + juce::String (t.index + 1)
                                        + (juce::isPositiveAndBelow (t.index, (int) player->cues.size()) ? " (" + player->cues[(size_t) t.index]->name + ")" : juce::String());
            case T::panic:       return BAL_TR ("PANIC : coupe tout et vide les réverbs / delays");
            case T::uiButton:
            {
                auto it = control->uiButtonNames.find (t.index);
                auto label = it != control->uiButtonNames.end() ? it->second.fromLastOccurrenceOf ("|", false, false) : juce::String (t.index);
                if (label.containsChar ('#') && label.fromLastOccurrenceOf ("#", false, false).containsOnly ("0123456789"))
                    label = label.upToLastOccurrenceOf ("#", false, false);   // onglet d'un sélecteur
                return BAL_TR ("Bouton : ") + label;
            }
            case T::none: break;
        }
        return BAL_TR ("—");
    }

    bool Session::wasTouchedRecently (const ControlTarget& t) const
    {
        const juce::ScopedLock sl (touchLock);
        auto it = touchTimes.find (targetKey (t));
        return it != touchTimes.end() && juce::Time::getMillisecondCounterHiRes() - it->second < 500.0;
    }

    //==========================================================================
    Snapshot Session::captureSnapshot (const juce::String& name, bool includeStates)
    {
        Snapshot s;
        s.name = name;
        s.recallPluginStates = includeStates;
        juce::ValueTree data ("SNAPDATA");
        for (auto& r : getAllRacksOrdered())
        {
            juce::ValueTree rv ("RACK");
            rv.setProperty ("id", r->getId(), nullptr);
            rv.setProperty ("mute", r->mute.load(), nullptr);
            rv.setProperty ("inGain", r->inGainDb.load(), nullptr);
            rv.setProperty ("outGain", r->outGainDb.load(), nullptr);
            rv.setProperty ("outSources", r->outSourcesToString(), nullptr);
            for (auto& sl : r->getSlots())
                rv.appendChild (sl->toValueTree (includeStates), nullptr);
            data.appendChild (rv, nullptr);
        }
        s.data = data;
        return s;
    }

    void Session::storeSnapshot (const juce::String& name)
    {
        snapshots.push_back (captureSnapshot (name.isNotEmpty() ? name : "Snapshot " + juce::String ((int) snapshots.size() + 1)));
        currentSnapshot = (int) snapshots.size() - 1;
        markDirty();
        sendChangeMessage();
    }

    void Session::updateSnapshot (int index)
    {
        if (! juce::isPositiveAndBelow (index, (int) snapshots.size())) return;
        auto& s = snapshots[(size_t) index];
        auto fresh = captureSnapshot (s.name, s.recallPluginStates);
        s.data = fresh.data;
        markDirty();
        sendChangeMessage();
    }

    void Session::applySnapshotData (const Snapshot& s)
    {
        for (auto rv : s.data)
        {
            auto r = findRack ((int) rv["id"]);
            if (r == nullptr) continue;
            r->mute.store ((bool) rv.getProperty ("mute", false));
            r->inGainDb.store ((float) rv.getProperty ("inGain", 0.0f));
            r->outGainDb.store ((float) rv.getProperty ("outGain", 0.0f));
            if (rv.hasProperty ("outSources")) r->outSourcesFromString (rv["outSources"].toString());
            for (auto sv : rv)
            {
                auto slot = r->findSlotById ((int) sv["id"]);
                if (slot == nullptr) continue;
                auto settings = sv.createCopy();
                settings.removeProperty ("label", nullptr);    // le nom donné au plugin n'est pas un réglage de scène
                slot->applySettings (settings);
                if (s.recallPluginStates) slot->applyPluginState (sv);
            }
            if (r->hasCustomRouting()) r->ensureRoutingBuffers();
        }
    }

    void Session::recallSnapshot (int index)
    {
        JUCE_ASSERT_MESSAGE_THREAD
        if (! juce::isPositiveAndBelow (index, (int) snapshots.size())) return;
        applySnapshotData (snapshots[(size_t) index]);
        currentSnapshot = index;
        editGeneration.fetch_add (1);   // point de retour : Ctrl+Z sur le réglage suivant n'annule pas aussi le rappel
        notify (BAL_TR ("Snapshot rappelé : ") + snapshots[(size_t) index].name);
        sendChangeMessage();
    }

    void Session::recallSnapshotById (int id)
    {
        recallSnapshot (indexOfSnapshotId (id));
    }

    void Session::deleteSnapshot (int index)
    {
        if (! juce::isPositiveAndBelow (index, (int) snapshots.size())) return;
        const auto before = snapshotIds();
        snapshots.erase (snapshots.begin() + index);
        if (index < currentSnapshot) --currentSnapshot;
        if (currentSnapshot >= (int) snapshots.size()) currentSnapshot = (int) snapshots.size() - 1;
        control->followObjects (ControlTarget::Type::snapshotRecall, before, snapshotIds());
        markDirty();
        sendChangeMessage();
    }

    void Session::moveSnapshot (int from, int to)
    {
        const int n = (int) snapshots.size();
        if (from == to || ! juce::isPositiveAndBelow (from, n) || ! juce::isPositiveAndBelow (to, n)) return;
        const auto before = snapshotIds();
        const int cur = juce::isPositiveAndBelow (currentSnapshot, n) ? before[(size_t) currentSnapshot] : 0;
        std::swap (snapshots[(size_t) from], snapshots[(size_t) to]);
        if (cur != 0) currentSnapshot = indexOfSnapshotId (cur);
        control->followObjects (ControlTarget::Type::snapshotRecall, before, snapshotIds());
        markDirty();
        sendChangeMessage();
    }

    std::vector<int> Session::snapshotIds() const
    {
        std::vector<int> ids;
        for (auto& s : snapshots) ids.push_back (s.id);
        return ids;
    }

    juce::File Session::relocate (const juce::File& f, const juce::String& rel, const juce::File& baseDir)
    {
        if (f.existsAsFile() || ! baseDir.isDirectory()) return f;
        const auto name = f.getFileName().isNotEmpty() ? f.getFileName() : rel.fromLastOccurrenceOf ("/", false, false);
        if (name.isEmpty()) return f;
        for (auto alt : { rel.isNotEmpty() ? baseDir.getChildFile (rel) : juce::File(), baseDir.getChildFile (name), baseDir.getChildFile ("Audio").getChildFile (name) })
            if (alt.existsAsFile()) return alt;
        return f;
    }

    int Session::findSnapshotByName (const juce::String& name) const
    {
        for (size_t i = 0; i < snapshots.size(); ++i)
            if (snapshots[i].name.equalsIgnoreCase (name)) return (int) i;
        return -1;
    }

    int Session::indexOfSnapshotId (int id) const
    {
        for (size_t i = 0; i < snapshots.size(); ++i)
            if (snapshots[i].id == id) return (int) i;
        return -1;
    }

    //==========================================================================
    juce::ValueTree Session::toValueTree() const
    {
        juce::ValueTree v ("BALSESSION");
        v.setProperty ("version", BAL_VERSION_STRING, nullptr);
        v.setProperty ("currentSnapshot", currentSnapshot, nullptr);

        juce::ValueTree ev ("ENGINES");
        for (auto& e : engines)
        {
            juce::ValueTree et ("ENGINE");
            et.setProperty ("id", e->getId(), nullptr);
            et.setProperty ("name", e->name, nullptr);
            if (! e->isDeviceOpen() && e->loadedDeviceState.isNotEmpty())
                et.setProperty ("device", e->loadedDeviceState, nullptr);   // carte absente : on garde la carte prévue
            else if (auto xml = e->saveDeviceState())
                et.setProperty ("device", xml->toString (juce::XmlElement::TextFormat().singleLine()), nullptr);
            if (e->expectedDevice.isNotEmpty()) et.setProperty ("expectedDevice", e->expectedDevice, nullptr);
            if (! e->expectedIns.isEmpty())  et.setProperty ("expectedIns", e->expectedIns.joinIntoString ("\n"), nullptr);
            if (! e->expectedOuts.isEmpty()) et.setProperty ("expectedOuts", e->expectedOuts.joinIntoString ("\n"), nullptr);
            ev.appendChild (et, nullptr);
        }
        v.appendChild (ev, nullptr);

        juce::ValueTree rv ("RACKS");
        for (auto& r : getAllRacksOrdered()) rv.appendChild (r->toValueTree (true), nullptr);
        v.appendChild (rv, nullptr);

        juce::ValueTree sv ("SNAPSHOTS");
        for (auto& s : snapshots)
        {
            juce::ValueTree st ("SNAPSHOT");
            st.setProperty ("id", s.id, nullptr);
            st.setProperty ("name", s.name, nullptr);
            st.setProperty ("states", s.recallPluginStates, nullptr);
            st.setProperty ("notes", s.notes, nullptr);
            st.appendChild (s.data.createCopy(), nullptr);
            sv.appendChild (st, nullptr);
        }
        v.appendChild (sv, nullptr);

        v.appendChild (control->toValueTree(), nullptr);
        v.appendChild (timecode.toValueTree(), nullptr);
        v.appendChild (automation->toValueTree(), nullptr);
        v.appendChild (player->toValueTree(), nullptr);
        v.appendChild (multitrack->toValueTree(), nullptr);
        v.appendChild (uiState.createCopy(), nullptr);
        return v;
    }

    bool Session::saveToFile (const juce::File& f)
    {
        const auto previous = currentFile;
        currentFile = f;   // chemins relatifs des fichiers audio calculés par rapport au nouvel emplacement
        auto xml = toValueTree().createXml();
        currentFile = previous;
        if (xml == nullptr) return false;
        // écriture atomique : fichier temporaire puis remplacement
        juce::TemporaryFile tmp (f);
        if (! xml->writeTo (tmp.getFile())) return false;
        if (! tmp.overwriteTargetFileWithTemporary()) return false;
        currentFile = f;
        dirty.store (false);
        sendChangeMessage();
        return true;
    }

    bool Session::loadFromFile (const juce::File& f, juce::StringArray& errors)
    {
        auto xml = juce::parseXML (f);
        if (xml == nullptr) { errors.add (BAL_TR ("Fichier illisible : ") + f.getFullPathName()); return false; }
        auto v = juce::ValueTree::fromXml (*xml);
        if (! v.hasType ("BALSESSION")) { errors.add (BAL_TR ("Ce n'est pas une session BAL")); return false; }
        const auto previous = currentFile;
        currentFile = f; // permet au lecteur de retrouver les fichiers audio à côté de la session
        const bool ok = loadFromValueTree (v, errors);
        if (ok) dirty.store (false); else currentFile = previous;
        return ok;
    }

    bool Session::loadFromValueTree (const juce::ValueTree& v, juce::StringArray& errors)
    {
        // Ferme les éditeurs, vide la session
        for (auto& r : getAllRacksOrdered())
            for (auto& s : r->getSlots()) s->showEditor (false);
        for (auto& r : getAllRacksOrdered())
            for (auto& e : engines) e->removeRack (r->getId());
        {
            const juce::ScopedLock sl (racksLock);
            racks.clear();
        }
        snapshots.clear();
        currentSnapshot = -1;
        {
            auto u = v.getChildWithName ("UISTATE");
            uiState = u.isValid() ? u.createCopy() : juce::ValueTree ("UISTATE");
        }

        multitrack->stop();
        // Moteurs : on réutilise ceux dont l'identifiant correspond pour éviter de rouvrir le périphérique
        auto ev = v.getChildWithName ("ENGINES");
        std::vector<std::unique_ptr<AudioEngine>> newEngines;
        for (auto et : ev)
        {
            const int id = et["id"];
            std::unique_ptr<AudioEngine> e;
            for (auto& old : engines) if (old && old->getId() == id) { e = std::move (old); break; }
            if (e == nullptr)
            {
                e = std::make_unique<AudioEngine> (id);
                std::unique_ptr<juce::XmlElement> dev;
                if (et.hasProperty ("device")) dev = juce::parseXML (et["device"].toString());
                const auto err = e->initialise (dev.get());
                if (err.isNotEmpty()) errors.add (et["name"].toString() + " : " + err);
                else if (e->lastOpenNote.isNotEmpty()) errors.add (et["name"].toString() + " : " + e->lastOpenNote);
            }
            if (! e->isDeviceOpen() || e->loadedDeviceState.isEmpty()) e->loadedDeviceState = et["device"].toString();
            if (! e->hasEverOpened())
            {
                e->expectedDevice = et["expectedDevice"].toString();
                e->expectedIns = juce::StringArray::fromLines (et["expectedIns"].toString());
                e->expectedOuts = juce::StringArray::fromLines (et["expectedOuts"].toString());
                e->expectedIns.removeEmptyStrings (false); e->expectedOuts.removeEmptyStrings (false);
            }
            e->name = et.getProperty ("name", "Moteur").toString();
            e->inputTap.store (&timecode);
            e->outputSource.store (player.get());
            e->inputStage.store (multitrack.get());
            newEngines.push_back (std::move (e));
        }
        engines = std::move (newEngines);
        if (engines.empty()) addEngine ("Moteur A");

        for (auto rt : v.getChildWithName ("RACKS"))
        {
            auto* engine = findEngine ((int) rt.getProperty ("engine", 0));
            auto r = Rack::fromValueTree (rt, pluginManager, engine->getSampleRate(), engine->getBlockSize(), errors);
            r->engineId = engine->getId();
            if (r->hadSeparateInputEngine)
                errors.add (BAL_TR ("Rack « ") + r->name + BAL_TR (" » : ses entrées venaient d'un autre moteur ; elles sont maintenant sur « ")
                            + engine->name + BAL_TR (" » (un rack = un moteur). Vérifiez ses entrées."));
            addExistingRack (r);
        }

        loadSnapshotsFrom (v);

        if (timecode.getSource() == TimecodeManager::Source::internal)
        {
            timecode.stop();        // l'horloge de la session précédente ne déclenche pas les cues de celle-ci
            timecode.locate (0.0);
        }
        control->fromValueTree (v.getChildWithName ("CONTROL"));
        timecode.fromValueTree (v.getChildWithName ("TIMECODE"));
        automation->fromValueTree (v.getChildWithName ("AUTOMATION"));
        player->fromValueTree (v.getChildWithName ("PLAYER"));
        multitrack->fromValueTree (v.getChildWithName ("MULTITRACK"));
        if (findEngineExact (multitrack->engineId) == nullptr && ! engines.empty()) multitrack->engineId = engines.front()->getId();
        rebuildBridges();
        resetUndoHistory();
        sendChangeMessage();
        return true;
    }

    void Session::loadSnapshotsFrom (const juce::ValueTree& v)
    {
        snapshots.clear();
        for (auto st : v.getChildWithName ("SNAPSHOTS"))
        {
            Snapshot s;
            s.id = st.getProperty ("id", nextObjectId());
            bumpObjectIdAbove (s.id);
            s.name = st["name"].toString();
            s.recallPluginStates = st.getProperty ("states", true);
            s.notes = st["notes"].toString();
            s.data = st.getChildWithName ("SNAPDATA").createCopy();
            snapshots.push_back (s);
        }
        currentSnapshot = juce::jmin ((int) v.getProperty ("currentSnapshot", -1), (int) snapshots.size() - 1);
    }

    //==========================================================================
    // Annuler / rétablir
    juce::String Session::captureUndoState() const
    {
        auto v = toValueTree();
        for (auto name : { "MULTITRACK", "UISTATE", "CONTROL", "TIMECODE" })
            v.removeChild (v.getChildWithName (name), nullptr);
        for (auto e : v.getChildWithName ("ENGINES"))
            for (auto p : { "device", "expectedDevice", "expectedIns", "expectedOuts" }) e.removeProperty (p, nullptr);
        v.removeProperty ("currentSnapshot", nullptr);
        // les MUTE ne font pas partie de l'historique (Ctrl+Z ne rouvre jamais le son)
        for (auto rt : v.getChildWithName ("RACKS"))
        {
            rt.removeProperty ("mute", nullptr);
            for (auto sv : rt) if (sv.hasType ("SLOT")) { sv.removeProperty ("mute", nullptr); sv.removeProperty ("window", nullptr); }
        }
        if (auto xml = v.createXml()) return xml->toString (juce::XmlElement::TextFormat().singleLine());
        return {};
    }

    void Session::resetUndoHistory()
    {
        undoStates.clear();
        undoStates.push_back (captureUndoState());
        undoPos = 0;
        undoPending = false;
        undoGenSeen = editGeneration.load();
    }

    void Session::flushUndoCheckpoint()
    {
        if (undoPos < 0) { resetUndoHistory(); return; }
        undoGenSeen = editGeneration.load();
        undoPending = false;
        auto st = captureUndoState();
        if (st.isEmpty() || st == undoStates[(size_t) undoPos]) return;
        undoStates.resize ((size_t) undoPos + 1);   // une nouvelle action efface les « rétablir »
        undoStates.push_back (std::move (st));
        undoPos = (int) undoStates.size() - 1;
        // limite : 60 étapes et ~200 Mo de texte (les états de certains plugins sont gros)
        size_t total = 0;
        for (auto& x : undoStates) total += (size_t) x.length();
        while (undoStates.size() > 2 && (undoStates.size() > 60 || total > 200u * 1024u * 1024u))
        {
            total -= (size_t) undoStates.front().length();
            undoStates.erase (undoStates.begin());
            --undoPos;
        }
    }

    bool Session::undo()
    {
        JUCE_ASSERT_MESSAGE_THREAD
        if (undoPending || editGeneration.load() != undoGenSeen) flushUndoCheckpoint();
        if (undoPos <= 0) return false;
        auto from = juce::parseXML (undoStates[(size_t) undoPos]);
        auto to = juce::parseXML (undoStates[(size_t) undoPos - 1]);
        if (from == nullptr || to == nullptr) return false;
        --undoPos;
        applyUndoState (juce::ValueTree::fromXml (*from), juce::ValueTree::fromXml (*to));
        return true;
    }

    bool Session::redo()
    {
        JUCE_ASSERT_MESSAGE_THREAD
        if (undoPending || editGeneration.load() != undoGenSeen) flushUndoCheckpoint();
        if (undoPos + 1 >= (int) undoStates.size()) return false;
        auto from = juce::parseXML (undoStates[(size_t) undoPos]);
        auto to = juce::parseXML (undoStates[(size_t) undoPos + 1]);
        if (from == nullptr || to == nullptr) return false;
        ++undoPos;
        applyUndoState (juce::ValueTree::fromXml (*from), juce::ValueTree::fromXml (*to));
        return true;
    }

    void Session::detachRack (int rackId)
    {
        auto r = findRack (rackId);
        if (r == nullptr) return;
        for (auto& s : r->getSlots()) s->showEditor (false);
        for (auto& e : engines) e->removeRack (rackId);
        const juce::ScopedLock sl (racksLock);
        racks.erase (std::remove (racks.begin(), racks.end(), r), racks.end());
    }

    void Session::applyUndoState (const juce::ValueTree& from, const juce::ValueTree& to)
    {
        lastUndoRebuiltRacks = false;
        juce::StringArray errors;
        // racks de l'état visé (avec leur moteur), dans l'ordre
        struct Target { juce::ValueTree tree; int engineId; };
        std::vector<Target> targets;
        std::map<int, juce::ValueTree> fromRacks;
        for (auto rt : to.getChildWithName ("RACKS"))   if (rt.hasType ("RACK")) targets.push_back ({ rt, (int) rt["engine"] });
        for (auto rt : from.getChildWithName ("RACKS")) if (rt.hasType ("RACK")) fromRacks[(int) rt["id"]] = rt;

        auto structure = [] (const juce::ValueTree& rt)
        {
            juce::String sig;
            sig << (int) rt["channels"] << "|";
            for (auto sv : rt)
                if (sv.hasType ("SLOT"))
                    sig << (int) sv["id"] << ":" << sv["desc"].toString().hashCode64() << ":" << (int) (bool) sv["sandbox"] << ":" << (int) sv["channelMode"] << ";";
            return sig;
        };
        auto pluginState = [] (const juce::ValueTree& sv)
        {
            juce::String st;
            for (auto c : sv) if (! c.hasType ("SLOT")) if (auto x = c.createXml()) st << x->toString (juce::XmlElement::TextFormat().singleLine());
            return st;
        };

        std::set<int> wanted;
        for (auto& t : targets) wanted.insert ((int) t.tree["id"]);
        for (auto& r : getAllRacksOrdered())
            if (wanted.count (r->getId()) == 0) { detachRack (r->getId()); lastUndoRebuiltRacks = true; }

        for (size_t i = 0; i < targets.size(); ++i)
        {
            auto& t = targets[i];
            const int id = (int) t.tree["id"];
            auto cur = findRack (id);
            auto* engine = findEngine (t.engineId);
            if (engine == nullptr) continue;
            const auto fr = fromRacks.count (id) ? fromRacks[id] : juce::ValueTree();
            if (cur != nullptr && fr.isValid() && structure (fr) == structure (t.tree) && cur->engineId == engine->getId())
            {
                // même chaîne : on applique les réglages en place (aucun plugin rechargé, aucun clic)
                cur->name = t.tree["name"].toString();
                cur->inGainDb.store ((float) t.tree.getProperty ("inGain", 0.0f));
                cur->outGainDb.store ((float) t.tree.getProperty ("outGain", 0.0f));
                cur->delayCompensation.store ((bool) t.tree["pdc"]);
                cur->outSourcesFromString (t.tree["outSources"].toString());
                const auto ins = juce::StringArray::fromTokens (t.tree["inputs"].toString(), ",", "");
                const auto outs = juce::StringArray::fromTokens (t.tree["outputs"].toString(), ",", "");
                const auto ex = juce::StringArray::fromTokens (t.tree["extraOutputs"].toString(), ",", "");
                for (int c = 0; c < maxRackChannels; ++c)
                {
                    if (c < ins.size())  cur->inputMap[(size_t) c].store (ins[c].getIntValue());
                    if (c < outs.size()) cur->outputMap[(size_t) c].store (outs[c].getIntValue());
                    cur->extraOutputs[(size_t) c].store (c < ex.size() ? (juce::uint64) ex[c].getHexValue64() : 0);
                }
                for (auto sv : t.tree)
                {
                    if (! sv.hasType ("SLOT")) continue;
                    auto slot = cur->findSlotById ((int) sv["id"]);
                    if (slot == nullptr) continue;
                    auto settings = sv.createCopy();
                    settings.setProperty ("mute", slot->mute.load(), nullptr);   // jamais de dé-mute par Ctrl+Z
                    slot->applySettings (settings);
                    slot->applyRouting (sv, cur->getNumChannels());
                    auto fsv = fr.getChildWithProperty ("id", sv["id"]);
                    if (! fsv.isValid() || pluginState (fsv) != pluginState (sv)) slot->applyPluginState (sv);
                }
                if (cur->hasCustomRouting()) cur->ensureRoutingBuffers();
            }
            else
            {
                // chaîne différente (plugin ajouté / retiré / déplacé) : on reconstruit ce rack, même id
                const bool wasMuted = cur != nullptr ? cur->mute.load() : true;
                auto r = Rack::fromValueTree (t.tree, pluginManager, engine->getSampleRate(), engine->getBlockSize(), errors);
                r->engineId = engine->getId();
                r->mute.store (wasMuted);   // rack recréé : MUTE conservé, ou MUTE par sécurité s'il avait été supprimé
                if (cur != nullptr)
                {
                    for (auto& ns : r->getSlots())   // MUTE des plugins conservés tels quels
                        if (auto os = cur->findSlotById (ns->getId())) ns->mute.store (os->mute.load());
                    detachRack (id);
                }
                addExistingRack (r);
                lastUndoRebuiltRacks = true;
            }
            moveRack (id, (int) i);
        }

        // snapshots, automation, lecteur
        auto sameXml = [] (const juce::ValueTree& a, const juce::ValueTree& b) { return a.isEquivalentTo (b); };
        if (! sameXml (from.getChildWithName ("SNAPSHOTS"), to.getChildWithName ("SNAPSHOTS")))
        {
            const int cur = currentSnapshot;
            const auto before = snapshotIds();
            loadSnapshotsFrom (to);
            const int found = juce::isPositiveAndBelow (cur, (int) before.size()) ? indexOfSnapshotId (before[(size_t) cur]) : -1;
            currentSnapshot = found >= 0 ? found : juce::jmin (cur, (int) snapshots.size() - 1);
            control->followObjects (ControlTarget::Type::snapshotRecall, before, snapshotIds());
        }
        if (! sameXml (from.getChildWithName ("AUTOMATION"), to.getChildWithName ("AUTOMATION")))
            automation->fromValueTree (to.getChildWithName ("AUTOMATION"));
        if (! sameXml (from.getChildWithName ("PLAYER"), to.getChildWithName ("PLAYER")))
            player->applyUndoState (to.getChildWithName ("PLAYER"));

        control->reconcileTargets();
        for (auto& e : errors) notify (e);
        rebuildBridges();
        dirty.store (true);
        undoGenSeen = editGeneration.load();
        undoPending = false;
        sendChangeMessage();
    }

    void Session::newSession()
    {
        juce::StringArray errors;
        juce::ValueTree v ("BALSESSION");
        juce::ValueTree ev ("ENGINES");
        juce::ValueTree et ("ENGINE");
        et.setProperty ("id", engines.empty() ? 0 : engines.front()->getId(), nullptr);
        et.setProperty ("name", "Moteur A", nullptr);
        ev.appendChild (et, nullptr);
        v.appendChild (ev, nullptr);
        loadFromValueTree (v, errors);   // session vide : aucun rack par défaut
        currentFile = juce::File();
        dirty.store (false);
    }

    void Session::pollEditorMovements()
    {
        const double tcNow = timecode.getPositionSeconds();
        const bool running = timecode.isRunning();
        const double nowMs = juce::Time::getMillisecondCounterHiRes();
        auto& fifo = PluginRunner::userEventFifo();
        const auto rd = fifo.read (fifo.getNumReady());
        auto handle = [&] (const PluginRunner::UserParamEvent& e)
        {
            for (auto& r : getAllRacksOrdered())
                for (auto& s : r->getSlots())
                    if (s->getRunner (0) == e.runner)
                    {
                        ControlTarget t; t.type = ControlTarget::Type::slotParam; t.slotId = s->getId(); t.param = e.index;
                        lastTouchedTarget = t;
                        markDirty();   // réglage fait dans l'interface du plugin : annulable
                        if (running) automation->targetChangedAt (t, e.value, tcNow - (nowMs - e.timeMs) * 0.001);
                        return;
                    }
        };
        for (int i = 0; i < rd.blockSize1; ++i) handle (PluginRunner::userEvents()[(size_t) (rd.startIndex1 + i)]);
        for (int i = 0; i < rd.blockSize2; ++i) handle (PluginRunner::userEvents()[(size_t) (rd.startIndex2 + i)]);

        // plugins en sandbox : leur éditeur est dans un autre process, on suit le « dernier touché »
        for (auto& r : getAllRacksOrdered())
            for (auto& s : r->getSlots())
                if (s->isSandboxed())
                    if (auto* run = s->getRunner (0))
                    {
                        juce::uint32 c = 0;
                        const int idx = run->getLastTouchedParameter (c);
                        auto& last = sandboxTouchCounters[run];
                        if (idx >= 0 && c != last)
                        {
                            last = c;
                            ControlTarget t; t.type = ControlTarget::Type::slotParam; t.slotId = s->getId(); t.param = idx;
                            lastTouchedTarget = t;
                            markDirty();
                            if (running) automation->targetChangedAt (t, run->getParameterValue (idx), tcNow);
                        }
                    }
    }

    juce::String Session::describeValue (const ControlTarget& t, float v) const
    {
        using T = ControlTarget::Type;
        switch (t.type)
        {
            case T::slotParam:
                if (auto s = findSlot (t.slotId)) if (auto* r = s->getRunner()) return r->getParameterTextFor (t.param, v);
                return juce::String (juce::roundToInt (v * 100.0f)) + " %";
            case T::slotInGain: case T::slotOutGain: case T::rackInGain: case T::rackOutGain:
                return juce::String (ControlTarget::normToGainDb (v), 1) + " dB";
            case T::slotMix: return juce::String (juce::roundToInt (v * 100.0f)) + " %";
            case T::slotBypass: case T::slotMute: case T::slotSolo: case T::rackMute:
                return v >= 0.5f ? "ON" : "OFF";
            default: return juce::String (juce::roundToInt (v * 100.0f)) + " %";
        }
    }

    void Session::retargetAutomation (const PluginSlot& oldSlot, const PluginSlot& newSlot)
    {
        const juce::ScopedLock sl (automation->lock);
        for (auto& l : automation->lanes)
        {
            if (l.target.slotId != oldSlot.getId()) continue;
            if (l.target.type == ControlTarget::Type::slotParam)
            {
                const auto name = oldSlot.getParameterName (l.target.param);
                int found = -1;
                for (int i = 0; i < newSlot.getNumParameters(); ++i) if (newSlot.getParameterName (i) == name) { found = i; break; }
                if (found < 0) continue;   // paramètre absent du nouveau plugin : la piste reste sur l'ancien (supprimée avec lui)
                l.target.param = found;
            }
            l.target.slotId = newSlot.getId();
        }
        // commandes MIDI / OSC / clavier : même principe
        auto follow = [&] (auto& list)
        {
            for (auto& m : list)
            {
                if (m.target.slotId != oldSlot.getId()) continue;
                if (m.target.type == ControlTarget::Type::slotParam)
                {
                    const auto name = oldSlot.getParameterName (m.target.param);
                    int found = -1;
                    for (int i = 0; i < newSlot.getNumParameters(); ++i) if (newSlot.getParameterName (i) == name) { found = i; break; }
                    if (found < 0) continue;
                    m.target.param = found;
                }
                m.target.slotId = newSlot.getId();
            }
        };
        follow (control->midiMappings); follow (control->oscMappings); follow (control->keyMappings);
    }

    //==========================================================================
    juce::File Session::getPresetFolder()
    {
        auto d = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("BAL").getChildFile ("Presets");
        d.createDirectory();
        return d;
    }

    juce::Array<juce::File> Session::listPresets()
    {
        auto files = getPresetFolder().findChildFiles (juce::File::findFiles, true, "*.balrack");
        std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b) { return a.getFileName().compareNatural (b.getFileName()) < 0; });
        return files;
    }

    namespace
    {
        // les identifiants internes ne sont pas gardés : chaque chargement crée de nouveaux slots / racks
        void stripIds (juce::ValueTree v)
        {
            v.removeProperty ("id", nullptr);
            for (auto c : v) stripIds (c);
        }

        juce::String mapSources (const juce::String& list, const std::map<int, int>& ids, int rackInput)
        {
            juce::StringArray out;
            for (auto& t : juce::StringArray::fromTokens (list, ",", ""))
            {
                const int id = t.trim().getIntValue();
                if (id == -1) out.add (juce::String (rackInput));
                else if (auto it = ids.find (id); it != ids.end()) out.add (juce::String (it->second));
            }
            return out.joinIntoString (",");
        }

        void remapPatch (juce::ValueTree v, const std::map<int, int>& ids, int rackInput)
        {
            for (auto c : v) if (c.hasProperty ("sources")) c.setProperty ("sources", mapSources (c["sources"].toString(), ids, rackInput), nullptr);
            if (v.hasProperty ("outSources")) v.setProperty ("outSources", mapSources (v["outSources"].toString(), ids, rackInput), nullptr);
        }

        /** Preset écrit : le patch libre désigne les plugins par leur rang (1, 2…) dans le preset. */
        void patchToRefs (juce::ValueTree v)
        {
            std::map<int, int> refs;
            int k = 0;
            for (auto c : v) if (c.hasType ("SLOT")) { refs[(int) c["id"]] = ++k; c.setProperty ("ref", k, nullptr); }
            remapPatch (v, refs, -1);
        }

        /** Preset relu : nouveaux identifiants, patch libre rebranché sur eux. rackInput = d'où vient l'entrée. */
        void refsToPatch (juce::ValueTree v, int rackInput)
        {
            std::map<int, int> ids;
            for (auto c : v)
                if (c.hasType ("SLOT"))
                {
                    const int id = nextObjectId();
                    c.setProperty ("id", id, nullptr);
                    if (c.hasProperty ("ref")) ids[(int) c["ref"]] = id;
                }
            remapPatch (v, ids, rackInput);
        }

        bool writePreset (const juce::ValueTree& content, const juce::String& kind, const juce::File& file)
        {
            juce::ValueTree p ("BALPRESET");
            p.setProperty ("kind", kind, nullptr);
            p.setProperty ("version", BAL_VERSION_STRING, nullptr);
            p.appendChild (content, nullptr);
            if (auto xml = p.createXml()) return xml->writeTo (file);
            return false;
        }
    }

    bool Session::saveRackPreset (const Rack& rack, const juce::File& file)
    {
        auto v = rack.toValueTree (true);
        patchToRefs (v);
        stripIds (v);
        return writePreset (v, "rack", file);
    }

    bool Session::saveChainPreset (const Rack& rack, const std::vector<int>& slotIds, const juce::File& file)
    {
        juce::ValueTree chain ("CHAIN");
        chain.setProperty ("channels", rack.getNumChannels(), nullptr);
        for (auto& s : rack.getSlots())
            if (std::find (slotIds.begin(), slotIds.end(), s->getId()) != slotIds.end())
                chain.appendChild (s->toValueTree (true), nullptr);
        patchToRefs (chain);
        stripIds (chain);
        return writePreset (chain, "chain", file);
    }

    std::shared_ptr<Rack> Session::addRackFromPreset (const juce::File& file, int engineId, juce::StringArray& errors)
    {
        auto xml = juce::parseXML (file);
        if (xml == nullptr) { errors.add (BAL_TR ("Preset illisible : ") + file.getFileName()); return nullptr; }
        auto p = juce::ValueTree::fromXml (*xml);
        auto rv = p.getChildWithName ("RACK");
        if (! rv.isValid())
        {
            // preset de chaîne : nouveau rack avec ses plugins
            auto r = addRack (engineId, file.getFileNameWithoutExtension(), (int) p.getChildWithName ("CHAIN").getProperty ("channels", 2));
            if (r != nullptr) insertChainPreset (r->getId(), -1, file, errors);
            return r;
        }
        auto* engine = findEngine (engineId);
        if (engine == nullptr) return nullptr;
        rv = rv.createCopy();
        stripIds (rv);
        refsToPatch (rv, -1);
        auto r = Rack::fromValueTree (rv, pluginManager, engine->getSampleRate(), engine->getBlockSize(), errors);
        r->name = file.getFileNameWithoutExtension();
        r->engineId = engine->getId();
        r->inputEngineId.store (0);
        r->mute.store (true);              // comme tout nouveau rack : muté (anti-larsen)
        addExistingRack (r);
        rebuildBridges();
        markDirty();
        sendChangeMessage();
        return r;
    }

    int Session::insertChainPreset (int rackId, int index, const juce::File& file, juce::StringArray& errors)
    {
        auto rack = findRack (rackId);
        auto xml = juce::parseXML (file);
        if (rack == nullptr || xml == nullptr) { errors.add (BAL_TR ("Preset illisible : ") + file.getFileName()); return 0; }
        auto p = juce::ValueTree::fromXml (*xml);
        auto src = p.getChildWithName ("CHAIN");
        if (! src.isValid()) src = p.getChildWithName ("RACK");
        int n = 0;
        int at = index < 0 ? rack->getNumSlots() : index;
        src = src.createCopy();
        stripIds (src);
        const auto previous = rack->getSlot (at - 1);
        refsToPatch (src, previous != nullptr ? previous->getId() : -1);   // l'entrée du preset = ce qui précède
        for (auto sv : src)
        {
            if (! sv.hasType ("SLOT")) continue;
            juce::String err;
            auto slot = PluginSlot::fromValueTree (sv, pluginManager, rack->getNumChannels(), rack->getSampleRate(), rack->getBlockSize(), err);
            if (err.isNotEmpty()) errors.add (err);
            rack->insertSlot (at++, slot);
            ++n;
        }
        if (rack->hasCustomRouting()) rack->ensureRoutingBuffers();
        markDirty();
        sendChangeMessage();
        return n;
    }

    void Session::setEditorsLocked (bool locked)
    {
        PluginWindow::editLocked.store (locked);
        for (auto& r : getAllRacksOrdered())
            for (auto& s : r->getSlots())
                for (int i = 0; s->getRunner (i) != nullptr; ++i) s->getRunner (i)->setEditorLocked (locked);
    }

    std::map<int, juce::StringArray> Session::getChannelUse (int engineId, bool outputs) const
    {
        std::map<int, juce::StringArray> use;
        auto add = [&] (int ch, const juce::String& who) { if (ch >= 0 && ch < 64) use[ch].addIfNotAlreadyThere (who); };
        for (auto& r : getAllRacksOrdered())
        {
            const auto who = "Rack " + r->name;
            for (int c = 0; c < r->getNumChannels(); ++c)
            {
                if (outputs && r->engineId == engineId)
                {
                    const auto m = r->getOutputMask (c);
                    for (int b = 0; b < 64; ++b) if (m & ((juce::uint64) 1 << b)) add (b, who);
                }
                if (! outputs && r->getInputEngineId() == engineId) add (r->inputMap[(size_t) c].load(), who);
            }
        }
        if (outputs)
        {
            auto* e = findEngine (engineId);
            auto cueUse = [&] (const AudioCue& c, const juce::String& who)
            {
                if (findEngine (c.engineId) != e) return;
                for (auto o : c.outputs) add (o, who);
            };
            for (size_t i = 0; i < player->cues.size(); ++i) cueUse (*player->cues[i], "Cue " + juce::String ((int) i + 1) + " " + player->cues[i]->name);
            for (auto& p : player->pads) if (p) cueUse (*p, "Pad " + juce::String (p->padIndex + 1));
        }
        return use;
    }

    juce::StringArray Session::getPlannedChannelNames (const AudioEngine& e, bool outputs) const
    {
        const auto actual = outputs ? e.getOutputChannelNames() : e.getInputChannelNames();
        const auto& expected = outputs ? e.expectedOuts : e.expectedIns;
        const bool open = e.isDeviceOpen();
        int maxUsed = -1;
        for (auto& u : getChannelUse (e.getId(), outputs)) maxUsed = juce::jmax (maxUsed, u.first);
        int n = juce::jmax (actual.size(), maxUsed + 1);
        if (! open) n = juce::jmax (n, expected.size(), 8);   // préparation : canaux de la carte prévue (8 au minimum)
        juce::StringArray names;
        for (int i = 0; i < n; ++i)
        {
            if (i < actual.size()) { names.add (actual[i]); continue; }
            const auto base = i < expected.size() ? expected[i] : juce::String();
            names.add ((base.isNotEmpty() ? base + " " : juce::String()) + (open ? BAL_TR ("(absente)") : BAL_TR ("(prévue)")));
        }
        return names;
    }

    juce::StringArray Session::getMissingChannels (const AudioEngine& e, juce::StringArray* users) const
    {
        juce::StringArray missing;
        if (! e.isDeviceOpen()) return missing;
        for (bool outputs : { false, true })
        {
            const int have = outputs ? e.getOutputChannelNames().size() : e.getInputChannelNames().size();
            for (auto& u : getChannelUse (e.getId(), outputs))
                if (u.first >= have)
                {
                    missing.add ((outputs ? "Out " : "In ") + juce::String (u.first + 1));
                    if (users != nullptr) for (auto& w : u.second) users->addIfNotAlreadyThere (w);
                }
        }
        return missing;
    }

    std::vector<Session::EngineAlert> Session::getEngineAlerts() const
    {
        std::vector<EngineAlert> v;
        for (auto& e : engines)
        {
            const auto h = e->getLastHealth();
            const bool split = engineHasSplitDevices (e->getId());
            if (! e->hasEverOpened() && ! e->isDeviceOpen())
            {
                // jamais de carte ouverte depuis le lancement : mode préparation (tout reste éditable)
                EngineAlert a { e->getId(), e->name, h.state, {}, false };
                a.kind = EngineAlert::Kind::preparation;
                a.message = e->expectedDevice.isNotEmpty()
                              ? BAL_TR ("carte prévue « ") + e->expectedDevice + BAL_TR (" » (") + juce::String (e->expectedIns.size()) + " in / "
                                  + juce::String (e->expectedOuts.size()) + BAL_TR (" out) absente : tout reste éditable, le routage est conservé")
                              : BAL_TR ("aucune carte son : tout reste éditable, le routage prévu est conservé");
                v.push_back (a);
                continue;
            }
            if (h.state == AudioEngine::Health::ok)
            {
                juce::StringArray users;
                const auto missing = getMissingChannels (*e, &users);
                if (! missing.isEmpty())
                {
                    EngineAlert a { e->getId(), e->name, AudioEngine::Health::unstable, {}, false };
                    a.kind = EngineAlert::Kind::missingChannels;
                    a.message = missing.joinIntoString (", ") + BAL_TR (" absente(s) de la carte actuelle — utilisée(s) par : ")
                                + users.joinIntoString (", ");
                    v.push_back (a);
                }
            }
            if (h.state != AudioEngine::Health::ok) v.push_back ({ e->getId(), e->name, h.state, h.message, false });
            else if (split)
                v.push_back ({ e->getId(), e->name, AudioEngine::Health::unstable,
                               (BAL_TR ("entrée et sortie sur deux périphériques différents, sans horloge commune : risque de décrochages. ") + BAL_TR ("Choisissez la même carte en entrée et en sortie (ou un périphérique agrégé) dans Réglages audio.")), false });
        }
        return v;
    }

    juce::File Session::getAutosaveFile()
    {
        return (autosaveDirOverride != juce::File() ? autosaveDirOverride : PluginManager::getSettingsDirectory()).getChildFile ("autosave.bal");
    }

    juce::File Session::getAutosavePreviousFile()
    {
        return (autosaveDirOverride != juce::File() ? autosaveDirOverride : PluginManager::getSettingsDirectory()).getChildFile ("autosave-precedente.bal");
    }

    bool Session::autosaveNow (bool force)
    {
        auto v = toValueTree();
        v.setProperty ("autosaveOf", currentFile.getFullPathName(), nullptr);
        v.setProperty ("autosaveDirty", dirty.load(), nullptr);
        auto xml = v.createXml();
        if (xml == nullptr) return false;
        const auto text = xml->toString();
        const auto hash = text.hashCode64();
        const auto target = getAutosaveFile();
        if (! force && hash == lastAutosaveHash && target.existsAsFile()) return true;

        target.getParentDirectory().createDirectory();
        juce::TemporaryFile tmp (target);
        if (! tmp.getFile().replaceWithText (text, false, false, "\n")) return false;
        if (target.existsAsFile()) target.copyFileTo (getAutosavePreviousFile());
        if (! tmp.overwriteTargetFileWithTemporary()) return false;
        lastAutosaveHash = hash;
        return true;
    }

    bool Session::restoreAutosave (const juce::File& f, juce::StringArray& errors, juce::String& info)
    {
        auto xml = juce::parseXML (f);
        if (xml == nullptr) return false;
        auto v = juce::ValueTree::fromXml (*xml);
        if (! v.hasType ("BALSESSION")) return false;
        const auto previous = currentFile;
        const juce::String origin = v["autosaveOf"].toString();
        currentFile = origin.isNotEmpty() ? juce::File (origin) : juce::File();
        if (! loadFromValueTree (v, errors)) { currentFile = previous; return false; }
        const bool wasDirty = (bool) v["autosaveDirty"];
        dirty.store (wasDirty);
        info = BAL_TR ("Session reprise telle qu'elle était (sauvegarde automatique du ")
             + f.getLastModificationTime().toString (true, true, false, true) + ")"
             + (wasDirty ? BAL_TR (" — modifications non enregistrées restaurées") : juce::String());
        lastAutosaveHash = 0;
        return true;
    }

    void Session::panic()
    {
        if (player) player->stopAll (0.0);
        if (multitrack) multitrack->stop();
        int n = 0;
        for (auto& r : getAllRacksOrdered()) { r->panic(); ++n; }
        notify (BAL_TR ("PANIC : sons coupés, réverbs et delays vidés (") + juce::String (n) + BAL_TR (" rack(s))"));
    }

    void Session::notify (const juce::String& message)
    {
        const juce::ScopedLock sl (notifLock);
        notifications.add (juce::Time::getCurrentTime().toString (false, true, true, true) + "  " + message);
    }

    juce::StringArray Session::consumeNotifications()
    {
        const juce::ScopedLock sl (notifLock);
        auto n = notifications;
        notifications.clear();
        return n;
    }

    void Session::resetInvalidPlugins()
    {
        // plugin qui a sorti un signal invalide (NaN) : court-circuité par le thread audio, remis à zéro ici ;
        // s'il recommence aussitôt, il reste court-circuité 5 s avant le nouvel essai
        for (auto& r : getAllRacksOrdered())
            for (auto& s : r->getSlots())
            {
                if (! s->needsReset()) continue;
                const double now = juce::Time::getMillisecondCounterHiRes();
                const auto it = lastInvalidReset.find (s->getId());
                if (it != lastInvalidReset.end() && now - it->second < 5000.0) continue;
                lastInvalidReset[s->getId()] = now;
                const Rack::ScopedSuspend suspend (*r);
                s->resetRunners();
                notify (BAL_TR ("Plugin « ") + s->getName() + BAL_TR (" » (") + r->name + BAL_TR (") : signal invalide, plugin remis à zéro"));
            }
    }

    void Session::timerCallback()
    {
        // libération différée des anciennes listes (jamais sur le thread audio)
        for (auto& e : engines) e->collectGarbage();
        if (player) player->collectGarbage();
        if (computeBridgeSignature() != bridgeSignature) rebuildBridges();
        // latence des ponts d'horloge (la consigne s'adapte à la gigue) : publiée pour l'affichage / la compensation
        for (auto& r : getAllRacksOrdered())
        {
            const int src = r->inputEngineId.load();
            if (src == 0 || src == r->engineId) continue;
            if (auto* ed = findEngineExact (r->engineId))
                for (auto& b : ed->inBridges.get())
                    if (b->getSourceId() == src) { r->bridgeLatency.store (b->getLatencySamples()); break; }
        }

        for (auto& r : getAllRacksOrdered())
            for (auto& s : r->getSlots())
            {
                s->syncDualMono();
                if (auto* run = s->getRunner())
                {
                    const int c = run->getCrashCount();
                    auto& last = lastCrashCounts[s->getId()];
                    if (c > last)
                        notify (BAL_TR ("CRASH plugin « ") + s->getName() + BAL_TR (" » (") + r->name + BAL_TR (") : signal en direct, relance automatique"));
                    last = c;
                }
            }

        resetInvalidPlugins();

        // surveillance des moteurs audio
        if (++healthCounter >= 3)
        {
            healthCounter = 0;
            for (auto& e : engines)
            {
                const auto h = e->checkHealth();
                if (const auto n = e->takeNotice(); n.isNotEmpty()) notify (e->name + " : " + n);
                auto& last = lastEngineHealth[e->getId()];
                if (h.state != last)
                {
                    if (h.state == AudioEngine::Health::disconnected) notify (BAL_TR ("ALERTE ") + e->name + " : " + h.message);
                    else if (h.state == AudioEngine::Health::unstable) notify (BAL_TR ("Attention ") + e->name + " : " + h.message);
                    else notify (e->name + BAL_TR (" : audio rétabli"));
                    last = h.state;
                    sendChangeMessage();
                }
            }
        }

        // Historique d'annulation : un point de retour 0,5 s après la dernière modification
        {
            const auto g = editGeneration.load();
            const double now = juce::Time::getMillisecondCounterHiRes();
            if (g != undoGenSeen) { undoGenSeen = g; undoLastEditMs = now; undoPending = true; }
            else if (undoPending && now - undoLastEditMs > 500.0) flushUndoCheckpoint();
        }

        // Routage : canaux utilisés absents de la carte ouverte (arrivée sur le lieu avec une autre carte)
        if (healthCounter % 10 == 0)
        {
            juce::String sig;
            for (auto& e : engines) sig << e->getId() << ":" << getMissingChannels (*e).joinIntoString (",") << ";";
            if (sig != lastMissingSig)
            {
                lastMissingSig = sig;
                for (auto& e : engines)
                {
                    juce::StringArray users;
                    const auto m = getMissingChannels (*e, &users);
                    if (! m.isEmpty())
                        notify (BAL_TR ("ATTENTION ") + e->name + " : " + m.joinIntoString (", ") + BAL_TR (" absente(s) de la carte actuelle — utilisée(s) par : ")
                                + users.joinIntoString (", "));
                }
            }
        }

        // Sauvegarde automatique (fichier de secours, n'écrase jamais la session) :
        // 3 s après une modification ou un changement de vue, et toutes les 30 s pour les réglages
        // faits dans les interfaces des plugins (qui ne marquent pas toujours la session modifiée).
        {
            const bool d = dirty.load();
            const auto ui = uiState.toXmlString();
            if (d != lastDirtySeen || ui != lastUiStateSeen)
            {
                lastDirtySeen = d; lastUiStateSeen = ui;
                if (autosaveSoon < 0) autosaveSoon = 30;
            }
            if (autosaveSoon >= 0 && --autosaveSoon < 0) { autosaveNow(); autosaveCounter = 0; }
            if (++autosaveCounter >= 300) { autosaveCounter = 0; autosaveNow(); }
        }
    }
}
