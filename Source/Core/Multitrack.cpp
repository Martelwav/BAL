#include "Multitrack.h"
#include "Session.h"

namespace bal
{
    namespace
    {
        const float zeros[8192] = {};

        juce::String sanitise (juce::String s)
        {
            s = s.trim();
            for (auto c : juce::String ("\\/:*?\"<>|"))
                s = s.replaceCharacter (c, '_');
            return s.isEmpty() ? juce::String ("Piste") : s;
        }

        int trackNumberFromFile (const juce::File& f)
        {
            const auto n = f.getFileNameWithoutExtension().upToFirstOccurrenceOf (" ", false, false).trim();
            return n.containsOnly ("0123456789") && n.isNotEmpty() ? n.getIntValue() : -1;
        }
    }

    MultitrackRecorder::MultitrackRecorder (Session& s) : session (s)
    {
        formats.registerBasicFormats();
        folder = defaultFolder();
        for (int i = 0; i < maxTracks; ++i)
        {
            tracks[(size_t) i].name = defaultTrackName (i);
            tracks[(size_t) i].input = i;
            tracks[(size_t) i].output = i;
        }
        diskThread.startThread (juce::Thread::Priority::high);
        startTimerHz (10);
    }

    MultitrackRecorder::~MultitrackRecorder()
    {
        stopTimer();
        alive.reset();
        jobs.removeAllJobs (true, 4000);
        stop();
        diskThread.stopThread (3000);
    }

    juce::File MultitrackRecorder::defaultFolder()
    {
        return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("BAL").getChildFile ("Multipistes");
    }

    void MultitrackRecorder::setNumTracks (int n)
    {
        numTracks = juce::jlimit (1, maxTracks, n);
        sendChangeMessage();
    }

    //==========================================================================
    void MultitrackRecorder::waitForCallback()
    {
        const auto end = juce::Time::getMillisecondCounter() + 500;
        while (inCallback.load() != 0 && juce::Time::getMillisecondCounter() < end)
            std::this_thread::yield();
    }

    bool MultitrackRecorder::startRecording (juce::String& error)
    {
        stop();
        auto* engine = session.findEngine (engineId);
        auto* dev = engine != nullptr ? engine->getDeviceManager().getCurrentAudioDevice() : nullptr;
        if (dev == nullptr) { error = BAL_TR ("Aucune carte son ouverte sur ce moteur (Réglages > Audio)."); return false; }
        return startRecordingWith (dev->getCurrentSampleRate(), engine->getNumInputChannels(), error);
    }

    bool MultitrackRecorder::startRecordingWith (double sr, int numIn, juce::String& error)
    {
        stop();
        auto r = std::make_unique<Recording>();
        r->sampleRate = sr;
        const auto stamp = juce::Time::getCurrentTime().formatted ("%Y-%m-%d %Hh%M");
        currentTake = folder.getChildFile (sanitise (stamp + (takeName.trim().isNotEmpty() ? " " + takeName.trim() : juce::String())));
        if (currentTake.exists()) currentTake = currentTake.getNonexistentSibling();
        // échec en cours de préparation : fichiers fermés puis dossier de la prise retiré (pas de prise vide)
        auto abandon = [&] { r.reset(); currentTake.deleteRecursively(); currentTake = juce::File(); return false; };
        if (! currentTake.createDirectory()) { error = BAL_TR ("Impossible de créer le dossier ") + currentTake.getFullPathName(); return false; }

        juce::WavAudioFormat wav;
        juce::String info;
        info << juce::String::fromUTF8 ("BAL — La Boite A Live — prise multipiste\r\n") << stamp << juce::String::fromUTF8 ("  ·  ") << sr << juce::String::fromUTF8 (" Hz  ·  ") << bitDepth << " bits\r\n\r\n";
        int armed = 0;
        for (int i = 0; i < numTracks; ++i)
        {
            auto& t = tracks[(size_t) i];
            if (! t.armed) continue;
            ++armed;
            const auto nm = t.name.trim().isNotEmpty() ? t.name.trim() : defaultTrackName (i);
            auto f = currentTake.getChildFile (juce::String (i + 1).paddedLeft ('0', 2) + " - " + sanitise (nm) + ".wav");
            auto os = std::make_unique<juce::FileOutputStream> (f);
            if (! os->openedOk()) { error = BAL_TR ("Écriture impossible : ") + f.getFullPathName(); return abandon(); }

            juce::StringPairArray meta;
            meta.set (juce::WavAudioFormat::riffInfoTitle, nm);                         // INFO / INAM : nom de piste
            meta.set (juce::WavAudioFormat::bwavDescription, "BAL piste " + juce::String (i + 1) + " : " + nm);
            meta.set (juce::WavAudioFormat::bwavOriginator, "BAL La Boite A Live");
            meta.set (juce::WavAudioFormat::bwavOriginationDate, juce::Time::getCurrentTime().formatted ("%Y-%m-%d"));
            meta.set (juce::WavAudioFormat::bwavOriginationTime, juce::Time::getCurrentTime().formatted ("%H:%M:%S"));
            meta.set (juce::WavAudioFormat::riffInfoSoftware, "BAL " BAL_VERSION_STRING);

           JUCE_BEGIN_IGNORE_WARNINGS_GCC_LIKE ("-Wdeprecated-declarations")
           JUCE_BEGIN_IGNORE_WARNINGS_MSVC (4996)
            std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (os.get(), sr, 1, bitDepth, meta, 0));
           JUCE_END_IGNORE_WARNINGS_MSVC
           JUCE_END_IGNORE_WARNINGS_GCC_LIKE
            if (w == nullptr) { error = BAL_TR ("Format WAV refusé (") + juce::String (bitDepth) + " bits)"; return abandon(); }
            os.release();   // appartient maintenant au writer
            r->writers.push_back (std::make_unique<juce::AudioFormatWriter::ThreadedWriter> (w.release(), diskThread, (int) (sr * 8)));
            // en-tête WAV réécrit toutes les 5 s : après une coupure de courant, la prise reste lisible
            r->writers.back()->setFlushInterval ((int) (sr * 5.0));
            r->inputs.push_back (t.input < numIn ? t.input : -1);
            info << juce::String (i + 1).paddedLeft ('0', 2) << "  " << nm << BAL_TR ("  <-  entrée ") << (t.input + 1) << "\r\n";
        }
        if (armed == 0) { error = BAL_TR ("Aucune piste armée (bouton REC des pistes)."); return abandon(); }
        currentTake.getChildFile ("BAL - prise.txt").replaceWithText (info);

        rate.store (sr);
        position.store (0);
        droppedBlocks.store (0);
        overview.clear();
        markers.clear();
        loopOn.store (false);
        peakFifo.reset();
        binPeak = 0.0f; binSamples = 0;
        recOwned = std::move (r);
        rec.store (recOwned.get());
        state.store (State::recording);
        sendChangeMessage();
        return true;
    }

    namespace
    {
        /** Lecteur d'un seul canal d'un fichier multicanal (les autres canaux ne sont pas copiés). */
        class ChannelPickReader : public juce::AudioFormatReader
        {
        public:
            ChannelPickReader (juce::AudioFormatReader* src, int ch)
                : juce::AudioFormatReader (nullptr, src->getFormatName()), source (src), channel (ch)
            {
                sampleRate = src->sampleRate; bitsPerSample = src->bitsPerSample; lengthInSamples = src->lengthInSamples;
                numChannels = 1; usesFloatingPointData = src->usesFloatingPointData;
                ptrs.resize ((size_t) juce::jmax (1, (int) src->numChannels), nullptr);
            }
            bool readSamples (int* const* dest, int numDest, int startOffset, juce::int64 startSample, int num) override
            {
                if (numDest < 1 || dest[0] == nullptr) return true;
                std::fill (ptrs.begin(), ptrs.end(), nullptr);
                ptrs[(size_t) channel] = dest[0] + startOffset;
                return source->readSamples (ptrs.data(), (int) ptrs.size(), 0, startSample, num);
            }
        private:
            std::unique_ptr<juce::AudioFormatReader> source;
            int channel;
            std::vector<int*> ptrs;
        };
    }

    bool MultitrackRecorder::isAudioFile (const juce::File& f)
    {
        return f.existsAsFile() && f.hasFileExtension ("wav;wave;bwf;aif;aiff;flac;ogg;mp3");
    }

    bool MultitrackRecorder::startPlayback (const juce::File& take, juce::String& error)
    {
        auto files = takeFiles (take);
        if (files.isEmpty()) { error = BAL_TR ("Aucun fichier audio dans ") + take.getFullPathName(); return false; }
        std::vector<Source> sources;
        int next = 0;
        for (auto& f : files)
        {
            const int num = trackNumberFromFile (f);
            const int idx = num > 0 ? num - 1 : next;
            if (idx >= maxTracks) continue;
            sources.push_back ({ idx, f, 0 });
            next = idx + 1;
        }
        playingAssigned = false;
        if (! startPlaybackSources (sources, take, error)) return false;
        for (auto& src : sources) tracks[(size_t) src.track].name = readTrackName (src.file);
        return true;
    }

    bool MultitrackRecorder::startPlaybackAssigned (juce::String& error)
    {
        std::vector<Source> sources;
        juce::Array<juce::File> files;
        for (int i = 0; i < maxTracks; ++i)
            if (assigned[(size_t) i].file.existsAsFile())
            {
                sources.push_back ({ i, assigned[(size_t) i].file, assigned[(size_t) i].channel });
                files.addIfNotAlreadyThere (assigned[(size_t) i].file);
            }
        if (sources.empty()) { error = BAL_TR ("Aucun fichier glissé sur les pistes (ou fichiers introuvables)."); return false; }
        // dossier de référence (marqueurs) : celui du premier fichier
        playingAssigned = true;
        if (! startPlaybackSources (sources, files[0].getParentDirectory(), error)) { playingAssigned = false; return false; }
        return true;
    }

    bool MultitrackRecorder::startPlaybackSources (const std::vector<Source>& sources, const juce::File& take, juce::String& error)
    {
        stop();
        auto* engine = session.findEngine (engineId);
        const double engineRate = engine != nullptr ? engine->getSampleRate() : 48000.0;

        auto p = std::make_unique<Playback>();
        juce::Array<juce::File> files;
        bool mixedRates = false;
        for (auto& src : sources)
        {
            if (src.track >= maxTracks) continue;
            std::unique_ptr<juce::AudioFormatReader> raw (formats.createReaderFor (src.file));
            if (raw == nullptr || src.channel >= (int) raw->numChannels) continue;
            if (! p->readers.empty() && std::abs (raw->sampleRate - p->sampleRate) > 1.0) mixedRates = true;
            p->sampleRate = raw->sampleRate;
            p->length = juce::jmax (p->length, raw->lengthInSamples);
            juce::AudioFormatReader* one = raw->numChannels > 1 ? new ChannelPickReader (raw.release(), src.channel) : raw.release();
            auto* buffered = new juce::BufferingAudioReader (one, diskThread, (int) (p->sampleRate * 6));
            buffered->setReadTimeout (400);
            float* d[1] = { p->scratch.getWritePointer (0) };
            buffered->read (d, 1, 0, 2048);          // amorce le tampon
            buffered->setReadTimeout (0);            // ensuite : jamais d'attente sur le thread audio
            p->readers.emplace_back (buffered);
            p->trackIndex.push_back (src.track);
            p->files.push_back (src.file);
            p->channels.push_back (src.channel);
            files.addIfNotAlreadyThere (src.file);
            numTracks = juce::jmax (numTracks, src.track + 1);
        }
        if (p->readers.empty()) { error = BAL_TR ("Fichiers illisibles dans ") + take.getFullPathName(); return false; }
        if (mixedRates)
            lastError = BAL_TR ("Attention : les fichiers n'ont pas tous la même fréquence d'échantillonnage.");
        else if (std::abs (p->sampleRate - engineRate) > 1.0)
            lastError = BAL_TR ("Attention : prise à ") + juce::String (p->sampleRate) + BAL_TR (" Hz, moteur à ") + juce::String (engineRate) + " Hz.";
        else lastError = {};

        currentTake = take;
        rate.store (p->sampleRate);
        loopStartSmp.store ((juce::int64) (loopStartS * p->sampleRate));   // boucle choisie avec une autre fréquence
        loopEndSmp.store ((juce::int64) (loopEndS * p->sampleRate));
        {
            // départ au point choisi sur la forme d'onde (0 s s'il est au-delà de la fin)
            const auto start = (juce::int64) (startPoint * p->sampleRate);
            position.store (start >= 0 && start < p->length ? start : 0);
        }
        pendingLocate.store (-1);
        p->loopHeads.resize (p->readers.size());
        p->interp.resize (p->readers.size());
        playEngineRate.store (engineRate);
        if (std::abs (p->sampleRate - engineRate) > 1.0 && ! mixedRates)
            lastError = BAL_TR ("Fichiers à ") + juce::String (p->sampleRate / 1000.0, 1) + BAL_TR (" kHz, moteur à ") + juce::String (engineRate / 1000.0, 1)
                      + BAL_TR (" kHz : rééchantillonnés à la lecture.");
        if (p->sampleRate / juce::jmax (1000.0, engineRate) > 4.0)
            lastError = BAL_TR ("Fréquence des fichiers plus de 4 fois celle du moteur : lecture impossible sans changer la fréquence du moteur.");
        playOwned = std::move (p);
        loadMarkers (take);
        buildOverviewAsync (take, files);
        if (loopOn.load()) loadLoopHeads();
        play.store (playOwned.get());
        state.store (State::playing);
        sendChangeMessage();
        return true;
    }

    bool MultitrackRecorder::hasAssignedFiles() const { return numAssignedFiles() > 0; }
    int MultitrackRecorder::numAssignedFiles() const
    {
        int n = 0;
        for (auto& a : assigned) if (a.file != juce::File()) ++n;
        return n;
    }
    void MultitrackRecorder::resetToDefaults()
    {
        stop();
        for (auto& a : assigned) a = {};
        numTracks = 32;
        for (int i = 0; i < maxTracks; ++i)
        {
            auto& t = tracks[(size_t) i];
            t.name = defaultTrackName (i);
            t.input = i;
            t.output = i;
            t.extraOutputs.store (0);
            t.armed = true; t.mute = false; t.solo = false;
        }
        markers.clear();
        loopOn.store (false);
        loopStartS = loopEndS = 0.0;
        loopStartSmp.store (0); loopEndSmp.store (0);
        selectedTrack = -1; trackOverviewTrack = -1; trackOverview.clear();
        overview.clear();
        currentTake = juce::File();
        lastRecorded = juce::File();
        takeName = {};
        startPoint = 0.0;
        position.store (0);
        playingAssigned = false;
        sendChangeMessage();
    }

    void MultitrackRecorder::clearAssignedFiles()
    {
        for (auto& a : assigned) a = {};
        sendChangeMessage();
    }

    int MultitrackRecorder::assignFiles (const juce::StringArray& paths, int firstTrack, juce::StringArray& skipped)
    {
        // dossiers : leurs fichiers audio, triés par numéro de piste puis par nom
        juce::Array<juce::File> list;
        for (auto& path : paths)
        {
            const juce::File f (path);
            if (f.isDirectory())
            {
                auto inside = f.findChildFiles (juce::File::findFiles, false);
                inside.removeIf ([] (const juce::File& x) { return ! isAudioFile (x); });
                std::sort (inside.begin(), inside.end(), [] (const juce::File& a, const juce::File& b)
                {
                    const int na = trackNumberFromFile (a), nb = trackNumberFromFile (b);
                    if (na != nb) return (na < 0 ? 1 << 20 : na) < (nb < 0 ? 1 << 20 : nb);
                    return a.getFileName().compareNatural (b.getFileName()) < 0;
                });
                list.addArray (inside);
            }
            else if (isAudioFile (f)) list.add (f);
            else if (f.existsAsFile()) skipped.add (f.getFileName());
        }
        int t = juce::jlimit (0, maxTracks - 1, firstTrack), filled = 0;
        for (auto& f : list)
        {
            if (t >= maxTracks) { skipped.add (f.getFileName()); continue; }
            std::unique_ptr<juce::AudioFormatReader> rd (formats.createReaderFor (f));
            if (rd == nullptr) { skipped.add (f.getFileName()); continue; }
            const int nch = juce::jmax (1, (int) rd->numChannels);
            auto base = readTrackName (f);
            if (base == f.getFileNameWithoutExtension())   // « 03 - Basse » -> « Basse »
            {
                const auto lead = base.upToFirstOccurrenceOf (" ", false, false);
                if (lead.containsOnly ("0123456789") && lead.isNotEmpty())
                    base = base.fromFirstOccurrenceOf (" ", false, false).trimCharactersAtStart (" -_.").trim();
                if (base.isEmpty()) base = f.getFileNameWithoutExtension();
            }
            for (int c = 0; c < nch && t < maxTracks; ++c, ++t, ++filled)
            {
                assigned[(size_t) t] = { f, c };
                tracks[(size_t) t].name = nch == 1 ? base : base + (nch == 2 ? (c == 0 ? " L" : " R") : " " + juce::String (c + 1));
            }
        }
        if (filled > 0) numTracks = juce::jmax (numTracks, t);
        sendChangeMessage();
        return filled;
    }

    void MultitrackRecorder::stop()
    {
        const auto was = state.exchange (State::stopped);
        rec.store (nullptr);
        play.store (nullptr);
        waitForCallback();
        if (recOwned != nullptr)
        {
            recOwned.reset();          // les ThreadedWriter vident leur tampon et ferment les fichiers
            lastRecorded = currentTake;
            timerCallback();           // vide les dernières crêtes de l'aperçu
            if (! overview.empty())
                currentTake.getChildFile ("BAL - apercu.bin").replaceWithData (overview.data(), overview.size() * sizeof (float));
            saveMarkers();
        }
        if (was == State::playing) startPoint = getPositionSeconds();
        else if (was == State::recording) startPoint = 0.0;
        playOwned.reset();
        for (auto& t : tracks) t.level.store (0.0f);
        if (was != State::stopped) sendChangeMessage();
    }

    double MultitrackRecorder::getPositionSeconds() const   { return (double) position.load() / juce::jmax (1.0, rate.load()); }
    double MultitrackRecorder::getTakeLengthSeconds() const
    {
        if (auto* p = playOwned.get()) return (double) p->length / juce::jmax (1.0, p->sampleRate);
        return getPositionSeconds();
    }
    void MultitrackRecorder::locate (double s)
    {
        s = juce::jmax (0.0, s);
        if (state.load() == State::stopped)
        {
            // à l'arrêt : le curseur se place et la prochaine lecture partira de là
            startPoint = s;
            position.store ((juce::int64) (s * rate.load()));
            sendChangeMessage();
            return;
        }
        pendingLocate.store ((juce::int64) (s * rate.load()));
    }

    juce::File MultitrackRecorder::fileForTrack (int t, int& channel) const
    {
        channel = 0;
        if (! juce::isPositiveAndBelow (t, maxTracks)) return {};
        if (auto& a = assigned[(size_t) t]; a.file.existsAsFile()) { channel = a.channel; return a.file; }
        for (auto take : { currentTake, lastRecorded })
            if (take.isDirectory())
                for (auto& f : takeFiles (take))
                    if (trackNumberFromFile (f) == t + 1) return f;
        return {};
    }

    void MultitrackRecorder::selectTrack (int t)
    {
        if (t == selectedTrack) return;
        selectedTrack = juce::isPositiveAndBelow (t, maxTracks) ? t : -1;
        trackOverview.clear();
        trackOverviewTrack = -1;
        sendChangeMessage();
        if (selectedTrack < 0) return;
        int ch = 0;
        const auto f = fileForTrack (selectedTrack, ch);
        if (! f.existsAsFile()) return;
        const int wanted = selectedTrack;
        std::weak_ptr<int> w (alive);
        jobs.addJob ([this, w, f, ch, wanted]
        {
            juce::AudioFormatManager fm; fm.registerBasicFormats();
            std::vector<float> ov;
            if (std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f)); rd != nullptr && ch < (int) rd->numChannels)
            {
                const auto bin = juce::jmax ((juce::int64) 1, (juce::int64) (rd->sampleRate / trackOverviewRate));
                const auto bins = (size_t) (rd->lengthInSamples / bin);
                ov.resize (bins, 0.0f);
                const int chunk = (int) juce::jmin ((juce::int64) 4096, bin);
                juce::AudioBuffer<float> b ((int) rd->numChannels, chunk);
                for (size_t i = 0; i < bins; ++i)
                {
                    if (w.expired()) return;
                    rd->read (&b, 0, chunk, (juce::int64) i * bin, true, true);
                    ov[i] = b.getMagnitude (ch, 0, chunk);
                }
            }
            juce::MessageManager::callAsync ([this, w, ov = std::move (ov), wanted]() mutable
            {
                if (w.expired() || selectedTrack != wanted) return;
                trackOverview = std::move (ov);
                trackOverviewTrack = wanted;
                sendChangeMessage();
            });
        });
    }

    juce::int64 MultitrackRecorder::getFreeDiskBytes() const
    {
        return (folder.exists() ? folder : folder.getParentDirectory().exists() ? folder.getParentDirectory()
                                                                                 : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)).getBytesFreeOnVolume();
    }

    //==========================================================================
    juce::Array<juce::File> MultitrackRecorder::listTakes() const
    {
        juce::Array<juce::File> out;
        for (auto& d : folder.findChildFiles (juce::File::findDirectories, false))
            if (! takeFiles (d).isEmpty()) out.add (d);
        std::sort (out.begin(), out.end(), [] (const juce::File& a, const juce::File& b)
                   { return a.getCreationTime() > b.getCreationTime(); });
        return out;
    }

    juce::Array<juce::File> MultitrackRecorder::takeFiles (const juce::File& take)
    {
        auto files = take.findChildFiles (juce::File::findFiles, false);
        files.removeIf ([] (const juce::File& f) { return ! isAudioFile (f); });
        std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b)
        {
            const int na = trackNumberFromFile (a), nb = trackNumberFromFile (b);
            if (na != nb) return na < nb;
            return a.getFileName() < b.getFileName();
        });
        return files;
    }

    juce::String MultitrackRecorder::readTrackName (const juce::File& wav)
    {
        juce::WavAudioFormat fmt;
        if (auto* in = wav.createInputStream().release())
            if (std::unique_ptr<juce::AudioFormatReader> r (fmt.createReaderFor (in, true)); r != nullptr)
            {
                const auto t = r->metadataValues[juce::WavAudioFormat::riffInfoTitle];
                if (t.isNotEmpty()) return t;
            }
        auto n = wav.getFileNameWithoutExtension();
        return n.contains (" - ") ? n.fromFirstOccurrenceOf (" - ", false, false) : n;
    }

    void MultitrackRecorder::loadNamesFromTake (const juce::File& take)
    {
        for (auto& f : takeFiles (take))
        {
            const int num = trackNumberFromFile (f);
            if (num >= 1 && num <= maxTracks)
            {
                tracks[(size_t) num - 1].name = readTrackName (f);
                numTracks = juce::jmax (numTracks, num);
            }
        }
        sendChangeMessage();
    }

    //==========================================================================
    bool MultitrackRecorder::processInputs (int eid, const float* const* in, int numIn,
                                            float* const*, int,
                                            float* const* out, int numOut, int n)
    {
        if (eid != engineId.load (std::memory_order_relaxed) || state.load (std::memory_order_relaxed) == State::stopped) return false;
        inCallback.fetch_add (1);   // ordre total avec stop() : annoncé avant de lire rec / play

        if (auto* r = rec.load (std::memory_order_seq_cst))
        {
            float blockPeak = 0.0f;
            for (size_t k = 0; k < r->writers.size(); ++k)
            {
                const int ch = r->inputs[k];
                const float* src = ch >= 0 && ch < numIn && in[ch] != nullptr ? in[ch] : zeros;
                for (int off = 0; off < n;)
                {
                    // entrée absente : du silence de la même longueur (les pistes restent alignées)
                    const int len = src == zeros ? juce::jmin (n - off, (int) std::size (zeros)) : n - off;
                    const float* p[1] = { src == zeros ? zeros : src + off };
                    if (! r->writers[k]->write (p, len)) droppedBlocks.fetch_add (1, std::memory_order_relaxed);
                    off += len;
                }
                if (src != zeros)
                    blockPeak = juce::jmax (blockPeak, juce::FloatVectorOperations::findMaximum (src, n), -juce::FloatVectorOperations::findMinimum (src, n));
            }
            // vumètres des pistes (entrées réelles)
            for (int i = 0; i < numTracks; ++i)
            {
                auto& t = tracks[(size_t) i];
                const int ch = t.input;
                if (ch >= 0 && ch < numIn && in[ch] != nullptr)
                {
                    const float pk = juce::FloatVectorOperations::findMaximum (in[ch], n);
                    const float mn = juce::FloatVectorOperations::findMinimum (in[ch], n);
                    t.level.store (juce::jmax (t.level.load (std::memory_order_relaxed), juce::jmax (pk, -mn)), std::memory_order_relaxed);
                }
            }
            // aperçu global (20 valeurs / s) construit en direct
            binPeak = juce::jmax (binPeak, blockPeak);
            binSamples += n;
            const auto binLen = (juce::int64) (r->sampleRate / overviewRate);
            while (binSamples >= binLen)
            {
                binSamples -= binLen;
                const auto w = peakFifo.write (1);
                if (w.blockSize1 > 0) peakData[(size_t) w.startIndex1] = binPeak;
                binPeak = 0.0f;
            }
            position.fetch_add (n, std::memory_order_relaxed);
        }
        else if (auto* p = play.load (std::memory_order_seq_cst))
        {
            const auto loc = pendingLocate.exchange (-1);
            if (loc >= 0) position.store (loc);
            juce::int64 pos = position.load (std::memory_order_relaxed);
            bool anySolo = false;
            for (int i = 0; i < numTracks; ++i) anySolo |= tracks[(size_t) i].solo;
            const int len = juce::jmin (n, p->scratch.getNumSamples());
            const bool looping = loopOn.load (std::memory_order_relaxed);
            const auto ls = loopStartSmp.load (std::memory_order_relaxed), le = loopEndSmp.load (std::memory_order_relaxed);
            const bool loopValid = looping && le > ls + 64;
            if (loopValid && pos >= le) pos = ls;
            const auto hs = p->loopHeadStart.load (std::memory_order_acquire);
            const int hl = p->loopHeadLength.load (std::memory_order_acquire);

            const double engRate = playEngineRate.load (std::memory_order_relaxed);
            const double ratio = engRate > 1000.0 ? p->sampleRate / engRate : 1.0;
            const bool resample = std::abs (ratio - 1.0) > 1.0e-6 && ratio > 0.0 && ratio <= 4.0;
            if (loc >= 0) for (auto& ip : p->interp) ip.reset();

            // lecture de `count` échantillons du fichier k à partir de rp0, retour en début de boucle à l'échantillon près
            auto readSrc = [&] (size_t k, juce::int64 rp, int count, float* dstBase)
            {
                int done = 0;
                while (done < count)
                {
                    if (loopValid && rp >= le) rp = ls;
                    int seg = count - done;
                    if (loopValid) seg = (int) juce::jmin ((juce::int64) seg, le - rp);
                    if (seg <= 0) { juce::FloatVectorOperations::clear (dstBase + done, count - done); break; }
                    float* dst[1] = { dstBase + done };
                    if (hl > 0 && hs >= 0 && hs == ls && rp >= hs && rp < hs + hl && k < p->loopHeads.size()
                        && p->loopHeads[k].getNumSamples() >= hl)
                    {
                        const int fromHead = (int) juce::jmin ((juce::int64) seg, hs + hl - rp);
                        juce::FloatVectorOperations::copy (dst[0], p->loopHeads[k].getReadPointer (0, (int) (rp - hs)), fromHead);
                        seg = fromHead;
                        // le flux disque se positionne pendant ce temps juste après la tête
                        float tmp[64]; float* tp[1] = { tmp };
                        p->readers[k]->read (tp, 1, hs + hl, 64);
                    }
                    else if (rp >= 0 && rp < p->length)
                    {
                        seg = (int) juce::jmin ((juce::int64) seg, p->length - rp);
                        p->readers[k]->read (dst, 1, rp, seg);
                    }
                    else juce::FloatVectorOperations::clear (dst[0], seg);
                    rp += seg; done += seg;
                }
            };

            int outLen = len;
            int need = len;
            if (resample)
            {
                const int srcMax = p->srcScratch.getNumSamples() - 8;
                outLen = juce::jmin (len, (int) ((srcMax - 8) / ratio));
                need = (int) std::ceil (outLen * ratio) + 4;
            }
            int consumed = (int) std::lround (outLen * ratio);

            for (size_t k = 0; k < p->readers.size(); ++k)
            {
                auto& t = tracks[(size_t) p->trackIndex[k]];
                float* d = p->scratch.getWritePointer (0);
                if (resample && k < p->interp.size())
                {
                    float* src = p->srcScratch.getWritePointer (0);
                    readSrc (k, pos, need, src);
                    const int used = p->interp[k].process (ratio, src, d, outLen);
                    if (k == 0) consumed = used;
                }
                else readSrc (k, pos, outLen, d);
                if (outLen < n) juce::FloatVectorOperations::clear (d + outLen, juce::jmin (n, p->scratch.getNumSamples()) - outLen);
                if (t.mute || (anySolo && ! t.solo)) juce::FloatVectorOperations::clear (d, len);
                const float pk = juce::jmax (juce::FloatVectorOperations::findMaximum (d, len), -juce::FloatVectorOperations::findMinimum (d, len));
                t.level.store (juce::jmax (t.level.load (std::memory_order_relaxed), pk), std::memory_order_relaxed);
                const int o = t.output;
                if (o >= 0 && o < numOut && out[o] != nullptr)
                    juce::FloatVectorOperations::add (out[o], d, len);
                // sorties supplémentaires (grille de patch)
                if (auto extra = t.extraOutputs.load (std::memory_order_relaxed); extra != 0)
                    for (int x = 0; x < juce::jmin (numOut, 64); ++x)
                        if (x != o && ((extra >> x) & 1u) && out[x] != nullptr)
                            juce::FloatVectorOperations::add (out[x], d, len);
            }
            pos += resample ? (juce::int64) consumed : (juce::int64) n;
            if (loopValid && pos >= le) pos = ls + (pos - le) % juce::jmax ((juce::int64) 1, le - ls);
            position.store (pos, std::memory_order_relaxed);
        }

        inCallback.fetch_sub (1);
        return false;   // les entrées des racks ne sont jamais remplacées
    }

    //==========================================================================
    void MultitrackRecorder::addMarker (double t, const juce::String& name)
    {
        Marker m;
        m.time = juce::jmax (0.0, t);
        m.name = name.isNotEmpty() ? name : BAL_TR ("Marqueur ") + juce::String ((int) markers.size() + 1);
        markers.push_back (m);
        std::sort (markers.begin(), markers.end(), [] (auto& a, auto& b) { return a.time < b.time; });
        if (state.load() != State::recording) saveMarkers();
        sendChangeMessage();
    }

    void MultitrackRecorder::saveMarkers()
    {
        if (! currentTake.isDirectory()) return;
        juce::XmlElement x ("BALTAKE");
        for (auto& m : markers)
        {
            auto* e = x.createNewChildElement ("MARKER");
            e->setAttribute ("t", m.time);
            e->setAttribute ("name", m.name);
        }
        auto* l = x.createNewChildElement ("LOOP");
        l->setAttribute ("start", loopStartS);
        l->setAttribute ("end", loopEndS);
        l->setAttribute ("on", loopOn.load());
        x.writeTo (currentTake.getChildFile ("BAL - marqueurs.xml"));
    }

    void MultitrackRecorder::loadMarkers (const juce::File& take)
    {
        markers.clear();
        if (auto x = juce::parseXML (take.getChildFile ("BAL - marqueurs.xml")))
        {
            for (auto* e : x->getChildWithTagNameIterator ("MARKER"))
                markers.push_back ({ e->getDoubleAttribute ("t"), e->getStringAttribute ("name") });
            if (auto* l = x->getChildByName ("LOOP"))
                setLoop (l->getDoubleAttribute ("start"), l->getDoubleAttribute ("end"), l->getBoolAttribute ("on"));
        }
        sendChangeMessage();
    }

    void MultitrackRecorder::setLoop (double a, double b, bool enabled)
    {
        if (b < a) std::swap (a, b);
        loopStartS = juce::jmax (0.0, a);
        loopEndS = juce::jmax (loopStartS, b);
        const double sr = rate.load();
        loopStartSmp.store ((juce::int64) (loopStartS * sr));
        loopEndSmp.store ((juce::int64) (loopEndS * sr));
        loopOn.store (enabled && loopEndS - loopStartS > 0.05);
        if (loopOn.load()) loadLoopHeads();
        sendChangeMessage();
    }

    void MultitrackRecorder::loadLoopHeads()
    {
        auto* p = playOwned.get();
        if (p == nullptr || currentTake == juce::File()) return;
        const auto start = loopStartSmp.load();
        const int len = (int) juce::jmin ((juce::int64) (p->sampleRate * 3.0), loopEndSmp.load() - start);
        if (len <= 0) return;
        p->loopHeadStart.store (-1);   // tête invalide pendant le chargement
        std::weak_ptr<int> w (alive);
        auto* playback = p;
        const auto files = p->files;
        const auto chans = p->channels;
        jobs.addJob ([this, w, playback, files, chans, start, len]
        {
            juce::AudioFormatManager fm; fm.registerBasicFormats();
            std::vector<juce::AudioBuffer<float>> heads (files.size());
            for (size_t k = 0; k < files.size(); ++k)
            {
                heads[k].setSize (1, len);
                heads[k].clear();
                if (std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (files[k])); rd != nullptr)
                {
                    juce::AudioBuffer<float> tmp ((int) rd->numChannels, len);
                    rd->read (&tmp, 0, len, start, true, true);
                    if (chans[k] < tmp.getNumChannels()) heads[k].copyFrom (0, 0, tmp, chans[k], 0, len);
                }
            }
            juce::MessageManager::callAsync ([this, w, playback, heads = std::move (heads), start, len]() mutable
            {
                if (w.expired() || playOwned.get() != playback) return;
                playback->loopHeadStart.store (-1);   // d'abord invalide, puis attente du bloc en cours
                playback->loopHeadLength.store (0);
                waitForCallback();
                // échange hors du thread audio : la tête est invalide tant que l'échange n'est pas fini
                for (size_t k = 0; k < heads.size() && k < playback->loopHeads.size(); ++k) std::swap (playback->loopHeads[k], heads[k]);
                playback->loopHeadLength.store (len);
                playback->loopHeadStart.store (start);
            });
        });
    }

    void MultitrackRecorder::buildOverviewAsync (const juce::File& take, const juce::Array<juce::File>& filesIn)
    {
        overview.clear();
        const auto saved = take.getChildFile ("BAL - apercu.bin");
        if (saved.existsAsFile() && ! playingAssigned && filesIn == takeFiles (take))
        {
            juce::MemoryBlock mb;
            saved.loadFileAsData (mb);
            overview.resize (mb.getSize() / sizeof (float));
            std::memcpy (overview.data(), mb.getData(), overview.size() * sizeof (float));
            sendChangeMessage();
            return;
        }
        // prise sans aperçu : estimation en tâche de fond (8 premières pistes, échantillonnage clairsemé)
        overviewJobRunning.store (true);
        std::weak_ptr<int> w (alive);
        jobs.addJob ([this, w, take, files = filesIn]
        {
            juce::AudioFormatManager fm; fm.registerBasicFormats();
            std::vector<float> ov;
            for (int fi = 0; fi < juce::jmin (8, files.size()); ++fi)
            {
                std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (files[fi]));
                if (rd == nullptr) continue;
                const auto bin = (juce::int64) (rd->sampleRate / overviewRate);
                const auto bins = (size_t) (rd->lengthInSamples / juce::jmax ((juce::int64) 1, bin));
                if (ov.size() < bins) ov.resize (bins, 0.0f);
                juce::AudioBuffer<float> b (1, 256);
                for (size_t i = 0; i < bins; ++i)
                {
                    if (w.expired()) return;
                    rd->read (&b, 0, 256, (juce::int64) i * bin, true, false);
                    ov[i] = juce::jmax (ov[i], b.getMagnitude (0, 0, 256));
                }
            }
            juce::MessageManager::callAsync ([this, w, ov = std::move (ov), take]() mutable
            {
                if (w.expired()) return;
                overviewJobRunning.store (false);
                if (currentTake != take) return;
                overview = std::move (ov);
                if (! overview.empty()) take.getChildFile ("BAL - apercu.bin").replaceWithData (overview.data(), overview.size() * sizeof (float));
                sendChangeMessage();
            });
        });
    }

    void MultitrackRecorder::refreshEngineRate()
    {
        if (auto* e = session.findEngine (engineId.load()))
            if (const double sr = e->getSampleRate(); sr > 1000.0) playEngineRate.store (sr);
    }

    void MultitrackRecorder::timerCallback()
    {
        refreshEngineRate();
        // fréquence de la carte changée pendant l'enregistrement : la suite serait à la mauvaise vitesse
        if (state.load() == State::recording && recOwned != nullptr)
            if (auto* e = session.findEngine (engineId.load()); e != nullptr && e->isDeviceOpen() && std::abs (e->getSampleRate() - recOwned->sampleRate) > 1.0)
            {
                stop();
                session.notify (BAL_TR ("ATTENTION multipiste : la fréquence de la carte a changé, enregistrement arrêté (la prise est gardée)"));
            }
        // crêtes de l'aperçu produites par le thread audio pendant l'enregistrement
        const auto rd = peakFifo.read (peakFifo.getNumReady());
        for (int i = 0; i < rd.blockSize1; ++i) overview.push_back (peakData[(size_t) (rd.startIndex1 + i)]);
        for (int i = 0; i < rd.blockSize2; ++i) overview.push_back (peakData[(size_t) (rd.startIndex2 + i)]);
        if (state.load() == State::playing && playOwned != nullptr && position.load() >= playOwned->length + (juce::int64) (rate.load() * 0.2))
        {
            stop();
            startPoint = 0.0;           // fin de prise : la prochaine lecture repart du début
            position.store (0);
        }
    }

    //==========================================================================
    juce::ValueTree MultitrackRecorder::toValueTree() const
    {
        juce::ValueTree v ("MULTITRACK");
        v.setProperty ("engine", engineId.load(), nullptr);
        v.setProperty ("tracks", numTracks, nullptr);
        v.setProperty ("bits", bitDepth, nullptr);
        v.setProperty ("folder", folder.getFullPathName(), nullptr);
        v.setProperty ("take", takeName, nullptr);
        const auto baseDir = session.currentFile.existsAsFile() || session.currentFile.getParentDirectory().isDirectory()
                               ? session.currentFile.getParentDirectory() : juce::File();
        for (int i = 0; i < numTracks; ++i)
        {
            auto& t = tracks[(size_t) i];
            juce::ValueTree tv ("TRACK");
            tv.setProperty ("i", i, nullptr);
            tv.setProperty ("name", t.name, nullptr);
            tv.setProperty ("in", t.input, nullptr);
            tv.setProperty ("out", t.output, nullptr);
            if (const auto x = t.extraOutputs.load(); x != 0) tv.setProperty ("outX", juce::String::toHexString ((juce::int64) x), nullptr);
            tv.setProperty ("arm", t.armed, nullptr);
            if (t.mute.load()) tv.setProperty ("mute", true, nullptr);
            if (t.solo.load()) tv.setProperty ("solo", true, nullptr);
            if (assigned[(size_t) i].file != juce::File())
            {
                tv.setProperty ("file", assigned[(size_t) i].file.getFullPathName(), nullptr);
                tv.setProperty ("fileCh", assigned[(size_t) i].channel, nullptr);
                if (session.currentFile != juce::File() && baseDir.isDirectory())
                    tv.setProperty ("fileRel", assigned[(size_t) i].file.getRelativePathFrom (baseDir).replaceCharacter ('\\', '/'), nullptr);
            }
            v.appendChild (tv, nullptr);
        }
        return v;
    }

    void MultitrackRecorder::fromValueTree (const juce::ValueTree& v)
    {
        // pistes de la session précédente : noms, fichiers glissés, patch… (dossier et format sont gardés)
        resetToDefaults();
        if (! v.isValid()) return;
        const auto baseDir = session.currentFile != juce::File() ? session.currentFile.getParentDirectory() : juce::File();
        engineId.store ((int) v.getProperty ("engine", 0));
        numTracks = juce::jlimit (1, maxTracks, (int) v.getProperty ("tracks", 32));
        bitDepth = (int) v.getProperty ("bits", 24) == 32 ? 32 : 24;
        const auto f = v["folder"].toString();
        folder = f.isNotEmpty() ? juce::File (f) : defaultFolder();
        takeName = v["take"].toString();
        for (auto tv : v)
        {
            const int i = tv.getProperty ("i", -1);
            if (! juce::isPositiveAndBelow (i, maxTracks)) continue;
            auto& t = tracks[(size_t) i];
            t.name = tv["name"].toString();
            t.input = tv.getProperty ("in", i);
            t.output = tv.getProperty ("out", i);
            t.extraOutputs.store ((juce::uint64) tv.getProperty ("outX", "0").toString().getHexValue64());
            t.armed = tv.getProperty ("arm", true);
            t.mute = (bool) tv.getProperty ("mute", false);
            t.solo = (bool) tv.getProperty ("solo", false);
            const auto fp = tv["file"].toString(), rel = tv["fileRel"].toString();
            juce::File af = fp.isNotEmpty() && juce::File::isAbsolutePath (fp) ? juce::File (fp) : juce::File();
            if (rel.isNotEmpty() || af != juce::File()) af = Session::relocate (af, rel, baseDir);
            assigned[(size_t) i] = af != juce::File() ? AssignedFile { af, (int) tv.getProperty ("fileCh", 0) } : AssignedFile {};
        }
        sendChangeMessage();
    }
}
