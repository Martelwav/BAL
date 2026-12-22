#include "SandboxWorker.h"
#include "SandboxProtocol.h"
#include "IpcSemaphore.h"
#include "../Core/PluginRunner.h"
#include "../Core/AudioThreadPriority.h"
#include "../Plugins/InternalPlugins.h"
#include <cstdlib>

namespace bal
{
    using namespace sandbox;

    namespace
    {
        class SandboxWorker : public juce::ChildProcessWorker,
                              private juce::Thread,
                              private juce::AudioProcessorListener
        {
        public:
            SandboxWorker() : Thread ("BAL sandbox audio")
            {
                bal::addDefaultPluginFormats (formats);
            }

            ~SandboxWorker() override
            {
                stopAudio();
                window.reset();
                if (plugin != nullptr) plugin->removeListener (this);
                plugin.reset();
            }

            //==================================================================
            void handleMessageFromCoordinator (const juce::MemoryBlock& mb) override
            {
                auto v = decode (mb);
                if (! v.isValid()) return;

                if (v.hasType (ids::init))
                {
                    juce::ValueTree r (ids::ack);
                    r.setProperty (ids::rid, v[ids::rid], nullptr);
                    r.setProperty (ids::ok, openShared (v[ids::shm].toString(), v[ids::sem].toString()), nullptr);
                    reply (r);
                    return;
                }

                // Tout le reste touche au plugin : thread message du worker
                juce::MessageManager::callAsync ([this, v] { handleOnMessageThread (v); });
            }

            void handleConnectionLost() override
            {
                // L'hôte a disparu (ou nous a tués) : on quitte immédiatement.
                std::_Exit (0);
            }

        private:
            //==================================================================
            void reply (const juce::ValueTree& v) { sendMessageToCoordinator (encode (v)); }

            bool openShared (const juce::String& path, const juce::String& semName)
            {
                stopAudio();
                mapped = std::make_unique<juce::MemoryMappedFile> (juce::File (path), juce::MemoryMappedFile::readWrite, false);
                if (mapped->getData() == nullptr || mapped->getSize() < sizeof (SharedBlock)) return false;
                shared = static_cast<SharedBlock*> (mapped->getData());
                if (shared->magicNumber != magic) return false;
                if (! sem.open (semName)) return false;
                lastHandledSeq = shared->requestSeq.load();
                shared->workerPid.store (IpcSemaphore::currentProcessId());
                startRealtimeThread (juce::Thread::RealtimeOptions().withPriority (10));
                if (! isThreadRunning()) startThread (juce::Thread::Priority::highest);
                return true;
            }

            void stopAudio()
            {
                if (isThreadRunning())
                {
                    signalThreadShouldExit();
                    sem.post();
                    stopThread (2000);
                }
            }

            /** Suspend le traitement audio le temps de modifier le plugin. */
            struct AudioPause
            {
                explicit AudioPause (SandboxWorker& w) : worker (w)
                {
                    worker.ready.store (false);
                    while (worker.inProcess.load()) juce::Thread::yield();
                }
                ~AudioPause() { worker.ready.store (worker.plugin != nullptr); }
                SandboxWorker& worker;
            };

            void handleOnMessageThread (const juce::ValueTree& v)
            {
                juce::ValueTree r (ids::ack);
                r.setProperty (ids::rid, v[ids::rid], nullptr);

                if (v.hasType (ids::load))
                {
                    r = juce::ValueTree (ids::loaded);
                    r.setProperty (ids::rid, v[ids::rid], nullptr);
                    juce::String error;
                    const bool ok = loadPlugin (v, error);
                    r.setProperty (ids::ok, ok, nullptr);
                    if (! ok) r.setProperty (ids::error, error, nullptr);
                    else
                    {
                        r.setProperty (ids::name, plugin->getName(), nullptr);
                        r.setProperty (ids::numIn, plugin->getTotalNumInputChannels(), nullptr);
                        r.setProperty (ids::numOut, plugin->getTotalNumOutputChannels(), nullptr);
                        r.setProperty (ids::latency, plugin->getLatencySamples(), nullptr);
                        juce::ValueTree params (ids::params);
                        for (auto* p : plugin->getParameters())
                        {
                            juce::ValueTree pt (ids::param);
                            pt.setProperty (ids::name, p->getName (64), nullptr);
                            params.appendChild (pt, nullptr);
                        }
                        r.appendChild (params, nullptr);
                    }
                }
                else if (v.hasType (ids::prepare))
                {
                    if (plugin != nullptr)
                    {
                        AudioPause pause (*this);
                        plugin->releaseResources();
                        sampleRate = (double) v[ids::sr];
                        blockSize = (int) v[ids::block];
                        plugin->setRateAndBufferSizeDetails (sampleRate, blockSize);
                        plugin->prepareToPlay (sampleRate, blockSize);
                        shared->latency.store (plugin->getLatencySamples());
                    }
                }
                else if (v.hasType (ids::setState))
                {
                    if (plugin != nullptr)
                        if (auto* mb = v[ids::data].getBinaryData())
                            plugin->setStateInformation (mb->getData(), (int) mb->getSize());
                }
                else if (v.hasType (ids::getState))
                {
                    r = juce::ValueTree (ids::state);
                    r.setProperty (ids::rid, v[ids::rid], nullptr);
                    if (plugin != nullptr)
                    {
                        juce::MemoryBlock mb;
                        plugin->getStateInformation (mb);
                        r.setProperty (ids::data, juce::var (mb), nullptr);
                    }
                }
                else if (v.hasType (ids::lockEditor))
                {
                    PluginWindow::editLocked.store ((bool) v[ids::show]);
                    return;
                }
                else if (v.hasType (ids::showEditor))
                {
                    if ((bool) v[ids::show] && plugin != nullptr)
                    {
                        if (window == nullptr)
                            window = std::make_unique<PluginWindow> (plugin->getName() + "  [sandbox]", *plugin, [this]
                            {
                                window.reset();
                                reply (juce::ValueTree (ids::editorClosed));
                            },
                            v[ids::data].toString(),
                            [this] (const juce::String& pl)
                            {
                                juce::ValueTree m (ids::placement);
                                m.setProperty (ids::data, pl, nullptr);
                                reply (m);
                            });
                        window->bringToFront();
                       #if JUCE_MAC
                        juce::Process::makeForegroundProcess();
                       #endif
                    }
                    else window.reset();
                    return; // pas de réponse attendue
                }
                else if (v.hasType (ids::scan))
                {
                    r = juce::ValueTree (ids::scanResult);
                    r.setProperty (ids::rid, v[ids::rid], nullptr);
                    juce::ValueTree list (ids::plugins);
                    const auto formatName = v[ids::format].toString();
                    for (auto* f : formats.getFormats())
                    {
                        if (f->getName() != formatName) continue;
                        juce::OwnedArray<juce::PluginDescription> found;
                        f->findAllTypesForFile (found, v[ids::file].toString());
                        for (auto* d : found)
                            if (auto xml = d->createXml())
                            {
                                juce::ValueTree t (ids::desc);
                                t.setProperty (ids::data, xml->toString(), nullptr);
                                list.appendChild (t, nullptr);
                            }
                    }
                    r.appendChild (list, nullptr);
                    r.setProperty (ids::ok, true, nullptr);
                }
                reply (r);
            }

            bool loadPlugin (const juce::ValueTree& v, juce::String& error)
            {
                juce::PluginDescription desc;
                if (auto xml = juce::parseXML (v[ids::desc].toString()))
                    desc.loadFromXml (*xml);
                else { error = BAL_TR ("Description de plugin invalide"); return false; }

                sampleRate = (double) v[ids::sr];
                blockSize = (int) v[ids::block];

                AudioPause pause (*this);
                window.reset();
                if (plugin != nullptr) { plugin->removeListener (this); plugin.reset(); }

                auto p = instantiatePlugin (formats, desc, sampleRate, blockSize, error);
                if (p == nullptr) { if (error.isEmpty()) error = BAL_TR ("Échec de création du plugin"); return false; }

                negotiateLayout (*p, (int) v[ids::channels]);
                p->setRateAndBufferSizeDetails (sampleRate, blockSize);
                p->prepareToPlay (sampleRate, blockSize);
                if (auto* mb = v[ids::data].getBinaryData())
                    if (mb->getSize() > 0)
                        p->setStateInformation (mb->getData(), (int) mb->getSize());

                const int ch = juce::jmax (p->getTotalNumInputChannels(), p->getTotalNumOutputChannels());
                if (ch > maxPluginChannels) { error = BAL_TR ("Trop de canaux"); return false; }

                plugin = std::move (p);
                plugin->addListener (this);
                const int np = juce::jmin (maxParams, plugin->getParameters().size());
                shared->numParams.store (np);
                for (int i = 0; i < np; ++i) shared->paramValues[i].store (plugin->getParameters()[i]->getValue());
                shared->latency.store (plugin->getLatencySamples());
                return true;
            }

            //==================================================================
            void run() override
            {
                audioThreadPriority::enterProAudio();   // MMCSS « Pro Audio » aussi dans la sandbox
                while (! threadShouldExit())
                {
                    sem.wait (-1);
                    if (threadShouldExit() || shared == nullptr || shared->quit.load()) break;

                    const auto req = shared->requestSeq.load (std::memory_order_acquire);
                    if (req == lastHandledSeq) continue;
                    lastHandledSeq = req;

                    inProcess.store (true);
                    juce::int32 flags = notReady;
                    if (ready.load() && plugin != nullptr)
                    {
                        processBlock();
                        flags = processed;
                    }
                    inProcess.store (false);

                    shared->heartbeat.fetch_add (1, std::memory_order_relaxed);
                    shared->responseFlags.store (flags, std::memory_order_relaxed);
                    shared->responseSeq.store (req, std::memory_order_release);
                }
            }

            void processBlock()
            {
                auto& sh = *shared;
                // événements de paramètres
                auto& params = plugin->getParameters();
                auto r = sh.paramRead.load (std::memory_order_relaxed);
                const auto w = sh.paramWrite.load (std::memory_order_acquire);
                while (r != w)
                {
                    const auto ev = sh.paramEvents[r % maxParamEvents];
                    if (auto* p = params[ev.index])
                    {
                        settingFromHost = true;
                        p->setValueNotifyingHost (ev.value); // nécessaire pour les APVTS (plugins BAL)
                        settingFromHost = false;
                    }
                    ++r;
                }
                sh.paramRead.store (r, std::memory_order_release);

                const int n = juce::jlimit (0, maxBlockSize, sh.numSamples.load());
                const int nc = juce::jlimit (0, maxPluginChannels, sh.numChannels.load());
                float* chans[maxPluginChannels];
                for (int c = 0; c < nc; ++c) chans[c] = sh.audio[c];
                juce::AudioBuffer<float> buf (chans, nc, n);

                midi.clear();
                const int nm = juce::jlimit (0, maxMidiEvents, sh.numMidi.load());
                for (int i = 0; i < nm; ++i)
                    midi.addEvent (sh.midi[i].data, sh.midi[i].size, sh.midi[i].sampleOffset);

                plugin->processBlock (buf, midi);
                sh.latency.store (plugin->getLatencySamples(), std::memory_order_relaxed);   // peut changer avec un réglage (lookahead…)

                // remonte une partie des valeurs de paramètres à chaque bloc (round-robin)
                const int np = juce::jmin (maxParams, params.size());
                for (int k = 0; k < 64 && np > 0; ++k)
                {
                    paramCursor = (paramCursor + 1) % np;
                    sh.paramValues[paramCursor].store (params[paramCursor]->getValue(), std::memory_order_relaxed);
                }
            }

            void audioProcessorParameterChanged (juce::AudioProcessor*, int index, float) override
            {
                if (settingFromHost || shared == nullptr) return;
                shared->lastTouchedIndex.store (index);
                shared->lastTouchedCounter.fetch_add (1);
            }
            void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails&) override {}
            void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int index) override
            {
                if (shared == nullptr) return;
                shared->lastTouchedIndex.store (index);
                shared->lastTouchedCounter.fetch_add (1);
            }

            juce::AudioPluginFormatManager formats;
            std::unique_ptr<juce::AudioProcessor> plugin;
            std::unique_ptr<PluginWindow> window;
            std::unique_ptr<juce::MemoryMappedFile> mapped;
            SharedBlock* shared = nullptr;
            IpcSemaphore sem;
            juce::uint32 lastHandledSeq = 0;
            std::atomic<bool> ready { false }, inProcess { false };
            double sampleRate = 48000.0;
            int blockSize = 512, paramCursor = 0;
            juce::MidiBuffer midi;
            static thread_local bool settingFromHost;
        };

        thread_local bool SandboxWorker::settingFromHost = false;

        std::unique_ptr<SandboxWorker>& workerInstance()
        {
            static std::unique_ptr<SandboxWorker> w;
            return w;
        }
    }

    bool startSandboxWorkerIfNeeded (const juce::String& commandLine)
    {
        if (! commandLine.contains (commandLineUID)) return false;
        auto w = std::make_unique<SandboxWorker>();
        if (! w->initialiseFromCommandLine (commandLine, commandLineUID, 4000))
            std::_Exit (1);
       #if JUCE_MAC
        juce::Process::setDockIconVisible (false);
       #endif
        juce::Process::setPriority (juce::Process::RealtimePriority);
        workerInstance() = std::move (w);
        return true;
    }

    bool isSandboxWorkerProcess() { return workerInstance() != nullptr; }

    void shutdownSandboxWorker() { workerInstance().reset(); }
}
