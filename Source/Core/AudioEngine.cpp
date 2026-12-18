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
        // Ouverture sans repli automatique : si le réglage enregistré échoue (fréquence refusée par
        // le mixeur Windows, périphérique occupé un instant…), on tente d'abord des variantes du même
        // périphérique avant de se rabattre sur la carte par défaut.
        auto err = deviceManager.initialise (64, 64, savedState, false);

        if (err.isNotEmpty() || deviceManager.getCurrentAudioDevice() == nullptr)
        {
            if (savedState != nullptr && savedState->hasTagName ("DEVICESETUP"))
            {
                juce::AudioDeviceManager::AudioDeviceSetup setup;
                if (savedState->getStringAttribute ("audioDeviceName").isNotEmpty())
                    setup.inputDeviceName = setup.outputDeviceName = savedState->getStringAttribute ("audioDeviceName");
                else
                {
                    setup.inputDeviceName  = savedState->getStringAttribute ("audioInputDeviceName");
                    setup.outputDeviceName = savedState->getStringAttribute ("audioOutputDeviceName");
                }
                setup.bufferSize = savedState->getIntAttribute ("audioDeviceBufferSize", 0);
                setup.sampleRate = savedState->getDoubleAttribute ("audioDeviceRate", 0.0);
                setup.inputChannels .parseString (savedState->getStringAttribute ("audioDeviceInChans",  "11"), 2);
                setup.outputChannels.parseString (savedState->getStringAttribute ("audioDeviceOutChans", "11"), 2);
                setup.useDefaultInputChannels  = ! savedState->hasAttribute ("audioDeviceInChans");
                setup.useDefaultOutputChannels = ! savedState->hasAttribute ("audioDeviceOutChans");

                const auto err2 = openDeviceRobust (savedState->getStringAttribute ("deviceType"), setup);
                if (err2.isEmpty()) err = {};
                else err = err2;
            }

            if (deviceManager.getCurrentAudioDevice() == nullptr)
            {
                const auto errDefault = deviceManager.initialise (64, 64, nullptr, true);
                if (deviceManager.getCurrentAudioDevice() != nullptr) openSafeDefaultDriver();
                if (deviceManager.getCurrentAudioDevice() != nullptr && err.isNotEmpty())
                    err = BAL_TR ("Carte enregistrée impossible à ouvrir (") + err + BAL_TR (") : carte par défaut utilisée.");
                else if (errDefault.isNotEmpty())
                    err = errDefault;
            }
        }

        // premier lancement (aucun réglage enregistré) : JUCE prend « Windows Audio », qui rame sur
        // beaucoup de PC -> DirectSound avec un buffer confortable
        if (savedState == nullptr && err.isEmpty()) openSafeDefaultDriver();

        deviceManager.addAudioCallback (this);
        lastError = err;
        lastUserChangeMs = juce::Time::getMillisecondCounterHiRes();
        autoMatchAtMs = lastUserChangeMs + 1500.0;
        return err;
    }

    bool AudioEngine::isSharedWindowsDriver (const juce::String& t)
    {
        return t == "DirectSound" || t == "Windows Audio" || t == "Windows Audio (Low Latency Mode)";
    }

    juce::String AudioEngine::lowerWindowsAudioLatency()
    {
        auto* dev = deviceManager.getCurrentAudioDevice();
        if (dev == nullptr) return BAL_TR ("aucune carte son ouverte");
        const auto type = dev->getTypeName();
        if (type != "Windows Audio" && type != "Windows Audio (Low Latency Mode)")
            return BAL_TR ("réservé au pilote Windows Audio (en ASIO, réglez le buffer dans le panneau du pilote)");
        const juce::String lowType = "Windows Audio (Low Latency Mode)";
        const auto previous = deviceManager.getAudioDeviceSetup();
        const int before = dev->getCurrentBufferSizeSamples();
        lastUserChangeMs = juce::Time::getMillisecondCounterHiRes();
        reconnecting = true;
        juce::String err;
        // « Windows Audio » partagé = période fixe du mélangeur (10 ms) : seul le mode faible latence
        // (IAudioClient3, Windows 10+) descend en dessous, si le pilote de la carte le permet.
        if (type != lowType)
        {
            auto s = previous;
            s.bufferSize = 0;
            err = openDeviceRobust (lowType, s);
            if (err.isNotEmpty() || deviceManager.getCurrentAudioDevice() == nullptr)
            {
                openDeviceRobust (type, previous);
                reconnecting = false;
                return BAL_TR ("mode faible latence refusé par le pilote : ") + err;
            }
        }
        dev = deviceManager.getCurrentAudioDevice();
        const double sr = dev->getCurrentSampleRate();
        // cible ~5 ms : en dessous, les cartes intégrées (Realtek…) recommencent à cliquer
        const int target = juce::roundToInt (0.005 * sr);
        int pick = 0;
        for (auto b : dev->getAvailableBufferSizes())
            if (b >= target && (pick == 0 || b < pick)) pick = b;
        if (pick == 0) for (auto b : dev->getAvailableBufferSizes()) pick = juce::jmax (pick, b);
        if (pick > 0 && pick != dev->getCurrentBufferSizeSamples())
        {
            auto s = deviceManager.getAudioDeviceSetup();
            s.bufferSize = pick;
            err = openDeviceRobust (lowType, s);
        }
        reconnecting = false;
        lastAutoOpenMs = lastCallbackProgressMs = juce::Time::getMillisecondCounterHiRes();
        xrunTimes.clear(); lastXruns = -1;
        dev = deviceManager.getCurrentAudioDevice();
        if (dev == nullptr) return BAL_TR ("échec : ") + err;
        const int now = dev->getCurrentBufferSizeSamples();
        const auto ms = [sr] (int b) { return juce::String (1000.0 * b / juce::jmax (1.0, sr), 1) + " ms"; };
        if (now >= before)
            return BAL_TR ("le pilote de cette carte n'accepte pas moins de ") + ms (now)
                 + BAL_TR (" en Windows Audio. Pour moins : ASIO (ASIO4ALL / FlexASIO) ou « Windows Audio (Exclusive Mode) ».");
        return BAL_TR ("Windows Audio faible latence : buffer ") + juce::String (before) + " → " + juce::String (now)
             + BAL_TR (" éch. (") + ms (before) + " → " + ms (now) + ")";
    }

    int AudioEngine::nextSaferBufferSize (const juce::Array<int>& available, int current)
    {
        constexpr int ceiling = 2048;
        if (current >= ceiling) return 0;
        const int wanted = juce::jmax (current + 1, (current * 3) / 2);
        for (auto b : available)
            if (b >= wanted && b <= ceiling) return b;
        // pas de taille assez grande dans la liste : la plus grande au-dessus de l'actuelle
        int best = 0;
        for (auto b : available)
            if (b > current && b <= ceiling) best = juce::jmax (best, b);
        return best;
    }

    juce::String AudioEngine::openSafeDefaultDriver()
    {
       #if JUCE_WINDOWS
        if (deviceManager.getCurrentAudioDeviceType() == "DirectSound") return {};
        for (auto* t : deviceManager.getAvailableDeviceTypes())
            if (t->getTypeName() == "DirectSound")
            {
                t->scanForDevices();
                if (t->getDeviceNames (false).isEmpty()) return {};
                juce::AudioDeviceManager::AudioDeviceSetup s;
                // « Pilote audio principal » (sans nom de carte) en tête de liste : on prend la vraie carte
                // qui suit (Windows énumère d'abord le périphérique par défaut), pour savoir qui est qui.
                auto pick = [t] (bool in)
                {
                    const auto names = t->getDeviceNames (in);
                    for (auto& n : names) if (n.contains ("(")) return n;
                    return names[juce::jmax (0, t->getDefaultDeviceIndex (in))];
                };
                s.outputDeviceName = pick (false);
                s.inputDeviceName  = pick (true);
                // entrée par défaut sur une autre carte que la sortie : sortie seule (horloges différentes)
                if (! sameHardware (s.inputDeviceName, s.outputDeviceName)) s.inputDeviceName = {};
                s.useDefaultInputChannels = s.useDefaultOutputChannels = true;
                s.bufferSize = 1024;
                const auto previousType = deviceManager.getCurrentAudioDeviceType();
                const auto previous = deviceManager.getAudioDeviceSetup();
                const auto err = openDeviceRobust ("DirectSound", s);
                if (err.isNotEmpty() || deviceManager.getCurrentAudioDevice() == nullptr)
                {
                    openDeviceRobust (previousType, previous);   // DirectSound refusé : on garde le défaut de JUCE
                    return err;
                }
                lastOpenNote = {};
                return {};
            }
       #endif
        return {};
    }

    double AudioEngine::probeDriverSampleRate()
    {
       #if JUCE_WINDOWS
        auto* dev = deviceManager.getCurrentAudioDevice();
        if (dev == nullptr) return 0.0;
        const auto typeName = dev->getTypeName();
        // DirectSound passe par le mélangeur de Windows qui rééchantillonne : rien à caler, et ouvrir en plus
        // un périphérique WASAPI de sonde à côté d'un périphérique DirectSound actif a fait planter BAL (1.8.6).
        if (typeName != "Windows Audio" && typeName != "Windows Audio (Low Latency Mode)") return 0.0;
        const auto setup = deviceManager.getAudioDeviceSetup();

        // Le mélangeur de Windows impose sa fréquence (panneau Son > Propriétés > Avancé) : on la lit via
        // WASAPI partagé, sur le même périphérique (les noms DirectSound et WASAPI sont ceux de Windows).
        // un seul objet « type WASAPI » de sonde par moteur, gardé vivant (le détruire juste après l'avoir créé
        // laisse des notifications de périphériques Windows en vol)
        if (probeType == nullptr)
            probeType.reset (juce::AudioIODeviceType::createAudioIODeviceType_WASAPI (juce::WASAPIDeviceMode::shared));
        auto* wt = probeType.get();
        if (wt == nullptr) return 0.0;
        wt->scanForDevices();
        auto match = [&] (const juce::String& name, bool input) -> juce::String
        {
            if (name.isEmpty()) return {};
            const auto names = wt->getDeviceNames (input);
            if (names.contains (name)) return name;
            for (auto& n : names) if (n.containsIgnoreCase (name) || name.containsIgnoreCase (n)) return n;
            if (name.containsIgnoreCase ("primary") || name.containsIgnoreCase ("principal"))
            {
                const int d = wt->getDefaultDeviceIndex (input);
                if (juce::isPositiveAndBelow (d, names.size())) return names[d];
            }
            return {};
        };
        const auto outName = match (setup.outputDeviceName, false);
        const auto inName = outName.isEmpty() ? match (setup.inputDeviceName, true) : juce::String();
        if (outName.isEmpty() && inName.isEmpty()) return 0.0;
        std::unique_ptr<juce::AudioIODevice> probe (wt->createDevice (outName, inName));
        if (probe == nullptr) return 0.0;
        juce::BigInteger ins, outs;
        if (outName.isNotEmpty()) outs.setRange (0, 2, true); else ins.setRange (0, 1, true);
        double rate = 0.0;
        if (probe->open (ins, outs, 0.0, 0).isEmpty()) rate = probe->getCurrentSampleRate();   // 0 = fréquence du mélangeur
        probe->close();
        return rate;
       #else
        return 0.0;
       #endif
    }

    juce::String AudioEngine::hardwareNameOf (const juce::String& endpoint)
    {
        // Windows nomme les points de terminaison « Rôle (Carte) » : « Haut-parleurs (Realtek(R) Audio) »,
        // « Réseau de microphones (Realtek(R) Audio) », « Casque (2- Dell USB Audio) »… La carte est entre
        // les parenthèses extérieures ; le préfixe « 2- » ajouté par Windows pour les doublons est ignoré.
        const int open = endpoint.indexOfChar ('(');
        const int close = endpoint.lastIndexOfChar (')');
        if (open < 0 || close <= open) return endpoint.trim().toLowerCase();
        auto hw = endpoint.substring (open + 1, close).trim();
        if (hw.length() > 3 && juce::CharacterFunctions::isDigit (hw[0]) && hw.substring (1, 3) == "- ") hw = hw.substring (3);
        return hw.trim().toLowerCase();
    }

    bool AudioEngine::sameHardware (const juce::String& a, const juce::String& b)
    {
        if (a == b) return true;
        const auto ha = hardwareNameOf (a), hb = hardwareNameOf (b);
        return ha.isNotEmpty() && ha == hb;
    }

    bool AudioEngine::inputOnOtherClock() const
    {
        auto* dev = deviceManager.getCurrentAudioDevice();
        if (dev == nullptr) return false;
        const auto t = dev->getTypeName();
        if (t != "DirectSound" && t != "Windows Audio" && t != "Windows Audio (Low Latency Mode)") return false;
        const auto setup = deviceManager.getAudioDeviceSetup();
        return setup.inputDeviceName.isNotEmpty() && setup.outputDeviceName.isNotEmpty()
            && ! sameHardware (setup.inputDeviceName, setup.outputDeviceName)
            && dev->getActiveInputChannels().countNumberOfSetBits() > 0
            && dev->getActiveOutputChannels().countNumberOfSetBits() > 0;
    }

    bool AudioEngine::clockMismatchAudible() const
    {
        return inputOnOtherClock() && juce::Time::getMillisecondCounterHiRes() - lastXrunMs.load() < 20000.0;
    }

    juce::String AudioEngine::syncToDriver()
    {
        // Décrochages en continu avec l'entrée sur une autre carte : la resynchronisation ne sert à rien,
        // les deux horloges redivergent aussitôt. On rouvre en sortie seule et on le dit.
        const bool dropOtherClockInput = inputOnOtherClock() && xrunTimes.size() >= 3;
        const auto droppedInput = deviceManager.getAudioDeviceSetup().inputDeviceName;

        const double now = juce::Time::getMillisecondCounterHiRes();
        lastAutoSyncMs = now;
        auto type = deviceManager.getCurrentAudioDeviceType();
        auto setup = deviceManager.getAudioDeviceSetup();
        if (deviceManager.getCurrentAudioDevice() == nullptr && hasGoodSetup) { type = goodType; setup = goodSetup; }
        const double before = deviceManager.getCurrentAudioDevice() != nullptr ? deviceManager.getCurrentAudioDevice()->getCurrentSampleRate() : setup.sampleRate;
        const double native = probeDriverSampleRate();
        if (native > 0.0) setup.sampleRate = native;
        if (dropOtherClockInput)
        {
            setup.inputDeviceName = {};
            setup.inputChannels.clear();
            setup.useDefaultInputChannels = false;
        }

        reconnecting = true;
        const auto err = openDeviceRobust (type, setup);
        reconnecting = false;
        lastAutoOpenMs = lastReconnectMs = juce::Time::getMillisecondCounterHiRes();
        lastCallbackProgressMs = lastAutoOpenMs;
        xrunTimes.clear();
        lastXruns = -1;
        deviceErrorFlag.store (false);

        if (err.isNotEmpty()) return BAL_TR ("synchronisation impossible : ") + err;
        auto* dev = deviceManager.getCurrentAudioDevice();
        const double after = dev != nullptr ? dev->getCurrentSampleRate() : 0.0;
        juce::String m = BAL_TR ("périphérique resynchronisé");
        if (native > 0.0 && std::abs (after - before) > 1.0)
            m << BAL_TR (" : fréquence calée sur le driver (") << juce::String (before / 1000.0, 1) << " > " << juce::String (after / 1000.0, 1) << " kHz)";
        else if (after > 0.0)
            m << " (" << juce::String (after / 1000.0, 1) << " kHz)";
        if (dropOtherClockInput)
            m << BAL_TR (" - entrée « ") << droppedInput
              << BAL_TR (" » coupée : elle est sur une autre carte que la sortie et leurs horloges dérivent. Pour garder une entrée, prenez la même carte en entrée et en sortie, ou passez en ASIO.");
        if (lastOpenNote.isNotEmpty()) { m << " - " << lastOpenNote; lastOpenNote = {}; }
        return m;
    }

    static juce::AudioDeviceManager::AudioDeviceSetup withSafeBuffer (const juce::String& type, juce::AudioDeviceManager::AudioDeviceSetup s)
    {
        // DirectSound : en dessous de 512 échantillons les cartes grand public (Realtek…) cliquent,
        // et 0 (« par défaut ») vaudrait 2560 chez JUCE (53 ms) : 1024 est un bon compromis.
        if (type == "DirectSound")
            s.bufferSize = s.bufferSize <= 0 ? 1024 : juce::jmax (s.bufferSize, AudioEngine::directSoundMinBuffer);
        return s;
    }

    juce::String AudioEngine::openDeviceRobust (const juce::String& type, juce::AudioDeviceManager::AudioDeviceSetup setup)
    {
        // Variantes essayées dans l'ordre. Chaque tentative ferme d'abord complètement le périphérique :
        // AudioDeviceManager ignore sinon un réglage identique au précédent (rien n'est rouvert).
        auto attempt = [this, &type] (const juce::AudioDeviceManager::AudioDeviceSetup& s) -> juce::String
        {
            deviceManager.closeAudioDevice();
            if (type.isNotEmpty() && deviceManager.getCurrentAudioDeviceType() != type)
                deviceManager.setCurrentAudioDeviceType (type, false);
            if (auto* t = deviceManager.getCurrentDeviceTypeObject()) t->scanForDevices();
            auto e = deviceManager.setAudioDeviceSetup (withSafeBuffer (deviceManager.getCurrentAudioDeviceType(), s), true);
            if (e.isEmpty() && deviceManager.getCurrentAudioDevice() == nullptr) e = "no device";
            return e;
        };

        // 1. réglage demandé
        auto err = attempt (setup);
        if (err.isEmpty()) return {};
        const auto firstErr = err;

        // 2. même réglage après une courte pause : WASAPI refuse souvent la réouverture d'un
        //    périphérique qui vient d'être libéré (AUDCLNT_E_DEVICE_IN_USE / pas encore relâché).
        juce::Thread::sleep (250);
        err = attempt (setup);
        if (err.isEmpty()) return {};

        // 3. fréquence et buffer par défaut du périphérique (le mode partagé de Windows Audio
        //    n'accepte que la fréquence réglée dans le panneau Son de Windows).
        auto s2 = setup;
        s2.sampleRate = 0.0;
        s2.bufferSize = 0;
        err = attempt (s2);
        if (err.isEmpty())
        {
            lastOpenNote = BAL_TR ("Fréquence ou buffer refusés par le pilote : valeurs par défaut du périphérique utilisées.");
            return {};
        }

        // 4. sortie seule : entrée et sortie à des fréquences différentes dans Windows (ex. micro à
        //    44,1 kHz et casque à 48 kHz) empêchent l'ouverture combinée en Windows Audio.
        if (s2.outputDeviceName.isNotEmpty() && s2.inputDeviceName.isNotEmpty())
        {
            auto s3 = s2;
            s3.inputDeviceName = {};
            s3.inputChannels.clear();
            s3.useDefaultInputChannels = false;
            err = attempt (s3);
            if (err.isEmpty())
            {
                lastOpenNote = BAL_TR ("Entrée « ") + setup.inputDeviceName
                             + BAL_TR (" » impossible à ouvrir avec cette sortie : réglez-les à la même fréquence dans le panneau Son de Windows, ou utilisez DirectSound / ASIO.");
                return {};
            }
        }

        return firstErr;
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
        prepareRackPool();
    }

    void AudioEngine::prepareRackPool()
    {
        rackPool.prepare ((int) racks.get().size(), juce::jmax (2, numOutputs.load()), juce::jmax (blockSize.load(), 512));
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
        audioThreadPriority::enterProAudio();   // MMCSS « Pro Audio » (une fois par thread, Windows)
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
            const RemoteInputs* rp = remote.count > 0 ? &remote : nullptr;
            Rack* list[64];
            int count = 0;
            for (auto& r : *rl) if (count < 64) list[count++] = r.get();
            // plusieurs racks : répartis sur les cœurs (repli en série si le pool n'est pas prêt)
            if (! rackPool.process (list, count, in, numIn, out, numOut, n, rp))
                for (auto& r : *rl)
                    r->process (in, numIn, out, numOut, n, rp);
        }

        if (auto* src = outputSource.load (std::memory_order_acquire))
            src->renderOutput (id, out, numOut, n, sampleRate.load (std::memory_order_relaxed));

        for (int c = 0; c < juce::jmin (numOut, 64); ++c)
            if (out[c] != nullptr) deviceOutMeters[c].push (out[c], n);
    }

    void AudioEngine::audioDeviceAboutToStart (juce::AudioIODevice* dev)
    {
        deviceStartMs.store (juce::Time::getMillisecondCounterHiRes());
        sampleRate.store (dev->getCurrentSampleRate());
        blockSize.store (dev->getCurrentBufferSizeSamples());
        numInputs.store (dev->getActiveInputChannels().countNumberOfSetBits());
        numOutputs.store (dev->getActiveOutputChannels().countNumberOfSetBits());
        prepareRackPool();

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
        // Le démarrage d'un périphérique (WASAPI surtout) peut prendre plus d'une seconde avant le
        // premier bloc : pas de verdict « muet » pendant ce délai de grâce.
        const double startedAgo = now - deviceStartMs.load (std::memory_order_relaxed);
        const bool silent = open && now - lastCallbackProgressMs > 1500.0 && startedAgo > 3000.0;
        // Un changement fait par l'utilisateur dans Réglages > Audio n'est jamais annulé par la
        // reconnexion automatique : on la suspend quelques secondes après chaque changement.
        // Menu déroulant ou fenêtre modale ouverts (ex. choix du pilote dans Réglages > Audio) : aucune
        // réouverture automatique du périphérique pendant que l'utilisateur est en train de le changer.
        const bool uiBusy = juce::ModalComponentManager::getInstance()->getNumModalComponents() > 0;
        if (uiBusy) lastUserChangeMs = juce::jmax (lastUserChangeMs, now - 6000.0);
        const bool userJustChanged = uiBusy || now - lastUserChangeMs < 8000.0;

        if (! open || silent || deviceErrorFlag.load())
        {
            r.state = Health::disconnected;
            if (dev == nullptr)       r.message = hasGoodSetup ? BAL_TR ("carte son déconnectée") : BAL_TR ("aucune carte son ouverte (Réglages > Audio)");
            else if (! dev->isOpen() || ! dev->isPlaying()) r.message = BAL_TR ("périphérique arrêté (") + dev->getName() + ")";
            else if (silent)          r.message = BAL_TR ("le périphérique ne répond plus (") + dev->getName() + ")";
            else                      r.message = BAL_TR ("erreur du périphérique : ") + lastError;

            // reconnexion automatique vers le dernier réglage valide, avec espacement progressif
            // (2, 4, 8 s puis toutes les 10 s) pour ne pas harceler le pilote
            const double interval = juce::jmin (10000.0, 2000.0 * std::pow (2.0, juce::jmin (reconnectAttempts, 3)));
            if (autoReconnect && hasGoodSetup && ! userJustChanged && ! reconnecting && now - lastReconnectMs > interval)
            {
                ++reconnectAttempts;
                deviceErrorFlag.store (false);
                reconnecting = true;
                const auto err = openDeviceRobust (goodType, goodSetup);
                reconnecting = false;
                lastReconnectMs = lastAutoOpenMs = juce::Time::getMillisecondCounterHiRes();
                if (err.isEmpty() && deviceManager.getCurrentAudioDevice() != nullptr)
                {
                    lastCallbackProgressMs = lastReconnectMs;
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

        // Calage automatique sur la fréquence du driver : peu après l'ouverture ou un changement de réglage,
        // et quand des décrochages persistent (fréquence changée dans Windows pendant que BAL tourne).
        if (matchDriverRate.load() && autoMatchAtMs > 0.0 && now >= autoMatchAtMs && ! uiBusy)
        {
            autoMatchAtMs = 0.0;
            const double native = probeDriverSampleRate();
            if (native > 0.0 && std::abs (native - dev->getCurrentSampleRate()) > 1.0)
            {
                notice = syncToDriver();
                lastHealth = r;
                return r;
            }
        }

        // instabilité : décrochages récents ou CPU saturé
        const int x = dev->getXRunCount();
        if (lastXruns >= 0 && x > lastXruns)
        {
            for (int i = 0; i < x - lastXruns; ++i) xrunTimes.push_back (now);
            lastXrunMs.store (now);
        }
        lastXruns = x;
        xrunTimes.erase (std::remove_if (xrunTimes.begin(), xrunTimes.end(), [now] (double t) { return now - t > 10000.0; }), xrunTimes.end());
        const double cpu = deviceManager.getCpuUsage();

        // Garde-fou : entrée sur une autre carte que la sortie (DirectSound / Windows Audio) et décrochages
        // qui s'accumulent -> on repasse en sortie seule plutôt que de laisser le son hacher.
        if (xrunTimes.size() >= 8 && inputOnOtherClock() && now - lastAutoSyncMs > 5000.0 && ! userJustChanged)
        {
            notice = BAL_TR ("décrochages : ") + syncToDriver();
            lastHealth = r;
            return r;
        }

        if (matchDriverRate.load() && xrunTimes.size() >= 3 && now - lastAutoSyncMs > 30000.0 && ! userJustChanged)
        {
            lastAutoSyncMs = now;
            const double native = probeDriverSampleRate();
            if (native > 0.0 && std::abs (native - dev->getCurrentSampleRate()) > 1.0)
            {
                notice = BAL_TR ("décrochages : ") + syncToDriver();
                lastHealth = r;
                return r;
            }
        }

        // DirectSound réglé sous le minimum (depuis Réglages > Audio) : remonté une fois l'utilisateur parti
        if (dev->getTypeName() == "DirectSound" && dev->getCurrentBufferSizeSamples() < directSoundMinBuffer
            && ! userJustChanged && ! reconnecting && now - lastBufferRaiseMs > 5000.0)
        {
            lastBufferRaiseMs = now;
            auto s = deviceManager.getAudioDeviceSetup();
            const int before = dev->getCurrentBufferSizeSamples();
            reconnecting = true;
            const auto err = openDeviceRobust ("DirectSound", s);
            reconnecting = false;
            lastAutoOpenMs = juce::Time::getMillisecondCounterHiRes();
            lastCallbackProgressMs = lastAutoOpenMs;
            xrunTimes.clear(); lastXruns = -1;
            if (err.isEmpty())
                notice = BAL_TR ("DirectSound : buffer remonté de ") + juce::String (before) + BAL_TR (" à ")
                       + juce::String (directSoundMinBuffer) + BAL_TR (" éch. (minimum pour éviter les clics ; ASIO pour moins de latence)");
            lastHealth = r;
            return r;
        }

        // Garde-fou clics : décrochages répétés en DirectSound / Windows Audio -> buffer augmenté d'un cran
        if (autoRaiseBuffer.load() && isSharedWindowsDriver (dev->getTypeName()) && xrunTimes.size() >= 3
            && ! userJustChanged && ! reconnecting && now - lastBufferRaiseMs > 15000.0 && now - lastAutoSyncMs > 5000.0)
        {
            const int before = dev->getCurrentBufferSizeSamples();
            const int next = nextSaferBufferSize (dev->getAvailableBufferSizes(), before);
            if (next > 0)
            {
                lastBufferRaiseMs = now;
                auto s = deviceManager.getAudioDeviceSetup();
                s.bufferSize = next;
                const auto type = dev->getTypeName();
                reconnecting = true;
                const auto err = openDeviceRobust (type, s);
                reconnecting = false;
                lastAutoOpenMs = juce::Time::getMillisecondCounterHiRes();
                lastCallbackProgressMs = lastAutoOpenMs;
                xrunTimes.clear(); lastXruns = -1;
                if (err.isEmpty())
                {
                    const double sr = deviceManager.getCurrentAudioDevice() != nullptr ? deviceManager.getCurrentAudioDevice()->getCurrentSampleRate() : 48000.0;
                    notice = BAL_TR ("décrochages : buffer augmenté de ") + juce::String (before) + BAL_TR (" à ") + juce::String (next)
                           + BAL_TR (" éch. (") + juce::String (1000.0 * next / sr, 1) + " ms)";
                }
                else notice = BAL_TR ("décrochages : augmentation du buffer impossible : ") + err;
                lastHealth = r;
                return r;
            }
        }

        if (! xrunTimes.empty() || cpu > 0.9)
        {
            r.state = Health::unstable;
            juce::StringArray why;
            if (! xrunTimes.empty()) why.add (juce::String ((int) xrunTimes.size()) + BAL_TR (" décrochage(s) audio dans les 10 dernières secondes"));
            if (xrunTimes.size() >= 3 && inputOnOtherClock())
                why.add (BAL_TR ("entrée et sortie sur deux cartes différentes (horloges qui dérivent) : « Synchroniser » passe en sortie seule"));
            if (cpu > 0.9) why.add ("CPU " + juce::String (juce::roundToInt (cpu * 100)) + BAL_TR (" % (augmentez la taille du buffer)"));
            r.message = why.joinIntoString (BAL_TR ("  ·  "));
        }
        lastHealth = r;
        return r;
    }

    void AudioEngine::changeListenerCallback (juce::ChangeBroadcaster*)
    {
        // changement de réglage (Réglages > Audio) : c'est le choix de l'utilisateur, il devient la
        // référence dès que le périphérique tourne, et la reconnexion automatique ne le contredit pas.
        if (! reconnecting && juce::Time::getMillisecondCounterHiRes() - lastAutoOpenMs > 1500.0)
        {
            lastUserChangeMs = juce::Time::getMillisecondCounterHiRes();
            lastCallbackProgressMs = lastUserChangeMs;
            autoMatchAtMs = lastUserChangeMs + 1200.0;
            reconnectAttempts = 0;
            deviceErrorFlag.store (false);
        }
        sendChangeMessage();
    }
}
