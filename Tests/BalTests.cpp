#include <thread>
/*  Suite de tests BAL : DSP de la banque, timecode LTC/MTC, routing des racks, snapshots,
    sauvegarde de session, OSC / MIDI learn, automation et cues, sandbox (crash et blocage).
    L'exécutable sert aussi de process sandbox pour ses propres tests. */

#include "DspTests.h"
#include "Core/Session.h"
#include "Sandbox/SandboxRunner.h"
#include "Sandbox/SandboxWorker.h"
#include "Core/ClockBridge.h"


using namespace baltest;

namespace
{
    void pump (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }

    template <typename Pred>
    bool waitFor (Pred&& p, int timeoutMs)
    {
        const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;
        while (juce::Time::getMillisecondCounter() < end)
        {
            if (p()) return true;
            pump (20);
        }
        return p();
    }

    /** Fait passer un sinus dans un rack comme le ferait le callback du périphérique. */
    float rackToneGainDb (bal::Rack& rack, double freq, float amp = 0.25f, double seconds = 0.5)
    {
        const int bs = rack.getBlockSize();
        juce::AudioBuffer<float> in (2, bs), out (2, bs);
        const int total = (int) (SR * seconds);
        double sum = 0; int cnt = 0;
        for (int pos = 0; pos < total; pos += bs)
        {
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < bs; ++i)
                    in.setSample (c, i, amp * (float) std::sin (2.0 * juce::MathConstants<double>::pi * freq * (pos + i) / SR));
            out.clear();
            rack.process (in.getArrayOfReadPointers(), 2, out.getArrayOfWritePointers(), 2, bs);
            if (pos > total / 2)
                for (int i = 0; i < bs; ++i) { sum += (double) out.getSample (0, i) * out.getSample (0, i); ++cnt; }
        }
        return bal::gainToDb ((float) std::sqrt (sum / juce::jmax (1, cnt))) - bal::gainToDb (amp / std::sqrt (2.0f));
    }

    //==========================================================================
    void timecodeTests()
    {
        std::cout << "\n== Timecode ==\n";
        for (double fps : { 24.0, 25.0, 30.0 })
        {
            bal::LtcEncoder enc;
            bal::TimecodeFrame start { 10, 59, 58, 0, fps, false };
            enc.setFrame (start);
            bal::LtcDecoder dec;
            std::vector<float> buf (512);
            bal::TimecodeFrame last; int decoded = 0;
            for (int b = 0; b < (int) (SR * 3 / 512); ++b)
            {
                enc.generate (buf.data(), 512, SR, 0.4f);
                if (dec.process (buf.data(), 512, SR)) { last = dec.lastFrame; ++decoded; }
            }
            const bool ok = decoded > (int) (fps * 2.5) && last.hours == 11 && last.minutes == 0 && last.seconds == 0 && std::abs (last.fps - fps) < 0.01;
            check (ok, "LTC " + juce::String (fps, 0) + " i/s : " + juce::String (decoded) + BAL_TR (" trames décodées, dernière ") + last.toString()
                       + " @" + juce::String (last.fps, 2) + " (passage 10:59:59 -> 11:00:00)");
        }

        // LTC avec bruit et niveau faible
        {
            bal::LtcEncoder enc; enc.setFrame ({ 1, 2, 3, 4, 25.0, false });
            bal::LtcDecoder dec; juce::Random r (9);
            std::vector<float> buf (480); int decoded = 0;
            for (int b = 0; b < 200; ++b)
            {
                enc.generate (buf.data(), 480, SR, 0.1f);
                for (auto& s : buf) s += 0.01f * (r.nextFloat() * 2 - 1);
                if (dec.process (buf.data(), 480, SR)) ++decoded;
            }
            check (decoded > 40, BAL_TR ("LTC à -20 dBFS avec bruit : ") + juce::String (decoded) + BAL_TR (" trames décodées"));
        }

        // MTC quarter frames
        {
            bal::TimecodeManager tc;
            tc.setSource (bal::TimecodeManager::Source::mtc);
            auto sendTc = [&] (int h, int m, int s, int f)
            {
                const int rateCode = 1; // 25 i/s
                const int pieces[8] = { f & 15, f >> 4, s & 15, s >> 4, m & 15, m >> 4, h & 15, ((h >> 4) & 1) | (rateCode << 1) };
                for (int p = 0; p < 8; ++p) tc.injectMidi (juce::MidiMessage::quarterFrame (p, pieces[p]));
            };
            sendTc (1, 2, 3, 4);
            sendTc (1, 2, 3, 6);
            const double expected = 3600 + 120 + 3 + 6 / 25.0 + 2 / 25.0;
            const double got = tc.getPositionSeconds();
            check (std::abs (got - expected) < 0.05 && tc.isRunning(), "MTC quarter-frame 01:02:03:06 -> " + juce::String (got, 3) + " s (attendu " + juce::String (expected, 3) + ")");
            tc.injectMidi (juce::MidiMessage::fullFrame (0, 10, 0, 0, juce::MidiMessage::fps25));
            check (std::abs (tc.getPositionSeconds() - 600.0) < 0.01 && ! tc.isRunning(), BAL_TR ("MTC full-frame = locate à 00:10:00:00"));
        }

        // TimecodeManager LTC via le tap audio
        {
            bal::TimecodeManager tc;
            tc.ltcEngineId.store (7); tc.ltcChannel.store (1);
            tc.setSource (bal::TimecodeManager::Source::ltc);
            bal::LtcEncoder enc; enc.setFrame ({ 0, 1, 0, 0, 25.0, false });
            std::vector<float> ltc (256), silence (256, 0.0f);
            for (int b = 0; b < 200; ++b)
            {
                enc.generate (ltc.data(), 256, SR, 0.4f);
                const float* ins[2] = { silence.data(), ltc.data() };
                tc.audioInputReceived (7, ins, 2, 256, SR);
            }
            const double expected = 60.0 + 200.0 * 256 / SR;
            check (tc.isRunning() && std::abs (tc.getPositionSeconds() - expected) < 0.1,
                   BAL_TR ("Chase LTC sur l'entrée 2 : ") + tc.getDisplayString() + " (" + juce::String (tc.getPositionSeconds(), 2) + " s, attendu ~" + juce::String (expected, 2) + ")");
        }
    }

    //==========================================================================
    void sessionTests (bal::PluginManager& pm)
    {
        std::cout << "\n== Racks, slots, routing ==\n";
        bal::Session session (pm);
        session.newSession();
        auto* engine = session.getEngines().front();
        check (session.getAllRacksOrdered().empty(), BAL_TR ("Nouvelle session : aucun rack par défaut"));
        auto rack = session.addRack (engine->getId(), "Rack 1", 2);
        check (rack->mute.load(), BAL_TR ("Nouveau rack créé muté (anti-larsen)"));
        rack->mute.store (false);
        rack->prepare (SR, BS);
        rack->inputMap[0].store (0); rack->inputMap[1].store (1);
        rack->outputMap[0].store (0); rack->outputMap[1].store (1);
        juce::ignoreUnused (engine);

        check (std::abs (rackToneGainDb (*rack, 1000)) < 0.05f, "Rack vide : transparent");

        juce::String err;
        auto eq = session.insertPlugin (rack->getId(), -1, bal::InternalPlugins::makeDescription ("BAL EQ8"), false, err);
        check (eq != nullptr && err.isEmpty(), "Insertion BAL EQ8 dans le rack");
        auto* eqProc = dynamic_cast<bal::EQ8*> (&dynamic_cast<bal::InProcessRunner*> (eq->getRunner())->getProcessor());
        for (int b = 1; b <= 8; ++b) setP (*eqProc, "b" + juce::String (b) + "on", 0);
        setP (*eqProc, "b3on", 1); setP (*eqProc, "b3type", 0); setP (*eqProc, "b3freq", 1000); setP (*eqProc, "b3gain", 6); setP (*eqProc, "b3q", 1);
        check (std::abs (rackToneGainDb (*rack, 1000) - 6.0f) < 0.3f, BAL_TR ("EQ +6 dB dans la chaîne"));

        eq->outGainDb.store (-6.0f);
        check (std::abs (rackToneGainDb (*rack, 1000)) < 0.3f, "Gain de sortie du slot -6 dB");
        eq->inGainDb.store (3.0f);
        check (std::abs (rackToneGainDb (*rack, 1000) - 3.0f) < 0.3f, BAL_TR ("Gain d'entrée du slot +3 dB"));
        eq->inGainDb.store (0.0f); eq->outGainDb.store (0.0f);

        eq->bypass.store (true);
        check (std::abs (rackToneGainDb (*rack, 1000)) < 0.05f, "Bypass du slot");
        eq->bypass.store (false);

        eq->mix.store (0.5f);
        const float halfMix = rackToneGainDb (*rack, 1000);
        check (halfMix > 1.5f && halfMix < 5.5f, "Mix 50 % : " + juce::String (halfMix, 2) + " dB");
        eq->mix.store (1.0f);

        eq->mute.store (true);
        check (rackToneGainDb (*rack, 1000) < -90.0f, "Mute du slot");
        eq->mute.store (false);

        // Solo / isolement : un second slot (+6 dB comp-like via CrashTest gain) puis solo sur EQ
        auto gainSlot = session.insertPlugin (rack->getId(), -1, bal::InternalPlugins::makeDescription ("BAL CrashTest"), false, err);
        check (std::abs (rackToneGainDb (*rack, 1000) - 12.0f) < 0.3f, BAL_TR ("Deux slots en série : +12 dB"));
        eq->solo.store (true);
        check (std::abs (rackToneGainDb (*rack, 1000) - 6.0f) < 0.3f, BAL_TR ("Solo (isolement) d'un slot : les autres sont bypassés"));
        eq->solo.store (false);

        // Routing : sortie du plugin seulement sur le canal gauche
        {
            std::vector<bal::PluginSlot::Routing> rt (1);
            rt[0].inMap[0] = 0; rt[0].inMap[1] = 1;
            rt[0].outMask[0] = 1u; rt[0].outMask[1] = 0u; // R non routé -> reste sec
            gainSlot->setCustomRouting (rt);
            juce::AudioBuffer<float> in (2, BS), out (2, BS);
            for (int k = 0; k < 40; ++k)
            {
                for (int i = 0; i < BS; ++i) { in.setSample (0, i, 0.1f); in.setSample (1, i, 0.1f); }
                out.clear();
                rack->process (in.getArrayOfReadPointers(), 2, out.getArrayOfWritePointers(), 2, BS);
            }
            const float l = out.getSample (0, BS - 1), r = out.getSample (1, BS - 1);
            // signal continu : la cloche 1 kHz de l'EQ ne fait rien, seul le slot +6 dB agit, et seulement sur L
            check (std::abs (bal::gainToDb (l / 0.1f) - 6.0f) < 0.5f && std::abs (bal::gainToDb (r / 0.1f)) < 0.5f,
                   BAL_TR ("Routing personnalisé : L traité (+") + juce::String (bal::gainToDb (l / 0.1f), 1) + BAL_TR (" dB), R sec après le slot (+") + juce::String (bal::gainToDb (r / 0.1f), 1) + " dB)");
            gainSlot->routingMode = bal::PluginSlot::RoutingMode::automatic;
            gainSlot->computeAutoRouting (2);
        }

        // Dual mono forcé
        {
            bal::PluginSlot dm;
            dm.channelMode = bal::PluginSlot::ChannelMode::dualMono;
            dm.load (pm, bal::InternalPlugins::makeDescription ("BAL Comp"), false, 2, SR, BS, err);
            check (dm.isDualMono() && dm.getRunner (0)->getNumInputs() == 1, BAL_TR ("Dual mono : 2 instances mono dans un rack stéréo"));
            dm.setParameterValue (0, 0.25f);
            check (std::abs (dm.getRunner (1)->getParameterValue (0) - 0.25f) < 1.0e-4f, BAL_TR ("Dual mono : paramètres liés"));
        }

        // Rack mono : un plugin stéréo reçoit le canal mono sur ses deux entrées
        {
            auto monoRack = session.addRack (session.getEngines().front()->getId(), "Mono", 1);
            monoRack->mute.store (false);
            monoRack->prepare (SR, BS);
            monoRack->inputMap[0].store (0); monoRack->outputMap[0].store (0);
            auto s = session.insertPlugin (monoRack->getId(), -1, bal::InternalPlugins::makeDescription ("BAL CrashTest"), false, err);
            check (s != nullptr && std::abs (rackToneGainDb (*monoRack, 500) - 6.0f) < 0.3f, "Rack mono + plugin : gestion mono automatique");
            session.removeRack (monoRack->getId());
        }

        // Automation enregistrée depuis l'éditeur d'un plugin (mouvement utilisateur, pas BAL)
        {
            session.timecode.setSource (bal::TimecodeManager::Source::internal);
            session.timecode.locate (10.0);
            session.timecode.play();
            session.automation->recordArmed.store (true);
            auto* p = dynamic_cast<bal::InProcessRunner*> (eq->getRunner())->getProcessor().getParameters()[2];
            p->beginChangeGesture(); p->setValueNotifyingHost (0.3f); p->setValueNotifyingHost (0.6f); p->endChangeGesture();
            session.pollEditorMovements();
            session.automation->recordArmed.store (false);
            session.timecode.stop();
            const auto last = session.getLastTouchedTarget();
            bool found = false; float lastVal = -1.0f;
            {
                const juce::ScopedLock sl (session.automation->lock);
                for (auto& l : session.automation->lanes)
                    if (l.target.type == bal::ControlTarget::Type::slotParam && l.target.slotId == eq->getId() && l.target.param == 2)
                    { found = ! l.points.empty(); lastVal = l.points.back().value; }
            }
            check (found && std::abs (lastVal - 0.6f) < 1.0e-4f && last.param == 2,
                   BAL_TR ("Automation enregistrée depuis l'éditeur du plugin (« ") + eq->getParameterName (2) + BAL_TR (" »), valeur lisible : ")
                   + session.describeValue (last, 0.6f));
            const juce::ScopedLock sl (session.automation->lock);
            session.automation->lanes.clear();
        }

        // Presets : rack entier et suite de plugins, avec réglages
        {
            auto pf = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("bal_preset_test.balrack");
            const float before = eq->getParameterValue (2);
            eq->setParameterValue (2, 0.77f);
            check (session.saveRackPreset (*rack, pf), BAL_TR ("Preset de rack enregistré"));
            juce::StringArray errs;
            auto copy = session.addRackFromPreset (pf, session.getEngines().front()->getId(), errs);
            check (copy != nullptr && copy->getNumSlots() == rack->getNumSlots() && copy->mute.load()
                   && std::abs (copy->getSlot (0)->getParameterValue (2) - 0.77f) < 1.0e-3f && copy->getSlot (0)->getId() != eq->getId(),
                   BAL_TR ("Rack recréé depuis le preset : plugins et réglages identiques, nouveaux identifiants, créé muté"));
            auto pc = pf.getSiblingFile ("bal_chain_test.balrack");
            check (session.saveChainPreset (*rack, { eq->getId() }, pc), BAL_TR ("Preset de chaîne enregistré"));
            const int n0 = copy->getNumSlots();
            session.insertChainPreset (copy->getId(), 0, pc, errs);
            check (copy->getNumSlots() == n0 + 1 && std::abs (copy->getSlot (0)->getParameterValue (2) - 0.77f) < 1.0e-3f,
                   BAL_TR ("Suite de plugins insérée dans un rack existant, avec ses réglages"));
            session.removeRack (copy->getId());
            eq->setParameterValue (2, before);
            pf.deleteFile(); pc.deleteFile();
        }

        // Sorties multiples : un rack mono vers les sorties 1 et 2
        {
            auto mr = session.addRack (session.getEngines().front()->getId(), "Mono multi", 1);
            mr->mute.store (false);
            mr->prepare (SR, BS);
            mr->inputMap[0].store (0);
            mr->setOutputMask (0, 0b11);
            juce::AudioBuffer<float> in (2, BS), out (2, BS);
            for (int i = 0; i < BS; ++i) { in.setSample (0, i, 0.5f); in.setSample (1, i, 0.0f); }
            out.clear();
            for (int k = 0; k < 4; ++k) { out.clear(); mr->process (in.getArrayOfReadPointers(), 2, out.getArrayOfWritePointers(), 2, BS); }
            auto v = mr->toValueTree (false);
            juce::StringArray errs;
            auto mr2 = bal::Rack::fromValueTree (v, pm, SR, BS, errs);
            check (std::abs (out.getSample (0, BS - 1) - 0.5f) < 1.0e-4f && std::abs (out.getSample (1, BS - 1) - 0.5f) < 1.0e-4f
                   && mr2->getOutputMask (0) == 0b11,
                   BAL_TR ("Rack mono vers deux sorties à la fois (sauvegardé)"));
            session.removeRack (mr->getId());
        }

        // Traitement parallèle + compensation de latence
        {
            auto pr = session.addRack (session.getEngines().front()->getId(), "Parallele", 2);
            pr->mute.store (false);
            pr->prepare (SR, BS);
            pr->inputMap[0].store (0); pr->inputMap[1].store (1);
            pr->outputMap[0].store (0); pr->outputMap[1].store (1);
            auto a = session.insertPlugin (pr->getId(), -1, bal::InternalPlugins::makeDescription ("BAL CrashTest"), false, err);
            auto b = session.insertPlugin (pr->getId(), -1, bal::InternalPlugins::makeDescription ("BAL CrashTest"), false, err);
            float best = 0.5f, bestErr = 1.0e9f;                                   // valeur normalisée de 0 dB
            for (int k = 0; k <= 2000; ++k)
            {
                a->setParameterValue (0, (float) k / 2000.0f);
                const float e = std::abs (a->getParameterText (0).getFloatValue());
                if (e < bestErr) { bestErr = e; best = (float) k / 2000.0f; }
            }
            a->setParameterValue (0, best); b->setParameterValue (0, best);       // 0 dB chacun
            a->lane.store (1); b->lane.store (2);
            check (std::abs (rackToneGainDb (*pr, 750) - 6.02f) < 0.1f, BAL_TR ("Deux branches parallèles A + B : sommées (+6 dB)"));
            a->setParameterValue (3, 0.5f);                                        // branche A : 32 éch. de latence
            rackToneGainDb (*pr, 750, 0.25f, 0.1);                                 // le plugin annonce sa latence
            const float off = rackToneGainDb (*pr, 750);
            check (off < -30.0f, BAL_TR ("Sans compensation : branche retardée de 32 éch. -> annulation à 750 Hz (") + juce::String (off, 1) + " dB)");
            pr->delayCompensation.store (true);
            rackToneGainDb (*pr, 750, 0.25f, 0.1);
            const float on = rackToneGainDb (*pr, 750);
            check (std::abs (on - 6.02f) < 0.1f && pr->getTotalLatencySamples() == 32,
                   BAL_TR ("Compensation de latence : branches réalignées (") + juce::String (on, 2) + " dB, latence chaîne " + juce::String (pr->getTotalLatencySamples()) + BAL_TR (" éch.)"));
            // dry/wet compensé : mix 50 % d'un plugin à 32 éch. de latence -> pas de filtrage en peigne
            a->lane.store (0); b->lane.store (0); b->bypass.store (true);
            a->mix.store (0.5f);
            rackToneGainDb (*pr, 750, 0.25f, 0.2);
            const float mixOn = rackToneGainDb (*pr, 750);
            check (std::abs (mixOn) < 0.1f, BAL_TR ("Dry/wet compensé : pas d'annulation (") + juce::String (mixOn, 2) + " dB)");
            session.removeRack (pr->getId());
        }

        // Patch libre du rack (wire view) : sauts de plugins, plugin -> plugin, sommes, sortie patchée
        {
            auto rr = session.addRack (session.getEngines().front()->getId(), "Patch", 2);
            rr->mute.store (false);
            rr->prepare (SR, BS);
            rr->inputMap[0].store (0); rr->inputMap[1].store (1);
            rr->outputMap[0].store (0); rr->outputMap[1].store (1);
            auto a = session.insertPlugin (rr->getId(), -1, bal::InternalPlugins::makeDescription ("BAL CrashTest"), false, err);
            auto b = session.insertPlugin (rr->getId(), -1, bal::InternalPlugins::makeDescription ("BAL CrashTest"), false, err);
            auto c = session.insertPlugin (rr->getId(), -1, bal::InternalPlugins::makeDescription ("BAL CrashTest"), false, err);
            auto normFor = [&] (float db)
            {
                float best = 0.5f, bestErr = 1.0e9f;
                for (int k = 0; k <= 2000; ++k)
                {
                    a->setParameterValue (0, (float) k / 2000.0f);
                    const float e = std::abs (a->getParameterText (0).getFloatValue() - db);
                    if (e < bestErr) { bestErr = e; best = (float) k / 2000.0f; }
                }
                return best;
            };
            const float six = normFor (6.0f), zero = normFor (0.0f);
            a->setParameterValue (0, six); b->setParameterValue (0, six); c->setParameterValue (0, zero);
            const float ga = a->getParameterText (0).getFloatValue();
            check (std::abs (rackToneGainDb (*rr, 750) - 2.0f * ga) < 0.15f, BAL_TR ("Patch : chaîne par défaut A -> B -> C"));
            rr->ensureRoutingBuffers();
            c->sources[0].store (a->getId());
            check (std::abs (rackToneGainDb (*rr, 750) - ga) < 0.15f, BAL_TR ("Patch : A -> C en sautant B"));
            c->sources[0].store (-1);
            check (std::abs (rackToneGainDb (*rr, 750)) < 0.15f, BAL_TR ("Patch : entrée du rack -> C (saute A et B)"));
            c->sources[1].store (b->getId());
            const float sum = rackToneGainDb (*rr, 750);
            const float expect = 20.0f * std::log10 (1.0f + std::pow (10.0f, 2.0f * ga / 20.0f));
            check (std::abs (sum - expect) < 0.2f, BAL_TR ("Patch : deux sources sommées (") + juce::String (sum, 2) + " dB)");
            c->sources[0].store (c->getId());     // source en aval / elle-même : ignorée, pas de boucle
            const float self = rackToneGainDb (*rr, 750);
            check (std::isfinite (self) && std::abs (self - 2.0f * ga) < 0.15f, BAL_TR ("Patch : source invalide ignorée"));
            rr->outSources[0].store (a->getId());
            check (std::abs (rackToneGainDb (*rr, 750) - ga) < 0.15f, BAL_TR ("Patch : sortie du rack prise après A"));
            auto v = rr->toValueTree (false);
            juce::StringArray errs;
            auto rr2 = bal::Rack::fromValueTree (v, pm, SR, BS, errs);
            auto s2 = rr2->getSlots();
            check (s2.size() == 3 && s2[2]->sourcesToString() == c->sourcesToString() && rr2->outSources[0].load() == s2[0]->getId()
                       && rr2->hasCustomRouting(),
                   BAL_TR ("Patch libre sauvegardé et rechargé"));
            for (auto& x : c->sources) x.store (0);
            for (auto& x : rr->outSources) x.store (0);
            check (std::abs (rackToneGainDb (*rr, 750) - 2.0f * ga) < 0.15f && ! rr->hasCustomRouting(), BAL_TR ("Patch retiré : retour à la chaîne normale"));
            // groupe parallèle patché depuis l'entrée du rack : A en série, (B | C) lit l'entrée
            b->lane.store (1); c->lane.store (2);
            b->sources[0].store (-1); c->sources[0].store (-1);
            const float par = rackToneGainDb (*rr, 750);
            const float expectPar = 20.0f * std::log10 (std::pow (10.0f, ga / 20.0f) + 1.0f);
            check (std::abs (par - expectPar) < 0.2f, BAL_TR ("Patch : groupe parallèle alimenté par l'entrée du rack (") + juce::String (par, 2) + " dB)");
            session.removeRack (rr->getId());
        }

        //======================================================================
        std::cout << "\n== Snapshots ==\n";
        setP (*eqProc, "b3gain", 6);
        session.storeSnapshot ("Couplet");
        setP (*eqProc, "b3gain", -10);
        eq->bypass.store (true);
        session.storeSnapshot ("Refrain");
        session.recallSnapshot (0);
        check (! eq->bypass.load() && std::abs (eqProc->param ("b3gain") - 6.0f) < 0.05f, BAL_TR ("Rappel snapshot 1 : bypass + état du plugin"));
        session.recallSnapshot (1);
        check (eq->bypass.load() && std::abs (eqProc->param ("b3gain") + 10.0f) < 0.05f, "Rappel snapshot 2");
        eq->bypass.store (false);

        //======================================================================
        std::cout << "\n== OSC / MIDI ==\n";
        {
            juce::OSCMessage m ("/bal/rack/1/slot/1/bypass", 1.0f);
            session.control->handleOsc (m);
            check (eq->bypass.load(), "OSC /bal/rack/1/slot/1/bypass 1");
            session.control->handleOsc (juce::OSCMessage ("/bal/rack/1/slot/1/bypass", 0));
            session.control->handleOsc (juce::OSCMessage ("/bal/rack/1/slot/2/outgain", -12.0f));
            check (std::abs (gainSlot->outGainDb.load() + 12.0f) < 0.01f, "OSC gain de sortie en dB");
            gainSlot->outGainDb.store (0);
            session.control->handleOsc (juce::OSCMessage ("/bal/snapshot/recall", juce::String ("Couplet")));
            check (session.currentSnapshot == 0, "OSC rappel de snapshot par nom");
            session.control->handleOsc (juce::OSCMessage ("/bal/snapshot/next"));
            check (session.currentSnapshot == 1, "OSC snapshot suivant");
            eq->bypass.store (false);

            // MIDI learn sur le paramètre 'B3 Gain' de l'EQ
            int gainIndex = -1;
            for (int i = 0; i < eq->getNumParameters(); ++i) if (eq->getParameterName (i) == "B3 Gain") gainIndex = i;
            bal::ControlTarget t; t.type = bal::ControlTarget::Type::slotParam; t.slotId = eq->getId(); t.param = gainIndex;
            session.control->startLearn (t);
            session.control->handleMidi (juce::MidiMessage::controllerEvent (3, 21, 10));
            check (session.control->midiMappings.size() == 1 && ! session.control->isLearning(), "MIDI learn : CC21 canal 3 appris");
            session.control->handleMidi (juce::MidiMessage::controllerEvent (3, 21, 127));
            check (std::abs (eqProc->param ("b3gain") - 24.0f) < 0.05f, "CC21 = 127 -> B3 Gain = +24 dB");
            session.control->handleMidi (juce::MidiMessage::controllerEvent (3, 21, 0));
            check (std::abs (eqProc->param ("b3gain") + 24.0f) < 0.05f, "CC21 = 0 -> B3 Gain = -24 dB");

            // note -> toggle bypass
            bal::ControlTarget bt; bt.type = bal::ControlTarget::Type::slotBypass; bt.slotId = eq->getId();
            session.control->startLearn (bt);
            session.control->handleMidi (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100));
            session.control->handleMidi (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100));
            check (eq->bypass.load(), "Note learn en mode bascule : bypass ON");
            session.control->handleMidi (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100));
            check (! eq->bypass.load(), "Note learn en mode bascule : bypass OFF");

            session.control->handleMidi (juce::MidiMessage::programChange (1, 0));
            check (session.currentSnapshot == 0, "Program Change 1 -> snapshot 1");

            // OSC learn sur une adresse personnalisée
            bal::ControlTarget mt; mt.type = bal::ControlTarget::Type::slotMix; mt.slotId = eq->getId();
            session.control->startLearn (mt);
            session.control->handleOsc (juce::OSCMessage ("/console/fader/3", 0.2f));
            session.control->handleOsc (juce::OSCMessage ("/console/fader/3", 0.7f));
            check (std::abs (eq->mix.load() - 0.7f) < 0.01f, "OSC learn : /console/fader/3 -> Mix");
            eq->mix.store (1.0f);

            // LEARN global : touche du clavier sur une commande, et bouton quelconque de l'interface en MIDI / OSC
            {
                bal::ControlTarget pt; pt.type = bal::ControlTarget::Type::slotBypass; pt.slotId = eq->getId();
                eq->bypass.store (false);
                session.control->startLearn (pt);
                const bool learnt = session.control->learnKey (juce::KeyPress ('b', juce::ModifierKeys::ctrlModifier, 0));
                session.control->handleKey (juce::KeyPress ('b', juce::ModifierKeys::ctrlModifier, 0));
                check (learnt && ! session.control->isLearning() && eq->bypass.load(), juce::String (juce::CharPointer_UTF8 ("LEARN clavier : Ctrl+B apprise, bascule le bypass")));
                eq->bypass.store (false);

                int fired = 0, firedHash = 0;
                session.control->onUiButton = [&] (int h) { ++fired; firedHash = h; };
                bal::ControlTarget ut; ut.type = bal::ControlTarget::Type::uiButton; ut.index = 123456;
                session.control->uiButtonNames[ut.index] = "MainComponent/Segmented|Multipiste#2";
                session.control->startLearn (ut);
                session.control->handleMidi (juce::MidiMessage::noteOn (5, 70, (juce::uint8) 100));
                session.control->handleMidi (juce::MidiMessage::noteOn (5, 70, (juce::uint8) 100));
                session.control->startLearn (ut);
                session.control->handleOsc (juce::OSCMessage ("/regie/vue/multi", 1.0f));
                session.control->handleOsc (juce::OSCMessage ("/regie/vue/multi", 1.0f));
                session.control->startLearn (ut);
                session.control->learnKey (juce::KeyPress (juce::KeyPress::F5Key));
                session.control->handleKey (juce::KeyPress (juce::KeyPress::F5Key));
                check (fired == 3 && firedHash == 123456 && session.describeTarget (ut).endsWith ("Multipiste"),
                       juce::String (juce::CharPointer_UTF8 ("LEARN : un bouton d'interface se déclenche par note MIDI, OSC et touche (")) + juce::String (fired) + ")");
                // sauvegarde / rappel avec la session
                auto saved = session.control->toValueTree();
                session.control->fromValueTree (saved);
                check (session.control->keyMappings.size() == 2 && session.control->uiButtonNames.count (123456) == 1,
                       juce::String (juce::CharPointer_UTF8 ("LEARN : touches et boutons assignés sauvegardés avec la session")));
                session.control->removeMappingsFor (ut);
                session.control->keyMappings.clear();
                session.control->onUiButton = nullptr;
            }
        }

        //======================================================================
        std::cout << "\n== Automation et cues ==\n";
        {
            bal::ControlTarget t; t.type = bal::ControlTarget::Type::slotOutGain; t.slotId = gainSlot->getId();
            {
                const juce::ScopedLock sl (session.automation->lock);
                bal::AutomationLane lane; lane.target = t;
                lane.addPoint (10.0, bal::ControlTarget::gainDbToNorm (0.0f));
                lane.addPoint (20.0, bal::ControlTarget::gainDbToNorm (-20.0f));
                session.automation->lanes.push_back (lane);
                bal::Cue c; c.time = 15.0; c.snapshotId = session.snapshots[1].id; c.name = "GO refrain";
                session.automation->cues.push_back (c);
            }
            session.automation->tickAt (14.9, true);
            check (std::abs (gainSlot->outGainDb.load() - (-9.8f)) < 0.2f, BAL_TR ("Automation interpolée à 14,9 s : ") + juce::String (gainSlot->outGainDb.load(), 2) + " dB");
            session.currentSnapshot = 0;
            session.automation->tickAt (15.1, true);
            pump (50);
            check (session.currentSnapshot == 1, BAL_TR ("Cue à 15 s : snapshot 'Refrain' déclenché"));
            session.automation->tickAt (30.0, true); // saut : pas de déclenchement, valeur finale
            check (std::abs (gainSlot->outGainDb.load() + 20.0f) < 0.05f, BAL_TR ("Automation après la fin : dernière valeur"));
            const juce::ScopedLock sl (session.automation->lock);
            session.automation->lanes.clear();
            session.automation->cues.clear();
            gainSlot->outGainDb.store (0);
        }

        //======================================================================
        std::cout << "\n== Sauvegarde / chargement de session ==\n";
        {
            setP (*eqProc, "b3gain", 4.5f);
            const auto f = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("bal_test_session.bal");
            check (session.saveToFile (f), BAL_TR ("Session sauvegardée (") + juce::String (f.getSize() / 1024) + " Ko)");

            bal::Session s2 (pm);
            juce::StringArray errors;
            const bool ok = s2.loadFromFile (f, errors);
            auto r2 = s2.getRackAtPosition (0);
            bool good = ok && r2 != nullptr && r2->getNumSlots() == 2 && s2.snapshots.size() == 2 && s2.control->midiMappings.size() == 2;
            if (good)
            {
                auto* p2 = dynamic_cast<bal::EQ8*> (&dynamic_cast<bal::InProcessRunner*> (r2->getSlot (0)->getRunner())->getProcessor());
                good = p2 != nullptr && std::abs (p2->param ("b3gain") - 4.5f) < 0.05f && r2->getSlot (0)->getId() == eq->getId();
            }
            check (good, BAL_TR ("Session rechargée : racks, slots, états, snapshots, mappings") + (errors.isEmpty() ? juce::String() : " (" + errors.joinIntoString ("; ") + ")"));
            f.deleteFile();
        }
    }

    //==========================================================================
    /** Sandbox avec la vraie application comme process enfant (celle qui est livrée), au lieu du programme de tests. */
    void sandboxAppTests (bal::PluginManager& pm, const juce::File& app)
    {
        std::cout << "\n== Sandbox : application " << app.getFileName() << " ==\n";
        check (app.existsAsFile(), "Application : " + app.getFullPathName());
        bal::SandboxRunner::budgetFraction.store (5.0f);
        bal::SandboxProcess::testExecutable = app;
        for (auto* name : { "BAL EQ8", "BAL Comp", "BAL Reverb" })
        {
            juce::String err;
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            auto runner = pm.createRunner (bal::InternalPlugins::makeDescription (name), true, 2, SR, BS, err);
            const auto ms = juce::Time::getMillisecondCounterHiRes() - t0;
            check (runner != nullptr && runner->isSandboxed() && err.isEmpty(), juce::String (name) + BAL_TR (" chargé en sandbox (") + juce::String (ms, 0) + " ms) " + err);
            if (runner == nullptr) continue;
            juce::AudioBuffer<float> buf (2, BS);
            juce::MidiBuffer midi;
            int ok = 0;
            for (int k = 0; k < 200; ++k)
            {
                for (int c = 0; c < 2; ++c) for (int i = 0; i < BS; ++i) buf.setSample (c, i, 0.1f * std::sin (0.1f * (float) i));
                if (runner->process (buf.getArrayOfWritePointers(), 2, BS, midi)) ++ok;
            }
            check (ok >= 198, juce::String (name) + " : " + juce::String (ok) + BAL_TR (" blocs sur 200 traités par le process enfant"));
        }
        bal::SandboxProcess::testExecutable = juce::File();
    }

    void sandboxTests (bal::PluginManager& pm)
    {
        std::cout << BAL_TR ("\n== Sandbox (process séparé) ==\n");
        bal::SandboxRunner::budgetFraction.store (5.0f); // la machine de test n'est pas temps réel : marge large

        juce::String err;
        auto runner = pm.createRunner (bal::InternalPlugins::makeDescription ("BAL CrashTest"), true, 2, SR, BS, err);
        check (runner != nullptr && runner->isSandboxed(), BAL_TR ("Plugin chargé en sandbox") + (err.isNotEmpty() ? " : " + err : juce::String()));
        if (runner == nullptr) return;
        auto* sb = dynamic_cast<bal::SandboxRunner*> (runner.get());

        juce::AudioBuffer<float> buf (2, BS);
        juce::MidiBuffer midi;
        auto runBlocks = [&] (int count, float& lastGainDb, int& okBlocks)
        {
            okBlocks = 0;
            for (int k = 0; k < count; ++k)
            {
                for (int c = 0; c < 2; ++c) for (int i = 0; i < BS; ++i) buf.setSample (c, i, 0.1f);
                if (runner->process (buf.getArrayOfWritePointers(), 2, BS, midi)) ++okBlocks;
                lastGainDb = bal::gainToDb (buf.getSample (0, BS - 1) / 0.1f);
            }
        };

        float g = 0; int ok = 0;
        runBlocks (50, g, ok);
        check (ok == 50 && std::abs (g - 6.0f) < 0.05f, BAL_TR ("Audio via mémoire partagée : 50/50 blocs, gain ") + juce::String (g, 2) + " dB");

        // paramètres et état
        int gainIdx = 0, crashIdx = 1, hangIdx = 2;
        check (runner->getNumParameters() == 5 && runner->getParameterName (0) == "Gain", BAL_TR ("Liste des paramètres reçue (") + juce::String (runner->getNumParameters()) + ")");
        runner->setParameterValue (gainIdx, (12.0f + 24.0f) / 48.0f);
        runBlocks (5, g, ok);
        check (std::abs (g - 12.0f) < 0.05f, BAL_TR ("Paramètre piloté depuis l'hôte : ") + juce::String (g, 2) + " dB");
        auto state = runner->getState();
        check (state.getSize() > 0, BAL_TR ("État récupéré depuis la sandbox (") + juce::String ((int) state.getSize()) + " octets)");

        // --- crash brutal du plugin
        runner->setParameterValue (crashIdx, 1.0f);
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        int dry = 0, bad = 0, processed = 0;
        for (int k = 0; k < 60; ++k)
        {
            for (int c = 0; c < 2; ++c) for (int i = 0; i < BS; ++i) buf.setSample (c, i, 0.1f);
            const bool done = runner->process (buf.getArrayOfWritePointers(), 2, BS, midi);
            const float out = buf.getSample (0, BS - 1);
            if (! done && std::abs (out - 0.1f) < 1.0e-6f) ++dry;
            else if (done && std::abs (bal::gainToDb (out / 0.1f) - 12.0f) < 0.05f) ++processed;
            else ++bad;
            pump (5);
        }
        check (dry >= 1 && bad == 0, "Crash du plugin : aucune coupure, " + juce::String (dry) + BAL_TR (" blocs passés en sec (strap), ")
                                     + juce::String (processed) + BAL_TR (" blocs traités après relance, ") + juce::String (bad) + " bloc corrompu");
        // l'état sauvegardé contient crash=1 : on le remet à 0 avant la relance
        {
            bal::CrashTestPlugin tmp; tmp.setStateInformation (state.getData(), (int) state.getSize());
            juce::MemoryBlock clean; tmp.getStateInformation (clean);
            runner->setState (clean);
        }
        const bool restarted = waitFor ([&] { return runner->getStatus() == bal::RunnerStatus::ok; }, 15000);
        runBlocks (10, g, ok);

        check (restarted && runner->getCrashCount() == 1 && ok == 10 && std::abs (g - 12.0f) < 0.05f,
               "Relance automatique en " + juce::String ((juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0, 2)
               + BAL_TR (" s, état restauré (gain ") + juce::String (g, 2) + " dB)");

        // --- blocage (boucle infinie) du plugin
        runner->setParameterValue (hangIdx, 1.0f);
        dry = 0;
        double worstMs = 0;
        bal::SandboxRunner::budgetFraction.store (0.5f);
        for (int k = 0; k < 400; ++k)
        {
            const auto s = juce::Time::getMillisecondCounterHiRes();
            if (! runner->process (buf.getArrayOfWritePointers(), 2, BS, midi)) ++dry;
            worstMs = juce::jmax (worstMs, juce::Time::getMillisecondCounterHiRes() - s);
            if (k % 10 == 0) pump (5);
        }
        check (dry >= 395 && worstMs < 2.0 * 1000.0 * BS / SR, BAL_TR ("Plugin bloqué : jamais d'attente > durée d'un bloc (pire ") + juce::String (worstMs, 2)
               + " ms pour un bloc de " + juce::String (1000.0 * BS / SR, 2) + " ms), signal sec");
        {
            bal::CrashTestPlugin tmp; tmp.setStateInformation (state.getData(), (int) state.getSize());
            juce::MemoryBlock clean; tmp.getStateInformation (clean);
            runner->setState (clean);
        }
        bal::SandboxRunner::budgetFraction.store (5.0f);
        const bool recovered = waitFor ([&] { return runner->getStatus() == bal::RunnerStatus::ok && runner->getCrashCount() >= 2; }, 20000);
        runBlocks (10, g, ok);
        check (recovered && ok == 10, BAL_TR ("Blocage détecté, process tué et relancé (") + sb->getStatusText() + ")");

        runner.reset();
        check (true, BAL_TR ("Arrêt propre de la sandbox"));
    }
}

//==============================================================================

/** Cue Playlist : à la suite, en boucle, aléatoire (chaque titre une fois), sauvegarde, titre suivant. */
static void playlistTests (bal::PluginManager& pm)
{
    std::cout << "\n== Lecteur : cue Playlist ==\n";
    bal::Session s (pm);
    s.newSession();
    auto* engine = s.getEngines().front();
    auto& pl = *s.player;
    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("bal_playlist");
    dir.deleteRecursively(); dir.createDirectory();
    juce::Array<juce::File> files;
    const float levels[] = { 0.1f, 0.2f, 0.3f };
    for (int k = 0; k < 3; ++k)
    {
        auto f = dir.getChildFile ("t" + juce::String (k + 1) + ".wav");
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> os (f.createOutputStream());
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (os.get(), 48000.0, 1, 32, {}, 0));
        os.release();
        juce::AudioBuffer<float> b (1, 48000 / 4);   // 0,25 s
        for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, levels[k]);
        w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        files.add (f);
    }
    constexpr int N = 512;
    juce::AudioBuffer<float> out (2, N);
    // lit jusqu'à `seconds` et renvoie la suite des niveaux entendus (un par titre)
    auto playAndListen = [&] (double seconds)
    {
        std::vector<int> seq;
        for (int b = 0; b < (int) (seconds * 48000 / N); ++b)
        {
            out.clear();
            pl.renderOutput (engine->getId(), out.getArrayOfWritePointers(), 2, N, 48000.0);
            const float v = out.getSample (0, N / 2);
            for (int k = 0; k < 3; ++k)
                if (std::abs (v - levels[k]) < 0.01f && (seq.empty() || seq.back() != k)) seq.push_back (k);
            pump (3);
        }
        return seq;
    };
    {
        // fondu de sortie dessiné = appliqué à la fin naturelle ; clic dans la forme d'onde = saut de la tête
        auto lf = dir.getChildFile ("long.wav");
        {
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (lf.createOutputStream());
            std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (os.get(), 48000.0, 1, 32, {}, 0));
            os.release();
            juce::AudioBuffer<float> b (1, 48000);   // 1 s à 0,5
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, 0.5f);
            w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        }
        auto fc = pl.addCue (lf);
        waitFor ([&] { return fc->media != nullptr; }, 5000);
        fc->fadeOut = 0.5;
        pl.playCue (fc->id);
        std::vector<float> lv;
        for (int b = 0; b < 48000 / N + 4; ++b)
        {
            out.clear();
            pl.renderOutput (engine->getId(), out.getArrayOfWritePointers(), 2, N, 48000.0);
            lv.push_back (out.getSample (0, N / 2));
        }
        // 0,25 s avant la fin : à mi-fondu (~0,25) ; 0,6 s du début : encore plein (~0,5)
        const float mid = lv[(size_t) (0.75 * 48000 / N)], full = lv[(size_t) (0.3 * 48000 / N)];
        check (std::abs (full - 0.5f) < 0.02f && mid > 0.18f && mid < 0.32f,
               juce::String (juce::CharPointer_UTF8 ("Fondu de sortie appliqué à la fin naturelle (plein ")) + juce::String (full, 2) + juce::String (juce::CharPointer_UTF8 (", à mi-fondu ")) + juce::String (mid, 2) + ")");
        pump (50);
        fc->fadeOut = 0.0;
        pl.playCue (fc->id);
        for (int b = 0; b < 4; ++b) { out.clear(); pl.renderOutput (engine->getId(), out.getArrayOfWritePointers(), 2, N, 48000.0); }
        const bool sought = pl.seekCue (fc->id, 0.8);
        for (int b = 0; b < 4; ++b) { out.clear(); pl.renderOutput (engine->getId(), out.getArrayOfWritePointers(), 2, N, 48000.0); }
        const double pos = pl.getPositionSeconds (fc->id);
        check (sought && pos > 0.8 && pos < 0.9,
               juce::String (juce::CharPointer_UTF8 ("Clic dans la forme d'onde : la tête saute à 0,8 s (position ")) + juce::String (pos, 3) + " s)");
        // mode avancé : STOP LISTE / STOP PADS séparés
        auto padC = pl.copyCueToPad (fc->id, 15);
        auto render = [&] (int blocks) { for (int b = 0; b < blocks; ++b) { out.clear(); pl.renderOutput (engine->getId(), out.getArrayOfWritePointers(), 2, N, 48000.0); } pump (30); };
        if (padC != nullptr)
        {
            pl.playCue (fc->id); pl.triggerPad (15, true); render (4);
            const bool both = pl.isPlaying (fc->id) && pl.isPlaying (padC->id);
            pl.stopList (0.0); render (4);
            const bool listOnly = ! pl.isPlaying (fc->id) && pl.isPlaying (padC->id);
            pl.playCue (fc->id); render (2);
            pl.stopPads (0.0); render (4);
            const bool padsOnly = pl.isPlaying (fc->id) && ! pl.isPlaying (padC->id);
            check (both && listOnly && padsOnly, juce::String (juce::CharPointer_UTF8 ("STOP LISTE arrête la cue list sans les PADS, STOP PADS l'inverse")));
            // cue list : un GO coupe le cue de la liste en cours (fondu), jamais les PADS ; option : superposer
            pl.stopAll (0.0); render (4);
            auto fc2 = pl.addCue (lf);
            waitFor ([&] { return fc2->media != nullptr; }, 5000);
            int i1 = -1;
            for (size_t i = 0; i < pl.cues.size(); ++i) if (pl.cues[i] == fc) i1 = (int) i;
            const bool wasDefault = pl.goStopsPrevious;
            fc->follow = bal::AudioCue::Follow::none;
            pl.setStandby (i1); pl.go(); pl.triggerPad (15, true); render (4);
            const int nb = (int) (0.6 * 48000 / N);
            pl.setStandby ((int) (std::find (pl.cues.begin(), pl.cues.end(), fc2) - pl.cues.begin()));
            pl.go(); render (nb);
            const bool cut = ! pl.isPlaying (fc->id) && pl.isPlaying (fc2->id) && pl.isPlaying (padC->id);
            pl.goStopsPrevious = false;
            pl.setStandby (i1); pl.go(); render (2);
            const bool layered = pl.isPlaying (fc->id) && pl.isPlaying (fc2->id);
            check (wasDefault && cut && layered,
                   juce::String (juce::CharPointer_UTF8 ("Cue list : GO coupe le cue en cours (pas les PADS) ; option décochée : les cues se superposent")));
            pl.goStopsPrevious = true;
            pl.stopAll (0.0); render (4);
            pl.removeCue (fc2->id);
            pl.pads[15].reset();
        }
        pl.stopAll (0.0);
        for (int b = 0; b < 4; ++b) { out.clear(); pl.renderOutput (engine->getId(), out.getArrayOfWritePointers(), 2, N, 48000.0); }
        pump (50);
        pl.removeCue (fc->id);
    }
    auto c = pl.addPlaylistCue (files);
    waitFor ([&] { return c->media != nullptr; }, 5000);
    pl.playCue (c->id);
    pump (50);
    auto seq = playAndListen (2.0);
    check (seq == std::vector<int> { 0, 1, 2 } && ! c->playlistRunning && ! pl.isPlaying (c->id),
           juce::String (juce::CharPointer_UTF8 ("Playlist à la suite : 3 titres dans l'ordre puis arrêt")));

    c->playlistMode = bal::AudioCue::PlaylistMode::loopAll;
    pl.playCue (c->id);
    pump (50);
    seq = playAndListen (1.6);
    const bool looped = seq.size() >= 5 && seq[0] == 0 && seq[1] == 1 && seq[2] == 2 && seq[3] == 0 && c->playlistRunning;
    pl.stopCue (c->id, false);
    playAndListen (0.1);
    check (looped && ! c->playlistRunning, juce::String (juce::CharPointer_UTF8 ("Playlist en boucle : repart au premier titre, STOP l'arrête")));

    c->playlistMode = bal::AudioCue::PlaylistMode::shuffleOnce;
    pl.playCue (c->id);
    pump (50);
    seq = playAndListen (2.0);
    auto sorted = seq; std::sort (sorted.begin(), sorted.end());
    check (sorted == std::vector<int> { 0, 1, 2 } && ! c->playlistRunning,
           juce::String (juce::CharPointer_UTF8 ("Playlist aléatoire : chaque titre une seule fois")));

    // titre suivant pendant la lecture
    c->playlistMode = bal::AudioCue::PlaylistMode::sequence;
    pl.playCue (c->id);
    pump (50);
    playAndListen (0.05);
    pl.skipTrack (c->id, +1);
    pump (100);
    seq = playAndListen (0.2);   // fondu croisé de 0,15 s : au-delà, seul le titre 2 reste
    check (c->currentTrack() == 1 && ! seq.empty() && seq.back() == 1, juce::String (juce::CharPointer_UTF8 ("Playlist : « Suivant » passe au titre 2")));
    pl.stopAll (0.0); playAndListen (0.05);

    // sauvegarde / pad
    auto v = c->toValueTree();
    auto c2 = bal::AudioCue::fromValueTree (v);
    auto pad = pl.copyCueToPad (c->id, 0);
    check (c2->isPlaylist() && c2->playlist.size() == 3 && c2->playlist[2] == files[2] && pad != nullptr && pad->isPlaylist() && pad->playlist.size() == 3,
           juce::String (juce::CharPointer_UTF8 ("Playlist sauvegardée et copiable sur un PAD")));
    if (pad)
    {
        pl.triggerPad (0, true); pump (80);
        seq = playAndListen (0.1);
        const bool padPlays = pl.isPlaying (pad->id) && ! seq.empty();
        pl.triggerPad (0, true); playAndListen (0.1);
        check (padPlays && ! pl.isPlaying (pad->id), juce::String (juce::CharPointer_UTF8 ("Playlist sur un PAD : bascule lecture / stop")));
    }
    dir.deleteRecursively();
}

/** Traitement multicœur des racks : même résultat qu'en série, sans blocage. */
static void multicoreTests (bal::PluginManager& pm)
{
    std::cout << juce::String (juce::CharPointer_UTF8 ("\n== Audio : racks en parallèle (multicœur) ==\n"));
    constexpr int NR = 6, BSZ = 256;
    auto build = [&] (bal::Session& s, std::vector<std::shared_ptr<bal::Rack>>& racks)
    {
        s.newSession();
        auto* engine = s.getEngines().front();
        juce::String err;
        for (int k = 0; k < NR; ++k)
        {
            auto r = s.addRack (engine->getId(), "R" + juce::String (k), 2);
            s.insertPlugin (r->getId(), -1, bal::InternalPlugins::makeDescription ("BAL EQ8"), false, err);
            s.insertPlugin (r->getId(), -1, bal::InternalPlugins::makeDescription ("BAL Comp"), false, err);
            r->outGainDb.store (-3.0f * (float) k);
            r->mute.store (false);
            r->inputMap[0].store (0); r->inputMap[1].store (1);
            r->outputMap[0].store (0); r->outputMap[1].store (1);
            r->prepare (48000.0, BSZ);
            racks.push_back (r);
        }
    };
    bal::Session sa (pm), sb (pm);
    std::vector<std::shared_ptr<bal::Rack>> ra, rb;
    build (sa, ra); build (sb, rb);
    std::vector<bal::Rack*> pa, pb;
    for (auto& r : ra) pa.push_back (r.get());
    for (auto& r : rb) pb.push_back (r.get());

    bal::RackWorkerPool pool;
    pool.prepare (NR, 2, BSZ);
    juce::AudioBuffer<float> in (2, BSZ), oa (2, BSZ), ob (2, BSZ);
    float maxDiff = 0.0f, peak = 0.0f;
    bool allParallel = true;
    juce::Random rnd (7);
    for (int b = 0; b < 400; ++b)
    {
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < BSZ; ++i)
                in.setSample (c, i, 0.3f * (float) std::sin (0.031 * (b * BSZ + i) * (c + 1)) + 0.05f * (rnd.nextFloat() - 0.5f));
        oa.clear(); ob.clear();
        for (auto* r : pa) r->process (in.getArrayOfReadPointers(), 2, oa.getArrayOfWritePointers(), 2, BSZ, nullptr);
        if (! pool.process (pb.data(), NR, in.getArrayOfReadPointers(), 2, ob.getArrayOfWritePointers(), 2, BSZ, nullptr))
        {
            allParallel = false;
            for (auto* r : pb) r->process (in.getArrayOfReadPointers(), 2, ob.getArrayOfWritePointers(), 2, BSZ, nullptr);
        }
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < BSZ; ++i)
            {
                maxDiff = juce::jmax (maxDiff, std::abs (oa.getSample (c, i) - ob.getSample (c, i)));
                peak = juce::jmax (peak, std::abs (oa.getSample (c, i)));
            }
    }
    check (pool.getNumWorkers() == bal::RackWorkerPool::defaultWorkers(),
           juce::String (juce::CharPointer_UTF8 ("Threads de travail démarrés : ")) + juce::String (pool.getNumWorkers()) + " + thread audio");
    check ((allParallel || pool.getNumWorkers() == 0) && peak > 0.1f && maxDiff < 1.0e-6f,
           juce::String (juce::CharPointer_UTF8 ("6 racks en parallèle = résultat identique au traitement en série (écart max ")) + juce::String (maxDiff, 9) + ", crête " + juce::String (peak, 2) + (allParallel ? "" : ", repli") + ")");

    // gain mesuré (indicatif : dépend de la machine)
    {
        auto timeIt = [&] (bool par)
        {
            const auto t = juce::Time::getMillisecondCounterHiRes();
            for (int b = 0; b < 300; ++b)
            {
                ob.clear();
                if (! par || ! pool.process (pb.data(), NR, in.getArrayOfReadPointers(), 2, ob.getArrayOfWritePointers(), 2, BSZ, nullptr))
                    for (auto* r : pb) r->process (in.getArrayOfReadPointers(), 2, ob.getArrayOfWritePointers(), 2, BSZ, nullptr);
            }
            return juce::Time::getMillisecondCounterHiRes() - t;
        };
        timeIt (true);
        const double ser = timeIt (false), par = timeIt (true);
        check (true, juce::String (juce::CharPointer_UTF8 ("Temps de calcul 6 racks : série ")) + juce::String (juce::roundToInt (ser / 300.0 * 1000.0))
                     + juce::String (juce::CharPointer_UTF8 (" µs, parallèle ")) + juce::String (juce::roundToInt (par / 300.0 * 1000.0))
                     + juce::String (juce::CharPointer_UTF8 (" µs par bloc (x")) + juce::String (ser / juce::jmax (1.0e-6, par), 2) + ")");
    }

    // charge : beaucoup de blocs courts, nombre de racks variable, aucun blocage
    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    int okBlocks = 0;
    juce::AudioBuffer<float> small (2, 32);
    for (int b = 0; b < 20000; ++b)
    {
        const int cnt = 2 + (b % (NR - 1));
        small.clear();
        if (pool.process (pb.data(), cnt, in.getArrayOfReadPointers(), 2, small.getArrayOfWritePointers(), 2, 32, nullptr)) ++okBlocks;
    }
    const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
    check ((okBlocks == 20000 || pool.getNumWorkers() == 0) && ms < 20000.0,
           juce::String (juce::CharPointer_UTF8 ("20 000 blocs de 32 échantillons répartis sans blocage (")) + juce::String (ms / 20000.0 * 1000.0, 1) + juce::String (juce::CharPointer_UTF8 (" µs / bloc)")));

    // trop de racks pour les tampons préparés / bloc trop long : repli en série
    juce::AudioBuffer<float> big (2, 8192);
    check (! pool.process (pb.data(), NR, in.getArrayOfReadPointers(), 2, big.getArrayOfWritePointers(), 2, 8192, nullptr),
           juce::String (juce::CharPointer_UTF8 ("Bloc plus long que prévu : repli en série (pas d'allocation sur le thread audio)")));
    bal::RackWorkerPool::enabled.store (false);
    check (! pool.process (pb.data(), NR, in.getArrayOfReadPointers(), 2, ob.getArrayOfWritePointers(), 2, BSZ, nullptr),
           juce::String (juce::CharPointer_UTF8 ("Multicœur désactivé dans les réglages : traitement en série")));
    bal::RackWorkerPool::enabled.store (true);
}

/** Pont d'horloge : deux périphériques simulés qui dérivent l'un par rapport à l'autre. */
static void bridgeTests()
{
    std::cout << BAL_TR ("\n— Synchronisation de périphériques (pont d'horloge)\n");
    struct Case { double srcNom, drift, dstNom; int srcBlock, dstBlock; const char* label; };
    const Case cases[] = {
        { 48000.0,  250e-6, 48000.0, 256, 128, "48k->48k, source +250 ppm, blocs 256/128" },
        { 48000.0, -400e-6, 48000.0,  64, 480, "48k->48k, source -400 ppm, blocs 64/480" },
        { 44100.0,  120e-6, 48000.0, 512, 256, "44,1k->48k, +120 ppm, blocs 512/256" },
        { 96000.0,  -80e-6, 48000.0, 128,  64, "96k->48k, -80 ppm, blocs 128/64" },
    };
    for (auto& cs : cases)
    {
        bal::ClockBridge br (1, 2, 2, cs.srcNom, cs.dstNom, cs.srcBlock, cs.dstBlock);
        const double srcReal = cs.srcNom * (1.0 + cs.drift);
        juce::AudioBuffer<float> sb (2, cs.srcBlock);
        double ts = 0.0, td = 0.0;
        juce::int64 k = 0;
        const double fSine = 1000.0;
        std::vector<float> outSig;
        const double total = 180.0;
        int underAfterLock = -1;
        while (td < total)
        {
            // petite gigue d'ordonnancement (±0,3 ms) comme sur un vrai système
            const double jit = 0.0003 * std::sin (td * 7.31);
            if (ts <= td + jit)
            {
                for (int i = 0; i < cs.srcBlock; ++i, ++k)
                {
                    const float v = 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * fSine * (double) k / cs.srcNom);
                    sb.setSample (0, i, v); sb.setSample (1, i, -v);
                }
                br.write (sb.getArrayOfReadPointers(), 2, cs.srcBlock, ts + jit);
                ts += cs.srcBlock / srcReal;
            }
            else
            {
                br.read (cs.dstBlock, td);
                if (td > 10.0 && underAfterLock < 0) underAfterLock = br.underruns.load() + br.resyncs.load();
                if (td > total - 2.0)
                    for (int i = 0; i < cs.dstBlock; ++i) outSig.push_back (br.getOutput()[0][i]);
                if (std::getenv ("BAL_TRACE") && std::fmod (td, 5.0) < cs.dstBlock / cs.dstNom)
                    std::cout << "    t=" << td << " fill=" << br.fillSamples.load() << " corr=" << br.correctionPpm.load() << " u=" << br.underruns.load() << " r=" << br.resyncs.load() << " ua=" << br.lastUnderrunAvail.load() << "\n";
                td += cs.dstBlock / cs.dstNom;
            }
        }
        const int glitches = br.underruns.load() + br.resyncs.load() - juce::jmax (0, underAfterLock);
        // qualité : ajustement d'un sinus par fenêtres de 20 ms (amplitude/phase libres) -> résidu
        const double fd = fSine * srcReal / cs.srcNom;
        const int W = (int) (cs.dstNom * 0.02);
        double sig = 0, res = 0, amplSum = 0; int nw = 0;
        for (size_t s0 = 0; s0 + (size_t) W <= outSig.size(); s0 += (size_t) W)
        {
            double ss = 0, sc = 0, cc = 0, ys = 0, yc = 0;
            for (int j = 0; j < W; ++j)
            {
                const double ph = 2.0 * juce::MathConstants<double>::pi * fd * (double) j / cs.dstNom;
                const double sn = std::sin (ph), cn = std::cos (ph), y = outSig[s0 + (size_t) j];
                ss += sn * sn; sc += sn * cn; cc += cn * cn; ys += y * sn; yc += y * cn;
            }
            const double det = ss * cc - sc * sc;
            const double A = (ys * cc - yc * sc) / det, B = (yc * ss - ys * sc) / det;
            for (int j = 0; j < W; ++j)
            {
                const double ph = 2.0 * juce::MathConstants<double>::pi * fd * (double) j / cs.dstNom;
                const double y = outSig[s0 + (size_t) j], e = y - (A * std::sin (ph) + B * std::cos (ph));
                sig += y * y; res += e * e;
            }
            amplSum += std::sqrt (A * A + B * B); ++nw;
        }
        const double snr = 10.0 * std::log10 (sig / juce::jmax (1.0e-30, res));
        const double ampl = amplSum / juce::jmax (1, nw);
        check (glitches == 0 && snr > 65.0 && std::abs (ampl - 0.5) < 0.01,
               juce::String (cs.label) + BAL_TR (" : 0 décrochage sur 3 min, SNR ") + juce::String (snr, 1) + " dB, correction "
               + juce::String (br.correctionPpm.load(), 0) + " ppm, latence " + juce::String (1000.0 * br.getLatencySamples() / cs.dstNom, 1)
               + " ms" + (glitches ? BAL_TR (" — DÉCROCHAGES : ") + juce::String (glitches) : juce::String()));
    }

    // Gigue forte (pilote Windows / USB) : blocs source qui arrivent par paquets avec jusqu'à 8 ms de retard.
    // Le pont doit agrandir sa consigne tout seul puis ne plus décrocher.
    {
        bal::ClockBridge br (1, 2, 1, 48000.0, 48000.0, 64, 64);
        const int lat0 = br.getLatencySamples();
        const double srcReal = 48000.0 * (1.0 + 150e-6);
        juce::AudioBuffer<float> sb (1, 64);
        sb.clear();
        double ts = 0.0, td = 0.0, held = 0.0;
        juce::Random rnd (42);
        int glitchesLate = 0, before = 0;
        const double total = 120.0;
        while (td < total)
        {
            // toutes les ~50 ms, la source est retenue de 2 à 8 ms puis livre ses blocs d'un coup
            if (held <= 0.0 && rnd.nextFloat() < 0.0013f) held = 0.002 + 0.006 * rnd.nextDouble();
            const double due = ts + held;
            if (due <= td)
            {
                br.write (sb.getArrayOfReadPointers(), 1, 64, td);
                ts += 64 / srcReal;
                if (ts + 64 / srcReal > due) held = 0.0;   // paquet livré
            }
            else
            {
                br.read (64, td);
                if (td > 40.0 && before == 0) before = br.underruns.load() + br.resyncs.load() + 1;
                td += 64 / 48000.0;
            }
        }
        glitchesLate = br.underruns.load() + br.resyncs.load() + 1 - before;
        const int lat1 = br.getLatencySamples();
        check (glitchesLate == 0 && lat1 > lat0 && lat1 < 48000 / 10,
               juce::String (juce::CharPointer_UTF8 ("Pont d'horloge, gigue jusqu'à 8 ms : consigne agrandie toute seule (")) + juce::String (1000.0 * lat0 / 48000.0, 1)
               + " > " + juce::String (1000.0 * lat1 / 48000.0, 1) + juce::String (juce::CharPointer_UTF8 (" ms), 0 décrochage après adaptation"))
               + (glitchesLate ? " (" + juce::String (glitchesLate) + ")" : juce::String()));
    }
}


/** Multipiste : enregistrement de fichiers WAV nommés puis relecture vers les racks (balance virtuelle). */
static void multitrackTests (bal::PluginManager& pm)
{
    std::cout << BAL_TR ("\n== Multipiste (balance virtuelle) ==\n");
    bal::Session s (pm);
    s.newSession();
    auto& mt = *s.multitrack;
    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("bal_multitrack_test");
    dir.deleteRecursively();
    mt.folder = dir;
    mt.takeName = "Balance";
    mt.setNumTracks (4);
    const char* names[] = { "Grosse caisse", "Caisse claire", "Basse DI", "Voix lead" };
    for (int i = 0; i < 4; ++i) { mt.tracks[(size_t) i].name = juce::String::fromUTF8 (names[i]); mt.tracks[(size_t) i].input = i; mt.tracks[(size_t) i].armed = true; }
    mt.tracks[2].armed = false;   // piste non armée : pas de fichier
    const int eid = mt.engineId;

    juce::String err;
    check (mt.startRecordingWith (SR, 4, err), BAL_TR ("Enregistrement démarré ") + err);
    const int bs = 256, total = (int) (SR * 2.0);
    juce::AudioBuffer<float> in (4, bs), vin (64, bs), out (2, bs);
    std::vector<float*> vptr; for (int c = 0; c < 64; ++c) vptr.push_back (vin.getWritePointer (c));
    const double freqs[] = { 100.0, 220.0, 330.0, 440.0 };
    for (int pos = 0; pos < total; pos += bs)
    {
        for (int c = 0; c < 4; ++c)
            for (int i = 0; i < bs; ++i)
                in.setSample (c, i, 0.25f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * freqs[c] * (pos + i) / SR));
        mt.processInputs (eid, in.getArrayOfReadPointers(), 4, vptr.data(), 64, out.getArrayOfWritePointers(), 2, bs);
        if ((pos / bs) % 64 == 0) juce::Thread::sleep (2);
    }
    mt.stop();
    const auto take = mt.getLastRecordedTake();
    auto files = bal::MultitrackRecorder::takeFiles (take);
    check (files.size() == 3 && files[0].getFileName() == juce::String::fromUTF8 ("01 - Grosse caisse.wav")
                              && files[2].getFileName() == "04 - Voix lead.wav",
           BAL_TR ("3 fichiers WAV nommés (« ") + (files.size() > 0 ? files[0].getFileName() : juce::String()) + BAL_TR (" »…), piste non armée ignorée"));
    check (bal::MultitrackRecorder::readTrackName (files[1]) == "Caisse claire",
           BAL_TR ("Nom de piste inscrit dans le WAV (INFO/INAM) : ") + bal::MultitrackRecorder::readTrackName (files[1]));
    {
        juce::AudioFormatManager fm; fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (files[0]));
        check (r != nullptr && r->lengthInSamples == total && r->bitsPerSample == 24 && r->numChannels == 1,
               BAL_TR ("WAV mono 24 bits, ") + juce::String (r ? r->lengthInSamples : 0) + BAL_TR (" éch. (attendu ") + juce::String (total) + ")");
        check (mt.droppedBlocks.load() == 0, BAL_TR ("Aucun bloc perdu à l'écriture disque"));
    }

    // relecture vers les sorties de la carte (balance virtuelle vers la console) + boucle + marqueurs
    mt.tracks[1].output = 1;
    check (mt.startPlayback (take, err), BAL_TR ("Lecture de la prise ") + err);
    in.clear();
    {
        double maxErr = 0; int checked = 0; bool touchedInputs = false;
        for (int pos = 0; pos < (int) SR; pos += bs)
        {
            if ((pos / bs) % 16 == 0) juce::Thread::sleep (3);
            out.clear();
            touchedInputs |= mt.processInputs (eid, in.getArrayOfReadPointers(), 4, vptr.data(), 64, out.getArrayOfWritePointers(), 2, bs);
            if (pos > 8192)
                for (int i = 0; i < bs; ++i)
                {
                    const double ref = 0.25 * std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * (pos + i) / SR);
                    maxErr = std::max (maxErr, std::abs (out.getSample (1, i) - ref));
                    ++checked;
                }
        }
        check (! touchedInputs && checked > 0 && maxErr < 1.0e-4,
               BAL_TR ("Lecture : piste 2 renvoyée sur la sortie 2 de la carte, entrées des racks intactes (erreur max ") + juce::String (maxErr, 6) + ")");
    }
    // boucle 0,5 s -> 1,0 s : après la fin de boucle on repart à 0,5 s, sans trou
    mt.setLoop (0.5, 1.0, true);
    for (int k = 0; k < 100 && ! mt.isLoopEnabled(); ++k) juce::Thread::sleep (5);
    {
        juce::MessageManager::getInstance()->runDispatchLoopUntil (300);   // tête de boucle chargée en RAM
        mt.locate (0.9);
        double maxErr = 0;
        for (int blk = 0; blk < 60; ++blk)
        {
            out.clear();
            const double before = mt.getPositionSeconds();
            mt.processInputs (eid, in.getArrayOfReadPointers(), 4, vptr.data(), 64, out.getArrayOfWritePointers(), 2, bs);
            if (blk == 0) continue;
            for (int i = 0; i < bs; ++i)
            {
                double t = before + i / SR;
                if (t >= 1.0) t = 0.5 + (t - 1.0);
                const double ref = 0.25 * std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * t);
                maxErr = std::max (maxErr, std::abs (out.getSample (1, i) - ref));
            }
        }
        check (maxErr < 1.0e-3 && mt.getPositionSeconds() >= 0.5 && mt.getPositionSeconds() < 1.0,
               BAL_TR ("Boucle 0,5 s › 1,0 s : retour en début de boucle sans trou (erreur max ") + juce::String (maxErr, 5) + ")");
    }
    mt.setLoop (0.5, 1.0, false);
    // marqueurs sauvegardés avec la prise
    mt.addMarker (1.25, "Refrain");
    mt.addMarker (0.25, "Intro");
    // locate
    mt.locate (1.5);
    mt.processInputs (eid, in.getArrayOfReadPointers(), 4, vptr.data(), 64, out.getArrayOfWritePointers(), 2, bs);
    check (std::abs (mt.getPositionSeconds() - (1.5 + bs / SR)) < 0.001, BAL_TR ("Déplacement dans la prise (locate)"));
    mt.stop();
    mt.locate (0.0);   // l'arrêt garde le curseur
    mt.loadMarkers (take);
    check (mt.markers.size() == 2 && mt.markers[0].name == "Intro" && std::abs (mt.markers[1].time - 1.25) < 1.0e-6,
           BAL_TR ("Marqueurs enregistrés dans le dossier de la prise (") + juce::String ((int) mt.markers.size()) + ")");
    check (! mt.getOverview().empty() || take.getChildFile ("BAL - apercu.bin").existsAsFile(), BAL_TR ("Aperçu de la prise (forme d'onde globale) enregistré"));

    // relecture vers les sorties de la carte
    mt.tracks[0].output = 1;
    mt.tracks[1].output = 5;
    mt.startPlayback (take, err);
    double e2 = 0;
    for (int pos = 0; pos < 24000; pos += bs)
    {
        out.clear();
        mt.processInputs (eid, in.getArrayOfReadPointers(), 4, vptr.data(), 64, out.getArrayOfWritePointers(), 2, bs);
        if (pos > 8192) for (int i = 0; i < bs; ++i)
            e2 = std::max (e2, (double) std::abs (out.getSample (1, i) - 0.25f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 100.0 * (pos + i) / SR)));
    }
    check (e2 < 1.0e-4, BAL_TR ("Relecture directe vers la sortie 2 (entrées des racks inchangées)"));
    mt.stop();

    // glisser-déposer : un fichier stéréo externe + un fichier de la prise, à partir de la piste 2
    {
        const auto ext = dir.getChildFile ("externe");
        ext.createDirectory();
        const auto st = ext.getChildFile ("Synth.wav");
        {
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (st.createOutputStream().release());
            std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (os.get(), SR, 2, 24, {}, 0));
            os.release();
            const int n = (int) SR * 2;
            juce::AudioBuffer<float> b (2, n);
            for (int i = 0; i < n; ++i)
            {
                b.setSample (0, i, 0.3f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 500.0 * i / SR));
                b.setSample (1, i, 0.3f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 700.0 * i / SR));
            }
            w->writeFromAudioSampleBuffer (b, 0, n);
        }
        juce::StringArray skipped;
        const int filled = mt.assignFiles ({ st.getFullPathName(), files[2].getFullPathName(), ext.getChildFile ("notes.txt").getFullPathName() }, 1, skipped);
        check (filled == 3 && mt.assigned[1].file == st && mt.assigned[1].channel == 0 && mt.assigned[2].channel == 1 && mt.assigned[3].file == files[2]
               && mt.tracks[2].name == "Synth R" && mt.tracks[3].name == "Voix lead",
               BAL_TR ("Glisser-déposer : stéréo réparti sur 2 pistes, noms repris (") + juce::String (filled) + BAL_TR (" pistes)"));
        mt.tracks[2].output = 1;
        mt.tracks[0].output = 7; mt.tracks[1].output = 7; mt.tracks[3].output = 7;
        mt.locate (0.0);
        check (mt.startPlaybackAssigned (err) && mt.isPlayingAssigned(), BAL_TR ("Lecture des fichiers glissés ") + err);
        double e3 = 0; int checked = 0;
        for (int pos = 0; pos < 24000; pos += bs)
        {
            if ((pos / bs) % 16 == 0) juce::Thread::sleep (3);
            out.clear();
            mt.processInputs (eid, in.getArrayOfReadPointers(), 4, vptr.data(), 64, out.getArrayOfWritePointers(), 2, bs);
            if (pos > 8192) for (int i = 0; i < bs; ++i, ++checked)
                e3 = std::max (e3, (double) std::abs (out.getSample (1, i) - 0.3f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 700.0 * (pos + i) / SR)));
        }
        check (checked > 0 && e3 < 1.0e-4, BAL_TR ("Fichiers glissés : canal R du fichier stéréo relu sur la sortie 2 (erreur max ") + juce::String (e3, 6) + ")");
        mt.stop();
        auto vt = mt.toValueTree();
        bal::MultitrackRecorder copy (s);
        copy.fromValueTree (vt);
        check (copy.numAssignedFiles() == 3 && copy.assigned[2].channel == 1, BAL_TR ("Fichiers glissés gardés dans la session"));
        mt.clearAssignedFiles();
        mt.tracks[0].output = 1; mt.tracks[1].output = 5;
    }

    // sauvegarde
    auto v = s.toValueTree();
    bal::Session s2 (pm);
    juce::StringArray errs;
    s2.loadFromValueTree (v, errs);
    check (s2.multitrack->getNumTracks() == 4 && s2.multitrack->tracks[3].name == "Voix lead" && s2.multitrack->tracks[1].output == 5,
           BAL_TR ("Configuration multipiste sauvegardée dans la session"));
    dir.deleteRecursively();
}


/** Multipiste blindé : fréquences différentes du moteur, relocalisation, boucle, fichiers multicanaux,
    fichiers illisibles, arrêts / relances pendant que le thread audio tourne. */
static void multitrackHardeningTests (bal::PluginManager& pm)
{
    std::cout << BAL_TR ("\n== Multipiste : robustesse de la lecture ==\n");
    bal::Session s (pm);
    s.newSession();
    auto& mt = *s.multitrack;
    const int eid = mt.engineId;
    {
        // grille de patch : une piste vers plusieurs sorties, mais une sortie = une seule piste
        auto& t0 = mt.tracks[0]; auto& t1 = mt.tracks[1];
        t0.output = 0; t0.extraOutputs.store (0); t1.output = 1; t1.extraOutputs.store (0);
        t0.toggleOutput (1); mt.releaseOutputFromOthers (0, 1);   // piste 1 -> Out 1 + Out 2
        const bool ok = t0.hasOutput (0) && t0.hasOutput (1) && ! t1.hasOutput (1) && t1.output == -1;
        t1.output = 1; mt.releaseOutputFromOthers (1, 1);          // Out 2 rendue à la piste 2
        check (ok && t1.hasOutput (1) && ! t0.hasOutput (1) && t0.hasOutput (0),
               juce::String (juce::CharPointer_UTF8 ("Grille de patch : une sortie ne reçoit qu'une seule piste")));
        t0.output = 0; t1.output = 1; t0.extraOutputs.store (0); t1.extraOutputs.store (0);
    }
    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("bal_mt_hard");
    dir.deleteRecursively(); dir.createDirectory();
    auto wavAt = [&] (const juce::String& name, double sr, double secs, std::vector<double> freqs)
    {
        auto f = dir.getChildFile (name);
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (os.get(), sr, (unsigned) freqs.size(), 24, {}, 0));
        os.release();
        const int n = (int) (sr * secs);
        juce::AudioBuffer<float> b ((int) freqs.size(), n);
        for (int c = 0; c < (int) freqs.size(); ++c)
            for (int i = 0; i < n; ++i) b.setSample (c, i, 0.4f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * freqs[(size_t) c] * i / sr));
        w->writeFromAudioSampleBuffer (b, 0, n);
        return f;
    };
    const int bs = 256;
    juce::AudioBuffer<float> in (2, bs), vin (64, bs), out (8, bs);
    in.clear();
    std::vector<float*> vptr; for (int c = 0; c < 64; ++c) vptr.push_back (vin.getWritePointer (c));
    auto render = [&] (int samples, int outCh, std::vector<float>* rec)
    {
        for (int pos = 0; pos < samples; pos += bs)
        {
            if ((pos / bs) % 16 == 0) juce::Thread::sleep (2);
            out.clear();
            mt.processInputs (eid, in.getArrayOfReadPointers(), 2, vptr.data(), 64, out.getArrayOfWritePointers(), 8, bs);
            if (rec != nullptr) for (int i = 0; i < bs; ++i) rec->push_back (out.getSample (outCh, i));
        }
    };
    auto freqOf = [] (const std::vector<float>& x, double sr, size_t from)
    {
        int crossings = 0; size_t first = 0, last = 0;
        for (size_t i = from + 1; i < x.size(); ++i)
            if (x[i - 1] < 0.0f && x[i] >= 0.0f) { if (crossings == 0) first = i; last = i; ++crossings; }
        return crossings > 1 ? (crossings - 1) * sr / (double) (last - first) : 0.0;
    };
    auto allFinite = [] (const std::vector<float>& x) { for (auto v : x) if (! std::isfinite (v) || std::abs (v) > 2.0f) return false; return true; };
    juce::String err;

    // 1. fichier 44,1 kHz sur moteur 48 kHz, et fichier 48 kHz sur moteur 96 kHz : hauteur et durée justes
    struct Case { double fileRate, engineRate; };
    for (auto c : { Case { 44100.0, 48000.0 }, Case { 48000.0, 96000.0 }, Case { 96000.0, 48000.0 }, Case { 48000.0, 48000.0 } })
    {
        const auto f = wavAt ("rate_" + juce::String ((int) c.fileRate) + ".wav", c.fileRate, 3.0, { 1000.0 });
        mt.clearAssignedFiles();
        juce::StringArray skipped;
        mt.assignFiles ({ f.getFullPathName() }, 0, skipped);
        mt.tracks[0].output = 0;
        mt.playEngineRate.store (c.engineRate);
        const bool ok = mt.startPlaybackAssigned (err);
        mt.playEngineRate.store (c.engineRate);   // le démarrage relit la fréquence du moteur de la session
        std::vector<float> rec;
        const int samples = (int) (c.engineRate * 1.5);
        render (samples, 0, &rec);
        const double hz = freqOf (rec, c.engineRate, (size_t) (c.engineRate * 0.1));
        const double posS = mt.getPositionSeconds();
        const double played = (double) ((samples + bs - 1) / bs * bs) / c.engineRate;
        check (ok && std::abs (hz - 1000.0) < 2.0 && std::abs (posS - played) < 0.02 && allFinite (rec),
               BAL_TR ("Fichier ") + juce::String (c.fileRate / 1000.0, 1) + BAL_TR (" kHz sur moteur ") + juce::String (c.engineRate / 1000.0, 1)
               + BAL_TR (" kHz : ") + juce::String (hz, 1) + BAL_TR (" Hz lus (1000 attendus), position ") + juce::String (posS, 3) + " s / " + juce::String (played, 3) + " s");
        mt.stop();
        mt.locate (0.0);   // l'arrêt garde le curseur : on repart du début pour le cas suivant
    }

    // 2. relocalisation et boucle pendant une lecture rééchantillonnée : pas de valeur aberrante, position cohérente
    {
        const auto f = wavAt ("loop.wav", 44100.0, 6.0, { 440.0 });
        mt.clearAssignedFiles();
        juce::StringArray skipped;
        mt.assignFiles ({ f.getFullPathName() }, 0, skipped);
        mt.tracks[0].output = 0;
        mt.playEngineRate.store (48000.0);
        bool ok = mt.startPlaybackAssigned (err);
        mt.playEngineRate.store (48000.0);
        std::vector<float> rec;
        render (24000, 0, &rec);
        mt.locate (4.0);
        render (2048, 0, &rec);
        ok &= std::abs (mt.getPositionSeconds() - 4.0) < 0.1;
        mt.setLoop (1.0, 1.5, true);
        mt.locate (1.2);
        double maxPos = 0, minPos = 99;
        for (int b = 0; b < 400; ++b)
        {
            render (bs, 0, &rec);
            maxPos = juce::jmax (maxPos, mt.getPositionSeconds()); minPos = juce::jmin (minPos, mt.getPositionSeconds());
        }
        const double hz = freqOf (std::vector<float> (rec.end() - 48000, rec.end()), 48000.0, 0);
        check (ok && allFinite (rec) && maxPos < 1.51 && minPos >= 0.99 && std::abs (hz - 440.0) < 3.0,
               BAL_TR ("Relocalisation et boucle en lecture rééchantillonnée (position ") + juce::String (minPos, 2) + "–" + juce::String (maxPos, 2)
               + " s, " + juce::String (hz, 1) + " Hz)");
        mt.setLoop (0.0, 0.0, false);
        mt.stop();
    }

    // 3. fichier 6 canaux + fichier corrompu + fichier vide : canaux répartis, rien ne plante
    {
        const auto f6 = wavAt ("six.wav", 48000.0, 1.0, { 200.0, 300.0, 400.0, 500.0, 600.0, 700.0 });
        auto bad = dir.getChildFile ("casse.wav"); bad.replaceWithText ("RIFF pas un vrai wav");
        auto empty = dir.getChildFile ("vide.wav"); empty.create();
        mt.clearAssignedFiles();
        juce::StringArray skipped;
        const int filled = mt.assignFiles ({ f6.getFullPathName(), bad.getFullPathName(), empty.getFullPathName() }, 0, skipped);
        for (int t = 0; t < 6; ++t) mt.tracks[(size_t) t].output = t;
        mt.playEngineRate.store (48000.0);
        const bool ok = mt.startPlaybackAssigned (err);
        mt.playEngineRate.store (48000.0);
        std::vector<float> rec5;
        render (24000, 5, &rec5);
        const double hz = freqOf (rec5, 48000.0, 4800);
        check (filled == 6 && skipped.size() == 2 && ok && std::abs (hz - 700.0) < 2.0,
               BAL_TR ("Fichier 6 canaux réparti sur 6 pistes, fichiers illisibles ignorés (") + juce::String (filled) + BAL_TR (" pistes, ")
               + juce::String (skipped.size()) + BAL_TR (" ignorés, canal 6 à ") + juce::String (hz, 1) + " Hz)");
        mt.stop();
    }

    // 4. plus de fichiers que de pistes : les derniers sont refusés proprement
    {
        mt.clearAssignedFiles();
        juce::StringArray paths, skipped;
        const auto f = wavAt ("st.wav", 48000.0, 0.2, { 100.0, 200.0 });
        for (int i = 0; i < 40; ++i) paths.add (f.getFullPathName());
        const int filled = mt.assignFiles (paths, 0, skipped);
        check (filled == bal::MultitrackRecorder::maxTracks && skipped.size() == 40 - bal::MultitrackRecorder::maxTracks / 2,
               BAL_TR ("Plus de fichiers que de pistes : ") + juce::String (filled) + BAL_TR (" pistes remplies, ") + juce::String (skipped.size()) + BAL_TR (" refusés"));
        mt.clearAssignedFiles();
    }

    // 4b. fichiers de longueurs différentes : la lecture va jusqu'au plus long, les pistes plus courtes se taisent
    {
        const auto shortF = wavAt ("court.wav", 48000.0, 0.5, { 300.0 });
        const auto longF = wavAt ("long.wav", 48000.0, 1.5, { 800.0 });
        mt.clearAssignedFiles();
        juce::StringArray skipped;
        mt.assignFiles ({ shortF.getFullPathName(), longF.getFullPathName() }, 0, skipped);
        mt.tracks[0].output = 0; mt.tracks[1].output = 1;
        mt.playEngineRate.store (48000.0);
        bool ok = mt.startPlaybackAssigned (err);
        mt.playEngineRate.store (48000.0);
        std::vector<float> r0, r1;
        for (int pos = 0; pos < 72000; pos += bs)
        {
            if ((pos / bs) % 16 == 0) juce::Thread::sleep (2);
            out.clear();
            mt.processInputs (eid, in.getArrayOfReadPointers(), 2, vptr.data(), 64, out.getArrayOfWritePointers(), 8, bs);
            for (int i = 0; i < bs; ++i) { r0.push_back (out.getSample (0, i)); r1.push_back (out.getSample (1, i)); }
        }
        float shortAfter = 0.0f, longAfter = 0.0f;
        for (size_t i = 30000; i < 70000; ++i) { shortAfter = juce::jmax (shortAfter, std::abs (r0[i])); longAfter = juce::jmax (longAfter, std::abs (r1[i])); }
        ok &= mt.getState() == bal::MultitrackRecorder::State::playing && std::abs (mt.getTakeLengthSeconds() - 1.5) < 0.01;
        check (ok && shortAfter < 1.0e-6f && longAfter > 0.3f,
               BAL_TR ("Longueurs différentes : prise de ") + juce::String (mt.getTakeLengthSeconds(), 2) + BAL_TR (" s (le plus long), piste courte muette après sa fin, piste longue continue"));

        // 4c. point de départ choisi à l'arrêt, curseur gardé à l'arrêt
        mt.stop();
        const double stoppedAt = mt.getPositionSeconds();
        mt.locate (1.0);
        const bool cursorOk = std::abs (mt.getPositionSeconds() - 1.0) < 0.01 && std::abs (mt.getStartPointSeconds() - 1.0) < 0.01;
        ok = mt.startPlaybackAssigned (err);
        const bool startOk = std::abs (mt.getPositionSeconds() - 1.0) < 0.01;
        render (4800, 1, nullptr);
        mt.stop();
        const bool keepOk = std::abs (mt.getStartPointSeconds() - mt.getPositionSeconds()) < 0.001 && mt.getStartPointSeconds() > 1.05;
        check (ok && cursorOk && startOk && keepOk && stoppedAt > 1.4,
               BAL_TR ("Curseur choisi à l'arrêt (1,00 s) : la lecture part de là, et l'arrêt garde la position (") + juce::String (mt.getStartPointSeconds(), 2) + " s)");
        mt.locate (0.0);

        // 4d. forme d'onde de la piste choisie
        mt.selectTrack (1);
        waitFor ([&] { return mt.isTrackOverviewReady(); }, 5000);
        const auto& tov = mt.getTrackOverview();
        int ch = -1;
        const auto tf = mt.fileForTrack (1, ch);
        check (mt.isTrackOverviewReady() && tf == longF && ch == 0 && std::abs ((double) tov.size() / bal::MultitrackRecorder::trackOverviewRate - 1.5) < 0.1
               && ! tov.empty() && tov[5] > 0.3f,
               BAL_TR ("Piste choisie : forme d'onde de son fichier (") + juce::String ((double) tov.size() / bal::MultitrackRecorder::trackOverviewRate, 2) + " s, " + tf.getFileName() + ")");
        mt.selectTrack (-1);
    }

    // 5. torture : le thread audio tourne pendant que l'on démarre / arrête / relocalise / change la fréquence moteur
    {
        const auto a = wavAt ("ta.wav", 44100.0, 2.0, { 300.0, 310.0 });
        const auto b = wavAt ("tb.wav", 48000.0, 1.0, { 500.0 });
        juce::StringArray skipped;
        mt.assignFiles ({ a.getFullPathName(), b.getFullPathName() }, 0, skipped);
        for (int t = 0; t < 3; ++t) mt.tracks[(size_t) t].output = t;
        std::atomic<bool> run { true }, bad { false };
        std::atomic<int> blocks { 0 };
        std::thread audio ([&]
        {
            juce::AudioBuffer<float> o (8, bs), i2 (2, bs), v2 (64, bs);
            i2.clear();
            std::vector<float*> vp; for (int c = 0; c < 64; ++c) vp.push_back (v2.getWritePointer (c));
            while (run.load())
            {
                o.clear();
                mt.processInputs (eid, i2.getArrayOfReadPointers(), 2, vp.data(), 64, o.getArrayOfWritePointers(), 8, bs);
                for (int c = 0; c < 8; ++c)
                    for (int k = 0; k < bs; ++k) if (! std::isfinite (o.getSample (c, k)) || std::abs (o.getSample (c, k)) > 2.0f) bad.store (true);
                ++blocks;
                std::this_thread::sleep_for (std::chrono::microseconds (300));
            }
        });
        juce::Random rnd (7);
        int starts = 0;
        for (int it = 0; it < 120; ++it)
        {
            const double rates[] = { 44100.0, 48000.0, 96000.0 };
            mt.playEngineRate.store (rates[rnd.nextInt (3)]);
            switch (rnd.nextInt (5))
            {
                case 0: case 1: starts += mt.startPlaybackAssigned (err) ? 1 : 0; break;
                case 2: mt.stop(); break;
                case 3: mt.locate (rnd.nextDouble() * 3.0); break;
                default: mt.setLoop (rnd.nextDouble(), 0.3 + rnd.nextDouble() * 1.5, rnd.nextBool()); break;
            }
            juce::Thread::sleep (rnd.nextInt (8));
        }
        mt.stop();
        run.store (false);
        audio.join();
        check (! bad.load() && starts > 10 && blocks.load() > 100,
               BAL_TR ("Torture : ") + juce::String (starts) + BAL_TR (" démarrages / arrêts / boucles pendant ") + juce::String (blocks.load())
               + BAL_TR (" blocs audio, aucune valeur aberrante"));
        mt.setLoop (0.0, 0.0, false);
        mt.clearAssignedFiles();
    }

    // 6. grille de patch : une piste vers plusieurs sorties
    {
        const auto a = wavAt ("multi.wav", 48000.0, 1.0, { 440.0 });
        juce::StringArray skipped;
        mt.assignFiles ({ a.getFullPathName() }, 0, skipped);
        auto& t0 = mt.tracks[0];
        t0.output = 1; t0.extraOutputs.store (0);
        t0.toggleOutput (3); t0.toggleOutput (6);
        const bool setOk = t0.hasOutput (1) && t0.hasOutput (3) && t0.hasOutput (6) && ! t0.hasOutput (2) && t0.numOutputs() == 3;
        mt.locate (0.0);
        juce::String err;
        const bool ok = mt.startPlaybackAssigned (err);
        juce::AudioBuffer<float> o (8, bs), i2 (2, bs), v2 (64, bs);
        i2.clear();
        std::vector<float*> vp; for (int c = 0; c < 64; ++c) vp.push_back (v2.getWritePointer (c));
        float pk[8] {};
        for (int k = 0; k < 40; ++k)
        {
            o.clear();
            mt.processInputs (eid, i2.getArrayOfReadPointers(), 2, vp.data(), 64, o.getArrayOfWritePointers(), 8, bs);
            if (k % 8 == 0) juce::Thread::sleep (2);
            for (int c = 0; c < 8; ++c) pk[c] = juce::jmax (pk[c], o.getMagnitude (c, 0, bs));
        }
        mt.stop();
        t0.toggleOutput (1);    // retire la sortie principale : la suivante (4) prend sa place
        const bool removeOk = t0.output == 3 && t0.hasOutput (6) && ! t0.hasOutput (1) && t0.numOutputs() == 2;
        auto v = mt.toValueTree();
        bal::MultitrackRecorder m2 (s);
        m2.fromValueTree (v);
        check (ok && setOk && removeOk && pk[1] > 0.3f && pk[3] > 0.3f && pk[6] > 0.3f && pk[2] < 1.0e-6f && pk[0] < 1.0e-6f
                   && m2.tracks[0].hasOutput (3) && m2.tracks[0].hasOutput (6),
               BAL_TR ("Grille de patch : piste 1 vers les sorties 2, 4 et 7 en même temps (sauvegardé)"));

        // 7. réinitialisation
        mt.addMarker (0.5, "M");
        mt.setLoop (0.2, 0.8, true);
        mt.tracks[2].name = "Basse"; mt.tracks[2].input = 9;
        mt.setNumTracks (5);
        mt.resetToDefaults();
        check (mt.getNumTracks() == 32 && ! mt.hasAssignedFiles() && mt.markers.empty() && ! mt.isLoopEnabled()
                   && mt.tracks[2].name == mt.defaultTrackName (2) && mt.tracks[2].input == 2 && mt.tracks[0].output == 0
                   && mt.tracks[0].extraOutputs.load() == 0 && mt.getPositionSeconds() == 0.0,
               BAL_TR ("Réinitialiser : le multipiste revient à l'état d'origine"));
    }
    dir.deleteRecursively();
}

static juce::File writeTestWav (const juce::String& name, double sr, double seconds, double freq, int channels)
{
    auto f = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (name);
    f.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
    std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (os.get(), sr, (unsigned) channels, 24, {}, 0));
    if (w == nullptr) return {};
    os.release();
    const int n = (int) (sr * seconds);
    juce::AudioBuffer<float> b (channels, n);
    for (int c = 0; c < channels; ++c)
        for (int i = 0; i < n; ++i) b.setSample (c, i, 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * freq * i / sr));
    w->writeFromAudioSampleBuffer (b, 0, n);
    return f;
}


/** EQ paramétrique 5 bandes + compresseur des cues : sauvegarde, reprise des anciennes sessions, réponse. */
static void cueFxTests()
{
    std::cout << BAL_TR ("\n== Lecteur audio : EQ 5 bandes + compresseur ==\n");
    bal::AudioCue c;
    c.fx.eqOn = true; c.fx.hpfHz = 80.0f;
    c.fx.bands[2] = { true, bal::AudioCue::Processing::bell, 2000.0f, 9.0f, 2.0f };
    c.fx.bands[4] = { true, bal::AudioCue::Processing::highCut, 8000.0f, 0.0f, 0.707f };
    c.fx.compOn = true; c.fx.threshDb = -24.0f; c.fx.ratio = 4.0f; c.fx.kneeDb = 0.0f; c.fx.makeupDb = 3.0f;
    auto back = bal::AudioCue::fromValueTree (c.toValueTree());
    const auto& b = back->fx;
    check (b.eqOn && std::abs (b.hpfHz - 80.0f) < 0.01f && b.bands[2].type == bal::AudioCue::Processing::bell && std::abs (b.bands[2].gainDb - 9.0f) < 0.01f
           && std::abs (b.bands[2].q - 2.0f) < 0.01f && b.bands[4].type == bal::AudioCue::Processing::highCut && b.compOn && std::abs (b.threshDb + 24.0f) < 0.01f,
           BAL_TR ("EQ 5 bandes et compresseur sauvegardés dans la session"));
    const double at2k = b.responseDb (2000.0, 48000.0), at40 = b.responseDb (40.0, 48000.0), at16k = b.responseDb (16000.0, 48000.0);
    check (std::abs (at2k - 9.0) < 0.6 && at40 < -8.0 && at16k < -9.0,
           BAL_TR ("Réponse de l'EQ : +") + juce::String (at2k, 1) + BAL_TR (" dB à 2 kHz, ") + juce::String (at40, 1) + BAL_TR (" dB à 40 Hz (passe-haut), ")
           + juce::String (at16k, 1) + BAL_TR (" dB à 16 kHz (passe-bas)"));
    check (std::abs (b.compOutDb (-12.0f) - (-24.0f + 12.0f / 4.0f + 3.0f)) < 0.01f && std::abs (b.compOutDb (-40.0f) - (-37.0f)) < 0.01f,
           BAL_TR ("Courbe du compresseur : 4:1 au-dessus du seuil, gain de compensation appliqué"));
    {
        bal::PluginManager pmx;
        bal::Session sx (pmx);
        sx.newSession();
        auto& pl = *sx.player;
        const auto fa = writeTestWav ("bal_dd_a.wav", 48000.0, 0.3, 440.0, 1);
        const auto fb = writeTestWav ("bal_dd_b.wav", 48000.0, 0.3, 660.0, 1);
        auto ca = pl.addCue (fa); pl.addCue (fb);
        ca->fx.eqOn = true; ca->fx.bands[1].gainDb = 5.0f; ca->hotkey = "F5"; ca->gainDb.store (-6.0f);
        auto pa = pl.copyCueToPad (ca->id, 3);
        const bool copyOk = pa != nullptr && pl.pads[3] == pa && pa->id != ca->id && pa->file == fa && pa->padIndex == 3 && pa->hotkey.isEmpty()
                            && pa->fx.eqOn && std::abs (pa->fx.bands[1].gainDb - 5.0f) < 0.01f && std::abs (pa->gainDb.load() + 6.0f) < 0.01f && pl.cues.size() == 2;
        auto back = pl.copyPadToList (3, 1);
        const bool backOk = back != nullptr && pl.cues.size() == 3 && pl.cues[1] == back && back->padIndex == -1 && back->id != pa->id && back->file == fa;
        pl.assignPad (5, fb);
        pl.swapPads (3, 5);
        const bool swapOk = pl.pads[5] == pa && pa->padIndex == 5 && pl.pads[3] != nullptr && pl.pads[3]->file == fb && pl.pads[3]->padIndex == 3;
        pl.swapPads (5, 9);
        const bool moveOk = pl.pads[9] == pa && pl.pads[5] == nullptr;
        check (copyOk && backOk && swapOk && moveOk, BAL_TR ("Glisser-déposer : cue -> pad (copie avec réglages), pad -> cue list, pad <-> pad (échange / déplacement)"));
    }
    // session 1.8.5 : graves / médium / aigus
    juce::ValueTree old ("CUE");
    old.setProperty ("fx", "1,60,4,-3,2,1500,0,-18,3,10,150,0", nullptr);
    auto o = bal::AudioCue::fromValueTree (old);
    check (o->fx.eqOn && std::abs (o->fx.bands[0].gainDb - 4.0f) < 0.01f && std::abs (o->fx.bands[2].freq - 1500.0f) < 0.1f
           && std::abs (o->fx.bands[2].gainDb + 3.0f) < 0.01f && std::abs (o->fx.bands[4].gainDb - 2.0f) < 0.01f && std::abs (o->fx.hpfHz - 60.0f) < 0.01f,
           BAL_TR ("Ancien EQ graves / médium / aigus repris dans les bandes 1, 3 et 5"));
}

static void playerPauseTests (bal::PluginManager& pm)
{
    std::cout << "\n== Lecteur : pause, automation de volume, EQ dynamique, cartes DirectSound ==\n";
    check (bal::AudioEngine::sameHardware ("Haut-parleurs (Realtek(R) Audio)", "Réseau de microphones (Realtek(R) Audio)")
           && ! bal::AudioEngine::sameHardware ("Microphone (Realtek(R) Audio)", "Haut-parleurs (2- Dell USB Audio)")
           && bal::AudioEngine::sameHardware ("Casque (2- Dell USB Audio)", "Microphone (Dell USB Audio)")
           && ! bal::AudioEngine::sameHardware ("Pilote de capture audio principal", "Pilote de son principal"),
           BAL_TR ("DirectSound : haut-parleurs et réseau de micros de la même carte = même horloge"));
    {
        juce::Array<int> ds;
        for (int n = 64, i = 0; i < 50; ++i) { ds.add (n); n += n < 512 ? 32 : (n < 1024 ? 64 : (n < 2048 ? 128 : 256)); }
        check (bal::AudioEngine::nextSaferBufferSize (ds, 512) == 768 && bal::AudioEngine::nextSaferBufferSize (ds, 1024) == 1536
               && bal::AudioEngine::nextSaferBufferSize (ds, 1920) == 2048 && bal::AudioEngine::nextSaferBufferSize (ds, 2048) == 0
               && bal::AudioEngine::nextSaferBufferSize ({ 480, 960 }, 480) == 960
               && bal::AudioEngine::isSharedWindowsDriver ("DirectSound") && ! bal::AudioEngine::isSharedWindowsDriver ("ASIO"),
               juce::String (juce::CharPointer_UTF8 ("Garde-fou clics : buffer augmenté d'un cran (x1,5, max 2048) en DirectSound / Windows Audio")));
    }

    bal::Session s (pm);
    s.newSession();
    auto* engine = s.getEngines().front();
    auto& pl = *s.player;
    const auto f = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("bal_pause.wav");
    {
        f.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> os (f.createOutputStream());
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (os.get(), 48000.0, 1, 32, {}, 0));
        os.release();
        juce::AudioBuffer<float> b (1, 48000 * 6);
        for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, 0.5f);
        w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    }
    auto c = pl.addCue (f);
    c->outputs = { 0 };
    waitFor ([&] { return c->media != nullptr; }, 5000);
    constexpr int N = 512;
    juce::AudioBuffer<float> out (2, N);
    float lastPk = 0.0f;
    bool finite = true;
    auto render = [&] (int blocks)
    {
        for (int b = 0; b < blocks; ++b)
        {
            out.clear();
            pl.renderOutput (engine->getId(), out.getArrayOfWritePointers(), 2, N, 48000.0);
            lastPk = 0.0f;
            for (int i = 0; i < N; ++i) { const float x = out.getSample (0, i); finite &= std::isfinite (x); lastPk = juce::jmax (lastPk, std::abs (x)); }
            juce::Thread::sleep (0);
        }
    };
    pl.go();
    render (30);
    const bool playingBefore = lastPk > 0.45f;
    pl.pauseAll();
    render (6);
    const double posPaused = pl.getPositionSeconds (c->id);
    render (40);
    check (playingBefore && pl.isPaused() && lastPk < 1.0e-6f && std::abs (pl.getPositionSeconds (c->id) - posPaused) < 1.0e-9,
           BAL_TR ("Pause : silence et position figée (") + juce::String (posPaused, 3) + " s)");
    pl.playOrResume();     // GO pendant la pause = reprise, pas de nouveau cue
    render (10);
    check (! pl.isPaused() && lastPk > 0.45f && pl.getPositionSeconds (c->id) > posPaused && pl.standby == 1,
           BAL_TR ("GO après pause : reprise au même endroit"));

    // automation de volume (temps du fichier) : -6 dB à 1 s, silence dès 3 s
    c->setVolumePoints ({ { 0.0f, 0.0f }, { 1.0f, -6.0f }, { 2.5f, -6.0f }, { 3.0f, bal::AudioCue::volFloorDb } });
    pl.stopAll (0.01); render (4); pump (100);
    pl.playCue (c->id);
    render ((int) (1.5 * 48000 / N));
    const float at15 = lastPk;
    render ((int) (1.7 * 48000 / N));
    const float at32 = lastPk;
    check (std::abs (at15 - 0.5f * juce::Decibels::decibelsToGain (-6.0f)) < 0.01f && at32 < 1.0e-4f,
           BAL_TR ("Automation de volume : -6 dB à 1,5 s (") + juce::String (at15, 3) + BAL_TR ("), silence après 3 s"));
    auto v = c->toValueTree();
    auto c2 = bal::AudioCue::fromValueTree (v);
    check (c2->volPoints.size() == 4 && std::abs (c2->volPoints[1].db + 6.0f) < 0.01f && c2->hasVolumeAutomation(),
           BAL_TR ("Automation de volume sauvegardée"));
    c->setVolumePoints ({});

    // EQ dynamique du cue
    pl.stopAll (0.01); render (4); pump (100);
    c->dynEqOn.store (true);
    pl.playCue (c->id);
    render (60);
    const bool dynOk = c->dynEq != nullptr && finite && lastPk > 0.1f;
    auto v2 = c->toValueTree();
    check (dynOk && (bool) v2.getProperty ("dynEqOn") && v2.hasProperty ("dynEq"), BAL_TR ("EQ dynamique BAL dans le lecteur (sauvegardé)"));

    // stop pendant une pause : la voix se termine
    pl.pauseAll(); render (6);
    pl.stopAll (1.0); render (4); pump (100);
    check (pl.getNumPlaying() == 0, BAL_TR ("STOP pendant la pause : sons arrêtés"));

    // PANIC : coupe le lecteur tout de suite, racks vidés puis de nouveau actifs
    {
        auto rk = s.addRack (engine->getId(), "Panic", 2);
        juce::String err;
        auto eq = s.insertPlugin (rk->getId(), -1, bal::InternalPlugins::makeDescription ("BAL EQ8"), false, err);
        pl.playCue (c->id);
        render (10);
        const bool wasPlaying = lastPk > 0.1f;
        s.panic();
        render (3); pump (100);
        bal::ControlTarget t; t.type = bal::ControlTarget::Type::panic;
        check (wasPlaying && pl.getNumPlaying() == 0 && lastPk < 1.0e-6f && eq != nullptr && eq->isLoaded()
               && rk->getSlots().size() == 1 && t.isTrigger() && ! s.describeTarget (t).isEmpty(),
               juce::String (juce::CharPointer_UTF8 ("PANIC : lecteur coupé net, plugins des racks vidés et toujours chargés")));
        s.removeRack (rk->getId());
    }
    f.deleteFile();
}

static void playerTests (bal::PluginManager& pm)
{
    std::cout << "\n== Lecteur audio (cue list + pads) ==\n";
    bal::Session s (pm);
    s.newSession();
    auto* engine = s.getEngines().front();
    auto& pl = *s.player;
    const auto f1 = writeTestWav ("bal_cue1.wav", 44100.0, 6.0, 1000.0, 2);
    const auto f2 = writeTestWav ("bal_cue2.wav", 48000.0, 0.5, 500.0, 1);
    auto c1 = pl.addCue (f1);
    auto c2 = pl.addCue (f2);
    c2->outputs = { 2 };   // cue mono sur la sortie 3
    waitFor ([&] { return c1->media != nullptr && c2->media != nullptr; }, 5000);
    check (c1->media != nullptr && std::abs (c1->media->durationSeconds() - 6.0) < 0.01, BAL_TR ("Cue chargé (6,00 s, 44,1 kHz)"));

    constexpr int N = 512;
    juce::AudioBuffer<float> out (4, N);
    std::vector<float> rec;
    auto render = [&] (int blocks)
    {
        for (int b = 0; b < blocks; ++b)
        {
            out.clear();
            pl.renderOutput (engine->getId(), out.getArrayOfWritePointers(), 4, N, 48000.0);
            for (int i = 0; i < N; ++i) rec.push_back (out.getSample (0, i));
            if (b % 8 == 0) juce::Thread::sleep (1);
        }
    };

    pl.go();
    check (pl.isPlaying (c1->id) && pl.standby == 1, BAL_TR ("GO : cue 1 lancé, cue 2 en standby"));
    rec.clear();
    render ((int) (48000 * 5.0 / N));
    // pas de trou : vérifie l'amplitude sur toute la durée, au-delà des 3 s chargées en RAM
    int silentBlocks = 0;
    for (size_t i = 2048; i + 480 < rec.size(); i += 480)
    {
        float pk = 0; for (size_t k = i; k < i + 480; ++k) pk = juce::jmax (pk, std::abs (rec[k]));
        if (pk < 0.4f) ++silentBlocks;
    }
    // fréquence après rééchantillonnage 44,1 -> 48 kHz (passages par zéro)
    int zc = 0;
    const size_t zEnd = std::min (rec.size(), (size_t) 48000 * 5);
    for (size_t i = 48000 * 4; i < zEnd; ++i) if ((rec[i - 1] < 0) != (rec[i] < 0)) ++zc;
    const double measured = zc / 2.0 / ((double) (zEnd - 48000 * 4) / 48000.0);
    check (silentBlocks == 0, BAL_TR ("Lecture continue sur 5 s (flux disque après 3 s en RAM) : ") + juce::String (silentBlocks) + " trou(s)");
    check (std::abs (measured - 1000.0) < 2.0, BAL_TR ("Rééchantillonnage 44,1 -> 48 kHz : ") + juce::String (measured, 1) + " Hz (attendu 1000)");

    pl.go();  // cue 2 mono -> sortie 3
    render (4);
    float pk3 = 0; for (int i = 0; i < N; ++i) pk3 = juce::jmax (pk3, std::abs (out.getSample (2, i)));
    check (pk3 > 0.4f, BAL_TR ("Cue mono routé sur la sortie 3"));

    pl.stopAll (0.05);
    render (20);
    float pk = 0; for (int c = 0; c < 4; ++c) pk = juce::jmax (pk, out.getMagnitude (c, 0, N));
    pump (100);
    check (pk < 1.0e-6f && pl.getNumPlaying() == 0, "Stop tout avec fondu : silence");

    // Pads
    auto pad = pl.assignPad (0, f2);
    pad->padMode = bal::AudioCue::PadMode::toggle;
    waitFor ([&] { return pad->media != nullptr; }, 5000);
    pl.triggerPad (0, true);
    render (2);
    const bool padOn = pl.isPlaying (pad->id);
    pl.triggerPad (0, true);
    render (10); pump (100);
    check (padOn && ! pl.isPlaying (pad->id), "Pad en mode bascule : appui = lecture, nouvel appui = stop");
    bal::ControlTarget pt; pt.type = bal::ControlTarget::Type::padTrigger; pt.index = 0;
    s.control->startLearn (pt);
    s.control->handleMidi (juce::MidiMessage::noteOn (10, 36, (juce::uint8) 100));
    s.control->handleMidi (juce::MidiMessage::noteOn (10, 36, (juce::uint8) 100));
    render (2);
    check (pl.isPlaying (pad->id), BAL_TR ("Pad 1 appris sur la note 36 (pad de contrôleur MIDI)"));
    pl.stopAll (0.01); render (4); pump (100);

    // Enchaînement automatique
    pl.setStandby (0);
    c1->follow = bal::AudioCue::Follow::autoContinue;
    pl.go();
    check (pl.isPlaying (c1->id) && pl.isPlaying (c2->id), "Auto-continue : les cues 1 et 2 partent ensemble");
    pl.stopAll (0.01); render (4); pump (100);
    c1->follow = bal::AudioCue::Follow::autoFollow;
    auto c3 = pl.addCue (f2);
    waitFor ([&] { return c3->media != nullptr; }, 5000);
    pl.moveCue (2, 0);   // c3 (0,5 s) en tête, suivi de c1
    c3->follow = bal::AudioCue::Follow::autoFollow;
    pl.setStandby (0);
    pl.go();
    for (int k = 0; k < 40 && ! pl.isPlaying (c1->id); ++k) { render (8); pump (20); }
    check (pl.isPlaying (c1->id), BAL_TR ("Auto-follow : le cue suivant démarre à la fin du précédent"));
    pl.stopAll (0.01); render (4); pump (100);

    // OSC
    pl.setStandby (0);
    s.control->handleOsc (juce::OSCMessage ("/bal/cue/go"));
    check (pl.isPlaying (c3->id), "OSC /bal/cue/go");
    s.control->handleOsc (juce::OSCMessage ("/bal/cue/stop"));
    render (60); pump (100);
    check (pl.getNumPlaying() == 0, "OSC /bal/cue/stop");

    // Points d'entrée / sortie : fichier « rampe » (valeur = position dans le temps)
    {
        auto rf = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("bal_ramp.wav");
        rf.deleteFile();
        {
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os (rf.createOutputStream().release());
            std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (os.get(), 48000.0, 1, 32, {}, 0));
            os.release();
            juce::AudioBuffer<float> b (1, 48000 * 10);
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, 0.09f * (float) i / 48000.0f); // 0,09 par seconde
            w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        }
        auto rc = pl.addCue (rf);
        rc->inPoint = 6.0; rc->outPoint = 7.0;
        pl.reload (*rc);
        rc->media.reset();
        waitFor ([&] { return rc->media != nullptr; }, 5000);
        pl.playCue (rc->id);
        std::vector<float> got;
        for (int b = 0; b < 200 && pl.isPlaying (rc->id); ++b)
        {
            out.clear();
            pl.renderOutput (engine->getId(), out.getArrayOfWritePointers(), 4, N, 48000.0);
            for (int i = 0; i < N; ++i) got.push_back (out.getSample (0, i));
            juce::Thread::sleep (1);
            pump (1);
        }
        const float first = got.size() > 200 ? got[200] : 0.0f;          // après le micro-fondu d'entrée
        float last = 0; for (auto v : got) if (std::abs (v) > 1.0e-6f) last = v;
        check (std::abs (first - 0.54f) < 0.01f && std::abs (last - 0.63f) < 0.01f && std::abs (rc->playDuration() - 1.0) < 1.0e-3,
               BAL_TR ("Points d'entrée / sortie : lecture de 6,00 s à 7,00 s (") + juce::String (first / 0.09f, 2) + " s -> " + juce::String (last / 0.09f, 2) + " s)");
        pl.removeCue (rc->id);
    }

    // sauvegarde
    const auto sf = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("bal_player.bal");
    s.saveToFile (sf);
    bal::Session s2 (pm);
    juce::StringArray errs;
    s2.loadFromFile (sf, errs);
    check (s2.player->cues.size() == 3 && s2.player->pads[0] != nullptr && s2.player->cues[2]->outputs[0] == 2,
           BAL_TR ("Cue list et pads sauvegardés / rechargés"));
    {
        auto cr = s.addRack (engine->getId(), "CPU", 2);
        check (cr->cpuLoad.load() >= 0.0f, BAL_TR ("Mesure de charge par chaîne disponible"));
    }
}

//==============================================================================
static void autosaveTests (bal::PluginManager& pm)
{
    std::cout << "\n--- Sauvegarde automatique / reprise ---\n";
    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("bal-autosave-test");
    dir.deleteRecursively(); dir.createDirectory();
    const auto sessionFile = dir.getChildFile ("Concert.bal");
    const auto snap = dir.getChildFile ("copie.bal");
    bal::Session::autosaveDirOverride = dir.getChildFile ("reglages");
    juce::String err;
    {
        bal::Session s (pm);
        s.newSession();
        auto r = s.addRack (s.getEngines().front()->getId(), "Voix", 2);
        s.insertPlugin (r->getId(), -1, bal::InternalPlugins::makeDescription ("BAL EQ8"), false, err);
        s.saveToFile (sessionFile);
        // modifications NON enregistrées : rack démuté, 2e rack, vue lecteur
        r->mute.store (false);
        s.addRack (s.getEngines().front()->getId(), "Retours", 2);
        s.markDirty();
        s.uiState.setProperty ("view", 1, nullptr);
        check (s.autosaveNow (true), BAL_TR ("Sauvegarde automatique écrite"));
        bal::Session::getAutosaveFile().copyFileTo (snap);
    }
    {
        bal::Session s (pm);
        s.newSession();
        juce::StringArray errors; juce::String info;
        const bool ok = s.restoreAutosave (snap, errors, info);
        const auto racks = s.getAllRacksOrdered();
        check (ok && racks.size() == 2, BAL_TR ("Reprise : les 2 racks reviennent (dont le non enregistré)"));
        check (ok && ! racks.empty() && ! racks[0]->mute.load(), BAL_TR ("Reprise : état MUTE conservé tel quel"));
        check (ok && racks.size() == 2 && racks[0]->getSlots().size() == 1, BAL_TR ("Reprise : plugin et réglages présents"));
        check (s.currentFile == sessionFile && s.dirty.load(), BAL_TR ("Reprise : fichier d'origine gardé, session marquée modifiée"));
        check ((int) s.uiState["view"] == 1, BAL_TR ("Reprise : vue (onglet) restaurée"));
        check (sessionFile.existsAsFile() && juce::parseXML (sessionFile) != nullptr
               && juce::parseXML (sessionFile)->getChildByName ("RACKS") != nullptr
               && juce::parseXML (sessionFile)->getChildByName ("RACKS")->getNumChildElements() == 1,
               BAL_TR ("Le fichier de session n'est jamais écrasé par la sauvegarde automatique"));
    }
    bal::Session::autosaveDirOverride = juce::File();
    dir.deleteRecursively();
}

//==============================================================================
static void v17Tests (bal::PluginManager& pm)
{
    std::cout << "\n== 1.7 : notes, CSV, préparation sans carte, télécommande ==\n";
    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("bal-v17-test");
    dir.deleteRecursively(); dir.createDirectory();
    const auto wav = writeTestWav ("bal_csv1.wav", 48000.0, 1.0, 440.0, 2);
    const auto local = dir.getChildFile ("sons/entree.wav");
    local.getParentDirectory().createDirectory();
    wav.copyFileTo (local);

    // --- notes : sauvegarde / rechargement
    {
        bal::Session s (pm);
        s.newSession();
        auto c = s.player->addCue (local);
        c->notes = BAL_TR ("Attendre le top régie");
        s.storeSnapshot ("Couplet");
        s.snapshots[0].notes = BAL_TR ("Reverb longue");
        const auto f = dir.getChildFile ("notes.bal");
        s.saveToFile (f);
        bal::Session t (pm);
        juce::StringArray err;
        t.loadFromFile (f, err);
        check (t.player->cues.size() == 1 && t.player->cues[0]->notes == BAL_TR ("Attendre le top régie")
               && t.snapshots.size() == 1 && t.snapshots[0].notes == BAL_TR ("Reverb longue"),
               BAL_TR ("Notes des cues et des snapshots gardées dans la session"));
    }

    // --- CSV : export puis import identique, et import d'un tableur fait à la main
    {
        bal::Session s (pm);
        s.newSession();
        s.storeSnapshot ("Intro");
        auto c = s.player->addCue (local);
        c->name = BAL_TR ("Musique d'entrée; « fin »");
        c->outputs = { 2, 3 };
        c->gainDb.store (-4.5f);
        c->fadeIn = 1.5; c->fadeOut = 3.0; c->loop = true;
        c->follow = bal::AudioCue::Follow::autoContinue;
        c->snapshotId = s.snapshots[0].id;
        c->notes = "Ligne 1\nLigne \"2\"";
        auto c2 = s.player->addCue (local);
        c2->name = "Gong"; c2->outputs = { 4 };
        const auto csv = dir.getChildFile ("liste.csv");
        juce::String err;
        check (s.player->exportCsv (csv, err) && csv.loadFileAsString().contains ("sons/entree.wav"),
               BAL_TR ("Export CSV (chemins relatifs au dossier du CSV)"));

        bal::Session t (pm);
        t.newSession();
        t.storeSnapshot ("Intro");
        juce::StringArray warn;
        const int n = t.player->importCsv (csv, true, warn);
        const auto& cs = t.player->cues;
        const bool same = n == 2 && cs.size() == 2 && cs[0]->name == c->name && cs[0]->file == local
                          && cs[0]->outputs == juce::Array<int> { 2, 3 } && std::abs (cs[0]->gainDb.load() + 4.5f) < 0.01f
                          && std::abs (cs[0]->fadeIn - 1.5) < 1e-6 && cs[0]->loop && cs[0]->follow == bal::AudioCue::Follow::autoContinue
                          && cs[0]->snapshotId == t.snapshots[0].id && cs[0]->notes == c->notes && cs[1]->outputs == juce::Array<int> { 4 };
        check (same && warn.isEmpty(), BAL_TR ("Import CSV : la cue list revient à l'identique (noms, sorties, fondus, notes…)"));

        const auto hand = dir.getChildFile ("main.csv");
        hand.replaceWithText (BAL_TR ("Name,File,Output,Volume,Note\nIntro,sons/entree.wav,1-2,-3,\"Top, régie\"\nAbsent,manque.wav,5,0,\n"));
        warn.clear();
        const int m = t.player->importCsv (hand, false, warn);
        check (m == 2 && t.player->cues.size() == 4 && t.player->cues[2]->outputs == juce::Array<int> { 0, 1 }
               && std::abs (t.player->cues[2]->gainDb.load() + 3.0f) < 0.01f && t.player->cues[2]->notes == BAL_TR ("Top, régie")
               && warn.size() == 1,
               BAL_TR ("Import d'un tableur fait à la main (virgules, en-têtes anglais, fichier manquant signalé)"));
    }

    // --- préparation sans carte son : routage conservé et canaux prévus
    {
        bal::Session s (pm);
        s.newSession();
        auto* e = s.getEngines().front();
        e->expectedDevice = "Fireface UCX";
        for (int i = 0; i < 18; ++i) e->expectedOuts.add ("Out " + juce::String (i + 1));
        auto r = s.addRack (e->getId(), "Retours", 1);
        r->setOutputMask (0, (juce::uint64) 1 << 11);   // Out 12
        auto c = s.player->addCue (local);
        c->outputs = { 19 };                               // Out 20 (au-delà de la carte prévue)
        const auto names = s.getPlannedChannelNames (*e, true);
        check (! e->isDeviceOpen() && names.size() == 20 && names[11].contains (BAL_TR ("(prévue)")),
               BAL_TR ("Sans carte : sorties de la carte prévue + celles utilisées proposées dans les menus"));
        const auto use = s.getChannelUse (e->getId(), true);
        check (use.count (11) == 1 && use.at (11).contains ("Rack Retours") && use.count (19) == 1,
               BAL_TR ("Routage : qui utilise quelle sortie (racks, cues)"));
        const auto f = dir.getChildFile ("prep.bal");
        s.saveToFile (f);
        bal::Session t (pm);
        juce::StringArray err;
        t.loadFromFile (f, err);
        auto* te = t.getEngines().front();
        check (te->expectedDevice == "Fireface UCX" && te->expectedOuts.size() == 18
               && t.getAllRacksOrdered().front()->getOutputMask (0) == ((juce::uint64) 1 << 11),
               BAL_TR ("Carte prévue et routage gardés dans la session même sans carte"));
        bool prep = false;
        for (auto& a : t.getEngineAlerts()) prep |= a.kind == bal::Session::EngineAlert::Kind::preparation;
        check (prep, BAL_TR ("Alerte « mode préparation » (bleue) au lieu de « déconnecté »"));
    }

    // --- télécommande : page, PIN, état, commandes (sans réseau), puis vrai serveur HTTP
    {
        bal::Session s (pm);
        s.newSession();
        auto c = s.player->addCue (local);
        c->notes = "Top";
        s.storeSnapshot ("A"); s.storeSnapshot ("B");
        auto r = s.addRack (s.getEngines().front()->getId(), "FOH", 2);
        r->mute.store (true);
        auto& rs = *s.remote;
        check (rs.start (18765, "2468").isEmpty() && rs.isRunning(), BAL_TR ("Télécommande : serveur démarré"));
        auto page = rs.handle ("GET", "/", "t");
        check (page.status == 200 && page.body.contains ("BAL") && page.body.contains ("data-cmd=\"go\""), BAL_TR ("Télécommande : page web servie"));
        check (rs.handle ("GET", "/api/state", "t").status == 401, BAL_TR ("Télécommande : code PIN exigé"));
        auto st = rs.handle ("GET", "/api/state?pin=2468", "t");
        auto js = juce::JSON::parse (st.body);
        check (st.status == 200 && js["cues"].size() == 1 && js["cues"][0]["note"] == "Top" && js["snapshots"].size() == 2
               && js["pads"].size() == s.player->getNumActivePads() && (bool) js["racks"][0]["mute"],
               BAL_TR ("Télécommande : état complet (cues, notes, pads, snapshots, racks)"));
        rs.handle ("GET", "/api/cmd?pin=2468&action=mute&rack=" + juce::String (r->getId()) + "&on=0", "t");
        rs.handle ("GET", "/api/cmd?pin=2468&action=snap&i=1", "t");
        rs.handle ("GET", "/api/cmd?pin=2468&action=standby&i=0", "t");
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        check (! r->mute.load() && s.currentSnapshot == 1, BAL_TR ("Télécommande : MUTE de rack et rappel de snapshot"));
        check (rs.handle ("GET", "/api/cmd?pin=2468&action=snap&i=9", "t").status == 400, BAL_TR ("Télécommande : commande invalide refusée"));

        // vraie requête HTTP sur le port (thread réseau -> thread message)
        juce::String body;
        std::thread client ([&]
        {
            juce::StreamingSocket sock;
            if (sock.connect ("127.0.0.1", 18765, 2000))
            {
                const juce::String req = "GET /api/state?pin=2468 HTTP/1.1\r\nHost: x\r\n\r\n";
                sock.write (req.toRawUTF8(), (int) req.getNumBytesAsUTF8());
                char b[8192];
                for (int k = 0; k < 50; ++k) { if (sock.waitUntilReady (true, 3000) <= 0) break; const int n = sock.read (b, sizeof (b), false); if (n <= 0) break; body += juce::String::fromUTF8 (b, n); }
            }
        });
        const auto t0 = juce::Time::getMillisecondCounter();
        while (body.isEmpty() && juce::Time::getMillisecondCounter() - t0 < 4000) juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        client.join();
        check (body.startsWith ("HTTP/1.1 200") && body.contains ("\"snapshots\""), BAL_TR ("Télécommande : réponse HTTP réelle sur le réseau"));
        // page complète (≈ 20 Ko) reçue en entier, comme un téléphone ; essai intégré
        juce::String selfTest;
        std::thread tester ([&] { selfTest = rs.selfTest (4000); });
        const auto t1 = juce::Time::getMillisecondCounter();
        while (juce::Time::getMillisecondCounter() - t1 < 6000 && tester.joinable())
        {
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
            if (juce::Time::getMillisecondCounter() - t1 > 4500) break;
        }
        tester.join();
        check (selfTest.isEmpty(), BAL_TR ("Télécommande : page complète reçue (essai intégré) ") + selfTest);
        // port occupé : BAL prend le suivant
        bal::RemoteServer other (s);
        check (other.start (18765, {}).isEmpty() && other.getPort() == 18766, BAL_TR ("Télécommande : port occupé -> port suivant"));
        other.stop();
        rs.stop();
        check (! rs.isRunning(), BAL_TR ("Télécommande : arrêt propre"));
        // GO en fin de liste : repart du premier cue (jamais grisé)
        s.player->setStandby ((int) s.player->cues.size());
        s.player->go();
        check (s.player->standby == 1, BAL_TR ("GO en fin de liste : repart du cue 1"));
    }
    dir.deleteRecursively();
}

//==============================================================================
static void undoTests (bal::PluginManager& pm)
{
    std::cout << "\n== Annuler / rétablir ==\n";
    bal::Session s (pm);
    s.newSession();
    juce::String err;
    const int eng = s.getEngines().front()->getId();
    auto r = s.addRack (eng, "Voix", 2);
    s.flushUndoCheckpoint();                                                 // état 1 : un rack vide
    auto slot = s.insertPlugin (r->getId(), -1, bal::InternalPlugins::makeDescription ("BAL EQ8"), false, err);
    s.flushUndoCheckpoint();                                                 // état 2 : + EQ
    auto* runner = slot->getRunner (0);
    const float before = runner->getParameterValue (0);
    runner->setParameterValue (0, before < 0.5f ? 0.9f : 0.1f);
    slot->inGainDb.store (-6.0f);
    s.markDirty();
    s.flushUndoCheckpoint();                                                 // état 3 : réglages changés
    r->mute.store (false);                                                   // dé-muté à la main (pas dans l'historique)
    s.player->addCue (writeTestWav ("bal_undo.wav", 48000.0, 0.5, 440.0, 2));
    s.storeSnapshot ("A");
    s.flushUndoCheckpoint();                                                 // état 4 : + cue + snapshot

    check (s.undo() && s.player->cues.empty() && s.snapshots.empty(), BAL_TR ("Ctrl+Z : cue et snapshot retirés"));
    check (s.findRack (r->getId()) != nullptr && ! s.findRack (r->getId())->mute.load(), BAL_TR ("Ctrl+Z ne remet jamais un MUTE (ni n'en retire)"));
    check (s.undo() && std::abs (runner->getParameterValue (0) - before) < 1e-4f && std::abs (slot->inGainDb.load()) < 1e-4f
           && s.findRack (r->getId())->getSlots().front().get() == slot.get(),
           BAL_TR ("Ctrl+Z : réglages du plugin revenus, sans recharger le plugin (aucun clic)"));
    check (s.undo() && s.findRack (r->getId()) != nullptr && s.findRack (r->getId())->getSlots().empty(), BAL_TR ("Ctrl+Z : plugin ajouté retiré"));
    check (! s.findRack (r->getId())->mute.load(), BAL_TR ("Rack reconstruit : son état MUTE est conservé"));
    check (s.redo() && s.findRack (r->getId())->getSlots().size() == 1, BAL_TR ("Ctrl+Maj+Z : plugin rétabli"));
    check (s.redo() && std::abs (s.findRack (r->getId())->getSlots().front()->inGainDb.load() + 6.0f) < 1e-4f, BAL_TR ("Ctrl+Maj+Z : réglages rétablis"));
    check (s.redo() && s.player->cues.size() == 1 && s.snapshots.size() == 1, BAL_TR ("Ctrl+Maj+Z : cue et snapshot rétablis"));
    check (! s.redo(), BAL_TR ("Rien à rétablir au bout de l'historique"));

    // suppression d'un rack puis Ctrl+Z : revient MUTE par sécurité
    s.removeRack (r->getId());
    s.flushUndoCheckpoint();
    check (s.findRack (r->getId()) == nullptr, BAL_TR ("Rack supprimé"));
    check (s.undo() && s.findRack (r->getId()) != nullptr && s.findRack (r->getId())->mute.load()
           && s.findRack (r->getId())->getSlots().size() == 1, BAL_TR ("Ctrl+Z après suppression : rack revenu avec ses plugins, en MUTE par sécurité"));
    // une nouvelle action efface les « rétablir »
    s.addRack (eng, "Autre", 1);
    s.flushUndoCheckpoint();
    check (! s.canRedo(), BAL_TR ("Nouvelle action : l'historique « rétablir » est vidé"));
    for (int i = 0; i < 80; ++i) { s.findRack (r->getId())->outGainDb.store ((float) -i * 0.1f); s.markDirty(); s.flushUndoCheckpoint(); }
    int n = 0;
    while (s.undo()) ++n;
    check (n >= 50 && n <= 60, BAL_TR ("Historique limité (60 étapes) : ") + juce::String (n));
}

#include "TortureTests.h"
#include "DeFeedBench.h"
#include "UI/Updater.h"

static void updaterTests()
{
    std::cout << BAL_TR ("\n== Mises à jour ==\n");
    using namespace bal::ui::updater;
    check (compareVersions ("1.8.10", "1.8.4") > 0 && compareVersions ("1.8.4", "1.8.4") == 0 && compareVersions ("v1.9", "1.10.0") < 0,
           BAL_TR ("Comparaison de versions (1.8.10 > 1.8.4, v1.9 < 1.10.0)"));
    check (isTrustedDownload ("https://github.com/Martelwav/BAL/releases/download/bal/BAL-Windows-Setup.exe")
           && isTrustedDownload ("https://martelwav.github.io/french-av/x.dmg")
           && ! isTrustedDownload ("http://github.com/Martelwav/BAL/x.exe")
           && ! isTrustedDownload ("https://github.com/autre/BAL/x.exe")
           && ! isTrustedDownload ("https://evil.example/Martelwav/x.exe"),
           BAL_TR ("Téléchargements limités aux dépôts et au site French AV, en HTTPS"));
    const auto info = parse (juce::String::fromUTF8 (R"({"app":"bal","version":"9.9.9","notes_url":"https://martelwav.github.io/french-av/bal.html","notes_fr":"Nouveautés",
        "downloads":{"windows":"https://github.com/Martelwav/BAL/releases/download/bal/BAL-Windows-Setup.exe","mac":"https://github.com/Martelwav/BAL/releases/download/bal/BAL-Mac.dmg","linux":"https://evil.example/x"}})"));
    check (info.ok && info.version == "9.9.9" && info.notes == juce::String::fromUTF8 ("Nouveautés") && (platformKey() == "linux" ? info.download.isEmpty() : info.download.endsWith (platformKey() == "windows" ? ".exe" : ".dmg")),
           BAL_TR ("Lecture du fichier de version du site (") + info.download + ")");
    check (! parse ("<html>404</html>").ok, BAL_TR ("Réponse invalide du site détectée"));
}

//==============================================================================
static void makeDemoSession (const juce::File& f)
{
    bal::PluginManager pm;
    bal::Session s (pm);
    s.newSession();
    auto engineId = s.getEngines().front()->getId();
    auto voice = s.addRack (engineId, "Voix lead", 2);
    voice->setNumChannels (1, pm);
    juce::String err;
    for (auto n : { "BAL Gate", "BAL EQ8", "BAL Comp", "BAL DeEsser", "BAL AntiLarsen" })
        s.insertPlugin (voice->getId(), -1, bal::InternalPlugins::makeDescription (n), false, err);
    auto bus = s.addRack (engineId, BAL_TR ("Bus façade"), 2);
    for (auto n : { "BAL DynEQ4", "BAL MultiComp", "BAL BusComp", "BAL Exciter", "BAL DeFeed" })
        s.insertPlugin (bus->getId(), -1, bal::InternalPlugins::makeDescription (n), false, err);
    auto retour = s.addRack (engineId, BAL_TR ("Retours scène"), 2);
    s.insertPlugin (retour->getId(), -1, bal::InternalPlugins::makeDescription ("BAL EQ8"), false, err);
    s.insertPlugin (retour->getId(), -1, bal::InternalPlugins::makeDescription ("BAL AntiLarsen"), false, err);
    voice->getSlot (2)->outGainDb.store (2.5f);
    voice->getSlot (1)->mix.store (0.85f);
    bus->getSlot (3)->bypass.store (true);
    {
        auto& mt = *s.multitrack;
        mt.setNumTracks (16);
        const char* names[] = { "Grosse caisse", "Caisse claire dessus", "Caisse claire dessous", "Charley", "Tom 1", "Tom 2", "Tom basse",
                                "OH gauche", "OH droite", "Basse DI", "Basse micro", "Guitare 1", "Guitare 2", "Clavier G", "Clavier D", "Voix lead" };
        for (int i = 0; i < 16; ++i) mt.tracks[(size_t) i].name = juce::String::fromUTF8 (names[i]);
        mt.takeName = "Balance groupe";
    }
    for (auto& r : s.getAllRacksOrdered()) r->mute.store (false);
    s.storeSnapshot ("Balance");
    s.storeSnapshot ("Couplet 1");
    s.storeSnapshot ("Refrain");
    s.storeSnapshot ("Final");
    s.snapshots[1].notes = BAL_TR ("Voix lead : reverb longue");
    s.snapshots[2].notes = BAL_TR ("Guitare solo au 2e refrain");
    s.currentSnapshot = 1;
    bal::ControlTarget t; t.type = bal::ControlTarget::Type::slotBypass; t.slotId = voice->getSlot (2)->getId();
    s.control->startLearn (t); s.control->handleMidi (juce::MidiMessage::controllerEvent (1, 64, 127));
    bal::ControlTarget g; g.type = bal::ControlTarget::Type::slotOutGain; g.slotId = voice->getSlot (2)->getId();
    s.control->startLearn (g); s.control->handleMidi (juce::MidiMessage::controllerEvent (1, 7, 100));
    bal::ControlTarget nx; nx.type = bal::ControlTarget::Type::snapshotNext;
    s.control->startLearn (nx); s.control->handleOsc (juce::OSCMessage ("/qlab/go"));
    {
        const juce::ScopedLock sl (s.automation->lock);
        bal::AutomationLane l; l.target = g;
        for (auto [tt, vv] : { std::pair<double, float> { 5, 0.83f }, { 20, 0.86f }, { 32, 0.7f }, { 45, 0.9f }, { 70, 0.83f } }) l.addPoint (tt, vv);
        s.automation->lanes.push_back (l);
        bal::AutomationLane l2; l2.target.type = bal::ControlTarget::Type::slotMix; l2.target.slotId = bus->getSlot (2)->getId();
        for (auto [tt, vv] : { std::pair<double, float> { 0, 0.4f }, { 30, 0.4f }, { 38, 1.0f }, { 80, 0.6f } }) l2.addPoint (tt, vv);
        s.automation->lanes.push_back (l2);
        for (auto [tt, idx, nm] : { std::tuple<double, int, juce::String> { 12.0, 1, BAL_TR ("Entrée chanteur") }, { 34.0, 2, "Refrain" }, { 78.0, 3, "Final" } })
        { bal::Cue c; c.time = tt; c.snapshotId = s.snapshots[(size_t) idx].id; c.name = nm; s.automation->cues.push_back (c); }
    }
    // lecteur audio : cue list + pads avec les sons de démonstration
    const auto audio = f.getParentDirectory().getChildFile ("Audio");
    auto& pl = *s.player;
    auto top = pl.addCue (audio.getChildFile ("Top depart.wav"));      top->name = BAL_TR ("Top départ régie");
    auto music = pl.addCue (audio.getChildFile ("Musique entree.wav")); music->name = BAL_TR ("Musique d'entrée"); music->fadeOut = 3.0; music->notes = BAL_TR ("Au noir salle, attendre le top régie");
    top->follow = bal::AudioCue::Follow::autoFollow;
    auto amb = pl.addCue (audio.getChildFile ("Ambiance salle.wav"));  amb->name = "Ambiance salle (boucle)"; amb->loop = true; amb->fadeIn = 2.0; amb->fadeOut = 4.0; amb->notes = BAL_TR ("Pendant l'entracte");
    amb->outputs = { 2, 3 };
    auto gong = pl.addCue (audio.getChildFile ("Gong.wav"));            gong->name = "Gong fin d'acte"; gong->snapshotId = s.snapshots[3].id;
    pl.setStandby (1);
    struct P { int i; const char* file; const char* name; bal::AudioCue::PadMode mode; };
    for (auto& p : { P { 0, "Applaudissements.wav", "Applaudissements", bal::AudioCue::PadMode::retrigger },
                     P { 1, "Sonnerie.wav", "Sonnerie", bal::AudioCue::PadMode::toggle },
                     P { 2, "Gong.wav", "Gong", bal::AudioCue::PadMode::oneShot },
                     P { 3, "Top depart.wav", "Bip", bal::AudioCue::PadMode::retrigger },
                     P { 4, "Ambiance salle.wav", "Ambiance", bal::AudioCue::PadMode::toggle } })
    {
        auto c = pl.assignPad (p.i, audio.getChildFile (p.file));
        c->name = BAL_TR (p.name);
        c->padMode = p.mode;
        if (p.i == 4) c->loop = true;
    }
    bal::ControlTarget goT; goT.type = bal::ControlTarget::Type::cueGo;
    s.control->startLearn (goT); s.control->handleMidi (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100));
    bal::ControlTarget padT; padT.type = bal::ControlTarget::Type::padTrigger; padT.index = 0;
    s.control->startLearn (padT); s.control->handleMidi (juce::MidiMessage::noteOn (10, 36, (juce::uint8) 100));
    waitFor ([&] { for (auto& c : pl.cues) if (! c->media) return false; return true; }, 5000);

    s.timecode.locate (24.0);
    s.saveToFile (f);
    std::cout << BAL_TR ("Session de démo : ") << f.getFullPathName() << "\n";
}

static void snapEditors (const juce::File& dir)
{
    dir.createDirectory();
    for (auto& n : bal::InternalPlugins::getNames())
    {
        if (n == "BAL CrashTest") continue;
        auto p = bal::InternalPlugins::create (n);
        prep (*p);
        // un peu de signal pour animer meters / spectres
        juce::Random r (1);
        run (*p, (int) SR, [&] (int i, int) {
            return 0.2f * (r.nextFloat() * 2 - 1) + 0.3f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 2500.0 * i / SR) * juce::jmin (1.0f, i / 12000.0f);
        });
        std::unique_ptr<juce::AudioProcessorEditor> ed (p->createEditor());
        for (int k = 0; k < 3; ++k) { ed->repaint(); pump (40); }
        auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
        juce::PNGImageFormat png;
        juce::FileOutputStream out (dir.getChildFile (n.replace (" ", "_") + ".png"));
        out.setPosition (0); out.truncate();
        png.writeImageToStream (img, out);
        std::cout << "  " << n << " " << ed->getWidth() << "x" << ed->getHeight() << "\n";
    }
}

/** Ouvrir, fermer puis rouvrir l'interface d'un plugin BAL doit redonner sa vraie interface (et pas un refus
    de JUCE, qui faisait retomber le rack et les fenêtres sur la vue générique des paramètres). */
static void editorReopenTests()
{
    std::cout << BAL_TR ("\n== Interfaces des plugins BAL : fermer puis rouvrir ==\n");
    for (auto& n : bal::InternalPlugins::getNames())
    {
        if (n == "BAL CrashTest") continue;
        auto p = bal::InternalPlugins::create (n);
        prep (*p);
        int opened = 0;
        for (int k = 0; k < 3; ++k)
        {
            std::unique_ptr<juce::AudioProcessorEditor> ed (p->createEditorAndMakeActive());
            if (ed != nullptr && p->getActiveEditor() == ed.get()) ++opened;
        }
        check (opened == 3 && p->getActiveEditor() == nullptr, n + BAL_TR (" : interface rouverte ") + juce::String (opened) + "/3");
    }
}

#include "RegressionTests.h"

int main (int argc, char* argv[])
{
    juce::String cmd;
    for (int i = 1; i < argc; ++i) cmd << argv[i] << " ";

    juce::ScopedJuceInitialiser_GUI init;

    if (bal::startSandboxWorkerIfNeeded (cmd))
    {
        auto* mm = juce::MessageManager::getInstance();
       #if JUCE_MAC
        // programme en console : pas de NSApplication, runDispatchLoop() rendrait la main aussitôt
        while (! mm->hasStopMessageBeenSent()) mm->runDispatchLoopUntil (50);
       #else
        mm->runDispatchLoop();
       #endif
        return 0;
    }

    if (argc >= 3 && juce::String (argv[1]) == "--make-demo") { makeDemoSession (juce::File (argv[2])); return 0; }
    if (argc >= 3 && juce::String (argv[1]) == "--snap-editors") { snapEditors (juce::File (argv[2])); return 0; }

    std::cout << BAL_TR ("BAL — tests (") << BAL_VERSION_STRING << ")\n";
    if (argc >= 3 && juce::String (argv[1]) == "--only" && juce::String (argv[2]) == "sandbox")
    { bal::PluginManager pm; sandboxTests (pm); std::cout << "\n" << passes << BAL_TR (" réussis, ") << failures << BAL_TR (" échoués\n"); return failures == 0 ? 0 : 1; }
    if (argc >= 4 && juce::String (argv[1]) == "--only" && juce::String (argv[2]) == "sandboxapp")
    { bal::PluginManager pm; sandboxAppTests (pm, juce::File::getCurrentWorkingDirectory().getChildFile (juce::String (juce::CharPointer_UTF8 (argv[3])))); std::cout << "\n" << passes << BAL_TR (" réussis, ") << failures << BAL_TR (" échoués\n"); return failures == 0 ? 0 : 1; }
    if (argc >= 3 && juce::String (argv[1]) == "--only" && juce::String (argv[2]) == "multitrack")
    { bal::PluginManager pm; multitrackTests (pm); multitrackHardeningTests (pm); std::cout << "\n" << passes << BAL_TR (" réussis, ") << failures << BAL_TR (" échoués\n"); return failures == 0 ? 0 : 1; }
    if (argc >= 3 && juce::String (argv[1]) == "--only" && juce::String (argv[2]) == "defeedbench")
    {
        defeedbench::run (std::getenv ("BAL_DEFEED_QUICK") != nullptr);
        std::cout << "\n" << passes << BAL_TR (" réussis, ") << failures << BAL_TR (" échoués\n");
        return failures == 0 ? 0 : 1;
    }
    if (argc >= 3 && juce::String (argv[1]) == "--only" && juce::String (argv[2]) == "torture")
    {
        bal::PluginManager pm;
        const int steps = argc >= 4 ? juce::String (argv[3]).getIntValue() : 3000;
        const int runs = argc >= 5 ? juce::String (argv[4]).getIntValue() : 1;
        for (int k = 0; k < runs; ++k) torture::run (pm, steps, 1000u + (unsigned) k * 7919u);
        std::cout << "\n" << passes << BAL_TR (" réussis, ") << failures << BAL_TR (" échoués\n");
        return failures == 0 ? 0 : 1;
    }
    if (argc >= 3 && juce::String (argv[1]) == "--only" && juce::String (argv[2]) == "player")
    { bal::PluginManager pm; playerPauseTests (pm); playlistTests (pm); std::cout << "\n" << passes << BAL_TR (" réussis, ") << failures << BAL_TR (" échoués\n"); return failures == 0 ? 0 : 1; }
    if (argc >= 3 && juce::String (argv[1]) == "--only" && juce::String (argv[2]) == "reverb")
    { runReverbTests(); std::cout << "\n" << passes << BAL_TR (" réussis, ") << failures << BAL_TR (" échoués\n"); return failures == 0 ? 0 : 1; }
    if (argc >= 3 && juce::String (argv[1]) == "--only" && juce::String (argv[2]) == "dsp")
    { runDspTests(); std::cout << "\n" << passes << BAL_TR (" réussis, ") << failures << BAL_TR (" échoués\n"); return failures == 0 ? 0 : 1; }
    if (argc >= 3 && juce::String (argv[1]) == "--only" && juce::String (argv[2]) == "multicore")
    { bal::PluginManager pm; multicoreTests (pm); std::cout << "\n" << passes << BAL_TR (" réussis, ") << failures << BAL_TR (" échoués\n"); return failures == 0 ? 0 : 1; }
    if (argc >= 3 && juce::String (argv[1]) == "--only" && juce::String (argv[2]) == "bridge")
    { bridgeTests(); std::cout << "\n" << passes << BAL_TR (" réussis, ") << failures << BAL_TR (" échoués\n"); return failures == 0 ? 0 : 1; }
    if (argc >= 3 && juce::String (argv[1]) == "--only" && juce::String (argv[2]) == "revue")
    { bal::PluginManager pm; regressionTests (pm); std::cout << "\n" << passes << BAL_TR (" réussis, ") << failures << BAL_TR (" échoués\n"); return failures == 0 ? 0 : 1; }
    if (argc >= 3 && juce::String (argv[1]) == "--only" && juce::String (argv[2]) == "editors")
    { editorReopenTests(); std::cout << "\n" << passes << BAL_TR (" réussis, ") << failures << BAL_TR (" échoués\n"); return failures == 0 ? 0 : 1; }
    bridgeTests();
    updaterTests();
    editorReopenTests();
    runDspTests();
    timecodeTests();
    {
        bal::PluginManager pm;
        sessionTests (pm);
        playerTests (pm);
        playerPauseTests (pm);
        playlistTests (pm);
        multicoreTests (pm);
        cueFxTests();
        multitrackTests (pm);
        multitrackHardeningTests (pm);
        autosaveTests (pm);
        v17Tests (pm);
        undoTests (pm);
        regressionTests (pm);
        torture::run (pm, 800, 42u);
        sandboxTests (pm);
    }
    std::cout << "\n" << passes << BAL_TR (" réussis, ") << failures << BAL_TR (" échoués\n");
    return failures == 0 ? 0 : 1;
}
