#pragma once
// Tests de torture : des milliers d'actions aléatoires (fausses manips comprises) pendant que le son tourne
// sur une carte son simulée (un vrai thread audio par moteur). But : aucun crash, aucun blocage,
// aucun NaN / Inf, aucune sortie hors limites. À lancer aussi sous AddressSanitizer / ThreadSanitizer.

#include <random>
#include <thread>

namespace torture
{
    /** Carte son factice : ce qu'il faut pour audioDeviceAboutToStart. */
    class FakeDevice : public juce::AudioIODevice
    {
    public:
        FakeDevice (int ins, int outs, double sr, int bs) : AudioIODevice ("Fake", "Fake"), nIn (ins), nOut (outs), rate (sr), block (bs) {}
        juce::StringArray getOutputChannelNames() override { juce::StringArray a; for (int i = 0; i < nOut; ++i) a.add ("Out " + juce::String (i + 1)); return a; }
        juce::StringArray getInputChannelNames() override  { juce::StringArray a; for (int i = 0; i < nIn; ++i) a.add ("In " + juce::String (i + 1)); return a; }
        juce::Array<double> getAvailableSampleRates() override { return { rate }; }
        juce::Array<int> getAvailableBufferSizes() override    { return { block }; }
        int getDefaultBufferSize() override                    { return block; }
        juce::String open (const juce::BigInteger&, const juce::BigInteger&, double, int) override { return {}; }
        void close() override {}
        bool isOpen() override { return true; }
        void start (juce::AudioIODeviceCallback*) override {}
        void stop() override {}
        bool isPlaying() override { return true; }
        juce::String getLastError() override { return {}; }
        int getCurrentBufferSizeSamples() override { return block; }
        double getCurrentSampleRate() override { return rate; }
        int getCurrentBitDepth() override { return 24; }
        juce::BigInteger getActiveOutputChannels() const override { juce::BigInteger b; b.setRange (0, nOut, true); return b; }
        juce::BigInteger getActiveInputChannels() const override  { juce::BigInteger b; b.setRange (0, nIn, true); return b; }
        int getOutputLatencyInSamples() override { return block; }
        int getInputLatencyInSamples() override  { return block; }
        int nIn, nOut;
        double rate;
        int block;
    };

    inline std::atomic<long long>& totalCallbacks() { static std::atomic<long long> n { 0 }; return n; }

    /** Un thread « audio » qui appelle le callback du moteur en continu (signal d'entrée : bruit + sinus). */
    class Driver
    {
    public:
        Driver (bal::AudioEngine& e, int ins, int outs, int block) : engine (e), dev (ins, outs, 48000.0, block)
        {
            engine.audioDeviceAboutToStart (&dev);
            th = std::thread ([this] { run(); });
        }
        ~Driver() { stop(); }
        void stop()
        {
            if (! th.joinable()) return;
            quit.store (true);
            th.join();
        }
        std::atomic<bool> bad { false };
        std::atomic<int> callbacks { 0 };
        std::atomic<double> worstMs { 0.0 };
        juce::String badWhat;
    private:
        void run()
        {
            std::vector<std::vector<float>> in ((size_t) dev.nIn, std::vector<float> ((size_t) dev.block)),
                                            out ((size_t) dev.nOut, std::vector<float> ((size_t) dev.block));
            std::vector<const float*> ip; std::vector<float*> op;
            for (auto& c : in) ip.push_back (c.data());
            for (auto& c : out) op.push_back (c.data());
            juce::Random rnd (1234);
            double ph = 0.0;
            juce::AudioIODeviceCallbackContext ctx;
            while (! quit.load())
            {
                for (auto& c : in)
                    for (auto& x : c) { x = 0.3f * (float) std::sin (ph) + 0.05f * (rnd.nextFloat() - 0.5f); ph += 0.0627; }
                const double t0 = juce::Time::getMillisecondCounterHiRes();
                engine.audioDeviceIOCallbackWithContext (ip.data(), dev.nIn, op.data(), dev.nOut, dev.block, ctx);
                const double dt = juce::Time::getMillisecondCounterHiRes() - t0;
                if (dt > worstMs.load()) worstMs.store (dt);
                for (int c = 0; c < dev.nOut; ++c)
                    for (auto x : out[(size_t) c])
                        if (! std::isfinite (x) || std::abs (x) > 64.0f)
                        {
                            if (! bad.exchange (true)) badWhat = "sortie " + juce::String (c + 1) + " = " + juce::String (x);
                            break;
                        }
                ++callbacks;
                ++totalCallbacks();
                std::this_thread::sleep_for (std::chrono::microseconds (600));   // ≈ temps réel accéléré
            }
        }
        bal::AudioEngine& engine;
        FakeDevice dev;
        std::thread th;
        std::atomic<bool> quit { false };
    };

    inline void pump (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }

    /** Fausses manips en rafale. steps = nombre d'actions. */
    inline void run (bal::PluginManager& pm, int steps, unsigned seed)
    {
        std::cout << "\n== Torture : " << steps << BAL_TR (" actions aléatoires, son en marche (graine ") << (int) seed << ") ==\n";
        std::mt19937 rng (seed);
        auto R = [&] (int n) { return n <= 1 ? 0 : (int) (rng() % (unsigned) n); };
        auto F = [&] { return (float) (rng() % 10001) / 10000.0f; };

        const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("bal-torture");
        dir.deleteRecursively(); dir.createDirectory();
        bal::Session::autosaveDirOverride = dir.getChildFile ("reglages");
        const auto wav = writeTestWav ("bal_torture.wav", 48000.0, 0.4, 330.0, 2);
        auto names = bal::InternalPlugins::getNames();
        names.removeString ("BAL CrashTest");   // plugin de test qui plante exprès (testé à part, en sandbox)

        auto s = std::make_unique<bal::Session> (pm);
        s->newSession();
        std::map<int, std::unique_ptr<Driver>> drivers;
        auto startDrivers = [&]
        {
            for (auto* e : s->getEngines())
                if (drivers.count (e->getId()) == 0)
                    drivers[e->getId()] = std::make_unique<Driver> (*e, 2 + R (15), 2 + R (15), 32 << R (4));
        };
        auto stopDriversNotIn = [&] (const std::set<int>& keep)
        {
            for (auto it = drivers.begin(); it != drivers.end();)
                if (keep.count (it->first) == 0) it = drivers.erase (it); else ++it;
        };
        startDrivers();

        juce::StringArray log;
        int opsDone = 0, worstStepMs = 0;
        bool hang = false;
        juce::String worstOp;
        for (int step = 0; step < steps && ! hang; ++step)
        {
            const int op = R (46);
            juce::String what;
            const double t0 = juce::Time::getMillisecondCounterHiRes();
            auto racks = s->getAllRacksOrdered();
            auto anyRack = [&] { return racks.empty() ? std::shared_ptr<bal::Rack>() : racks[(size_t) R ((int) racks.size())]; };
            auto anySlot = [&] (std::shared_ptr<bal::Rack>& rk) -> std::shared_ptr<bal::PluginSlot>
            {
                rk = anyRack();
                if (rk == nullptr || rk->getSlots().empty()) return {};
                auto sl = rk->getSlots();
                return sl[(size_t) R ((int) sl.size())];
            };
            auto engines = s->getEngines();
            const int eng = engines[(size_t) R ((int) engines.size())]->getId();
            juce::String err;
            switch (op)
            {
                case 0: case 1: what = "addRack"; s->addRack (eng, "R" + juce::String (step), 1 + R (8))->mute.store (R (2) == 0); break;
                case 2: what = "removeRack"; if (auto r = anyRack()) s->removeRack (r->getId()); break;
                case 3: case 4: case 5:
                    what = "insertPlugin";
                    if (auto r = anyRack()) s->insertPlugin (r->getId(), R (r->getNumSlots() + 2) - 1, bal::InternalPlugins::makeDescription (names[R (names.size())]), false, err);
                    break;
                case 6: { what = "removePlugin"; std::shared_ptr<bal::Rack> rk; if (auto sl = anySlot (rk)) s->removePlugin (rk->getId(), sl->getId()); break; }
                case 7: { what = "moveSlot"; std::shared_ptr<bal::Rack> rk; if (auto sl = anySlot (rk)) rk->moveSlot (rk->indexOfSlot (sl->getId()), R (rk->getNumSlots() + 3) - 1); break; }
                case 8: { what = "bypass/mute/solo"; std::shared_ptr<bal::Rack> rk; if (auto sl = anySlot (rk)) { sl->bypass.store (R (2)); sl->mute.store (R (5) == 0); sl->solo.store (R (6) == 0); } break; }
                case 9: { what = "slotGains"; std::shared_ptr<bal::Rack> rk; if (auto sl = anySlot (rk)) { sl->inGainDb.store (F() * 120.0f - 90.0f); sl->outGainDb.store (F() * 60.0f - 48.0f); sl->mix.store (F() * 1.4f - 0.2f); } break; }
                case 10: case 11:
                {
                    what = "param";
                    std::shared_ptr<bal::Rack> rk;
                    if (auto sl = anySlot (rk))
                        if (auto* run = sl->getRunner (0))
                            for (int k = 0; k < 6; ++k) run->setParameterValue (R (run->getNumParameters() + 3) - 1, F() * 1.2f - 0.1f);
                    break;
                }
                case 12: { what = "lane"; std::shared_ptr<bal::Rack> rk; if (auto sl = anySlot (rk)) sl->lane.store (R (5)); break; }
                case 13: what = "pdc"; if (auto r = anyRack()) r->delayCompensation.store (R (2) == 0); break;
                case 14: case 15:
                    what = "routing";
                    if (auto r = anyRack())
                        for (int c = 0; c < bal::maxRackChannels; ++c)
                        {
                            r->inputMap[(size_t) c].store (R (80) - 8);               // y compris hors carte / négatif
                            r->outputMap[(size_t) c].store (R (80) - 8);
                            r->setOutputMask (c, ((juce::uint64) rng() << 32) ^ rng());
                        }
                    break;
                case 16: what = "rackGains"; if (auto r = anyRack()) { r->inGainDb.store (F() * 100.0f - 80.0f); r->outGainDb.store (F() * 40.0f - 30.0f); r->mute.store (R (3) == 0); } break;
                case 17:
                {
                    what = "rackEngine";
                    if (auto r = anyRack())
                        if (auto* to = s->findEngineExact (eng))
                        {
                            if (auto* old = s->findEngine (r->engineId)) old->removeRack (r->getId());
                            to->addRack (r);
                            r->inputEngineId.store (0);
                        }
                    break;
                }
                case 18:
                    what = "addEngine";
                    if (engines.size() < 4) { s->addEngine ("E" + juce::String (step)); startDrivers(); }
                    break;
                case 19:
                    what = "removeEngine";
                    if (engines.size() > 1)
                    {
                        const int id = engines.back()->getId();
                        drivers.erase (id);               // la carte s'arrête d'abord (comme la vraie fermeture)
                        s->removeEngine (id);
                    }
                    break;
                case 20: what = "storeSnapshot"; s->storeSnapshot ({}); break;
                case 21: case 22: what = "recallSnapshot"; s->recallSnapshot (R ((int) s->snapshots.size() + 2) - 1); break;
                case 23: what = "deleteSnapshot"; s->deleteSnapshot (R ((int) s->snapshots.size() + 1) - 1); break;
                case 24: what = "addCue"; if (s->player->cues.size() < 20) { auto c = s->player->addCue (R (5) == 0 ? dir.getChildFile ("absent.wav") : wav); c->engineId = eng; c->outputs = { R (40), R (40) }; c->loop = R (3) == 0; } break;
                case 25: case 26:
                {
                    what = "playCue";
                    auto& pl = *s->player;
                    if (! pl.cues.empty()) { bal::ControlTarget t; t.type = bal::ControlTarget::Type::cuePlay; t.index = R ((int) pl.cues.size() + 2) - 1; s->setTargetValue (t, 1.0f, bal::Session::ChangeSource::controller); }
                    break;
                }
                case 27: { what = "go/stop"; bal::ControlTarget t; t.type = R (2) ? bal::ControlTarget::Type::cueGo : bal::ControlTarget::Type::cueStopAll; s->setTargetValue (t, 1.0f, bal::Session::ChangeSource::controller); break; }
                case 28: what = "removeCue"; if (! s->player->cues.empty()) s->player->removeCue (s->player->cues[(size_t) R ((int) s->player->cues.size())]->id); break;
                case 29: { what = "pad"; bal::ControlTarget t; t.type = bal::ControlTarget::Type::padTrigger; t.index = R (20) - 2; s->setTargetValue (t, (float) R (2), bal::Session::ChangeSource::controller); break; }
                case 30:
                {
                    what = "automation";
                    std::shared_ptr<bal::Rack> rk;
                    if (auto sl = anySlot (rk))
                    {
                        bal::ControlTarget t; t.type = bal::ControlTarget::Type::slotParam; t.slotId = sl->getId(); t.param = R (8);
                        for (int k = 0; k < 5; ++k) s->automation->targetChangedAt (t, F(), F() * 30.0);
                    }
                    break;
                }
                case 31: what = "timecode"; if (R (2)) s->timecode.play(); else s->timecode.stop(); s->timecode.locate (F() * 40.0); break;
                case 32: case 33: what = "undo"; s->flushUndoCheckpoint(); s->undo(); break;
                case 34: what = "redo"; s->redo(); break;
                case 35:
                {
                    what = "save+load";
                    const auto f = dir.getChildFile ("t.bal");
                    s->saveToFile (f);
                    std::set<int> keep;
                    if (auto x = juce::parseXML (f)) if (auto* ev = x->getChildByName ("ENGINES")) for (auto* et : ev->getChildIterator()) keep.insert (et->getIntAttribute ("id"));
                    stopDriversNotIn (keep);
                    juce::StringArray errs;
                    s->loadFromFile (f, errs);
                    startDrivers();
                    break;
                }
                case 36:
                {
                    what = "loadCorrupt";
                    // session abîmée (fichier tronqué, attributs aberrants) : ne doit jamais planter
                    auto text = s->toValueTree().toXmlString();
                    const int variant = R (4);
                    what << variant;
                    switch (variant)
                    {
                        case 0: text = text.substring (0, R (text.length())); break;
                        case 1: text = text.replace ("\"", "\"-", false).substring (0, 400000); break;
                        case 2: text = text.replace ("channels=\"", "channels=\"99", false); break;
                        default: text = text.replace ("id=\"", "id=\"" + juce::String (R (3)), false); break;
                    }
                    const auto f = dir.getChildFile ("corrompu.bal");
                    f.replaceWithText (text);
                    if (juce::SystemStats::getEnvironmentVariable ("BAL_KEEP_CORRUPT", {}).isNotEmpty()) f.copyFileTo (juce::File ("/tmp/corrompu_" + juce::String (step) + ".bal"));
                    for (auto& d : drivers) d.second->stop();
                    drivers.clear();
                    juce::StringArray errs;
                    if (! s->loadFromFile (f, errs)) s->newSession();
                    startDrivers();
                    break;
                }
                case 37:
                {
                    what = "csv";
                    const auto f = dir.getChildFile ("x.csv");
                    juce::String junk;
                    for (int k = 0; k < 40; ++k) junk << juce::String::charToString ((juce::juce_wchar) (R (3) == 0 ? ';' : R (3) == 0 ? '"' : R (6) == 0 ? '\n' : 32 + R (200)));
                    f.replaceWithText (R (2) ? junk : "Nom;Fichier;Sorties;Volume\n" + junk);
                    juce::StringArray w;
                    s->player->importCsv (f, R (2) == 0, w);
                    break;
                }
                case 38:
                {
                    what = "remote";
                    static const char* acts[] = { "go", "stopall", "standby", "playcue", "stopcue", "pad", "snap", "snapnext", "snapprev", "mute", "zz" };
                    s->remote->handle ("GET", juce::String ("/api/cmd?action=") + acts[R (11)] + "&i=" + juce::String (R (40) - 5) + "&rack=" + juce::String (R (200)) + "&on=" + juce::String (R (2)), "t");
                    s->remote->handle ("GET", "/api/state", "t");
                    break;
                }
                case 39:
                {
                    what = "preset";
                    if (auto r = anyRack())
                    {
                        const auto f = dir.getChildFile ("p.balrack");
                        s->saveRackPreset (*r, f);
                        juce::StringArray errs;
                        if (R (2)) s->addRackFromPreset (f, eng, errs);
                        else s->insertChainPreset (r->getId(), R (r->getNumSlots() + 1), f, errs);
                    }
                    break;
                }
                case 40: { what = "dualMono"; std::shared_ptr<bal::Rack> rk; if (auto sl = anySlot (rk)) s->reloadSlot (rk->getId(), sl->getId(), false, (bal::PluginSlot::ChannelMode) R (3), err); break; }
                case 41: { what = "setState"; std::shared_ptr<bal::Rack> rk; if (auto sl = anySlot (rk)) if (auto* run = sl->getRunner (0)) { juce::MemoryBlock mb; for (int k = 0; k < R (300); ++k) mb.append (&k, 1); run->setState (R (2) ? mb : run->getState()); } break; }
                case 42: what = "moveRack"; if (auto r = anyRack()) s->moveRack (r->getId(), R ((int) racks.size() + 3) - 1); break;
                case 43: what = "updateSnapshot"; s->updateSnapshot (R ((int) s->snapshots.size() + 1) - 1); break;
                case 44: what = "standby"; s->player->setStandby (R ((int) s->player->cues.size() + 4) - 2); break;
                case 45: what = "newSession"; if (R (8) == 0) { for (auto& d : drivers) d.second->stop(); drivers.clear(); s->newSession(); startDrivers(); } break;
                default: break;
            }
            pump (R (4) == 0 ? 15 : 1);
            const int dt = (int) (juce::Time::getMillisecondCounterHiRes() - t0);
            if (dt > worstStepMs) { worstStepMs = dt; worstOp = what; }
            if (dt > 1500) std::cout << "  (lent : " << what << " " << dt << " ms, etape " << step << ")\n";
            if (dt > 15000) { hang = true; log.add ("BLOCAGE " + what); }
            ++opsDone;
            for (auto& d : drivers)
                if (d.second->bad.load()) { log.add ("Etape " + juce::String (step) + " (" + what + ") : " + d.second->badWhat); d.second->bad.store (false); }
        }
        double worstCb = 0.0;
        for (auto& d : drivers) worstCb = juce::jmax (worstCb, d.second->worstMs.load());
        const long long cbs = totalCallbacks().exchange (0);
        drivers.clear();
        s.reset();
        bal::Session::autosaveDirOverride = juce::File();
        dir.deleteRecursively();
        check (! hang, BAL_TR ("Torture : aucun blocage (pire action ") + juce::String (worstStepMs) + " ms : " + worstOp + ")");
        check (log.isEmpty(), BAL_TR ("Torture : aucune sortie NaN / Inf / hors limites") + (log.isEmpty() ? juce::String() : " — " + log.joinIntoString (" | ").substring (0, 400)));
        check (opsDone == steps && cbs > steps, BAL_TR ("Torture : ") + juce::String (opsDone) + BAL_TR (" actions, ") + juce::String ((juce::int64) cbs)
                                                + BAL_TR (" blocs audio traités, pire bloc ") + juce::String (worstCb, 2) + " ms");
    }
}
