#include "AudioPlayer.h"
#include "../Plugins/DspCommon.h"
#include "Session.h"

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
        m->head.setSize (m->numChannels, (int) m->headLength);
        reader->read (&m->head, 0, (int) m->headLength, m->headStart, true, true);
        if (m->length > m->headLength)
        {
            m->threadRef = thread;
            m->stream = std::make_unique<juce::BufferingAudioReader> (reader.release(), *thread, (int) (m->sampleRate * 10.0));
            m->stream->setReadTimeout (0); // jamais bloquant dans le thread audio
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
                juce::FloatVectorOperations::copy (dest[c], head.getReadPointer (juce::jmin (c, numChannels - 1), (int) (start - headStart)), k);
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
        {
            juce::StringArray f;
            for (auto x : { (float) fx.eqOn, fx.hpfHz, fx.lowDb, fx.midDb, fx.highDb, fx.midHz, (float) fx.compOn,
                            fx.threshDb, fx.ratio, fx.attackMs, fx.releaseMs, fx.makeupDb })
                f.add (juce::String (x, 3));
            v.setProperty ("fx", f.joinIntoString (","), nullptr);
        }
        return v;
    }

    std::shared_ptr<AudioCue> AudioCue::fromValueTree (const juce::ValueTree& v)
    {
        auto c = std::make_shared<AudioCue>();
        c->id = v.getProperty ("id", c->id);
        bumpObjectIdAbove (c->id);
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
        {
            auto f = juce::StringArray::fromTokens (v["fx"].toString(), ",", "");
            if (f.size() >= 12)
            {
                c->fx.eqOn = f[0].getFloatValue() > 0.5f; c->fx.hpfHz = f[1].getFloatValue(); c->fx.lowDb = f[2].getFloatValue();
                c->fx.midDb = f[3].getFloatValue(); c->fx.highDb = f[4].getFloatValue(); c->fx.midHz = f[5].getFloatValue();
                c->fx.compOn = f[6].getFloatValue() > 0.5f; c->fx.threshDb = f[7].getFloatValue(); c->fx.ratio = f[8].getFloatValue();
                c->fx.attackMs = f[9].getFloatValue(); c->fx.releaseMs = f[10].getFloatValue(); c->fx.makeupDb = f[11].getFloatValue();
            }
        }
        return c;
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

    void AudioPlayer::reload (AudioCue& c)
    {
        for (auto& x : cues) if (x.get() == &c) { loadAsync (x); return; }
        for (auto& x : pads) if (x.get() == &c) { loadAsync (x); return; }
    }

    std::shared_ptr<AudioCue> AudioPlayer::addCue (const juce::File& f, int insertIndex)
    {
        auto c = std::make_shared<AudioCue>();
        c->file = f;
        c->name = f.getFileNameWithoutExtension();
        if (auto engines = session.getEngines(); ! engines.empty()) c->engineId = engines.front()->getId();
        static const juce::uint32 palette[] = { 0xff4fc3f7, 0xff81c784, 0xffffb74d, 0xffba68c8, 0xffe57373, 0xff4db6ac, 0xfffff176, 0xff90a4ae };
        c->colour = juce::Colour (palette[(cues.size()) % 8]);
        if (insertIndex < 0 || insertIndex > (int) cues.size()) cues.push_back (c);
        else cues.insert (cues.begin() + insertIndex, c);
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
        c->colour = juce::Colour::fromHSV ((float) i / numPads, 0.55f, 0.9f, 1.0f);
        pads[(size_t) i] = c;
        loadAsync (c);
        session.markDirty();
        sendChangeMessage();
        return c;
    }

    void AudioPlayer::removeCue (int cueId)
    {
        stopCue (cueId, false);
        for (size_t i = 0; i < cues.size(); ++i)
            if (cues[i]->id == cueId)
            {
                cues.erase (cues.begin() + (long) i);
                if (standby > (int) i) --standby;
                standby = juce::jlimit (0, (int) cues.size(), standby);
                break;
            }
        for (auto& p : pads) if (p && p->id == cueId) p.reset();
        session.markDirty();
        sendChangeMessage();
    }

    void AudioPlayer::moveCue (int from, int to)
    {
        if (! juce::isPositiveAndBelow (from, (int) cues.size())) return;
        to = juce::jlimit (0, (int) cues.size() - 1, to);
        auto c = cues[(size_t) from];
        cues.erase (cues.begin() + from);
        cues.insert (cues.begin() + to, c);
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
        v->cue = cue;
        v->startSample = cue->inSample();
        v->endSample = cue->outSample();
        v->srcPos = v->startSample;
        v->engineId = engine->getId();
        v->in.setSize (maxRackChannels, 8 * 512 + 64);
        v->out.setSize (maxRackChannels, 512);
        const double sr = juce::jmax (8000.0, engine->getSampleRate());
        v->fadeInSamples = juce::jmax (64, (int) (cue->fadeIn * sr));
        v->envStep = 1.0f / (float) v->fadeInSamples;
        for (int c = 0; c < maxRackChannels; ++c)
            v->outMap[(size_t) c] = cue->outputs.isEmpty() ? c : cue->outputs[c % cue->outputs.size()];
        v->media->prime();

        voices.modify ([&] (auto& l) { if ((int) l.size() < maxVoices) l.push_back (v); });
    }

    void AudioPlayer::playCue (int cueId)
    {
        auto cue = findCue (cueId);
        if (cue == nullptr) return;
        if (cue->snapshotId != 0) session.recallSnapshotById (cue->snapshotId);
        if (auto existing = findVoice (cueId)) existing->stopRequestSamples.store (256); // relance propre
        startVoice (cue);
        sendChangeMessage();
    }

    void AudioPlayer::stopCue (int cueId, bool withFade)
    {
        auto cue = findCue (cueId);
        for (auto& v : voices.get())
            if (v && v->cue->id == cueId)
            {
                auto* e = session.findEngine (v->engineId);
                const double sr = e ? e->getSampleRate() : 48000.0;
                const double fade = withFade && cue ? juce::jmax (0.01, cue->fadeOut) : 0.01;
                v->stopRequestSamples.store (juce::jmax (64, (int) (fade * sr)));
            }
    }

    void AudioPlayer::stopAll (double fadeSeconds)
    {
        for (auto& v : voices.get())
            if (v)
            {
                auto* e = session.findEngine (v->engineId);
                const double sr = e ? e->getSampleRate() : 48000.0;
                v->stopRequestSamples.store (juce::jmax (64, (int) (fadeSeconds * sr)));
            }
    }

    void AudioPlayer::go()
    {
        if (! juce::isPositiveAndBelow (standby, (int) cues.size())) return;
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

    bool AudioPlayer::isPlaying (int cueId) const { return findVoice (cueId) != nullptr; }

    double AudioPlayer::getPositionSeconds (int cueId) const
    {
        if (auto v = findVoice (cueId)) return v->positionSeconds.load();
        return 0.0;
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
    void AudioPlayer::processCueFx (Voice& v, int nch, int n, double sr)
    {
        const auto fx = v.cue->fx;   // copie (réglée depuis l'interface)
        const bool eqChanged = ! v.fxInit || v.fxRate != sr || fx.hpfHz != v.fxState.hpfHz || fx.lowDb != v.fxState.lowDb
                               || fx.midDb != v.fxState.midDb || fx.highDb != v.fxState.highDb || fx.midHz != v.fxState.midHz;
        if (eqChanged)
        {
            const dsp::BiquadCoeffs c[4] = {
                fx.hpfHz > 21.0f ? dsp::makeCoeffs (dsp::FilterType::lowCut, sr, fx.hpfHz, 0.707, 0.0) : dsp::BiquadCoeffs(),
                dsp::makeCoeffs (dsp::FilterType::lowShelf, sr, 150.0, 0.707, fx.lowDb),
                dsp::makeCoeffs (dsp::FilterType::bell, sr, fx.midHz, 0.9, fx.midDb),
                dsp::makeCoeffs (dsp::FilterType::highShelf, sr, 6000.0, 0.707, fx.highDb) };
            for (auto& ch : v.eq)
                for (int k = 0; k < 4; ++k) { auto& b = ch[(size_t) k]; b.b0 = c[k].b0; b.b1 = c[k].b1; b.b2 = c[k].b2; b.a1 = c[k].a1; b.a2 = c[k].a2; }
            v.fxState = fx; v.fxRate = sr; v.fxInit = true;
        }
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
                }
            }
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
                const double target = dsp::compressorGainDb ((float) inDb, fx.threshDb, juce::jmax (1.0f, fx.ratio), 6.0f);
                const double coef = target < v.compGrDb ? att : rel;
                v.compGrDb = target + coef * (v.compGrDb - target);
                const float g = (float) std::pow (10.0, v.compGrDb / 20.0) * makeup;
                for (int c = 0; c < nch; ++c) v.out.getWritePointer (c)[i] *= g;
            }
        }
    }

    void AudioPlayer::renderVoice (Voice& v, float* const* out, int numOut, int n, double sr)
    {
        auto& media = *v.media;
        const int nch = media.numChannels;
        const double ratio = media.sampleRate / sr;
        const bool resample = std::abs (ratio - 1.0) > 1.0e-9;
        const float cueGain = dbToGain (v.cue->gainDb.load (std::memory_order_relaxed));
        const bool loop = v.cue->loop;

        int done = 0;
        while (done < n)
        {
            const int chunk = juce::jmin (512, n - done);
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

            v.srcPos += consumed;
            if (loop && v.srcPos >= v.endSample) { v.srcPos = v.startSample + (v.srcPos - v.startSample) % loopLen; media.prime(); }
            if (v.srcPos < media.headStart + (juce::int64) (media.sampleRate * 2.0)) media.prime();

            // enveloppe (fondus) + mixage vers les sorties
            const int stopReq = v.stopRequestSamples.exchange (-1);
            if (stopReq >= 0 && ! v.fadingOut) { v.fadingOut = true; v.envStep = -juce::jmax (v.env, 1.0e-3f) / (float) stopReq; }

            float peak = 0.0f;
            for (int i = 0; i < chunk; ++i)
            {
                v.env = juce::jlimit (0.0f, 1.0f, v.env + v.envStep);
                const float g = v.env * cueGain;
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
                        const int o = v.outMap[(size_t) c];
                        if (juce::isPositiveAndBelow (o, numOut) && out[o] != nullptr) out[o][done + i] += s;
                    }
                }
            }
            if (v.envStep > 0.0f && v.env >= 1.0f) v.envStep = 0.0f;
            v.level.store (juce::jmax (v.level.load (std::memory_order_relaxed), peak), std::memory_order_relaxed);

            done += chunk;
            if (v.fadingOut && v.env <= 0.0f) { v.finished.store (true); return; }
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
            if (l.engineId == engineId || l.engineId == 0)
            {
                l.engineId = engineId;
                const float old = l.load.load (std::memory_order_relaxed);
                l.load.store (load > old ? 0.5f * (old + load) : 0.97f * old + 0.03f * load, std::memory_order_relaxed);
                break;
            }
    }

    void AudioPlayer::timerCallback()
    {
        std::vector<std::shared_ptr<Voice>> ended;
        for (auto& v : voices.get())
            if (v && v->finished.load()) ended.push_back (v);
        if (! ended.empty())
            voices.modify ([&] (auto& l)
            {
                l.erase (std::remove_if (l.begin(), l.end(), [] (auto& v) { return v == nullptr || v->finished.load(); }), l.end());
            });
        bool changed = ! ended.empty();
        for (auto& v : ended)
        {
            // enchaînement automatique à la fin naturelle d'un cue de la liste
            if (! v->fadingOut && v->cue->follow == AudioCue::Follow::autoFollow && v->cue->padIndex < 0)
                for (size_t i = 0; i + 1 < cues.size(); ++i)
                    if (cues[i]->id == v->cue->id)
                    {
                        standby = (int) i + 1;
                        go();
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

    juce::ValueTree AudioPlayer::toValueTree() const
    {
        juce::ValueTree v ("PLAYER");
        v.setProperty ("standby", standby, nullptr);
        const auto baseDir = session.currentFile.getParentDirectory();
        auto add = [&] (const AudioCue& c)
        {
            auto t = c.toValueTree();
            if (session.currentFile != juce::File())   // chemin relatif : la session peut être déplacée avec ses sons
                t.setProperty ("rel", c.file.getRelativePathFrom (baseDir).replaceCharacter ('\\', '/'), nullptr);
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
            if (! cue->file.existsAsFile() && baseDir.isDirectory())
            {
                // session déplacée avec ses fichiers : chemin relatif, puis à côté de la session, puis dans « Audio »
                const auto name = cue->file.getFileName().isNotEmpty() ? cue->file.getFileName()
                                                                         : juce::File (c["rel"].toString()).getFileName();
                for (auto alt : { baseDir.getChildFile (c["rel"].toString()), baseDir.getChildFile (name), baseDir.getChildFile ("Audio").getChildFile (name) })
                    if (alt.existsAsFile()) { cue->file = alt; break; }
            }
            if (session.findEngine (cue->engineId) && session.findEngine (cue->engineId)->getId() != cue->engineId)
                cue->engineId = session.findEngine (cue->engineId)->getId();
            if (cue->padIndex >= 0 && cue->padIndex < numPads) pads[(size_t) cue->padIndex] = cue;
            else cues.push_back (cue);
            loadAsync (cue);
        }
        standby = juce::jlimit (0, (int) cues.size(), (int) v.getProperty ("standby", 0));
        sendChangeMessage();
    }
}
