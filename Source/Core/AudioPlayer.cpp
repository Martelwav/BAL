#include "AudioPlayer.h"
#include "../Plugins/DspCommon.h"
#include "Session.h"
#include "../Plugins/DynEQ4.h"

namespace bal
{
    //==========================================================================
    std::shared_ptr<CueMedia> CueMedia::load (juce::AudioFormatManager& fm, std::shared_ptr<juce::TimeSliceThread> thread,
                                              const juce::File& f, double headStartSeconds, juce::String& error)
    {
        std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (f));
        if (reader == nullptr) { error = BAL_TR ("Format non reconnu ou fichier introuvable : ") + f.getFileName(); return {}; }
        if (reader->lengthInSamples <= 0) { error = BAL_TR ("Fichier vide : ") + f.getFileName(); return {}; }

        auto m = std::make_shared<CueMedia>();
        m->file = f;
        m->sampleRate = reader->sampleRate > 0 ? reader->sampleRate : 48000.0;
        m->numChannels = juce::jlimit (1, maxRackChannels, (int) reader->numChannels);
        m->length = reader->lengthInSamples;
        m->headStart = juce::jlimit ((juce::int64) 0, juce::jmax ((juce::int64) 0, m->length - 1), (juce::int64) (headStartSeconds * m->sampleRate));
        m->headLength = juce::jmin (m->length - m->headStart, (juce::int64) (m->sampleRate * 3.0));
        m->head = std::make_shared<juce::AudioBuffer<float>> (m->numChannels, (int) m->headLength);
        reader->read (m->head.get(), 0, (int) m->headLength, m->headStart, true, true);
        if (m->length > m->headLength)
        {
            m->threadRef = thread;
            m->stream = std::make_unique<juce::BufferingAudioReader> (reader.release(), *thread, (int) (m->sampleRate * 10.0));
            m->stream->setReadTimeout (0); // jamais bloquant dans le thread audio
            m->prime();
        }
        return m;
    }

    std::shared_ptr<CueMedia> CueMedia::openSecondReader (juce::AudioFormatManager& fm, std::shared_ptr<juce::TimeSliceThread> thread) const
    {
        auto m = std::make_shared<CueMedia>();
        m->file = file; m->sampleRate = sampleRate; m->numChannels = numChannels; m->length = length;
        m->headStart = headStart; m->headLength = headLength; m->head = head;
        if (stream != nullptr)
        {
            std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (file));
            if (reader == nullptr) return {};
            m->threadRef = thread;
            m->stream = std::make_unique<juce::BufferingAudioReader> (reader.release(), *thread, (int) (sampleRate * 10.0));
            m->stream->setReadTimeout (0);
            m->prime();
        }
        return m;
    }

    void CueMedia::prime()
    {
        if (stream == nullptr) return;
        float dummy[1] = { 0 };
        float* p[1] = { dummy };
        stream->read (p, 1, headStart + headLength, 1);
    }

    void CueMedia::read (float* const* dest, int nch, juce::int64 start, int num)
    {
        int offset = 0;
        if (start >= headStart && start < headStart + headLength && num > 0)
        {
            const int k = (int) juce::jmin ((juce::int64) num, headStart + headLength - start);
            for (int c = 0; c < nch; ++c)
                juce::FloatVectorOperations::copy (dest[c], head->getReadPointer (juce::jmin (c, numChannels - 1), (int) (start - headStart)), k);
            offset += k; start += k; num -= k;
        }
        if (num <= 0) return;
        if (stream == nullptr || start >= length)
        {
            for (int c = 0; c < nch; ++c) juce::FloatVectorOperations::clear (dest[c] + offset, num);
            return;
        }
        float* p[maxRackChannels];
        for (int c = 0; c < nch; ++c) p[c] = dest[c] + offset;
        stream->read (p, juce::jmin (nch, numChannels), start, num);
        for (int c = numChannels; c < nch; ++c) juce::FloatVectorOperations::copy (p[c], p[numChannels - 1], num);
    }

    //==========================================================================
    juce::String AudioCue::outputsToString() const
    {
        juce::StringArray s;
        for (auto o : outputs) s.add (juce::String (o));
        return s.joinIntoString (",");
    }

    void AudioCue::outputsFromString (const juce::String& s)
    {
        outputs.clear();
        for (auto& t : juce::StringArray::fromTokens (s, ",", "")) if (t.trim().isNotEmpty()) outputs.add (t.getIntValue());
        if (outputs.isEmpty()) outputs = { 0, 1 };
    }

    void AudioCue::setVolumePoints (std::vector<VolPoint> pts)
    {
        std::sort (pts.begin(), pts.end(), [] (const VolPoint& a, const VolPoint& b) { return a.t < b.t; });
        if ((int) pts.size() > maxVolPoints) pts.resize ((size_t) maxVolPoints);
        for (auto& p : pts) { p.t = juce::jmax (0.0f, p.t); p.db = juce::jlimit (volFloorDb, 12.0f, p.db); }
        volPoints = pts;
        const int next = 1 - volActive.load();
        auto& b = volBuf[(size_t) next];
        b.n = (int) pts.size();
        for (int i = 0; i < b.n; ++i) b.p[(size_t) i] = pts[(size_t) i];
        volActive.store (next, std::memory_order_release);
    }

    float AudioCue::volumeDbAt (const std::vector<VolPoint>& pts, double t)
    {
        if (pts.empty()) return 0.0f;
        if (t <= pts.front().t) return pts.front().db;
        if (t >= pts.back().t) return pts.back().db;
        for (size_t i = 1; i < pts.size(); ++i)
            if (t < pts[i].t)
            {
                const auto& a = pts[i - 1]; const auto& b = pts[i];
                const double k = (t - a.t) / juce::jmax (1.0e-6, (double) (b.t - a.t));
                return (float) (a.db + (b.db - a.db) * k);
            }
        return pts.back().db;
    }

    float AudioCue::volumeGainAt (double t) const
    {
        const auto& b = volBuf[(size_t) volActive.load (std::memory_order_acquire)];
        if (b.n <= 0) return 1.0f;
        float db = b.p[0].db;
        if (t >= b.p[(size_t) b.n - 1].t) db = b.p[(size_t) b.n - 1].db;
        else if (t > b.p[0].t)
            for (int i = 1; i < b.n; ++i)
                if (t < b.p[(size_t) i].t)
                {
                    const auto& x = b.p[(size_t) i - 1]; const auto& y = b.p[(size_t) i];
                    db = (float) (x.db + (y.db - x.db) * (t - x.t) / juce::jmax (1.0e-6, (double) (y.t - x.t)));
                    break;
                }
        return db <= volFloorDb + 0.01f ? 0.0f : juce::Decibels::decibelsToGain (db);
    }

    juce::AudioProcessor* AudioCue::ensureDynEq (double sr)
    {
        sr = juce::jmax (8000.0, sr);
        if (dynEq == nullptr)
        {
            auto p = std::make_shared<DynEQ4>();
            p->setPlayConfigDetails (2, 2, sr, 512);
            p->prepareToPlay (sr, 512);
            if (dynEqState.getSize() > 0) p->setStateInformation (dynEqState.getData(), (int) dynEqState.getSize());
            dynEq = p;
            dynEqRate = sr;
            dynEqPtr.store (p.get(), std::memory_order_release);
        }
        else if (std::abs (dynEqRate - sr) > 0.5)
        {
            dynEqPtr.store (nullptr, std::memory_order_release);
            const juce::ScopedLock sl (dynEq->getCallbackLock());   // une voix qui finit peut encore être dedans
            dynEq->prepareToPlay (sr, 512);
            dynEqRate = sr;
            dynEqPtr.store (dynEq.get(), std::memory_order_release);
        }
        return dynEq.get();
    }

    juce::ValueTree AudioCue::toValueTree() const
    {
        juce::ValueTree v ("AUDIOCUE");
        v.setProperty ("id", id, nullptr);
        v.setProperty ("name", name, nullptr);
        v.setProperty ("file", file.getFullPathName(), nullptr);
        v.setProperty ("engine", engineId, nullptr);
        v.setProperty ("outputs", outputsToString(), nullptr);
        v.setProperty ("gain", gainDb.load(), nullptr);
        v.setProperty ("fadeIn", fadeIn, nullptr);
        v.setProperty ("fadeOut", fadeOut, nullptr);
        v.setProperty ("in", inPoint, nullptr);
        v.setProperty ("out", outPoint, nullptr);
        v.setProperty ("loop", loop, nullptr);
        v.setProperty ("follow", (int) follow, nullptr);
        v.setProperty ("padMode", (int) padMode, nullptr);
        v.setProperty ("pad", padIndex, nullptr);
        v.setProperty ("snapshot", snapshotId, nullptr);
        v.setProperty ("colour", colour.toString(), nullptr);
        v.setProperty ("notes", notes, nullptr);
        v.setProperty ("key", hotkey, nullptr);
        if (kind != Kind::file)
        {
            v.setProperty ("kind", (int) kind, nullptr);
            v.setProperty ("plMode", (int) playlistMode, nullptr);
            juce::StringArray files;
            for (auto& f : playlist) files.add (f.getFullPathName());
            v.setProperty ("playlist", files.joinIntoString ("\n"), nullptr);
        }
        {
            juce::StringArray f;
            for (auto x : { (float) fx.eqOn, fx.hpfHz })
                f.add (juce::String (x, 3));
            for (auto& b : fx.bands)
                for (auto x : { (float) b.on, (float) b.type, b.freq, b.gainDb, b.q })
                    f.add (juce::String (x, 3));
            for (auto x : { (float) fx.compOn, fx.threshDb, fx.ratio, fx.attackMs, fx.releaseMs, fx.makeupDb, fx.kneeDb })
                f.add (juce::String (x, 3));
            v.setProperty ("fx2", f.joinIntoString (","), nullptr);
        }
        if (! volPoints.empty())
        {
            juce::StringArray a;
            for (auto& pt : volPoints) a.add (juce::String (pt.t, 4) + ":" + juce::String (pt.db, 2));
            v.setProperty ("vol", a.joinIntoString (","), nullptr);
        }
        v.setProperty ("dynEqOn", dynEqOn.load(), nullptr);
        {
            juce::MemoryBlock mb;
            if (dynEq != nullptr) dynEq->getStateInformation (mb);
            else mb = dynEqState;
            if (mb.getSize() > 0) v.setProperty ("dynEq", mb.toBase64Encoding(), nullptr);
        }
        return v;
    }

    std::shared_ptr<AudioCue> AudioCue::fromValueTree (const juce::ValueTree& v)
    {
        auto c = std::make_shared<AudioCue>();
        c->id = v.getProperty ("id", c->id);
        bumpObjectIdAbove (c->id);
        c->readFrom (v);
        return c;
    }

    void AudioCue::readFrom (const juce::ValueTree& v)
    {
        auto* c = this;
        ++revision;
        c->name = v["name"].toString();
        c->file = juce::File (v["file"].toString());
        c->engineId = v.getProperty ("engine", 0);
        c->outputsFromString (v.getProperty ("outputs", "0,1").toString());
        c->gainDb.store ((float) v.getProperty ("gain", 0.0f));
        c->fadeIn = v.getProperty ("fadeIn", 0.0);
        c->fadeOut = v.getProperty ("fadeOut", 0.0);
        c->inPoint = v.getProperty ("in", 0.0);
        c->outPoint = v.getProperty ("out", 0.0);
        c->loop = v.getProperty ("loop", false);
        c->follow = (Follow) (int) v.getProperty ("follow", 0);
        c->padMode = (PadMode) (int) v.getProperty ("padMode", 0);
        c->padIndex = v.getProperty ("pad", -1);
        c->snapshotId = v.getProperty ("snapshot", 0);
        c->colour = juce::Colour::fromString (v.getProperty ("colour", "ff4fc3f7").toString());
        c->notes = v["notes"].toString();
        c->hotkey = v["key"].toString();
        c->kind = (Kind) juce::jlimit (0, 1, (int) v.getProperty ("kind", 0));
        c->playlistMode = (PlaylistMode) juce::jlimit (0, 2, (int) v.getProperty ("plMode", 0));
        c->playlist.clear();
        for (auto& path : juce::StringArray::fromLines (v["playlist"].toString()))
            if (path.isNotEmpty()) c->playlist.add (juce::File (path));
        {
            std::vector<VolPoint> pts;
            for (auto& tok : juce::StringArray::fromTokens (v["vol"].toString(), ",", ""))
                if (tok.containsChar (':'))
                    pts.push_back ({ juce::jmax (0.0f, tok.upToFirstOccurrenceOf (":", false, false).getFloatValue()),
                                     juce::jlimit (volFloorDb, 12.0f, tok.fromFirstOccurrenceOf (":", false, false).getFloatValue()) });
            c->setVolumePoints (std::move (pts));
            c->dynEqOn.store ((bool) v.getProperty ("dynEqOn", false));
            if (v.hasProperty ("dynEq"))
            {
                c->dynEqState.fromBase64Encoding (v["dynEq"].toString());
                if (c->dynEq != nullptr && c->dynEqState.getSize() > 0)
                    c->dynEq->setStateInformation (c->dynEqState.getData(), (int) c->dynEqState.getSize());
            }
        }
        {
            auto& fx = c->fx;
            const auto f2 = juce::StringArray::fromTokens (v["fx2"].toString(), ",", "");
            const auto f = juce::StringArray::fromTokens (v["fx"].toString(), ",", "");
            auto num = [] (const juce::StringArray& a, int i, float lo, float hi) { return juce::jlimit (lo, hi, a[i].getFloatValue()); };
            if (f2.size() >= 2 + 5 * AudioCue::Processing::numBands + 7)
            {
                int i = 0;
                fx.eqOn = f2[i++].getFloatValue() > 0.5f; fx.hpfHz = num (f2, i++, 20.0f, 1000.0f);
                for (auto& b : fx.bands)
                {
                    b.on = f2[i++].getFloatValue() > 0.5f; b.type = (int) num (f2, i++, 0.0f, 4.0f);
                    b.freq = num (f2, i++, 20.0f, 20000.0f); b.gainDb = num (f2, i++, -24.0f, 24.0f); b.q = num (f2, i++, 0.1f, 18.0f);
                }
                fx.compOn = f2[i++].getFloatValue() > 0.5f; fx.threshDb = num (f2, i++, -60.0f, 0.0f); fx.ratio = num (f2, i++, 1.0f, 30.0f);
                fx.attackMs = num (f2, i++, 0.1f, 500.0f); fx.releaseMs = num (f2, i++, 1.0f, 5000.0f); fx.makeupDb = num (f2, i++, -12.0f, 30.0f);
                fx.kneeDb = num (f2, i++, 0.0f, 24.0f);
            }
            else if (f.size() >= 12)   // sessions 1.8.5 et avant : graves / médium / aigus
            {
                fx.eqOn = f[0].getFloatValue() > 0.5f; fx.hpfHz = num (f, 1, 20.0f, 1000.0f);
                fx.bands[0] = { true, AudioCue::Processing::lowShelf, 150.0f, num (f, 2, -24.0f, 24.0f), 0.707f };
                fx.bands[2] = { true, AudioCue::Processing::bell, num (f, 5, 20.0f, 20000.0f), num (f, 3, -24.0f, 24.0f), 0.9f };
                fx.bands[4] = { true, AudioCue::Processing::highShelf, 6000.0f, num (f, 4, -24.0f, 24.0f), 0.707f };
                fx.compOn = f[6].getFloatValue() > 0.5f; fx.threshDb = num (f, 7, -60.0f, 0.0f); fx.ratio = num (f, 8, 1.0f, 30.0f);
                fx.attackMs = num (f, 9, 0.1f, 500.0f); fx.releaseMs = num (f, 10, 1.0f, 5000.0f); fx.makeupDb = num (f, 11, -12.0f, 30.0f);
            }
        }
    }

    //==========================================================================
    AudioPlayer::AudioPlayer (Session& s) : session (s)
    {
        formats.registerBasicFormats();
        // thread partagé : il s'arrête quand plus aucun média ne l'utilise (même un chargement encore en vol)
        readThread = std::shared_ptr<juce::TimeSliceThread> (new juce::TimeSliceThread ("BAL lecture audio"),
                                                             [] (juce::TimeSliceThread* t) { t->stopThread (2000); delete t; });
        readThread->startThread (juce::Thread::Priority::high);
        startTimerHz (30);
    }

    AudioPlayer::~AudioPlayer()
    {
        stopTimer();
        loader.removeAllJobs (true, 5000);
        voices.modify ([] (auto& l) { l.clear(); });
        voices.waitForReaders (500);
        voices.collect();
        cues.clear();
        for (auto& p : pads) p.reset();
        readThread.reset();
    }

    void AudioPlayer::loadAsync (std::shared_ptr<AudioCue> cue)
    {
        if (cue->isPlaylist())
        {
            // premier titre chargé d'avance : départ instantané au GO
            if (! cue->playlist.isEmpty()) loadTrack (cue, cue->playlistMode == AudioCue::PlaylistMode::shuffleOnce ? -1 : 0, false);
            return;
        }
        const auto file = cue->file;
        const double in = cue->inPoint;
        std::weak_ptr<int> alive (aliveToken);
        loader.addJob ([this, cue, file, in, alive]
        {
            if (alive.expired()) return;
            juce::String err;
            auto media = CueMedia::load (formats, readThread, file, in, err);
            juce::MessageManager::callAsync ([this, cue, media, err, alive]
            {
                if (alive.expired()) return;
                cue->media = media;
                cue->loadError = err;
                if (err.isNotEmpty()) session.notify (BAL_TR ("Lecteur : ") + err);
                sendChangeMessage();
            });
        });
    }

    void AudioPlayer::loadTrack (std::shared_ptr<AudioCue> cue, int track, bool start)
    {
        // track = -1 : premier titre de l'ordre de lecture (tiré au sort au démarrage en mode aléatoire)
        if (track < 0) track = cue->currentTrack() >= 0 ? cue->currentTrack() : 0;
        if (! juce::isPositiveAndBelow (track, cue->playlist.size())) return;
        const auto file = cue->playlist[track];
        std::weak_ptr<int> alive (aliveToken);
        loader.addJob ([this, cue, file, track, start, alive]
        {
            if (alive.expired()) return;
            juce::String err;
            auto media = CueMedia::load (formats, readThread, file, 0.0, err);
            juce::MessageManager::callAsync ([this, cue, media, err, file, track, start, alive]
            {
                if (alive.expired()) return;
                if (cue->playlist[track] != file)           // liste modifiée pendant le chargement
                {
                    if (start && cue->playlistRunning)
                    {
                        if (const int t = cue->playlist.indexOf (cue->currentTrackFile); t >= 0 && t == cue->currentTrack()) loadTrack (cue, t, true);
                        else advancePlaylist (cue, +1, true);
                    }
                    return;
                }
                if (media == nullptr)
                {
                    session.notify (BAL_TR ("Playlist « ") + cue->name + " » : " + err);
                    // titre illisible : on passe au suivant plutôt que de s'arrêter
                    if (start && cue->playlistRunning && cue->currentTrack() == track)
                    {
                        if (++cue->unreadableTracks < cue->playlist.size()) advancePlaylist (cue, +1, true);
                        else { cue->playlistRunning = false; cue->orderPos = -1; cue->unreadableTracks = 0; sendChangeMessage(); }
                    }
                    return;
                }
                if (start)
                {
                    if (! cue->playlistRunning || cue->currentTrack() != track) return;   // arrêté / sauté entre-temps
                    cue->media = media;
                    cue->unreadableTracks = 0;
                    startVoice (cue);
                    // préchargement du titre suivant
                    const int np = cue->orderPos + 1;
                    if (juce::isPositiveAndBelow (np, (int) cue->order.size())) loadTrack (cue, cue->order[(size_t) np], false);
                    else if (cue->playlistMode == AudioCue::PlaylistMode::loopAll && ! cue->order.empty()) loadTrack (cue, cue->order.front(), false);
                }
                else
                {
                    if (cue->media == nullptr) cue->media = media;     // premier titre : prêt pour le GO
                    cue->nextMedia = media;
                    cue->nextMediaTrack = track;
                }
                sendChangeMessage();
            });
        });
    }

    void AudioPlayer::startPlaylist (const std::shared_ptr<AudioCue>& cue)
    {
        const int n = cue->playlist.size();
        if (n == 0) { session.notify (BAL_TR ("Playlist « ") + cue->name + BAL_TR (" » vide : déposez des fichiers dans l'inspecteur")); return; }
        cue->order.resize ((size_t) n);
        for (int i = 0; i < n; ++i) cue->order[(size_t) i] = i;
        if (cue->playlistMode == AudioCue::PlaylistMode::shuffleOnce)
        {
            juce::Random r;
            for (int i = n - 1; i > 0; --i) std::swap (cue->order[(size_t) i], cue->order[(size_t) r.nextInt (i + 1)]);
        }
        cue->orderPos = 0;
        cue->playlistRunning = true;
        const int t = cue->order.front();
        cue->currentTrackFile = cue->playlist[t];
        if (cue->nextMedia != nullptr && cue->nextMediaTrack == t)
        {
            cue->media = cue->nextMedia;
            startVoice (cue);
            if (n > 1) loadTrack (cue, cue->order[1], false);
        }
        else loadTrack (cue, t, true);
    }

    void AudioPlayer::advancePlaylist (const std::shared_ptr<AudioCue>& cue, int delta, bool fromNaturalEnd)
    {
        const int n = (int) cue->order.size();
        if (n == 0 || ! cue->playlistRunning) return;
        int p = cue->orderPos + delta;
        if (p >= n)
        {
            if (cue->playlistMode != AudioCue::PlaylistMode::loopAll)
            {
                cue->playlistRunning = false;
                cue->orderPos = -1;
                if (fromNaturalEnd && cue->follow == AudioCue::Follow::autoFollow && cue->padIndex < 0)
                    for (size_t i = 0; i + 1 < cues.size(); ++i)
                        if (cues[i]->id == cue->id) { standby = (int) i + 1; go (false); break; }
                sendChangeMessage();
                return;
            }
            p = 0;
        }
        if (p < 0) p = cue->playlistMode == AudioCue::PlaylistMode::loopAll ? n - 1 : 0;
        cue->orderPos = p;
        const int t = cue->order[(size_t) p];
        cue->currentTrackFile = cue->playlist[t];
        if (cue->nextMedia != nullptr && cue->nextMediaTrack == t)
        {
            cue->media = cue->nextMedia;
            startVoice (cue);
            const int np = p + 1 < n ? p + 1 : (cue->playlistMode == AudioCue::PlaylistMode::loopAll ? 0 : -1);
            if (np >= 0 && cue->order[(size_t) np] != t) loadTrack (cue, cue->order[(size_t) np], false);
        }
        else loadTrack (cue, t, true);
        sendChangeMessage();
    }

    void AudioPlayer::skipTrack (int cueId, int delta)
    {
        auto cue = findCue (cueId);
        if (cue == nullptr) return;
        if (! cue->isPlaylist()) return;
        if (! cue->playlistRunning) { startPlaylist (cue); return; }
        // titre en cours : court fondu (la voix en fondu ne déclenche pas d'enchaînement)
        for (auto& v : voices.get())
            if (v && v->cue == cue)
            {
                auto* e = session.findEngine (v->engineId);
                v->stopRequestSamples.store ((int) (0.15 * (e ? e->getSampleRate() : 48000.0)));
            }
        advancePlaylist (cue, delta, false);
    }

    std::shared_ptr<AudioCue> AudioPlayer::addPlaylistCue (const juce::Array<juce::File>& files, int insertIndex)
    {
        auto c = std::make_shared<AudioCue>();
        c->kind = AudioCue::Kind::playlist;
        c->playlist = files;
        c->name = BAL_TR ("Playlist");
        if (auto engines = session.getEngines(); ! engines.empty()) c->engineId = engines.front()->getId();
        c->colour = juce::Colour (0xff9575cd);
        insertCue (c, insertIndex);
        loadAsync (c);
        session.markDirty();
        sendChangeMessage();
        return c;
    }

    void AudioPlayer::playlistChanged (AudioCue& c)
    {
        c.nextMedia = nullptr; c.nextMediaTrack = -1;
        const int n = c.playlist.size();
        if (! c.playlistRunning) { c.media = nullptr; reload (c); }
        else if (n == 0) stopCue (c.id);
        else
        {
            // liste modifiée pendant la lecture : on garde le titre en cours et on refait l'ordre de la suite
            int cur = c.playlist.indexOf (c.currentTrackFile);
            std::vector<int> next;
            if (c.playlistMode == AudioCue::PlaylistMode::shuffleOnce)
            {
                for (int i = 0; i < n; ++i) if (i != cur) next.push_back (i);
                juce::Random r;
                for (int i = (int) next.size() - 1; i > 0; --i) std::swap (next[(size_t) i], next[(size_t) r.nextInt (i + 1)]);
                if (cur >= 0) next.insert (next.begin(), cur);
                c.orderPos = cur >= 0 ? 0 : -1;
            }
            else
            {
                for (int i = 0; i < n; ++i) next.push_back (i);
                c.orderPos = cur >= 0 ? cur : juce::jmin (c.orderPos, n) - 1;   // titre en cours retiré : la suite reprend au même rang
            }
            c.order = std::move (next);
            const int np = c.orderPos + 1 < n ? c.orderPos + 1 : (c.playlistMode == AudioCue::PlaylistMode::loopAll ? 0 : -1);
            if (np >= 0)
                for (auto& x : cues) if (x.get() == &c) { loadTrack (x, c.order[(size_t) np], false); break; }
        }
        session.markDirty();
        sendChangeMessage();
    }

    void AudioPlayer::reload (AudioCue& c)
    {
        for (auto& x : cues) if (x.get() == &c) { loadAsync (x); return; }
        for (auto& x : pads) if (x.get() == &c) { loadAsync (x); return; }
    }

    std::vector<int> AudioPlayer::cueIds() const
    {
        std::vector<int> ids;
        for (auto& c : cues) ids.push_back (c->id);
        return ids;
    }

    void AudioPlayer::followCues (const std::vector<int>& idsBefore)
    {
        if (session.control != nullptr) session.control->followObjects (ControlTarget::Type::cuePlay, idsBefore, cueIds());
    }

    void AudioPlayer::insertCue (const std::shared_ptr<AudioCue>& c, int insertIndex)
    {
        const auto before = cueIds();
        if (insertIndex < 0 || insertIndex >= (int) cues.size()) cues.push_back (c);
        else
        {
            cues.insert (cues.begin() + insertIndex, c);
            if (insertIndex <= standby) ++standby;      // le cue en standby reste le même
        }
        followCues (before);
    }

    std::shared_ptr<AudioCue> AudioPlayer::addCue (const juce::File& f, int insertIndex)
    {
        auto c = std::make_shared<AudioCue>();
        c->file = f;
        c->name = f.getFileNameWithoutExtension();
        if (auto engines = session.getEngines(); ! engines.empty()) c->engineId = engines.front()->getId();
        static const juce::uint32 palette[] = { 0xff4fc3f7, 0xff81c784, 0xffffb74d, 0xffba68c8, 0xffe57373, 0xff4db6ac, 0xfffff176, 0xff90a4ae };
        c->colour = juce::Colour (palette[(cues.size()) % 8]);
        insertCue (c, insertIndex);
        loadAsync (c);
        session.markDirty();
        sendChangeMessage();
        return c;
    }

    std::shared_ptr<AudioCue> AudioPlayer::assignPad (int i, const juce::File& f)
    {
        if (! juce::isPositiveAndBelow (i, numPads)) return nullptr;
        if (pads[(size_t) i] != nullptr) stopCue (pads[(size_t) i]->id, false);
        auto c = std::make_shared<AudioCue>();
        c->file = f;
        c->name = f.getFileNameWithoutExtension();
        c->padIndex = i;
        if (auto engines = session.getEngines(); ! engines.empty()) c->engineId = engines.front()->getId();
        c->colour = juce::Colour::fromHSV ((float) (i % 16) / 16.0f, 0.55f, 0.9f, 1.0f);
        pads[(size_t) i] = c;
        loadAsync (c);
        session.markDirty();
        sendChangeMessage();
        return c;
    }

    void AudioPlayer::removeCue (int cueId)
    {
        stopCue (cueId, false);
        const auto before = cueIds();
        for (size_t i = 0; i < cues.size(); ++i)
            if (cues[i]->id == cueId)
            {
                cues.erase (cues.begin() + (long) i);
                if (standby > (int) i) --standby;
                standby = juce::jlimit (0, (int) cues.size(), standby);
                break;
            }
        for (auto& p : pads) if (p && p->id == cueId) p.reset();
        followCues (before);
        session.markDirty();
        sendChangeMessage();
    }

    void AudioPlayer::moveCue (int from, int to)
    {
        if (! juce::isPositiveAndBelow (from, (int) cues.size())) return;
        to = juce::jlimit (0, (int) cues.size() - 1, to);
        const auto before = cueIds();
        const auto next = juce::isPositiveAndBelow (standby, (int) cues.size()) ? cues[(size_t) standby] : nullptr;
        auto c = cues[(size_t) from];
        cues.erase (cues.begin() + from);
        cues.insert (cues.begin() + to, c);
        if (next != nullptr) standby = (int) (std::find (cues.begin(), cues.end(), next) - cues.begin());   // le standby suit son cue
        followCues (before);
        session.markDirty();
        sendChangeMessage();
    }

    namespace
    {
        std::shared_ptr<AudioCue> cloneCue (const AudioCue& src)
        {
            auto v = src.toValueTree();
            v.removeProperty ("id", nullptr);   // nouvel identifiant
            auto c = AudioCue::fromValueTree (v);
            c->file = src.file;
            c->hotkey = {};                      // une touche ne déclenche qu'un seul cue
            c->media = src.media;                // son déjà chargé : partagé, pas de rechargement
            return c;
        }
    }

    std::shared_ptr<AudioCue> AudioPlayer::copyCueToPad (int cueId, int padIndex)
    {
        if (! juce::isPositiveAndBelow (padIndex, numPads)) return nullptr;
        auto src = findCue (cueId);
        if (src == nullptr) return nullptr;
        if (pads[(size_t) padIndex] == src) return src;
        if (pads[(size_t) padIndex] != nullptr) stopCue (pads[(size_t) padIndex]->id, false);
        auto c = cloneCue (*src);
        c->padIndex = padIndex;
        c->follow = AudioCue::Follow::none;
        pads[(size_t) padIndex] = c;
        if (c->media == nullptr) loadAsync (c);
        session.markDirty();
        sendChangeMessage();
        return c;
    }

    std::shared_ptr<AudioCue> AudioPlayer::copyPadToList (int padIndex, int insertIndex)
    {
        if (! juce::isPositiveAndBelow (padIndex, numPads) || pads[(size_t) padIndex] == nullptr) return nullptr;
        auto c = cloneCue (*pads[(size_t) padIndex]);
        c->padIndex = -1;
        insertCue (c, insertIndex);
        if (c->media == nullptr) loadAsync (c);
        session.markDirty();
        sendChangeMessage();
        return c;
    }

    void AudioPlayer::swapPads (int a, int b)
    {
        if (a == b || ! juce::isPositiveAndBelow (a, numPads) || ! juce::isPositiveAndBelow (b, numPads)) return;
        std::swap (pads[(size_t) a], pads[(size_t) b]);
        if (pads[(size_t) a]) pads[(size_t) a]->padIndex = a;
        if (pads[(size_t) b]) pads[(size_t) b]->padIndex = b;
        session.markDirty();
        sendChangeMessage();
    }

    std::shared_ptr<AudioCue> AudioPlayer::findCue (int cueId) const
    {
        for (auto& c : cues) if (c->id == cueId) return c;
        for (auto& p : pads) if (p && p->id == cueId) return p;
        return nullptr;
    }

    //==========================================================================
    std::shared_ptr<AudioPlayer::Voice> AudioPlayer::findVoice (int cueId) const
    {
        for (auto& v : voices.get())
            if (v && v->cue->id == cueId && ! v->finished.load() && ! v->fadingOut && v->stopRequestSamples.load() < 0) return v;
        return nullptr;
    }

    void AudioPlayer::startVoice (const std::shared_ptr<AudioCue>& cue)
    {
        if (cue->media == nullptr)
        {
            session.notify (BAL_TR ("Lecteur : « ") + cue->name + BAL_TR (" » n'est pas chargé") + (cue->loadError.isNotEmpty() ? " (" + cue->loadError + ")" : juce::String()));
            return;
        }
        auto* engine = session.findEngine (cue->engineId);
        if (engine == nullptr) return;

        auto v = std::make_shared<Voice>();
        v->media = cue->media;
        // ce fichier est déjà en lecture (relance rapide, copie sur un pad) : lecteur séparé, sinon les deux se
        // disputent le même tampon disque et décrochent
        for (auto& other : voices.get())
            if (other && other->media == cue->media && ! other->finished.load())
            {
                if (auto own = cue->media->openSecondReader (formats, readThread)) v->media = own;
                break;
            }
        v->cue = cue;
        v->startSample = cue->isPlaylist() ? 0 : cue->inSample();
        v->endSample = cue->isPlaylist() ? juce::jmax ((juce::int64) 1, cue->media->length) : cue->outSample();
        v->srcPos = v->startSample;
        v->engineId = engine->getId();
        const double sr = juce::jmax (8000.0, engine->getSampleRate());
        v->in.setSize (maxRackChannels, (int) (512.0 * juce::jmax (8.0, std::ceil (cue->media->sampleRate / sr))) + 64);
        v->out.setSize (maxRackChannels, 512);
        if (cue->dynEqOn.load()) cue->ensureDynEq (sr);
        v->fadeInSamples = juce::jmax (64, (int) (cue->fadeIn * sr));
        v->envStep = 1.0f / (float) v->fadeInSamples;
        v->media->prime();

        bool added = false;
        voices.modify ([&] (auto& l) { if ((int) l.size() < maxVoices) { l.push_back (v); added = true; } });
        if (! added) session.notify (BAL_TR ("Lecteur : trop de sons en même temps (") + juce::String (maxVoices) + ") : " + cue->name);
    }

    void AudioPlayer::playCue (int cueId)
    {
        auto cue = findCue (cueId);
        if (cue == nullptr) return;
        if (cue->snapshotId != 0) session.recallSnapshotById (cue->snapshotId);
        if (auto existing = findVoice (cueId)) existing->stopRequestSamples.store (256); // relance propre
        if (cue->isPlaylist())
        {
            for (auto& v : voices.get()) if (v && v->cue == cue) v->stopRequestSamples.store (256);
            startPlaylist (cue);
        }
        else startVoice (cue);
        sendChangeMessage();
    }

    void AudioPlayer::stopCue (int cueId, bool withFade)
    {
        auto cue = findCue (cueId);
        if (cue != nullptr)
        {
            if (cue->playlistRunning) { cue->playlistRunning = false; cue->orderPos = -1; sendChangeMessage(); }
        }
        for (auto& v : voices.get())
            if (v && v->cue->id == cueId)
            {
                auto* e = session.findEngine (v->engineId);
                const double sr = e ? e->getSampleRate() : 48000.0;
                const double fade = withFade && cue ? juce::jmax (0.01, cue->fadeOut) : 0.01;
                v->stopRequestSamples.store (juce::jmax (64, (int) (fade * sr)));
            }
    }

    void AudioPlayer::stopList (double fadeSeconds) { stopWhere (fadeSeconds, false); }
    void AudioPlayer::stopPads (double fadeSeconds) { stopWhere (fadeSeconds, true); }

    void AudioPlayer::stopWhere (double fadeSeconds, bool padsOnly)
    {
        auto isPad = [] (const std::shared_ptr<AudioCue>& c) { return c != nullptr && c->padIndex >= 0; };
        auto clearState = [] (const std::shared_ptr<AudioCue>& c) { if (c != nullptr && c->playlistRunning) { c->playlistRunning = false; c->orderPos = -1; } };
        if (padsOnly) for (auto& c : pads) clearState (c);
        else          for (auto& c : cues) clearState (c);
        for (auto& v : voices.get())
            if (v && isPad (v->cue) == padsOnly)
            {
                auto* e = session.findEngine (v->engineId);
                const double sr = e ? e->getSampleRate() : 48000.0;
                v->stopRequestSamples.store (juce::jmax (64, (int) (fadeSeconds * sr)));
            }
        sendChangeMessage();
    }

    void AudioPlayer::stopAll (double fadeSeconds)
    {
        auto stopState = [] (const std::shared_ptr<AudioCue>& c)
        {
            if (c != nullptr && c->playlistRunning) { c->playlistRunning = false; c->orderPos = -1; }
        };
        for (auto& c : cues) stopState (c);
        for (auto& p : pads) stopState (p);
        for (auto& v : voices.get())
            if (v)
            {
                auto* e = session.findEngine (v->engineId);
                const double sr = e ? e->getSampleRate() : 48000.0;
                v->stopRequestSamples.store (juce::jmax (64, (int) (fadeSeconds * sr)));
            }
    }

    void AudioPlayer::pauseAll()
    {
        bool any = false;
        for (auto& v : voices.get())
            if (v && ! v->finished.load() && ! v->fadingOut) { v->paused.store (true); any = true; }
        if (any) sendChangeMessage();
    }

    void AudioPlayer::resumeAll()
    {
        for (auto& v : voices.get()) if (v) v->paused.store (false);
        sendChangeMessage();
    }

    bool AudioPlayer::isPaused() const
    {
        for (auto& v : voices.get()) if (v && ! v->finished.load() && v->paused.load()) return true;
        return false;
    }

    void AudioPlayer::stopListForGo()
    {
        for (auto& c : cues) if (c != nullptr && c->playlistRunning) { c->playlistRunning = false; c->orderPos = -1; }
        for (auto& v : voices.get())
            if (v && v->cue != nullptr && v->cue->padIndex < 0 && ! v->fadingOut && ! v->finished.load())
            {
                auto* e = session.findEngine (v->engineId);
                const double sr = e ? e->getSampleRate() : 48000.0;
                const double fade = v->cue->fadeOut > 0.0 ? v->cue->fadeOut : 0.5;   // jamais de coupure sèche
                v->stopRequestSamples.store (juce::jmax (64, (int) (fade * sr)));
            }
    }

    void AudioPlayer::playListCue (int cueId)
    {
        auto c = findCue (cueId);
        if (c == nullptr) return;
        if (goStopsPrevious && c->padIndex < 0) stopListForGo();
        playCue (cueId);
    }

    void AudioPlayer::go (bool manual)
    {
        if (cues.empty()) return;
        if (manual && goStopsPrevious) stopListForGo();
        // fin de la liste : GO repart du premier cue (jamais de GO « mort » en plein spectacle)
        if (! juce::isPositiveAndBelow (standby, (int) cues.size())) standby = 0;
        for (;;)
        {
            auto cue = cues[(size_t) standby];
            playCue (cue->id);
            standby = juce::jmin ((int) cues.size(), standby + 1);
            if (cue->follow != AudioCue::Follow::autoContinue || standby >= (int) cues.size()) break;
        }
        sendChangeMessage();
    }

    void AudioPlayer::setStandby (int index)
    {
        standby = juce::jlimit (0, (int) cues.size(), index);
        sendChangeMessage();
    }

    void AudioPlayer::triggerPad (int i, bool pressed)
    {
        if (! pressed || ! juce::isPositiveAndBelow (i, numPads) || pads[(size_t) i] == nullptr) return;
        auto& p = pads[(size_t) i];
        const bool playing = isPlaying (p->id);
        switch (p->padMode)
        {
            case AudioCue::PadMode::toggle:    if (playing) stopCue (p->id); else playCue (p->id); break;
            case AudioCue::PadMode::oneShot:   if (! playing) playCue (p->id); break;
            case AudioCue::PadMode::retrigger: playCue (p->id); break;
        }
    }

    bool AudioPlayer::isPlaying (int cueId) const
    {
        if (findVoice (cueId) != nullptr) return true;
        if (auto c = findCue (cueId)) return c->playlistRunning;   // playlist entre deux titres
        return false;
    }

    double AudioPlayer::getPositionSeconds (int cueId) const
    {
        if (auto v = findVoice (cueId)) return v->positionSeconds.load();
        return 0.0;
    }

    bool AudioPlayer::seekCue (int cueId, double fileSeconds)
    {
        auto v = findVoice (cueId);
        if (v == nullptr || v->media == nullptr) return false;
        const auto target = (juce::int64) (fileSeconds * v->media->sampleRate);
        v->seekTo.store (juce::jlimit (v->startSample, juce::jmax (v->startSample, v->endSample - 1), target));
        return true;
    }

    void AudioPlayer::playCueFrom (int cueId, double fileSeconds)
    {
        playCue (cueId);
        seekCue (cueId, fileSeconds);
    }

    float AudioPlayer::getLevel (int cueId) const
    {
        if (auto v = findVoice (cueId)) return v->level.exchange (0.0f);
        return 0.0f;
    }

    int AudioPlayer::getNumPlaying() const
    {
        int n = 0;
        for (auto& v : voices.get()) if (v && ! v->finished.load()) ++n;
        return n;
    }

    float AudioPlayer::getCpuLoad (int engineId) const
    {
        for (auto& l : loads) if (l.engineId == engineId) return l.load.load();
        return 0.0f;
    }

    //==========================================================================
    namespace
    {
        dsp::BiquadCoeffs bandCoeffs (const AudioCue::Processing::Band& b, double sr)
        {
            using P = AudioCue::Processing;
            if (! b.on) return {};
            switch (b.type)
            {
                case P::lowShelf:  return dsp::makeCoeffs (dsp::FilterType::lowShelf, sr, b.freq, b.q, b.gainDb);
                case P::highShelf: return dsp::makeCoeffs (dsp::FilterType::highShelf, sr, b.freq, b.q, b.gainDb);
                case P::lowCut:    return dsp::makeCoeffs (dsp::FilterType::lowCut, sr, b.freq, b.q, 0.0);
                case P::highCut:   return dsp::makeCoeffs (dsp::FilterType::highCut, sr, b.freq, b.q, 0.0);
                default:           return std::abs (b.gainDb) < 0.01f ? dsp::BiquadCoeffs() : dsp::makeCoeffs (dsp::FilterType::bell, sr, b.freq, b.q, b.gainDb);
            }
        }
        dsp::BiquadCoeffs hpfCoeffs (float hz, double sr)
        {
            return hz > 21.0f ? dsp::makeCoeffs (dsp::FilterType::lowCut, sr, hz, 0.707, 0.0) : dsp::BiquadCoeffs();
        }
    }

    double AudioCue::Processing::responseDb (double f, double sr) const
    {
        double mag = hpfCoeffs (hpfHz, sr).magnitude (f, sr);
        for (auto& b : bands) mag *= bandCoeffs (b, sr).magnitude (f, sr);
        return 20.0 * std::log10 (juce::jmax (1.0e-9, mag));
    }

    float AudioCue::Processing::compOutDb (float inDb) const
    {
        return inDb + dsp::compressorGainDb (inDb, threshDb, juce::jmax (1.0f, ratio), kneeDb) + makeupDb;
    }

    bool AudioCue::Processing::sameEq (const Processing& o) const
    {
        if (hpfHz != o.hpfHz) return false;
        for (int i = 0; i < numBands; ++i)
        {
            const auto& x = bands[(size_t) i]; const auto& y = o.bands[(size_t) i];
            if (x.on != y.on || x.type != y.type || x.freq != y.freq || x.gainDb != y.gainDb || x.q != y.q) return false;
        }
        return true;
    }

    void AudioPlayer::processCueFx (Voice& v, int nch, int n, double sr)
    {
        auto& cue = *v.cue;
        const auto fx = cue.fx;   // copie (réglée depuis l'interface)
        nch = juce::jmin (nch, (int) v.eq.size(), v.out.getNumChannels());
        if (! v.fxInit || v.fxRate != sr || ! fx.sameEq (v.fxState))
        {
            std::array<dsp::BiquadCoeffs, 1 + AudioCue::Processing::numBands> c;
            c[0] = hpfCoeffs (fx.hpfHz, sr);
            for (int k = 0; k < AudioCue::Processing::numBands; ++k) c[(size_t) k + 1] = bandCoeffs (fx.bands[(size_t) k], sr);
            for (auto& ch : v.eq)
                for (size_t k = 0; k < c.size(); ++k)
                {
                    auto& b = ch[k];
                    const bool wasBypass = b.b0 == 1.0 && b.b1 == 0.0 && b.b2 == 0.0 && b.a1 == 0.0 && b.a2 == 0.0;
                    b.b0 = c[k].b0; b.b1 = c[k].b1; b.b2 = c[k].b2; b.a1 = c[k].a1; b.a2 = c[k].a2;
                    if (wasBypass) b.z1 = b.z2 = 0.0;   // bande réactivée : pas de reste d'un ancien état
                }
            v.fxState = fx; v.fxRate = sr; v.fxInit = true;
        }

        float inPk = 0.0f;
        for (int c = 0; c < nch; ++c) inPk = juce::jmax (inPk, v.out.getMagnitude (c, 0, n));

        if (fx.eqOn)
            for (int c = 0; c < nch; ++c)
            {
                auto* d = v.out.getWritePointer (c);
                for (auto& b : v.eq[(size_t) c])
                {
                    if (b.b0 == 1.0 && b.b1 == 0.0 && b.b2 == 0.0 && b.a1 == 0.0 && b.a2 == 0.0) continue;
                    for (int i = 0; i < n; ++i)
                    {
                        const double x = d[i], y = b.b0 * x + b.z1;
                        b.z1 = b.b1 * x - b.a1 * y + b.z2;
                        b.z2 = b.b2 * x - b.a2 * y;
                        d[i] = (float) y;
                    }
                    if (std::abs (b.z1) < 1.0e-20) b.z1 = 0;
                    if (std::abs (b.z2) < 1.0e-20) b.z2 = 0;
                    if (! std::isfinite (b.z1) || ! std::isfinite (b.z2)) { b.z1 = b.z2 = 0; juce::FloatVectorOperations::clear (d, n); }
                }
            }
        float maxGr = 0.0f;
        if (fx.compOn)
        {
            const double att = std::exp (-1.0 / (0.001 * juce::jmax (0.1f, fx.attackMs) * sr));
            const double rel = std::exp (-1.0 / (0.001 * juce::jmax (1.0f, fx.releaseMs) * sr));
            const float makeup = dbToGain (fx.makeupDb);
            for (int i = 0; i < n; ++i)
            {
                float pk = 0.0f;
                for (int c = 0; c < nch; ++c) pk = juce::jmax (pk, std::abs (v.out.getSample (c, i)));   // détection liée (stéréo)
                const double inDb = 20.0 * std::log10 (pk + 1.0e-9);
                const double target = dsp::compressorGainDb ((float) inDb, fx.threshDb, juce::jmax (1.0f, fx.ratio), fx.kneeDb);
                const double coef = target < v.compGrDb ? att : rel;
                v.compGrDb = target + coef * (v.compGrDb - target);
                if (! std::isfinite (v.compGrDb)) v.compGrDb = 0.0;
                maxGr = juce::jmin (maxGr, (float) v.compGrDb);
                const float g = (float) std::pow (10.0, v.compGrDb / 20.0) * makeup;
                for (int c = 0; c < nch; ++c) v.out.getWritePointer (c)[i] *= g;
            }
        }
        else v.compGrDb = 0.0;
        float outPk = 0.0f;
        for (int c = 0; c < nch; ++c) outPk = juce::jmax (outPk, v.out.getMagnitude (c, 0, n));
        auto toDb = [] (float x) { return x > 1.0e-5f ? 20.0f * std::log10 (x) : -100.0f; };
        // mesures pour l'interface : crête maintenue, relâchée par l'interface
        cue.fxInDb.store (juce::jmax (cue.fxInDb.load (std::memory_order_relaxed), toDb (inPk)), std::memory_order_relaxed);
        cue.fxOutDb.store (juce::jmax (cue.fxOutDb.load (std::memory_order_relaxed), toDb (outPk)), std::memory_order_relaxed);
        cue.fxGrDb.store (juce::jmin (cue.fxGrDb.load (std::memory_order_relaxed), maxGr), std::memory_order_relaxed);
    }

    void AudioPlayer::renderVoice (Voice& v, float* const* out, int numOut, int n, double sr)
    {
        auto& media = *v.media;
        const int nch = media.numChannels;
        const double ratio = media.sampleRate / sr;
        const bool resample = std::abs (ratio - 1.0) > 1.0e-9;
        const float cueGain = dbToGain (v.cue->gainDb.load (std::memory_order_relaxed));
        const bool loop = v.cue->loop && v.cue->kind == AudioCue::Kind::file;
        const bool wantPause = v.paused.load (std::memory_order_relaxed);
        const float pauseStep = 1.0f / (float) juce::jmax (64.0, 0.02 * sr);
        if (wantPause && v.pauseEnv <= 0.0f)
        {
            // en pause : rien n'avance ; un stop pendant la pause termine la voix tout de suite
            // (comme un arrêt demandé, pas comme une fin naturelle : aucun enchaînement automatique)
            if (v.stopRequestSamples.exchange (-1) >= 0) { v.fadingOut.store (true); v.finished.store (true); }
            return;
        }
        auto* dyn = v.cue->dynEqOn.load (std::memory_order_relaxed) ? v.cue->dynEqPtr.load (std::memory_order_acquire) : nullptr;
        const bool volAuto = v.cue->hasVolumeAutomation();
        // sorties lues à chaque bloc : un changement de routage s'entend tout de suite
        int outMap[maxRackChannels];
        {
            const auto& outs = v.cue->outputs;
            const int no = outs.size();
            for (int c = 0; c < maxRackChannels; ++c) outMap[c] = no == 0 ? c : outs[c % no];
        }

        // déplacement de la tête (clic dans la forme d'onde) : saut + micro-fondu d'entrée anti-clic
        if (const auto seek = v.seekTo.exchange (-1); seek >= 0)
        {
            v.srcPos = seek;
            for (auto& ip : v.interp) ip.reset();
            v.volGain = -1.0f;
            if (! v.fadingOut) { v.env = 0.0f; v.envStep = 1.0f / (float) juce::jmax (32.0, 0.008 * sr); }
        }
        // fondu de sortie dessiné sur la forme d'onde : appliqué aussi à la fin naturelle (fichier, sans boucle)
        const double fadeOutSec = v.cue->kind == AudioCue::Kind::file && ! loop ? v.cue->fadeOut : 0.0;
        const double fadeOutSrc = fadeOutSec * media.sampleRate;

        int done = 0;
        while (done < n)
        {
            // très grand écart de fréquence (fichier 384 kHz sur une carte à 44,1 kHz) : blocs plus courts
            const int chunk = juce::jmin (512, n - done, resample ? juce::jmax (1, (int) ((v.in.getNumSamples() - 8) / ratio)) : 512);
            const int need = resample ? (int) std::ceil (chunk * ratio) + 4 : chunk;
            if (need > v.in.getNumSamples()) { v.finished.store (true); return; }

            // lecture de la source (avec bouclage)
            const juce::int64 loopLen = juce::jmax ((juce::int64) 1, v.endSample - v.startSample);
            int got = 0;
            while (got < need)
            {
                juce::int64 pos = v.srcPos + got;
                int k = need - got;
                if (loop)
                {
                    pos = v.startSample + (pos - v.startSample) % loopLen;
                    k = (int) juce::jmin ((juce::int64) k, v.endSample - pos);
                }
                else if (pos >= v.endSample)
                {
                    for (int c = 0; c < nch; ++c) juce::FloatVectorOperations::clear (v.in.getWritePointer (c, got), k);
                    got += k;
                    continue;
                }
                else k = (int) juce::jmin ((juce::int64) k, v.endSample - pos);
                float* p[maxRackChannels];
                for (int c = 0; c < nch; ++c) p[c] = v.in.getWritePointer (c, got);
                media.read (p, nch, pos, k);
                got += k;
            }

            int consumed = chunk;
            if (resample)
                for (int c = 0; c < nch; ++c)
                    consumed = v.interp[(size_t) c].process (ratio, v.in.getReadPointer (c), v.out.getWritePointer (c), chunk);
            else
                for (int c = 0; c < nch; ++c) v.out.copyFrom (c, 0, v.in, c, 0, chunk);

            if (v.cue->fx.eqOn || v.cue->fx.compOn) processCueFx (v, nch, chunk, sr);
            if (dyn != nullptr)
            {
                float* ch[2] = { v.out.getWritePointer (0), v.out.getWritePointer (juce::jmin (1, v.out.getNumChannels() - 1)) };
                juce::AudioBuffer<float> ref (ch, juce::jmin (2, nch), chunk);
                const juce::ScopedTryLock dl (dyn->getCallbackLock());   // jamais pendant une nouvelle préparation
                if (dl.isLocked()) dyn->processBlock (ref, v.noMidi);
                for (int c = 0; c < juce::jmin (2, nch); ++c)
                    for (int i = 0; i < chunk; ++i)
                        if (! std::isfinite (v.out.getSample (c, i))) { v.out.clear (c, 0, chunk); break; }
            }
            const double t0 = (double) v.srcPos / media.sampleRate;

            v.srcPos += consumed;
            if (loop && v.srcPos >= v.endSample) { v.srcPos = v.startSample + (v.srcPos - v.startSample) % loopLen; media.prime(); }
            if (v.srcPos < media.headStart + (juce::int64) (media.sampleRate * 2.0)) media.prime();

            // enveloppe (fondus) + mixage vers les sorties
            const int stopReq = v.stopRequestSamples.exchange (-1);
            if (stopReq >= 0)
            {
                // un stop plus court (STOP TOUT, PANIC) accélère un fondu de sortie déjà en cours
                const float step = -juce::jmax (v.env, 1.0e-3f) / (float) stopReq;
                if (! v.fadingOut || step < v.envStep) { v.fadingOut = true; v.envStep = step; }
            }

            // automation de volume : rampe entre le début et la fin du bloc (temps du fichier)
            float vg0 = 1.0f, vg1 = 1.0f;
            if (volAuto)
            {
                vg1 = v.cue->volumeGainAt ((double) v.srcPos / media.sampleRate);
                vg0 = v.volGain >= 0.0f ? v.volGain : v.cue->volumeGainAt (t0);
                v.volGain = vg1;
            }
            if (fadeOutSrc > 1.0)
            {
                const float e0 = (float) juce::jlimit (0.0, 1.0, (double) (v.endSample - (v.srcPos - consumed)) / fadeOutSrc);
                const float e1 = (float) juce::jlimit (0.0, 1.0, (double) (v.endSample - v.srcPos) / fadeOutSrc);
                vg0 *= e0; vg1 *= e1;
            }
            const float vgStep = (vg1 - vg0) / (float) chunk;
            float peak = 0.0f;
            for (int i = 0; i < chunk; ++i)
            {
                v.env = juce::jlimit (0.0f, 1.0f, v.env + v.envStep);
                v.pauseEnv = juce::jlimit (0.0f, 1.0f, v.pauseEnv + (wantPause ? -pauseStep : pauseStep));
                const float g = v.env * cueGain * v.pauseEnv * (vg0 + vgStep * (float) i);
                for (int c = 0; c < nch; ++c)
                {
                    const float s = v.out.getSample (c, i) * g;
                    peak = juce::jmax (peak, std::abs (s));
                    if (nch == 1)
                    {
                        for (int o : v.cue->outputs)
                            if (juce::isPositiveAndBelow (o, numOut) && out[o] != nullptr) out[o][done + i] += s;
                    }
                    else
                    {
                        const int o = outMap[c];
                        if (juce::isPositiveAndBelow (o, numOut) && out[o] != nullptr) out[o][done + i] += s;
                    }
                }
            }
            if (v.envStep > 0.0f && v.env >= 1.0f) v.envStep = 0.0f;
            v.level.store (juce::jmax (v.level.load (std::memory_order_relaxed), peak), std::memory_order_relaxed);

            done += chunk;
            if (v.fadingOut && v.env <= 0.0f) { v.finished.store (true); return; }
            if (wantPause && v.pauseEnv <= 0.0f) break;   // pause atteinte : le reste du bloc reste silencieux
            if (! loop && v.srcPos >= v.endSample) { v.finished.store (true); v.positionSeconds.store ((double) (v.endSample - v.startSample) / media.sampleRate); return; }
        }
        v.positionSeconds.store ((double) (v.srcPos - v.startSample) / media.sampleRate, std::memory_order_relaxed);
    }

    void AudioPlayer::renderOutput (int engineId, float* const* out, int numOut, int n, double sr)
    {
        const auto t0 = juce::Time::getHighResolutionTicks();
        {
            const RcuList<Voice>::ReadScope vl (voices);
            for (auto& v : *vl)
                if (v && v->engineId == engineId && ! v->finished.load (std::memory_order_relaxed))
                    renderVoice (*v, out, numOut, n, sr);
        }
        const double elapsed = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0);
        const float load = (float) (elapsed / (n / juce::jmax (1.0, sr)));
        for (auto& l : loads)
        {
            int expected = 0;
            // chaque moteur (un thread audio par carte) réserve sa case sans verrou
            if (l.engineId.load (std::memory_order_acquire) == engineId
                || l.engineId.compare_exchange_strong (expected, engineId, std::memory_order_acq_rel))
            {
                const float old = l.load.load (std::memory_order_relaxed);
                l.load.store (load > old ? 0.5f * (old + load) : 0.97f * old + 0.03f * load, std::memory_order_relaxed);
                break;
            }
        }
    }

    void AudioPlayer::timerCallback()
    {
        std::vector<std::shared_ptr<Voice>> ended;
        for (auto& v : voices.get())
        {
            // carte son arrêtée ou débranchée : plus personne ne termine le fondu, on libère la voix ici
            if (v && ! v->finished.load())
            {
                if (v->stopRequestSamples.load() < 0) v->stuckTicks = 0;
                else if (++v->stuckTicks > 45) { v->fadingOut.store (true); v->finished.store (true); }
            }
            if (v && v->finished.load()) ended.push_back (v);
        }
        if (! ended.empty())
            voices.modify ([&] (auto& l)
            {
                l.erase (std::remove_if (l.begin(), l.end(), [] (auto& v) { return v == nullptr || v->finished.load(); }), l.end());
            });
        bool changed = ! ended.empty();
        for (auto& v : ended)
        {
            // playlist : titre suivant à la fin naturelle (l'enchaînement se fait à la fin de la playlist)
            if (v->cue->isPlaylist())
            {
                if (! v->fadingOut && v->stopRequestSamples.load() < 0 && v->cue->playlistRunning && findVoice (v->cue->id) == nullptr)
                    advancePlaylist (v->cue, +1, true);
                continue;
            }
            // enchaînement automatique à la fin naturelle d'un cue de la liste
            if (! v->fadingOut && v->cue->follow == AudioCue::Follow::autoFollow && v->cue->padIndex < 0)
                for (size_t i = 0; i + 1 < cues.size(); ++i)
                    if (cues[i]->id == v->cue->id)
                    {
                        standby = (int) i + 1;
                        go (false);
                        break;
                    }
        }
        if (changed) sendChangeMessage();
    }

    //==========================================================================
    void AudioPlayer::clear()
    {
        stopAll (0.01);
        voices.modify ([] (auto& l) { l.clear(); });
        cues.clear();
        for (auto& p : pads) p.reset();
        standby = 0;
        sendChangeMessage();
    }

    void AudioPlayer::applyUndoState (const juce::ValueTree& v)
    {
        const auto idsBefore = cueIds();
        std::map<int, std::shared_ptr<AudioCue>> old;
        for (auto& c : cues) old[c->id] = c;
        for (auto& p : pads) if (p) old[p->id] = p;
        std::vector<std::shared_ptr<AudioCue>> newCues;
        std::array<std::shared_ptr<AudioCue>, numPads> newPads;
        for (auto c : v)
        {
            if (! c.hasType ("AUDIOCUE")) continue;
            std::shared_ptr<AudioCue> cue;
            if (auto it = old.find ((int) c["id"]); it != old.end())
            {
                // même cue : réglages appliqués sur place. La voix en lecture, l'inspecteur et la forme d'onde
                // gardent le même objet ; le son n'est rechargé que si le fichier ou le point d'entrée change.
                cue = it->second;
                const auto file = cue->file;
                const auto in = cue->inPoint;
                const auto list = cue->playlist;
                cue->readFrom (c);
                if (cue->isPlaylist()) { if (cue->playlist != list) playlistChanged (*cue); }
                else if (cue->file != file) { cue->media = nullptr; cue->loadError = {}; loadAsync (cue); }
                else if (cue->inPoint != in || cue->media == nullptr) loadAsync (cue);
                old.erase (it);
            }
            else
            {
                cue = AudioCue::fromValueTree (c);
                loadAsync (cue);
            }
            if (cue->padIndex >= 0 && cue->padIndex < numPads) newPads[(size_t) cue->padIndex] = cue;
            else newCues.push_back (cue);
        }
        for (auto& [id, c] : old) stopCue (id);          // cue retiré par l'annulation : son arrêté (fondu)
        cues = std::move (newCues);
        pads = newPads;
        followCues (idsBefore);
        standby = juce::jlimit (0, (int) cues.size(), (int) v.getProperty ("standby", standby));
        sendChangeMessage();
    }

    juce::ValueTree AudioPlayer::toValueTree() const
    {
        juce::ValueTree v ("PLAYER");
        v.setProperty ("standby", standby, nullptr);
        v.setProperty ("goStops", goStopsPrevious, nullptr);
        v.setProperty ("padCols", padCols, nullptr);
        v.setProperty ("padRows", padRows, nullptr);
        const auto baseDir = session.currentFile.getParentDirectory();
        auto add = [&] (const AudioCue& c)
        {
            auto t = c.toValueTree();
            if (session.currentFile != juce::File())   // chemin relatif : la session peut être déplacée avec ses sons
            {
                auto rel = [&] (const juce::File& f) { return f.getRelativePathFrom (baseDir).replaceCharacter ('\\', '/'); };
                t.setProperty ("rel", rel (c.file), nullptr);
                if (c.isPlaylist())
                {
                    juce::StringArray files;
                    for (auto& f : c.playlist) files.add (rel (f));
                    t.setProperty ("playlistRel", files.joinIntoString ("\n"), nullptr);
                }
            }
            v.appendChild (t, nullptr);
        };
        for (auto& c : cues) add (*c);
        for (auto& p : pads) if (p) add (*p);
        return v;
    }

    void AudioPlayer::fromValueTree (const juce::ValueTree& v)
    {
        clear();
        if (! v.isValid()) return;
        const auto baseDir = session.currentFile.getParentDirectory();
        for (auto c : v)
        {
            if (! c.hasType ("AUDIOCUE")) continue;
            auto cue = AudioCue::fromValueTree (c);
            cue->file = Session::relocate (cue->file, c["rel"].toString(), baseDir);
            if (cue->isPlaylist())
            {
                const auto rels = juce::StringArray::fromLines (c["playlistRel"].toString());
                for (int k = 0; k < cue->playlist.size(); ++k)
                    cue->playlist.set (k, Session::relocate (cue->playlist[k], rels[k], baseDir));
            }
            if (session.findEngine (cue->engineId) && session.findEngine (cue->engineId)->getId() != cue->engineId)
                cue->engineId = session.findEngine (cue->engineId)->getId();
            if (cue->padIndex >= 0 && cue->padIndex < numPads) pads[(size_t) cue->padIndex] = cue;
            else cues.push_back (cue);
            loadAsync (cue);
        }
        standby = juce::jlimit (0, (int) cues.size(), (int) v.getProperty ("standby", 0));
        goStopsPrevious = (bool) v.getProperty ("goStops", true);
        padCols = juce::jlimit (1, 8, (int) v.getProperty ("padCols", 4));
        padRows = juce::jlimit (1, 8, (int) v.getProperty ("padRows", 4));
        sendChangeMessage();
    }

    void AudioPlayer::setPadGrid (int cols, int rows)
    {
        cols = juce::jlimit (1, 8, cols); rows = juce::jlimit (1, 8, rows);
        if (cols == padCols && rows == padRows) return;
        padCols = cols; padRows = rows;
        session.markDirty();
        sendChangeMessage();
    }
}

//==============================================================================
// Cue list <-> CSV
namespace bal
{
    namespace
    {
        const char* const csvColumns[] = { "N", "Nom", "Fichier", "Moteur", "Sorties", "Volume (dB)", "Fondu entree (s)", "Fondu sortie (s)",
                                           "Entree (s)", "Sortie (s)", "Boucle", "Enchainement", "Snapshot au GO", "Couleur", "Touche", "Note" };

        juce::String csvQuote (const juce::String& v, juce::juce_wchar sep)
        {
            if (v.containsChar (sep) || v.containsAnyOf ("\"\r\n") || v != v.trim())
                return "\"" + v.replace ("\"", "\"\"") + "\"";
            return v;
        }

        std::vector<juce::StringArray> csvParse (const juce::String& text, juce::juce_wchar sep)
        {
            std::vector<juce::StringArray> rows;
            juce::StringArray row;
            juce::String field;
            bool inQuotes = false, any = false;
            auto p = text.getCharPointer();
            while (! p.isEmpty())
            {
                const auto c = p.getAndAdvance();
                if (inQuotes)
                {
                    if (c == '"') { if (*p == '"') { field << '"'; ++p; } else inQuotes = false; }
                    else if (c != '\r') field << juce::String::charToString (c);
                    continue;
                }
                if (c == '"') { inQuotes = true; any = true; }
                else if (c == sep) { row.add (field); field.clear(); any = true; }
                else if (c == '\r') {}
                else if (c == '\n')
                {
                    row.add (field); field.clear();
                    if (any || row.size() > 1 || row[0].isNotEmpty()) rows.push_back (row);
                    row.clear(); any = false;
                }
                else { field << juce::String::charToString (c); any = true; }
            }
            if (any || field.isNotEmpty()) { row.add (field); rows.push_back (row); }
            return rows;
        }

        juce::String number (double v) { return juce::String (v, 3).trimCharactersAtEnd ("0").trimCharactersAtEnd (".").replaceCharacter ('.', ','); }
        double parseNumber (const juce::String& s) { return s.trim().replaceCharacter (',', '.').retainCharacters ("0123456789.-").getDoubleValue(); }

        juce::String normaliseHeader (juce::String h)
        {
            h = h.toLowerCase().trim();
            const char* from[] = { "\xc3\xa9", "\xc3\xa8", "\xc3\xaa", "\xc3\xa0", "\xc3\xa2", "\xc3\xae", "\xc3\xb4", "\xc3\xbb", "\xc3\xa7" };
            const char* to[]   = { "e", "e", "e", "a", "a", "i", "o", "u", "c" };
            for (int i = 0; i < 9; ++i) h = h.replace (juce::String (juce::CharPointer_UTF8 (from[i])), to[i]);
            return h.retainCharacters ("abcdefghijklmnopqrstuvwxyz0123456789");
        }

        /** Colonne logique d'un en-tête (FR ou EN), -1 si inconnu. */
        int columnFor (const juce::String& header)
        {
            const auto h = normaliseHeader (header);
            static const std::vector<std::pair<int, juce::StringArray>> keys = {
                { 0, { "n", "no", "num", "numero", "number", "cue", "#" } },
                { 1, { "nom", "name", "titre", "title" } },
                { 2, { "fichier", "file", "chemin", "path", "son", "sound" } },
                { 3, { "moteur", "engine" } },
                { 4, { "sorties", "sortie", "outputs", "output", "out" } },
                { 5, { "volumedb", "volume", "gain", "gaindb", "niveau", "level" } },
                { 6, { "fonduentrees", "fonduentree", "fadeins", "fadein" } },
                { 7, { "fondusorties", "fondusortie", "fadeouts", "fadeout" } },
                { 8, { "entrees", "entree", "ins", "in", "inpoint", "start" } },
                { 9, { "sorties2", "pointdesorties", "pointsortie", "outs", "outpoint", "end", "fin" } },
                { 10, { "boucle", "loop" } },
                { 11, { "enchainement", "follow", "suite" } },
                { 12, { "snapshotaugo", "snapshot", "snap" } },
                { 13, { "couleur", "colour", "color" } },
                { 14, { "touche", "hotkey", "key", "raccourci" } },
                { 15, { "note", "notes", "commentaire", "comment", "remarque" } } };
            if (h == "sorties" && header.contains ("(s)")) return 9;   // « Sortie (s) » = point de sortie
            if (h == "sorties" || h == "sortie") return header.containsIgnoreCase ("(s)") ? 9 : 4;
            for (auto& k : keys) if (k.second.contains (h)) return k.first;
            return -1;
        }
    }

    bool AudioPlayer::exportCsv (const juce::File& f, juce::String& error) const
    {
        const juce::juce_wchar sep = ';';
        juce::String out;
        out << juce::String (juce::CharPointer_UTF8 ("\xef\xbb\xbf")); // BOM : Excel lit l'UTF-8
        juce::StringArray head;
        for (auto* c : csvColumns) head.add (c);
        head.set (6, juce::String (juce::CharPointer_UTF8 ("Fondu entr\xc3\xa9" "e (s)")));
        head.set (8, juce::String (juce::CharPointer_UTF8 ("Entr\xc3\xa9" "e (s)")));
        head.set (11, juce::String (juce::CharPointer_UTF8 ("Encha\xc3\xae" "nement")));
        out << head.joinIntoString (juce::String::charToString (sep)) << "\r\n";

        const auto dir = f.getParentDirectory();
        int n = 0;
        for (auto& c : cues)
        {
            juce::StringArray v;
            v.add (juce::String (++n));
            v.add (c->name);
            v.add (c->file.isAChildOf (dir) ? c->file.getRelativePathFrom (dir).replaceCharacter ('\\', '/') : c->file.getFullPathName());
            auto* e = session.findEngineExact (c->engineId);
            v.add (e != nullptr ? e->name : juce::String());
            juce::StringArray outs;
            if (c->outputs.size() == 2 && c->outputs[1] == c->outputs[0] + 1) outs.add (juce::String (c->outputs[0] + 1) + "-" + juce::String (c->outputs[1] + 1));
            else for (auto o : c->outputs) outs.add (juce::String (o + 1));
            v.add (outs.joinIntoString (" "));
            v.add (number (c->gainDb.load()));
            v.add (number (c->fadeIn));
            v.add (number (c->fadeOut));
            v.add (number (c->inPoint));
            v.add (c->outPoint > 0.0 ? number (c->outPoint) : juce::String());
            v.add (c->loop ? "oui" : "non");
            v.add (c->follow == AudioCue::Follow::autoContinue ? "auto-continue" : c->follow == AudioCue::Follow::autoFollow ? "auto-follow" : "aucun");
            juce::String snap;
            for (auto& s : session.snapshots) if (s.id == c->snapshotId) snap = s.name;
            v.add (snap);
            v.add ("#" + c->colour.toDisplayString (false));
            v.add (c->hotkey);
            v.add (c->notes);
            juce::StringArray q;
            for (auto& x : v) q.add (csvQuote (x, sep));
            out << q.joinIntoString (juce::String::charToString (sep)) << "\r\n";
        }
        if (! f.replaceWithText (out, false, false, "\r\n")) { error = f.getFullPathName(); return false; }
        return true;
    }

    int AudioPlayer::importCsv (const juce::File& f, bool replace, juce::StringArray& warnings)
    {
        auto text = f.loadFileAsString();
        if (text.isEmpty()) return -1;
        if (text.startsWith (juce::String (juce::CharPointer_UTF8 ("\xef\xbb\xbf")))) text = text.substring (1);
        // séparateur : celui qui revient le plus dans la 1re ligne
        const auto first = text.upToFirstOccurrenceOf ("\n", false, false);
        juce::juce_wchar sep = ';';
        int best = -1;
        for (auto cand : { (juce::juce_wchar) ';', (juce::juce_wchar) ',', (juce::juce_wchar) '\t' })
        {
            int k = 0;
            for (auto ch : first) if (ch == cand) ++k;
            if (k > best) { best = k; sep = cand; }
        }
        auto rows = csvParse (text, sep);
        if (rows.size() < 1) return -1;

        // en-têtes (sinon ordre de colonnes de BAL)
        std::array<int, 16> col;
        col.fill (-1);
        int known = 0;
        for (int i = 0; i < rows[0].size(); ++i)
            if (const int c = columnFor (rows[0][i]); c >= 0 && col[(size_t) c] < 0) { col[(size_t) c] = i; ++known; }
        size_t start = 1;
        if (known < 2) { for (int i = 0; i < 16; ++i) col[(size_t) i] = i; start = 0; }
        if (col[1] < 0 && col[2] < 0) return -1;

        auto get = [&] (const juce::StringArray& r, int c) { return col[(size_t) c] >= 0 ? r[col[(size_t) c]].trim() : juce::String(); };

        if (replace)
        {
            stopAll (0.0);
            cues.clear();
            standby = 0;
        }
        const auto dir = f.getParentDirectory();
        const auto sessionDir = session.currentFile.getParentDirectory();
        int imported = 0;
        for (size_t ri = start; ri < rows.size(); ++ri)
        {
            const auto& r = rows[ri];
            const auto name = get (r, 1), path = get (r, 2);
            if (name.isEmpty() && path.isEmpty()) continue;
            auto c = std::make_shared<AudioCue>();
            if (path.isNotEmpty())
            {
                juce::File file = juce::File::isAbsolutePath (path) ? juce::File (path) : dir.getChildFile (path);
                if (! file.existsAsFile() && ! juce::File::isAbsolutePath (path) && sessionDir.isDirectory())
                    if (auto alt = sessionDir.getChildFile (path); alt.existsAsFile()) file = alt;
                if (! file.existsAsFile())
                    warnings.add (juce::String (juce::CharPointer_UTF8 ("Ligne ")) + juce::String ((int) ri + 1) + " : "
                                  + juce::String (juce::CharPointer_UTF8 ("fichier introuvable ")) + path);
                c->file = file;
            }
            c->name = name.isNotEmpty() ? name : c->file.getFileNameWithoutExtension();
            const auto engs = session.getEngines();
            if (! engs.empty()) c->engineId = engs.front()->getId();
            for (auto* e : engs) if (e->name.equalsIgnoreCase (get (r, 3))) c->engineId = e->getId();
            if (auto o = get (r, 4); o.isNotEmpty())
            {
                c->outputs.clear();
                for (auto& t : juce::StringArray::fromTokens (o.replace (",", " ").replace ("+", " "), " ", ""))
                {
                    if (t.contains ("-"))
                    {
                        const int a = t.upToFirstOccurrenceOf ("-", false, false).getIntValue(), b = t.fromFirstOccurrenceOf ("-", false, false).getIntValue();
                        for (int k = a; k <= b && k - a < 64; ++k) if (k > 0) c->outputs.add (k - 1);
                    }
                    else if (t.getIntValue() > 0) c->outputs.add (t.getIntValue() - 1);
                }
                if (c->outputs.isEmpty()) c->outputs = { 0, 1 };
            }
            if (auto v = get (r, 5); v.isNotEmpty()) c->gainDb.store ((float) juce::jlimit (-60.0, 12.0, parseNumber (v)));
            if (auto v = get (r, 6); v.isNotEmpty()) c->fadeIn = juce::jlimit (0.0, 60.0, parseNumber (v));
            if (auto v = get (r, 7); v.isNotEmpty()) c->fadeOut = juce::jlimit (0.0, 60.0, parseNumber (v));
            if (auto v = get (r, 8); v.isNotEmpty()) c->inPoint = juce::jmax (0.0, parseNumber (v));
            if (auto v = get (r, 9); v.isNotEmpty()) c->outPoint = juce::jmax (0.0, parseNumber (v));
            const auto lp = normaliseHeader (get (r, 10));
            c->loop = lp == "oui" || lp == "yes" || lp == "1" || lp == "x" || lp == "true" || lp == "vrai";
            const auto fo = normaliseHeader (get (r, 11));
            c->follow = fo.contains ("continue") ? AudioCue::Follow::autoContinue : fo.contains ("follow") || fo.contains ("suivant") ? AudioCue::Follow::autoFollow : AudioCue::Follow::none;
            if (auto sn = get (r, 12); sn.isNotEmpty())
            {
                for (auto& s : session.snapshots) if (s.name.equalsIgnoreCase (sn)) c->snapshotId = s.id;
                if (c->snapshotId == 0 && sn.getIntValue() > 0 && sn.getIntValue() <= (int) session.snapshots.size() && sn.containsOnly ("0123456789"))
                    c->snapshotId = session.snapshots[(size_t) sn.getIntValue() - 1].id;
                if (c->snapshotId == 0) warnings.add (juce::String (juce::CharPointer_UTF8 ("Ligne ")) + juce::String ((int) ri + 1) + " : snapshot inconnu " + sn);
            }
            if (auto col_ = get (r, 13); col_.isNotEmpty()) c->colour = juce::Colour::fromString ("ff" + col_.retainCharacters ("0123456789abcdefABCDEF").getLastCharacters (6));
            else c->colour = juce::Colour (0xff4fc3f7);
            c->hotkey = get (r, 14);
            c->notes = col[15] >= 0 ? r[col[15]].trim() : juce::String();
            cues.push_back (c);
            if (c->file.existsAsFile()) loadAsync (c);
            else c->loadError = "introuvable";
            ++imported;
        }
        session.markDirty();
        sendChangeMessage();
        return imported;
    }
}
