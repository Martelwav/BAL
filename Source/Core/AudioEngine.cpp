#include "AudioEngine.h"
#include "AudioPlayer.h"

namespace bal
{
    AudioEngine::AudioEngine (int i) : id (i > 0 ? i : nextObjectId())
    {
        if (i > 0) bumpObjectIdAbove (i);
        deviceManager.addChangeListener (this);
    }

    AudioEngine::~AudioEngine()
    {
        deviceManager.removeChangeListener (this);
        deviceManager.removeAudioCallback (this);
        deviceManager.closeAudioDevice();
    }

    juce::String AudioEngine::initialise (const juce::XmlElement* savedState)
    {
        auto err = deviceManager.initialise (64, 64, savedState, true);
        deviceManager.addAudioCallback (this);
        lastError = err;
        return err;
    }

    std::unique_ptr<juce::XmlElement> AudioEngine::saveDeviceState() const
    {
        return deviceManager.createStateXml();
    }

    void AudioEngine::addRack (std::shared_ptr<Rack> rack)
    {
        rack->engineId = id;
        if (auto* dev = deviceManager.getCurrentAudioDevice())
            rack->prepare (dev->getCurrentSampleRate(), dev->getCurrentBufferSizeSamples());
        racks.modify ([&] (auto& l) { l.push_back (std::move (rack)); });
    }

    void AudioEngine::removeRack (int rackId)
    {
        racks.modify ([&] (auto& l)
        {
            l.erase (std::remove_if (l.begin(), l.end(), [&] (auto& r) { return r->getId() == rackId; }), l.end());
        });
        // Attendre la fin du bloc audio en cours : un rack ne doit jamais être traité par deux moteurs
        // à la fois (changement de moteur), ni détruit pendant qu'il joue.
        racks.waitForReaders (500);
    }

    bool AudioEngine::hasRack (int rackId) const
    {
        for (auto& r : racks.get()) if (r->getId() == rackId) return true;
        return false;
    }

    void AudioEngine::collectGarbage()
    {
        racks.collect();
        outBridges.collect();
        inBridges.collect();
        for (auto& r : racks.get()) r->collectGarbage();
    }

    std::vector<std::shared_ptr<Rack>> AudioEngine::getRacks() const
    {
        return racks.get();
    }

    bool AudioEngine::isDeviceOpen() const
    {
        auto* d = deviceManager.getCurrentAudioDevice();
        return d != nullptr && d->isOpen();
    }

    int AudioEngine::getNumInputChannels() const  { return numInputs.load(); }
    int AudioEngine::getNumOutputChannels() const { return numOutputs.load(); }

    juce::StringArray AudioEngine::getInputChannelNames() const
    {
        juce::StringArray names;
        if (auto* d = deviceManager.getCurrentAudioDevice())
        {
            auto all = d->getInputChannelNames();
            auto active = d->getActiveInputChannels();
            for (int i = 0; i < all.size(); ++i) if (active[i]) names.add (all[i]);
        }
        return names;
    }

    juce::StringArray AudioEngine::getOutputChannelNames() const
    {
        juce::StringArray names;
        if (auto* d = deviceManager.getCurrentAudioDevice())
        {
            auto all = d->getOutputChannelNames();
            auto active = d->getActiveOutputChannels();
            for (int i = 0; i < all.size(); ++i) if (active[i]) names.add (all[i]);
        }
        return names;
    }

    juce::String AudioEngine::getDeviceDescription() const
    {
        if (auto* d = deviceManager.getCurrentAudioDevice())
            return d->getTypeName() + BAL_TR (" — ") + d->getName() + "  " + juce::String (d->getCurrentSampleRate() / 1000.0, 1)
                   + " kHz / " + juce::String (d->getCurrentBufferSizeSamples()) + BAL_TR (" éch. (")
                   + juce::String (1000.0 * d->getCurrentBufferSizeSamples() / d->getCurrentSampleRate(), 1) + " ms)";
        return BAL_TR ("Aucun périphérique");
    }

    int AudioEngine::getDeviceLatencySamples() const
    {
        if (auto* d = deviceManager.getCurrentAudioDevice())
            return d->getInputLatencyInSamples() + d->getOutputLatencyInSamples();
        return 0;
    }

    float AudioEngine::getRacksCpuLoad() const
    {
        float total = 0.0f;
        for (auto& r : getRacks()) total += r->cpuLoad.load();
        return total;
    }

    int AudioEngine::getXRunCount() const
    {
        if (auto* d = deviceManager.getCurrentAudioDevice()) return d->getXRunCount();
        return 0;
    }

    void AudioEngine::audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const* out, int numOut,
                                                        int n, const juce::AudioIODeviceCallbackContext&)
    {
        juce::ScopedNoDenormals noDenormals;
        callbackCount.fetch_add (1, std::memory_order_relaxed);
        for (int c = 0; c < numOut; ++c)
            if (out[c] != nullptr) juce::FloatVectorOperations::clear (out[c], n);

        // multipiste : enregistre les entrées réelles, ou les remplace par la relecture (balance virtuelle)
        if (auto* stage = inputStage.load (std::memory_order_acquire); stage != nullptr && n <= virtualInputs.getNumSamples())
        {
            const int nv = juce::jmax (juce::jmin (numIn, 64), 64);
            for (int c = 0; c < 64; ++c) virtualPtrs[(size_t) c] = virtualInputs.getWritePointer (c);
            if (stage->processInputs (id, in, numIn, virtualPtrs.data(), nv, out, numOut, n))
            {
                in = virtualPtrs.data();
                numIn = juce::jmax (numIn, nv);
            }
        }

        for (int c = 0; c < juce::jmin (numIn, 64); ++c)
            if (in[c] != nullptr) deviceInMeters[c].push (in[c], n);

        // entrées de ce moteur -> autres moteurs (ponts d'horloge)
        {
            const RcuList<ClockBridge>::ReadScope ob (outBridges);
            for (auto& b : *ob) b->write (in, numIn, n);
        }

        if (auto* tap = inputTap.load (std::memory_order_acquire))
            tap->audioInputReceived (id, in, numIn, n, sampleRate.load (std::memory_order_relaxed));

        // entrées des autres moteurs, recalées sur l'horloge de ce périphérique
        const RcuList<ClockBridge>::ReadScope ib (inBridges);
        RemoteInputs remote;
        for (auto& b : *ib)
        {
            if (remote.count >= RemoteInputs::maxSources) break;
            b->read (n);
            const int k = remote.count++;
            remote.engineIds[k] = b->getSourceId();
            remote.channels[k] = b->getOutput();
            remote.numChannels[k] = b->getNumChannels();
            remote.latency[k] = b->getLatencySamples();
        }

        {
            const RcuList<Rack>::ReadScope rl (racks);
            for (auto& r : *rl)
                r->process (in, numIn, out, numOut, n, remote.count > 0 ? &remote : nullptr);
        }

        if (auto* src = outputSource.load (std::memory_order_acquire))
            src->renderOutput (id, out, numOut, n, sampleRate.load (std::memory_order_relaxed));

        for (int c = 0; c < juce::jmin (numOut, 64); ++c)
            if (out[c] != nullptr) deviceOutMeters[c].push (out[c], n);
    }

    void AudioEngine::audioDeviceAboutToStart (juce::AudioIODevice* dev)
    {
        sampleRate.store (dev->getCurrentSampleRate());
        blockSize.store (dev->getCurrentBufferSizeSamples());
        numInputs.store (dev->getActiveInputChannels().countNumberOfSetBits());
        numOutputs.store (dev->getActiveOutputChannels().countNumberOfSetBits());

        // Les racks dont la fréquence ou la taille de bloc a changé passent en sec, puis sont
        // re-préparés sur le thread message (les plugins ne doivent pas être préparés ici).
        std::weak_ptr<int> alive (aliveToken);
        juce::MessageManager::callAsync ([this, alive] { if (! alive.expired()) prepareRacksOnMessageThread(); });
    }

    void AudioEngine::prepareRacksOnMessageThread()
    {
        const double sr = sampleRate.load();
        const int bs = blockSize.load();
        for (auto& r : getRacks())
            if (r->getSampleRate() != sr || r->getBlockSize() != juce::jmin (bs, maxBlockSize))
                r->prepare (sr, bs);
        sendChangeMessage();
    }

    void AudioEngine::audioDeviceStopped() {}

    void AudioEngine::audioDeviceError (const juce::String& message)
    {
        lastError = message;
        deviceErrorFlag.store (true);
    }

    AudioEngine::HealthReport AudioEngine::checkHealth()
    {
        const double now = juce::Time::getMillisecondCounterHiRes();
        HealthReport r;
        auto* dev = deviceManager.getCurrentAudioDevice();

        const auto cb = callbackCount.load();
        if (cb != lastSeenCallbacks) { lastSeenCallbacks = cb; lastCallbackProgressMs = now; }

        const bool open = dev != nullptr && dev->isOpen() && dev->isPlaying();
        const bool silent = open && now - lastCallbackProgressMs > 600.0;   // plus aucun bloc audio

        if (! open || silent || deviceErrorFlag.load())
        {
            r.state = Health::disconnected;
            if (dev == nullptr)       r.message = hasGoodSetup ? BAL_TR ("carte son déconnectée") : BAL_TR ("aucune carte son ouverte (Réglages > Audio)");
            else if (! dev->isOpen() || ! dev->isPlaying()) r.message = BAL_TR ("périphérique arrêté (") + dev->getName() + ")";
            else if (silent)          r.message = BAL_TR ("le périphérique ne répond plus (") + dev->getName() + ")";
            else                      r.message = BAL_TR ("erreur du périphérique : ") + lastError;

            // reconnexion automatique toutes les 2 s vers le dernier réglage valide
            if (autoReconnect && hasGoodSetup && now - lastReconnectMs > 2000.0)
            {
                lastReconnectMs = now;
                ++reconnectAttempts;
                deviceErrorFlag.store (false);
                deviceManager.setCurrentAudioDeviceType (goodType, true);
                const auto err = deviceManager.setAudioDeviceSetup (goodSetup, true);
                if (err.isEmpty() && deviceManager.getCurrentAudioDevice() != nullptr)
                {
                    lastCallbackProgressMs = now;
                    r.message << BAL_TR (" · reconnexion en cours…");
                }
                else r.message << BAL_TR (" · tentative de reconnexion n°") << reconnectAttempts;
            }
            lastHealth = r;
            return r;
        }

        // périphérique sain : on mémorise ce réglage pour pouvoir le rouvrir
        reconnectAttempts = 0;
        hasGoodSetup = true;
        goodType = deviceManager.getCurrentAudioDeviceType();
        goodSetup = deviceManager.getAudioDeviceSetup();
        expectedDevice = dev->getName();
        expectedIns = getInputChannelNames();
        expectedOuts = getOutputChannelNames();
        if (auto xml = deviceManager.createStateXml()) loadedDeviceState = xml->toString (juce::XmlElement::TextFormat().singleLine());

        // instabilité : décrochages récents ou CPU saturé
        const int x = dev->getXRunCount();
        if (lastXruns >= 0 && x > lastXruns)
            for (int i = 0; i < x - lastXruns; ++i) xrunTimes.push_back (now);
        lastXruns = x;
        xrunTimes.erase (std::remove_if (xrunTimes.begin(), xrunTimes.end(), [now] (double t) { return now - t > 10000.0; }), xrunTimes.end());
        const double cpu = deviceManager.getCpuUsage();

        if (! xrunTimes.empty() || cpu > 0.9)
        {
            r.state = Health::unstable;
            juce::StringArray why;
            if (! xrunTimes.empty()) why.add (juce::String ((int) xrunTimes.size()) + BAL_TR (" décrochage(s) audio dans les 10 dernières secondes"));
            if (cpu > 0.9) why.add ("CPU " + juce::String (juce::roundToInt (cpu * 100)) + BAL_TR (" % (augmentez la taille du buffer)"));
            r.message = why.joinIntoString (BAL_TR ("  ·  "));
        }
        lastHealth = r;
        return r;
    }

    void AudioEngine::changeListenerCallback (juce::ChangeBroadcaster*)
    {
        sendChangeMessage();
    }
}
