#pragma once
// Tests de non-régression de la revue complète 1.10.5 : chaque contrôle reproduit un défaut trouvé
// à la relecture (il échouait en 1.10.4) et vérifie que la correction tient.

#include "TortureTests.h"

static void regressionTests (bal::PluginManager& pm)
{
    std::cout << juce::String (juce::CharPointer_UTF8 ("\n== Revue 1.10.5 : non-régression ==\n"));
    auto U8 = [] (const char* s) { return juce::String (juce::CharPointer_UTF8 (s)); };
    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("bal-revue");
    dir.deleteRecursively(); dir.createDirectory();
    using T = bal::ControlTarget::Type;
    constexpr int N = 512;

    // fichier de niveau constant (mono)
    auto writeConst = [&] (const juce::String& name, double sr, double seconds, float level)
    {
        const auto f = dir.getChildFile (name);
        f.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> os (f.createOutputStream());
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (os.get(), sr, 1, 32, {}, 0));
        os.release();
        juce::AudioBuffer<float> b (1, (int) (sr * seconds));
        for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, level);
        w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        return f;
    };
    const auto shortWav = writeConst ("court.wav", 48000.0, 1.0, 0.5f);
    const auto longWav  = writeConst ("long.wav", 48000.0, 20.0, 0.5f);
    const auto hiRate   = writeConst ("haute-frequence.wav", 384000.0, 0.5, 0.5f);

    auto newS = [&] { auto s = std::make_unique<bal::Session> (pm); s->newSession(); return s; };
    auto renderTo = [&] (bal::Session& s, juce::AudioBuffer<float>& out, double sr = 48000.0)
    {
        out.clear();
        s.player->renderOutput (s.getEngines().front()->getId(), out.getArrayOfWritePointers(), out.getNumChannels(), out.getNumSamples(), sr);
    };

    // ---------------------------------------------------------------- lecteur
    {
        auto s = newS();
        auto& pl = *s->player;
        auto a = pl.addCue (shortWav), b = pl.addCue (shortWav);
        a->follow = bal::AudioCue::Follow::autoFollow;
        waitFor ([&] { return a->media && b->media; }, 5000);
        juce::AudioBuffer<float> out (2, N);
        pl.go();
        for (int k = 0; k < 10; ++k) renderTo (*s, out);
        pl.pauseAll();
        for (int k = 0; k < 6; ++k) renderTo (*s, out);
        pl.stopAll (0.1);
        for (int k = 0; k < 6; ++k) renderTo (*s, out);
        pump (150);
        check (! pl.isPlaying (a->id) && ! pl.isPlaying (b->id), U8 ("STOP pendant une pause : le cue suivant (enchaînement auto) ne part pas"));
    }
    {
        auto s = newS();
        auto& pl = *s->player;
        for (int k = 0; k < 4; ++k) pl.addCue (shortWav)->name = "C" + juce::String (k);
        pl.setStandby (2);
        const int id = pl.cues[2]->id;
        pl.addCue (shortWav, 1);
        const bool ok1 = pl.cues[(size_t) pl.standby]->id == id;
        pl.moveCue (0, 4);
        const bool ok2 = pl.cues[(size_t) pl.standby]->id == id;
        pl.addPlaylistCue ({}, 0);
        const bool ok3 = pl.cues[(size_t) pl.standby]->id == id;
        check (ok1 && ok2 && ok3, U8 ("Cue en standby : reste le même quand on insère ou déplace un cue avant lui"));
    }
    {
        // le même fichier joué deux fois en même temps (cue + pad), loin l'un de l'autre, au-delà des 3 s gardées en mémoire
        auto s = newS();
        auto& pl = *s->player;
        auto a = pl.addCue (longWav);
        a->outputs = { 0 };
        waitFor ([&] { return a->media != nullptr; }, 5000);
        auto p = pl.copyCueToPad (a->id, 0);
        p->outputs = { 1 };
        juce::AudioBuffer<float> out (2, N);
        pl.playCue (a->id);
        int holesA = 0, holesB = 0;
        double sec = 0.0;
        for (int k = 0; k < (int) (16.0 * 48000 / N); ++k, sec += N / 48000.0)
        {
            if (k == (int) (6.0 * 48000 / N)) pl.playCue (p->id);
            renderTo (*s, out);
            if (sec > 0.5 && out.getMagnitude (0, 0, N) < 0.4f) ++holesA;
            if (sec > 6.5 && out.getMagnitude (1, 0, N) < 0.4f) ++holesB;
            juce::Thread::sleep (2);
        }
        check (holesA == 0 && holesB == 0, U8 ("Même fichier joué en même temps par un cue et un pad : aucun trou (") + juce::String (holesA) + " / " + juce::String (holesB) + " blocs muets)");
    }
    {
        auto s = newS();
        auto a = s->player->addCue (hiRate);
        a->outputs = { 0 };
        waitFor ([&] { return a->media != nullptr; }, 5000);
        juce::AudioBuffer<float> out (2, N);
        s->player->playCue (a->id);
        float pk = 0.0f;
        for (int k = 0; k < 20; ++k) { renderTo (*s, out, 44100.0); pk = juce::jmax (pk, out.getMagnitude (0, 0, N)); }
        check (pk > 0.4f, U8 ("Fichier 384 kHz sur une carte à 44,1 kHz : lu (crête ") + juce::String (pk, 2) + ")");
    }
    {
        // annuler : le cue reste le même objet (l'inspecteur et la voix en cours continuent de le piloter)
        auto s = newS();
        auto& pl = *s->player;
        auto a = pl.addCue (longWav);
        a->outputs = { 0 };
        waitFor ([&] { return a->media != nullptr; }, 5000);
        s->flushUndoCheckpoint();
        a->gainDb.store (-20.0f); s->markDirty(); s->flushUndoCheckpoint();
        juce::AudioBuffer<float> out (2, N);
        pl.playCue (a->id);
        for (int k = 0; k < 10; ++k) renderTo (*s, out);
        s->undo();
        for (int k = 0; k < 3; ++k) renderTo (*s, out);
        check (pl.cues.size() == 1 && pl.cues[0] == a && out.getMagnitude (0, 0, N) > 0.45f,
               U8 ("Ctrl+Z sur un cue en lecture : le volume rétabli s'entend tout de suite"));
    }
    {
        // playlist modifiée pendant la lecture : le titre retiré n'arrête pas la playlist
        auto s = newS();
        auto& pl = *s->player;
        auto c = pl.addPlaylistCue ({ shortWav, longWav, shortWav });
        waitFor ([&] { return c->nextMedia != nullptr; }, 5000);
        juce::AudioBuffer<float> out (2, N);
        pl.playCue (c->id);
        waitFor ([&] { return c->nextMediaTrack == 1; }, 5000);
        c->playlist.remove (1); c->playlist.remove (1);        // il ne reste que le titre en cours
        pl.playlistChanged (*c);
        pump (100);
        for (int k = 0; k < 110; ++k) renderTo (*s, out);
        waitFor ([&] { return ! c->playlistRunning; }, 1500);
        check (! pl.isPlaying (c->id), U8 ("Playlist raccourcie pendant la lecture : elle se termine normalement"));
    }
    {
        // session et sons déplacés ensemble : la playlist retrouve ses fichiers
        const auto d1 = dir.getChildFile ("ici"), d2 = dir.getChildFile (juce::String (juce::CharPointer_UTF8 ("ailleurs")));
        d1.createDirectory();
        shortWav.copyFileTo (d1.getChildFile ("titre.wav"));
        {
            auto s = newS();
            s->player->addPlaylistCue ({ d1.getChildFile ("titre.wav") });
            s->multitrack->assigned[0] = { d1.getChildFile ("titre.wav"), 0 };
            s->multitrack->tracks[1].mute = true;
            s->saveToFile (d1.getChildFile ("spectacle.bal"));
        }
        d1.moveFileTo (d2);
        auto s = newS();
        juce::StringArray errs;
        s->loadFromFile (d2.getChildFile ("spectacle.bal"), errs);
        check (s->player->cues.size() == 1 && s->player->cues[0]->playlist.size() == 1 && s->player->cues[0]->playlist[0].existsAsFile(),
               U8 ("Session déplacée avec ses sons : les playlists retrouvent leurs fichiers"));
        check (s->multitrack->assigned[0].file.existsAsFile(), U8 ("Session déplacée avec ses sons : les pistes du multipiste retrouvent leurs fichiers"));
        check (s->multitrack->tracks[1].mute, U8 ("Multipiste : MUTE / SOLO des pistes gardés avec la session"));
        s->newSession();
        check (! s->multitrack->hasAssignedFiles(), U8 ("Nouvelle session : le multipiste ne garde pas les fichiers de la session précédente"));
    }

    // ---------------------------------------------------------------- MIDI / touches
    {
        auto s = newS();
        for (int k = 0; k < 3; ++k) s->player->addCue (shortWav)->name = "C" + juce::String (k);
        waitFor ([&] { for (auto& c : s->player->cues) if (! c->media) return false; return true; }, 5000);
        const int id = s->player->cues[1]->id;
        bal::MidiMapping m; m.kind = bal::MidiMapping::Kind::note; m.number = 60; m.target.type = T::cuePlay; m.target.index = 1;
        s->control->midiMappings.push_back (m);
        s->player->addCue (shortWav, 0);
        s->control->handleMidi (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100));
        check (s->player->isPlaying (id), U8 ("Note MIDI liée à un cue : suit ce cue quand on en insère un avant"));
        s->player->stopAll (0.01);

        for (int k = 0; k < 3; ++k) s->storeSnapshot ("S" + juce::String (k));
        const int sid = s->snapshots[2].id;
        bal::MidiMapping q; q.kind = bal::MidiMapping::Kind::note; q.number = 61; q.target.type = T::snapshotRecall; q.target.index = 2;
        s->control->midiMappings.push_back (q);
        s->recallSnapshot (2);
        s->deleteSnapshot (0);
        const bool curOk = juce::isPositiveAndBelow (s->currentSnapshot, 2) && s->snapshots[(size_t) s->currentSnapshot].id == sid;
        s->recallSnapshot (0);
        s->control->handleMidi (juce::MidiMessage::noteOn (1, 61, (juce::uint8) 100));
        check (curOk && s->currentSnapshot >= 0 && s->snapshots[(size_t) s->currentSnapshot].id == sid,
               U8 ("Snapshot supprimé : le snapshot courant et la note MIDI restent sur le bon snapshot"));
    }
    {
        auto s = newS();
        for (int k = 0; k < 6; ++k) s->storeSnapshot ("S" + juce::String (k));
        s->recallSnapshot (0);
        bal::MidiMapping m; m.kind = bal::MidiMapping::Kind::cc; m.number = 20; m.target.type = T::snapshotNext;
        s->control->midiMappings.push_back (m);
        for (int v = 60; v <= 127; v += 5) s->control->handleMidi (juce::MidiMessage::controllerEvent (1, 20, v));   // un seul geste
        const int after1 = s->currentSnapshot;
        s->control->handleMidi (juce::MidiMessage::controllerEvent (1, 20, 0));
        s->control->handleMidi (juce::MidiMessage::controllerEvent (1, 20, 127));
        check (after1 == 1 && s->currentSnapshot == 2, U8 ("Potard / fader MIDI sur une commande : un geste = un seul déclenchement (") + juce::String (after1) + ")");
    }
    {
        auto s = newS();
        auto r = s->addRack (s->getEngines().front()->getId(), "R", 2);
        juce::String err;
        auto sl = s->insertPlugin (r->getId(), -1, bal::InternalPlugins::makeDescription ("BAL EQ8"), false, err);
        s->flushUndoCheckpoint();
        bal::KeyMapping k; k.key = "F5"; k.target.type = T::slotBypass; k.target.slotId = sl->getId();
        s->control->keyMappings.push_back (k);
        bal::MidiMapping m; m.number = 7; m.target.type = T::rackOutGain; m.target.rackId = r->getId();
        s->control->midiMappings.push_back (m);
        const int slotId = sl->getId();
        sl.reset();
        s->removePlugin (r->getId(), slotId);
        const bool keyGone = s->control->keyMappings.empty();
        s->flushUndoCheckpoint();
        s->undo();
        const bool keyBack = s->control->keyMappings.size() == 1 && s->findSlot (slotId) != nullptr;
        const int rackId = r->getId();
        s->removeRack (rackId);
        const bool rackGone = s->control->midiMappings.empty();
        s->flushUndoCheckpoint();
        s->undo();
        check (keyGone && rackGone, U8 ("Plugin ou rack supprimé : ses touches et commandes MIDI sont retirées aussi"));
        check (keyBack && s->control->midiMappings.size() == 1, U8 ("Ctrl+Z après suppression : les touches et commandes MIDI reviennent avec le plugin / le rack"));
        s->newSession();
        check (s->control->midiMappings.empty() && s->control->keyMappings.empty(), U8 ("Nouvelle session : pas de commande MIDI / clavier héritée de l'ancienne"));
    }
    {
        auto s = newS();
        auto r = s->addRack (s->getEngines().front()->getId(), "R", 2);
        bal::ControlTarget t; t.type = T::rackOutGain; t.rackId = r->getId();
        s->setTargetValue (t, std::numeric_limits<float>::quiet_NaN(), bal::Session::ChangeSource::controller);
        s->timecode.locate (std::numeric_limits<double>::quiet_NaN());
        check (std::isfinite (r->outGainDb.load()) && std::isfinite (s->timecode.getPositionSeconds()), U8 ("Valeur OSC invalide (NaN) : ignorée"));
    }

    // ---------------------------------------------------------------- racks et sessions
    {
        // plugin absent de cette machine : ses réglages ne sont pas perdus à l'enregistrement
        auto s = newS();
        auto r = s->addRack (s->getEngines().front()->getId(), "R", 2);
        juce::String err;
        auto sl = s->insertPlugin (r->getId(), -1, bal::InternalPlugins::makeDescription ("BAL EQ8"), false, err);
        sl->setParameterValue (2, 0.8123f);
        const auto f = dir.getChildFile ("manquant.bal"), f2 = dir.getChildFile ("manquant2.bal"), f3 = dir.getChildFile ("retour.bal");
        s->saveToFile (f);
        f.replaceWithText (f.loadFileAsString().replace ("BAL EQ8", "BAL ABSENT"));
        juce::StringArray errs;
        s->loadFromFile (f, errs);
        s->saveToFile (f2);
        f3.replaceWithText (f2.loadFileAsString().replace ("BAL ABSENT", "BAL EQ8"));
        s->loadFromFile (f3, errs);
        auto racks = s->getAllRacksOrdered();
        auto back = racks.empty() ? nullptr : racks[0]->getSlot (0);
        check (back != nullptr && back->isLoaded() && std::abs (back->getParameterValue (2) - 0.8123f) < 0.001f,
               U8 ("Plugin manquant : session ouverte puis enregistrée sans perdre ses réglages"));
    }
    {
        auto s = newS();
        auto r = s->addRack (s->getEngines().front()->getId(), "R", 2);
        juce::String err;
        auto a = s->insertPlugin (r->getId(), -1, bal::InternalPlugins::makeDescription ("BAL EQ8"), false, err);
        auto b = s->insertPlugin (r->getId(), -1, bal::InternalPlugins::makeDescription ("BAL EQ8"), false, err);
        a->getRunner (0)->setWindowPlacement ("1,120,130");
        b->sources[0].store (-1);                              // patch libre : b lit l'entrée du rack
        r->outSources[0].store (a->getId()); r->outSources[1].store (b->getId());
        r->ensureRoutingBuffers();
        r->outGainDb.store (0.0f); r->mute.store (false);
        const float before = rackToneGainDb (*r, 1000.0);      // deux branches sommées : +6 dB
        const auto f = dir.getChildFile ("patch.bal"), pf = dir.getChildFile ("patch.balrack");
        s->saveRackPreset (*r, pf);
        s->saveToFile (f);
        juce::StringArray errs;
        s->loadFromFile (f, errs);
        auto r2 = s->getAllRacksOrdered().front();
        r2->mute.store (false);
        const float after = rackToneGainDb (*r2, 1000.0);
        check (before > 5.5f && std::abs (after - before) < 0.2f, U8 ("Patch libre : actif dès l'ouverture de la session (") + juce::String (before, 1) + " dB / " + juce::String (after, 1) + " dB)");
        check (r2->getSlot (0)->getRunner (0)->getWindowPlacement() == "1,120,130", U8 ("Fenêtre de plugin épinglée : place retrouvée à l'ouverture de la session"));
        auto r3 = s->addRackFromPreset (pf, s->getEngines().front()->getId(), errs);
        r3->mute.store (false);
        const float preset = rackToneGainDb (*r3, 1000.0);
        check (std::abs (preset - before) < 0.2f, U8 ("Preset de rack : le patch libre est rétabli (") + juce::String (preset, 1) + " dB)");

        // annuler un changement de patch de sortie
        s->flushUndoCheckpoint();
        for (auto& o : r2->outSources) o.store (0);
        s->markDirty(); s->flushUndoCheckpoint();
        s->undo();
        check (r2->outSources[0].load() != 0 && r2->outSources[1].load() != 0, U8 ("Ctrl+Z : le patch de sortie du rack revient aussi"));
        r3->setNumChannels (4, pm);
        check (r3->getSlot (0)->isLoaded(), U8 ("Changement de largeur du rack : plugins toujours chargés"));

        s->storeSnapshot ("A");
        r2->getSlot (0)->userLabel = "Voix lead";
        s->recallSnapshot (0);
        check (r2->getSlot (0)->userLabel == "Voix lead", U8 ("Rappel de snapshot : le nom donné au plugin n'est pas remplacé"));

        // un réglage après un rappel de snapshot : Ctrl+Z n'annule que le réglage
        r2->outGainDb.store (-3.0f); s->markDirty(); s->flushUndoCheckpoint();
        s->recallSnapshot (0);                                 // outGain revient à 0
        pump (800);
        r2->inGainDb.store (-5.0f); s->markDirty(); s->flushUndoCheckpoint();
        s->undo();
        check (std::abs (r2->outGainDb.load()) < 0.01f && std::abs (r2->inGainDb.load()) < 0.01f,
               U8 ("Ctrl+Z après un rappel de snapshot : seul le dernier réglage est annulé"));
    }
    {
        // NaN en entrée : la sortie reste propre et le son revient dès que l'entrée est saine
        auto s = newS();
        auto r = s->addRack (s->getEngines().front()->getId(), "R", 2);
        juce::String err;
        s->insertPlugin (r->getId(), -1, bal::InternalPlugins::makeDescription ("BAL EQ8"), false, err);
        r->mute.store (false);
        for (int c = 0; c < 2; ++c) { r->inputMap[(size_t) c].store (c); r->outputMap[(size_t) c].store (c); }
        const int bs = r->getBlockSize();
        juce::AudioBuffer<float> in (2, bs), out (2, bs);
        for (int c = 0; c < 2; ++c) for (int i = 0; i < bs; ++i) in.setSample (c, i, std::numeric_limits<float>::quiet_NaN());
        out.clear();
        r->process (in.getArrayOfReadPointers(), 2, out.getArrayOfWritePointers(), 2, bs);
        bool finite = true;
        for (int i = 0; i < bs; ++i) finite &= std::isfinite (out.getSample (0, i));
        const float g = rackToneGainDb (*r, 1000.0);
        check (finite && std::isfinite (g) && std::abs (g) < 1.0f, U8 ("Signal invalide (NaN) en entrée d'un rack : ni bruit ni plugin bloqué"));
    }

   #if BAL_TESTS
    {
        // plugin qui part en NaN : court-circuité tout de suite, remis à zéro tout seul
        auto s = newS();
        auto r = s->addRack (s->getEngines().front()->getId(), "R", 2);
        juce::String err;
        auto sl = s->insertPlugin (r->getId(), -1, bal::InternalPlugins::makeDescription ("BAL CrashTest"), false, err);
        r->mute.store (false);
        if (sl != nullptr)
        {
            for (int c = 0; c < 2; ++c) { r->inputMap[(size_t) c].store (c); r->outputMap[(size_t) c].store (c); }
            sl->setParameterValue (4, 1.0f);
            const int bs = r->getBlockSize();
            juce::AudioBuffer<float> in (2, bs), out (2, bs);
            for (int c = 0; c < 2; ++c) juce::FloatVectorOperations::fill (in.getWritePointer (c), 0.1f, bs);
            bool finite = true;
            for (int k = 0; k < 5; ++k)
            {
                out.clear();
                r->process (in.getArrayOfReadPointers(), 2, out.getArrayOfWritePointers(), 2, bs);
                for (int i = 0; i < bs; ++i) finite &= std::isfinite (out.getSample (0, i));
            }
            sl->setParameterValue (4, 0.0f);
            pump (300);
            const float g = rackToneGainDb (*r, 1000.0);
            check (finite && std::abs (g - 6.0f) < 0.3f, U8 ("Plugin qui sort un signal invalide : court-circuité, puis relancé seul (gain ") + juce::String (g, 1) + " dB)");
        }
    }
    for (auto* name : { "BAL Reverb", "BAL Delay", "BAL Convolution" })
    {
        auto s = newS();
        auto r = s->addRack (s->getEngines().front()->getId(), "R", 2);
        juce::String err;
        auto sl = s->insertPlugin (r->getId(), -1, bal::InternalPlugins::makeDescription (name), false, err);
        if (sl == nullptr) { check (false, juce::String (name) + " : introuvable"); continue; }
        r->mute.store (false);
        for (int c = 0; c < 2; ++c) { r->inputMap[(size_t) c].store (c); r->outputMap[(size_t) c].store (c); }
        const int bs = r->getBlockSize();
        juce::AudioBuffer<float> in (2, bs), out (2, bs);
        auto run = [&] (int blocks)
        {
            float pk = 0.0f;
            for (int k = 0; k < blocks; ++k)
            {
                out.clear();
                r->process (in.getArrayOfReadPointers(), 2, out.getArrayOfWritePointers(), 2, bs);
                pk = juce::jmax (pk, out.getMagnitude (0, bs));
            }
            return pk;
        };
        juce::Random rnd (1);
        for (int c = 0; c < 2; ++c) for (int i = 0; i < bs; ++i) in.setSample (c, i, rnd.nextFloat() - 0.5f);
        pump (400);
        run ((int) (r->getSampleRate() / bs));
        in.clear();
        run (2);
        const float tail = run (4);
        r->panic();
        const float after = run ((int) (r->getSampleRate() / bs));
        check (tail > 1.0e-3f && after < 1.0e-4f, "PANIC : queue de " + juce::String (name) + U8 (" coupée net (") + juce::String (tail, 4) + " / " + juce::String (after, 6) + ")");
    }
   #endif

    // ---------------------------------------------------------------- automation / timecode
    {
        auto s = newS();
        auto r = s->addRack (s->getEngines().front()->getId(), "R", 2);
        bal::ControlTarget t; t.type = T::rackOutGain; t.rackId = r->getId();
        auto& au = *s->automation;
        au.playbackEnabled.store (false);
        s->timecode.play();
        au.recordArmed.store (true);
        for (double x = 0.0; x <= 10.0; x += 0.05) au.targetChangedAt (t, 0.25f, x);
        for (double x = 2.0; x <= 4.0; x += 0.05) au.targetChangedAt (t, 0.75f, x);      // 2e passe, plus tôt dans le morceau
        s->timecode.stop();
        const juce::ScopedLock sl (au.lock);
        auto* l = au.findLane (t);
        check (l != nullptr && std::abs (l->valueAt (3.03) - 0.75f) < 0.01f && std::abs (l->valueAt (6.0) - 0.25f) < 0.01f,
               U8 ("Automation : une 2e passe d'enregistrement remplace bien la première"));
    }
    {
        auto s = newS();
        s->storeSnapshot ("A"); s->storeSnapshot ("B");
        bal::Cue c; c.time = 0.0; c.snapshotId = s->snapshots[0].id;
        { const juce::ScopedLock sl (s->automation->lock); s->automation->cues.push_back (c); }
        s->timecode.stop(); s->timecode.locate (0.0);
        pump (30);
        s->timecode.play();
        waitFor ([&] { return s->currentSnapshot == 0; }, 500);
        check (s->currentSnapshot == 0, U8 ("Cue de timeline placé à 0:00 : déclenché au départ"));
        s->timecode.stop();
        juce::ValueTree bad ("TIMECODE"); bad.setProperty ("internalFps", 0.0, nullptr); bad.setProperty ("source", 9, nullptr);
        s->timecode.fromValueTree (bad);
        check (s->timecode.internalFps >= 1.0 && s->timecode.getDisplayString().isNotEmpty(), U8 ("Session abîmée : cadence de timecode invalide corrigée"));
    }

    // ---------------------------------------------------------------- multipiste
    {
        auto s = newS();
        auto& mt = *s->multitrack;
        mt.folder = dir.getChildFile ("prises");
        for (int i = 0; i < bal::MultitrackRecorder::maxTracks; ++i) mt.tracks[(size_t) i].armed = i == 0;
        juce::String err;
        const bool started = mt.startRecordingWith (48000.0, 2, err);
        juce::AudioBuffer<float> in (2, N), out (2, N);
        for (int c = 0; c < 2; ++c) juce::FloatVectorOperations::fill (in.getWritePointer (c), 0.5f, N);
        const float* ip[2] = { in.getReadPointer (0), in.getReadPointer (1) };
        for (int k = 0; k < 10 * 48000 / N; ++k)
        {
            mt.processInputs (mt.engineId.load(), ip, 2, nullptr, 0, out.getArrayOfWritePointers(), 2, N);
            juce::Thread::sleep (1);
        }
        pump (700);
        // coupure de courant simulée : on lit le fichier SANS arrêter l'enregistrement
        double seconds = 0.0;
        for (auto& f : bal::MultitrackRecorder::takeFiles (mt.getCurrentTake()))
        {
            juce::WavAudioFormat wav;
            if (std::unique_ptr<juce::AudioFormatReader> rd (wav.createReaderFor (f.createInputStream().release(), true)); rd != nullptr)
                seconds = (double) rd->lengthInSamples / rd->sampleRate;
        }
        mt.stop();
        check (started && seconds > 3.0, U8 ("Enregistrement multipiste interrompu brutalement : le fichier reste lisible (") + juce::String (seconds, 1) + " s sur 10)");
    }

    // ---------------------------------------------------------------- télécommande
    {
        auto s = newS();
        for (int k = 0; k < 3; ++k) s->storeSnapshot ("S" + juce::String (k));
        std::atomic<int> status { 0 };
        std::thread th ([&] { status.store (s->remote->handle ("GET", "/api/state", "test").status); });
        juce::Thread::sleep (2000);                              // BAL occupé (chargement d'un gros plugin)
        th.join();                                               // la requête a abandonné ; son travail est encore en attente
        pump (200);                                              // en 1.10.4 : écriture dans une mémoire libérée
        check (status.load() == 503, U8 ("Télécommande pendant que BAL est occupé : réponse « occupé », sans plantage"));
    }
    dir.deleteRecursively();
}
