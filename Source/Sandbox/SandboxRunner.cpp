#include "SandboxRunner.h"
#include <thread>

namespace bal
{
    using namespace sandbox;

    //==========================================================================
    SandboxProcess::~SandboxProcess()
    {
        abortAll();
        killWorkerProcess();
    }

    bool SandboxProcess::launch()
    {
        auto exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
       #if BAL_TESTS
        if (testExecutable != juce::File()) exe = testExecutable;
       #endif
        return launchWorkerProcess (exe, commandLineUID, 4000);
    }

    bool SandboxProcess::send (const juce::ValueTree& msg)
    {
        return ! connectionLost.load() && sendMessageToWorker (encode (msg));
    }

    juce::ValueTree SandboxProcess::request (juce::ValueTree msg, int timeoutMs)
    {
        auto p = std::make_shared<Pending>();
        const int rid = nextRid++;
        {
            std::lock_guard<std::mutex> lg (mutex);
            if (aborted) return {};
            pending[rid] = p;
        }
        msg.setProperty (ids::rid, rid, nullptr);
        if (! send (msg))
        {
            std::lock_guard<std::mutex> lg (mutex);
            pending.erase (rid);
            return {};
        }
        std::unique_lock<std::mutex> lk (mutex);
        cv.wait_for (lk, std::chrono::milliseconds (timeoutMs), [&] { return p->done || aborted || connectionLost.load(); });
        pending.erase (rid);
        return p->done ? p->reply : juce::ValueTree();
    }

    void SandboxProcess::abortAll()
    {
        {
            std::lock_guard<std::mutex> lg (mutex);
            aborted = true;
        }
        cv.notify_all();
    }

    void SandboxProcess::handleMessageFromWorker (const juce::MemoryBlock& mb)
    {
        auto v = decode (mb);
        if (! v.isValid()) return;
        if (v.hasProperty (ids::rid))
        {
            const int rid = v[ids::rid];
            std::lock_guard<std::mutex> lg (mutex);
            auto it = pending.find (rid);
            if (it != pending.end())
            {
                it->second->reply = v;
                it->second->done = true;
                cv.notify_all();
                return;
            }
        }
        if (onUnsolicited) onUnsolicited (v);
    }

    void SandboxProcess::handleConnectionLost()
    {
        connectionLost.store (true);
        cv.notify_all();
    }

    //==========================================================================
    class SandboxRunner::RestartThread : public juce::Thread
    {
    public:
        explicit RestartThread (SandboxRunner& r) : Thread ("BAL sandbox restart"), owner (r) {}
        void run() override
        {
            juce::String err;
            const bool ok = owner.launchAndLoad (err);
            if (! ok && ! threadShouldExit())
            {
                owner.status.store (RunnerStatus::failed);
                DBG ("Sandbox restart failed: " << err);
            }
        }
    private:
        SandboxRunner& owner;
    };

    //==========================================================================
    SandboxRunner::SandboxRunner (const juce::PluginDescription& d, int requested)
        : description (d), requestedChannels (requested), pluginName (d.name)
    {
        semName = IpcSemaphore::makeUniqueName();
        shmFile = juce::File::getSpecialLocation (juce::File::tempDirectory)
                    .getChildFile ("bal_shm_" + juce::String::toHexString (juce::Random::getSystemRandom().nextInt64()) + ".bin");

        juce::MemoryBlock zeros (sizeof (SharedBlock), true);
        shmFile.replaceWithData (zeros.getData(), zeros.getSize());
        mapped = std::make_unique<juce::MemoryMappedFile> (shmFile, juce::MemoryMappedFile::readWrite, false);
        if (mapped->getData() != nullptr && mapped->getSize() >= sizeof (SharedBlock))
        {
            shared = static_cast<SharedBlock*> (mapped->getData());
            shared->magicNumber = magic;
        }
        semaphore.create (semName);
    }

    SandboxRunner::~SandboxRunner()
    {
        stopTimer();
        if (auto p = getProcess()) p->abortAll();
        if (restartThread != nullptr) restartThread->stopThread (8000);

        {
            const juce::SpinLock::ScopedLockType sl (audioLock);
            if (shared != nullptr) shared->quit.store (1);
            semaphore.post();
        }
        {
            const juce::ScopedLock sl (processLock);
            process_.reset();
        }
        semaphore.close();
        shared = nullptr;
        mapped.reset();
        shmFile.deleteFile();
    }

    std::shared_ptr<SandboxProcess> SandboxRunner::getProcess() const
    {
        const juce::ScopedLock sl (processLock);
        return process_;
    }

    bool SandboxRunner::start (double sr, int block, juce::String& error)
    {
        sampleRate = sr;
        blockSize = juce::jmin (block, maxBlockSize);
        if (shared == nullptr) { error = BAL_TR ("Impossible de créer la mémoire partagée"); return false; }
        if (! semaphore.isValid()) { error = BAL_TR ("Impossible de créer le sémaphore"); return false; }
        const bool ok = launchAndLoad (error);
        startTimer (50);
        return ok;
    }

    bool SandboxRunner::launchAndLoad (juce::String& error)
    {
        status.store (RunnerStatus::restarting);

        // Remise à zéro de l'état partagé, le thread audio est tenu à l'écart
        {
            const juce::SpinLock::ScopedLockType sl (audioLock);
            shared->requestSeq.store (0);
            shared->responseSeq.store (0);
            shared->quit.store (0);
            shared->paramRead.store (0);
            shared->paramWrite.store (0);
            shared->workerPid.store (0);
            lastSeq.store (0);
            consecutiveTimeouts = 0;
        }

        auto proc = std::make_shared<SandboxProcess>();
        if (! proc->launch()) { error = BAL_TR ("Lancement du process sandbox impossible"); return false; }

        proc->onUnsolicited = [flags = editorFlags] (const juce::ValueTree& v)
        {
            if (v.hasType (ids::editorClosed)) { flags->showing.store (false); flags->wanted.store (false); }
            else if (v.hasType (ids::placement)) { const juce::ScopedLock sl (flags->lock); flags->placement = v[ids::data].toString(); }
        };

        juce::ValueTree init (ids::init);
        init.setProperty (ids::shm, shmFile.getFullPathName(), nullptr);
        init.setProperty (ids::sem, semName, nullptr);
        auto r = proc->request (init, 5000);
        if (! r.isValid() || ! (bool) r[ids::ok]) { error = BAL_TR ("La sandbox ne répond pas"); return false; }

        const auto configSent = configGeneration.load();
        juce::ValueTree load (ids::load);
        if (auto xml = description.createXml())
            load.setProperty (ids::desc, xml->toString(), nullptr);
        load.setProperty (ids::sr, sampleRate, nullptr);
        load.setProperty (ids::block, blockSize, nullptr);
        load.setProperty (ids::channels, requestedChannels, nullptr);
        {
            const juce::ScopedLock sl (stateBox->lock);
            if (stateBox->data.getSize() > 0)
                load.setProperty (ids::data, juce::var (stateBox->data), nullptr);
        }
        r = proc->request (load, isSlowShellPlugin (description.fileOrIdentifier) ? 120000 : 30000);
        if (! r.isValid() || ! (bool) r[ids::ok])
        {
            error = r.isValid() ? r[ids::error].toString() : juce::String (BAL_TR ("Délai dépassé au chargement du plugin"));
            return false;
        }

        {
            const juce::ScopedLock sl (infoLock);
            pluginName = r[ids::name].toString();
            paramNames.clear();
            for (auto c : r.getChildWithName (ids::params))
                paramNames.add (c[ids::name].toString());
        }
        numIn.store ((int) r[ids::numIn]);
        numOut.store ((int) r[ids::numOut]);

        {
            const juce::ScopedLock sl (processLock);
            process_ = proc;
        }
        if (configGeneration.load() != configSent)
        {
            // fréquence, taille de bloc ou réglages changés pendant la relance : le plugin rechargé les reçoit maintenant
            juce::ValueTree p (ids::prepare);
            p.setProperty (ids::sr, sampleRate, nullptr);
            p.setProperty (ids::block, blockSize, nullptr);
            proc->request (p, 5000);
            juce::MemoryBlock latest;
            { const juce::ScopedLock sl (stateBox->lock); latest = stateBox->data; }
            if (latest.getSize() > 0)
            {
                juce::ValueTree s (ids::setState);
                s.setProperty (ids::data, juce::var (latest), nullptr);
                proc->request (s, 4000);
            }
        }
        hung.store (false);
        lastOkTime.store (juce::Time::getMillisecondCounterHiRes());
        status.store (RunnerStatus::ok);

        {
            juce::ValueTree lk (ids::lockEditor);
            lk.setProperty (ids::show, editorFlags->locked.load(), nullptr);
            proc->send (lk);
        }
        if (editorFlags->wanted.load())
        {
            if (shared != nullptr) IpcSemaphore::allowForeground (shared->workerPid.load());
            juce::ValueTree e (ids::showEditor);
            e.setProperty (ids::show, true, nullptr);
            e.setProperty (ids::data, getWindowPlacement(), nullptr);
            proc->send (e);
        }
        return true;
    }

    void SandboxRunner::prepare (double sr, int block)
    {
        sampleRate = sr;
        blockSize = juce::jmin (block, maxBlockSize);
        configGeneration.fetch_add (1);
        if (auto p = getProcess())
        {
            juce::ValueTree v (ids::prepare);
            v.setProperty (ids::sr, sr, nullptr);
            v.setProperty (ids::block, blockSize, nullptr);
            p->request (v, 5000);
        }
    }

    bool SandboxRunner::process (float* const* data, int numChannels, int numSamples, juce::MidiBuffer& midi)
    {
        if (status.load (std::memory_order_acquire) != RunnerStatus::ok || shared == nullptr)
            return false;

        const juce::SpinLock::ScopedTryLockType tl (audioLock);
        if (! tl.isLocked()) return false;

        auto& sh = *shared;
        numChannels = juce::jmin (numChannels, maxPluginChannels);
        if (numSamples > maxBlockSize) return false;

        // Le worker a-t-il fini le bloc précédent ? Sinon on ne touche pas au buffer partagé.
        if (sh.responseSeq.load (std::memory_order_acquire) != lastSeq)
        {
            ++consecutiveTimeouts;
            if (juce::Time::getMillisecondCounterHiRes() - pendingSinceMs > hangTimeoutMs.load()) hung.store (true);
            return false;
        }

        for (int c = 0; c < numChannels; ++c)
            std::memcpy (sh.audio[c], data[c], sizeof (float) * (size_t) numSamples);

        int nm = 0;
        for (const auto m : midi)
        {
            if (nm >= maxMidiEvents || m.numBytes > 4) continue;
            auto& ev = sh.midi[nm++];
            ev.sampleOffset = m.samplePosition;
            ev.size = m.numBytes;
            std::memcpy (ev.data, m.data, (size_t) m.numBytes);
        }
        sh.numMidi.store (nm, std::memory_order_relaxed);
        sh.numSamples.store (numSamples, std::memory_order_relaxed);
        sh.numChannels.store (numChannels, std::memory_order_relaxed);

        const juce::uint32 seq = lastSeq.load() + 1;
        lastSeq.store (seq);
        pendingSinceMs = juce::Time::getMillisecondCounterHiRes();
        sh.requestSeq.store (seq, std::memory_order_release);
        semaphore.post();

        // Attente active bornée
        const double budgetMs = 1000.0 * numSamples / sampleRate * (double) budgetFraction.load();
        const auto start = juce::Time::getHighResolutionTicks();
        const auto budgetTicks = (juce::int64) (budgetMs * 0.001 * (double) juce::Time::getHighResolutionTicksPerSecond());
        int spins = 0;
        while (sh.responseSeq.load (std::memory_order_acquire) != seq)
        {
            if (juce::Time::getHighResolutionTicks() - start > budgetTicks)
            {
                timeoutCount.fetch_add (1, std::memory_order_relaxed);
                ++consecutiveTimeouts;
                return false;
            }
            if (++spins > 64) std::this_thread::yield();
        }
        consecutiveTimeouts = 0;

        if ((sh.responseFlags.load (std::memory_order_relaxed) & processed) == 0)
            return false;

        for (int c = 0; c < numChannels; ++c)
            std::memcpy (data[c], sh.audio[c], sizeof (float) * (size_t) numSamples);
        midi.clear();
        return true;
    }

    int SandboxRunner::getNumParameters() const
    {
        const juce::ScopedLock sl (infoLock);
        return paramNames.size();
    }

    juce::String SandboxRunner::getParameterName (int i) const
    {
        const juce::ScopedLock sl (infoLock);
        return paramNames[i];
    }

    float SandboxRunner::getParameterValue (int i) const
    {
        if (shared == nullptr || i < 0 || i >= maxParams) return 0.0f;
        return shared->paramValues[i].load (std::memory_order_relaxed);
    }

    juce::String SandboxRunner::getParameterText (int i) const
    {
        return juce::String (getParameterValue (i) * 100.0f, 1) + " %";
    }

    void SandboxRunner::setParameterValue (int i, float v)
    {
        if (shared == nullptr || i < 0 || i >= maxParams) return;
        v = juce::jlimit (0.0f, 1.0f, v);
        const juce::SpinLock::ScopedLockType sl (paramProducerLock);
        auto& sh = *shared;
        const auto w = sh.paramWrite.load (std::memory_order_relaxed);
        const auto r = sh.paramRead.load (std::memory_order_acquire);
        if (w - r >= (juce::uint32) maxParamEvents) return; // file pleine : on ignore (rare)
        sh.paramEvents[w % maxParamEvents] = { i, v };
        sh.paramWrite.store (w + 1, std::memory_order_release);
        sh.paramValues[i].store (v, std::memory_order_relaxed);
    }

    int SandboxRunner::getLastTouchedParameter (uint32_t& counter) const
    {
        if (shared == nullptr) { counter = 0; return -1; }
        counter = shared->lastTouchedCounter.load();
        return shared->lastTouchedIndex.load();
    }

    juce::MemoryBlock SandboxRunner::getState()
    {
        if (status.load() == RunnerStatus::ok)
            if (auto p = getProcess())
            {
                auto r = p->request (juce::ValueTree (ids::getState), 4000);
                if (r.isValid())
                    if (auto* mb = r[ids::data].getBinaryData())
                    {
                        const juce::ScopedLock sl (stateBox->lock);
                        stateBox->data = *mb;
                    }
            }
        const juce::ScopedLock sl (stateBox->lock);
        return stateBox->data;
    }

    void SandboxRunner::setState (const juce::MemoryBlock& mb)
    {
        {
            const juce::ScopedLock sl (stateBox->lock);
            stateBox->data = mb;
        }
        configGeneration.fetch_add (1);
        if (status.load() == RunnerStatus::ok)
            if (auto p = getProcess())
            {
                juce::ValueTree v (ids::setState);
                v.setProperty (ids::data, juce::var (mb), nullptr);
                p->request (v, 4000);
            }
    }

    void SandboxRunner::setEditorLocked (bool locked)
    {
        editorFlags->locked.store (locked);
        if (auto p = getProcess())
        {
            juce::ValueTree v (ids::lockEditor);
            v.setProperty (ids::show, locked, nullptr);
            p->send (v);
        }
    }

    void SandboxRunner::showEditor (bool show)
    {
        editorFlags->wanted.store (show);
        editorFlags->showing.store (show);
        if (show && shared != nullptr) IpcSemaphore::allowForeground (shared->workerPid.load());   // Windows : sinon la fenêtre reste derrière BAL
        if (auto p = getProcess())
        {
            juce::ValueTree v (ids::showEditor);
            v.setProperty (ids::show, show, nullptr);
            v.setProperty (ids::data, getWindowPlacement(), nullptr);
            p->send (v);
        }
    }

    juce::String SandboxRunner::getStatusText() const
    {
        switch (status.load())
        {
            case RunnerStatus::ok:         return crashCount.load() > 0 ? BAL_TR ("Sandbox OK (relancé ") + juce::String (crashCount.load()) + "x)" : "Sandbox OK";
            case RunnerStatus::loading:    return BAL_TR ("Chargement…");
            case RunnerStatus::crashed:    return BAL_TR ("CRASH — signal en direct (strap)");
            case RunnerStatus::restarting: return BAL_TR ("Relance du plugin…");
            case RunnerStatus::failed:     return BAL_TR ("Plugin désactivé (crashs répétés)");
        }
        return {};
    }

    void SandboxRunner::killForTesting()
    {
        if (auto p = getProcess()) p->killWorkerProcess();
        if (auto p = getProcess()) p->connectionLost.store (true);
    }

    void SandboxRunner::restartAsync()
    {
        if (restartThread != nullptr && restartThread->isThreadRunning()) return;
        restartThread = std::make_unique<RestartThread> (*this);
        restartThread->startThread();
    }

    void SandboxRunner::timerCallback()
    {
        const auto st = status.load();
        auto p = getProcess();

        if (st == RunnerStatus::ok)
        {
            if (shared != nullptr && shared->responseSeq.load() != lastSeq.load()
                && juce::Time::getMillisecondCounterHiRes() - pendingSinceMs.load() > hangTimeoutMs.load())
                hung.store (true);

            const bool lost = p == nullptr || p->connectionLost.load()
                              || ! IpcSemaphore::isProcessAlive (shared != nullptr ? shared->workerPid.load() : 0);
            if (lost || hung.load())
            {
                // Le plugin a planté ou est bloqué : le slot est déjà en sec, on relance.
                status.store (RunnerStatus::crashed);
                crashCount.fetch_add (1);
                const double now = juce::Time::getMillisecondCounterHiRes();
                crashTimes.add (now);
                while (crashTimes.size() > 0 && now - crashTimes.getFirst() > 60000.0) crashTimes.remove (0);
                {
                    const juce::ScopedLock sl (processLock);
                    if (process_ != nullptr) { process_->abortAll(); process_->killWorkerProcess(); }
                    process_.reset();
                }
                if (crashTimes.size() >= 5)
                {
                    status.store (RunnerStatus::failed);   // trop de crashs : on laisse en sec
                    return;
                }
                restartAsync();
                return;
            }

            // Rafraîchit périodiquement l'état connu (utilisé pour restaurer après un crash)
            if (++ticksSinceStateRefresh >= 100 && p != nullptr)
            {
                ticksSinceStateRefresh = 0;
                std::weak_ptr<SandboxProcess> wp (p);
                juce::Thread::launch ([box = stateBox, wp]
                {
                    if (auto proc = wp.lock())
                    {
                        auto r = proc->request (juce::ValueTree (ids::getState), 2000);
                        if (! r.isValid()) return;
                        if (auto* mb = r[ids::data].getBinaryData())
                        {
                            const juce::ScopedLock sl (box->lock);
                            box->data = *mb;
                        }
                    }
                });
            }
        }
    }
}
