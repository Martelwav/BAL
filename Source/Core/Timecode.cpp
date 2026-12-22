#include "Timecode.h"

namespace bal
{
    //==========================================================================
    TimecodeFrame TimecodeFrame::fromSeconds (double t, double fps)
    {
        TimecodeFrame f;
        f.fps = fps;
        t = juce::jmax (0.0, t);
        const int nominal = juce::jmax (1, (int) std::round (fps));
        const auto totalFrames = (juce::int64) std::floor (t * nominal + 1.0e-6);
        f.frames = (int) (totalFrames % nominal);
        const auto totalSecs = totalFrames / nominal;
        f.seconds = (int) (totalSecs % 60);
        f.minutes = (int) ((totalSecs / 60) % 60);
        f.hours = (int) ((totalSecs / 3600) % 24);
        return f;
    }

    juce::String TimecodeFrame::toString() const
    {
        return juce::String::formatted ("%02d:%02d:%02d%c%02d", hours, minutes, seconds, dropFrame ? ';' : ':', frames);
    }

    bool TimecodeFrame::parse (const juce::String& s, double fps, double& out)
    {
        auto parts = juce::StringArray::fromTokens (s.trim(), ":;.", "");
        if (parts.size() < 3 || parts.size() > 4) return false;
        for (auto& p : parts) if (! p.containsOnly ("0123456789")) return false;
        TimecodeFrame f;
        f.fps = fps;
        f.hours = parts[0].getIntValue();
        f.minutes = parts[1].getIntValue();
        f.seconds = parts[2].getIntValue();
        f.frames = parts.size() == 4 ? parts[3].getIntValue() : 0;
        out = f.toSeconds();
        return true;
    }

    //==========================================================================
    void LtcDecoder::reset()
    {
        lo = hi = 0; lastSign = 0; samplesSinceEdge = 0; bitPeriod = 0; pendingShort = 0; halfPending = false;
    }

    static int bitAt (juce::uint64 lo, juce::uint64 hi, int i)
    {
        return i < 64 ? (int) ((lo >> i) & 1u) : (int) ((hi >> (i - 64)) & 1u);
    }

    void LtcDecoder::pushBit (int bit, int offset, double sr)
    {
        // registre : bit le plus récent en position 79
        lo = (lo >> 1) | ((hi & 1u) << 63);
        hi = (hi >> 1) | ((juce::uint64) (bit & 1) << 15);

        static constexpr int sync[16] = { 0,0,1,1,1,1,1,1,1,1,1,1,1,1,0,1 };
        for (int i = 0; i < 16; ++i)
            if (bitAt (lo, hi, 64 + i) != sync[i]) return;

        auto bits = [&] (int start, int count)
        {
            int v = 0;
            for (int i = 0; i < count; ++i) v |= bitAt (lo, hi, start + i) << i;
            return v;
        };

        TimecodeFrame f;
        f.frames  = bits (0, 4)  + 10 * bits (8, 2);
        f.dropFrame = bits (10, 1) != 0;
        f.seconds = bits (16, 4) + 10 * bits (24, 3);
        f.minutes = bits (32, 4) + 10 * bits (40, 3);
        f.hours   = bits (48, 4) + 10 * bits (56, 2);
        if (f.frames > 29 || f.seconds > 59 || f.minutes > 59 || f.hours > 23) return;

        const double est = bitPeriod > 0 ? sr / (bitPeriod * 80.0) : 25.0;
        double best = 25.0, bestErr = 1.0e9;
        for (double c : { 24.0, 25.0, 30.0 })
            if (std::abs (c - est) < bestErr) { bestErr = std::abs (c - est); best = c; }
        f.fps = (best == 30.0 && f.dropFrame) ? 29.97 : best;

        lastFrame = f;
        lastFrameEndOffset = offset;
        decodedThisBlock = true;
    }

    bool LtcDecoder::process (const float* x, int n, double sr)
    {
        decodedThisBlock = false;
        const double minBit = sr / (80.0 * 32.0), maxBit = sr / (80.0 * 22.0);
        if (bitPeriod <= 0) bitPeriod = sr / (80.0 * 25.0);
        constexpr float hyst = 0.02f;

        for (int i = 0; i < n; ++i)
        {
            samplesSinceEdge += 1.0;
            int sign = lastSign;
            if (x[i] > hyst) sign = 1;
            else if (x[i] < -hyst) sign = -1;
            if (sign == lastSign || lastSign == 0)
            {
                lastSign = sign;
                if (samplesSinceEdge > maxBit * 4) { halfPending = false; samplesSinceEdge = maxBit * 4; }
                continue;
            }
            lastSign = sign;
            const double d = samplesSinceEdge;
            samplesSinceEdge = 0;

            if (d > bitPeriod * 0.75)
            {
                // demi-bit long = bit 0
                halfPending = false;
                if (d < maxBit * 1.6) bitPeriod = juce::jlimit (minBit, maxBit, 0.9 * bitPeriod + 0.1 * d);
                pushBit (0, i, sr);
            }
            else
            {
                if (halfPending)
                {
                    halfPending = false;
                    bitPeriod = juce::jlimit (minBit, maxBit, 0.9 * bitPeriod + 0.1 * (d + pendingShort));
                    pushBit (1, i, sr);
                }
                else { halfPending = true; pendingShort = d; }
            }
        }
        return decodedThisBlock;
    }

    //==========================================================================
    std::array<int, 80> LtcEncoder::buildBits() const
    {
        std::array<int, 80> b {};
        auto put = [&] (int start, int count, int v) { for (int i = 0; i < count; ++i) b[(size_t) (start + i)] = (v >> i) & 1; };
        put (0, 4, frame.frames % 10);   put (8, 2, frame.frames / 10);
        put (10, 1, frame.dropFrame ? 1 : 0);
        put (16, 4, frame.seconds % 10); put (24, 3, frame.seconds / 10);
        put (32, 4, frame.minutes % 10); put (40, 3, frame.minutes / 10);
        put (48, 4, frame.hours % 10);   put (56, 2, frame.hours / 10);
        static constexpr int sync[16] = { 0,0,1,1,1,1,1,1,1,1,1,1,1,1,0,1 };
        for (int i = 0; i < 16; ++i) b[(size_t) (64 + i)] = sync[i];
        // bit de parité (bit 27 en 25 i/s) pour un nombre pair de zéros : facultatif pour le décodeur
        return b;
    }

    void LtcEncoder::generate (float* out, int n, double sr, float level)
    {
        level_ = level;
        const double samplesPerBit = sr / (80.0 * frame.fps);
        if (! bitsValid) { bits = buildBits(); bitsValid = true; bitIndex = 0; phase = 0; midDone = false; }

        for (int i = 0; i < n; ++i)
        {
            out[i] = current * level_;
            phase += 1.0 / samplesPerBit;
            if (! midDone && phase >= 0.5)
            {
                midDone = true;
                if (bits[(size_t) bitIndex]) current = -current;   // transition de mi-bit pour un 1
            }
            if (phase >= 1.0)
            {
                phase -= 1.0;
                midDone = false;
                current = -current;                                 // transition à chaque frontière de bit
                if (++bitIndex >= 80)
                {
                    bitIndex = 0;
                    const int nominal = (int) std::round (frame.fps);
                    if (++frame.frames >= nominal) { frame.frames = 0; if (++frame.seconds >= 60) { frame.seconds = 0; if (++frame.minutes >= 60) { frame.minutes = 0; frame.hours = (frame.hours + 1) % 24; } } }
                    bits = buildBits();
                }
            }
        }
    }

    //==========================================================================
    TimecodeManager::TimecodeManager()
    {
        midiWatch = juce::MidiDeviceListConnection::make ([this]
        {
            if (mtcDeviceId.isEmpty()) return;
            bool present = false;
            for (auto& d : juce::MidiInput::getAvailableDevices()) present |= d.identifier == mtcDeviceId;
            if (present != (mtcInput != nullptr)) setMtcInput (juce::String (mtcDeviceId));
        });
    }

    TimecodeManager::~TimecodeManager()
    {
        if (mtcInput) mtcInput->stop();
    }

    void TimecodeManager::setSource (Source s)
    {
        source.store (s);
        extRunning.store (false);
        ltcReset.store (true);
        sendChangeMessage();
    }

    void TimecodeManager::setMtcInput (const juce::String& deviceId)
    {
        if (mtcInput) { mtcInput->stop(); mtcInput.reset(); }
        mtcDeviceId = deviceId;
        if (deviceId.isNotEmpty())
        {
            mtcInput = juce::MidiInput::openDevice (deviceId, this);
            if (mtcInput) mtcInput->start();
        }
    }

    void TimecodeManager::play()
    {
        {
            const juce::SpinLock::ScopedLockType sl (intLock);
            if (intRunning.load()) return;
            intStartWallMs.store (juce::Time::getMillisecondCounterHiRes());
            intRunning.store (true);
        }
        sendChangeMessage();
    }

    void TimecodeManager::stop()
    {
        {
            const juce::SpinLock::ScopedLockType sl (intLock);
            if (! intRunning.load()) return;
            intStartSeconds.store (intStartSeconds.load() + (juce::Time::getMillisecondCounterHiRes() - intStartWallMs.load()) * 0.001);
            intRunning.store (false);
        }
        sendChangeMessage();
    }

    void TimecodeManager::locate (double s)
    {
        if (! std::isfinite (s)) return;
        {
            const juce::SpinLock::ScopedLockType sl (intLock);
            intStartSeconds.store (juce::jmax (0.0, s));
            intStartWallMs.store (juce::Time::getMillisecondCounterHiRes());
        }
        sendChangeMessage();
    }

    bool TimecodeManager::hasSignal() const
    {
        if (source.load() == Source::internal) return true;
        const double age = juce::Time::getMillisecondCounterHiRes() - extWallMs.load();
        return age < 1000.0 * getFreewheelSeconds();
    }

    bool TimecodeManager::isRunning() const
    {
        if (source.load() == Source::internal) return intRunning.load();
        return extRunning.load() && hasSignal();
    }

    double TimecodeManager::getPositionSeconds() const
    {
        double t;
        if (source.load() == Source::internal)
        {
            const juce::SpinLock::ScopedLockType sl (intLock);
            t = intStartSeconds.load();
            if (intRunning.load()) t += (juce::Time::getMillisecondCounterHiRes() - intStartWallMs.load()) * 0.001;
        }
        else
        {
            t = extSeconds.load();
            if (extRunning.load())
            {
                // interpolation entre trames + roue libre, figée à la fin de la roue libre (pas de retour en arrière)
                const double age = (juce::Time::getMillisecondCounterHiRes() - extWallMs.load()) * 0.001;
                t += juce::jmin (age, getFreewheelSeconds());
            }
        }
        return t - offsetSeconds.load();
    }

    juce::String TimecodeManager::getDisplayString() const
    {
        const double f = source.load() == Source::internal ? internalFps : fps.load();
        return TimecodeFrame::fromSeconds (getPositionSeconds() + offsetSeconds.load(), f).toString();
    }

    void TimecodeManager::externalFrameReceived (double seconds, double frameRate)
    {
        // signal revenu après une coupure plus longue que la roue libre : à l'arrêt tant qu'on n'a pas revu
        // la position avancer (une trame isolée ne relance pas le spectacle)
        if (! hasSignal()) extRunning.store (false);
        const double prev = extSeconds.exchange (seconds);
        fps.store (frameRate);
        // en mouvement si la position avance de façon cohérente (pas un simple "locate")
        const bool moving = std::abs (seconds - prev) < 0.5 && std::abs (seconds - prev) > 1.0e-6;
        if (moving) extRunning.store (true);
        extWallMs.store (juce::Time::getMillisecondCounterHiRes());
    }

    void TimecodeManager::audioInputReceived (int engineId, const float* const* in, int numIn, int n, double sr)
    {
        if (source.load (std::memory_order_relaxed) != Source::ltc || engineId != ltcEngineId.load (std::memory_order_relaxed)) return;
        const int ch = ltcChannel.load (std::memory_order_relaxed);
        if (ch < 0 || ch >= numIn || in[ch] == nullptr) return;
        if (ltcReset.exchange (false)) ltc.reset();
        if (ltc.process (in[ch], n, sr))
        {
            // la trame décodée se termine au début de la suivante : position = début + 1 trame
            const auto& f = ltc.lastFrame;
            const double t = f.toSeconds() + 1.0 / juce::jmax (1.0, std::round (f.fps)) + (n - ltc.lastFrameEndOffset) / sr;
            externalFrameReceived (t, f.fps);
        }
    }

    void TimecodeManager::handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& m)
    {
        if (source.load() != Source::mtc) return;
        static const double rates[] = { 24.0, 25.0, 29.97, 30.0 };

        if (m.isQuarterFrame())
        {
            const int piece = m.getQuarterFrameSequenceNumber();
            mtcPieces[piece] = m.getQuarterFrameValue();
            mtcPieceMask |= 1 << piece;
            if (piece == 7 && mtcPieceMask == 0xff)
            {
                mtcPieceMask = 0;
                const int frames = mtcPieces[0] | (mtcPieces[1] << 4);
                const int secs = mtcPieces[2] | (mtcPieces[3] << 4);
                const int mins = mtcPieces[4] | (mtcPieces[5] << 4);
                const int hrs = mtcPieces[6] | ((mtcPieces[7] & 1) << 4);
                const double rate = rates[(mtcPieces[7] >> 1) & 3];
                TimecodeFrame f { hrs, mins, secs, frames, rate, rate == 29.97 };
                // les 8 quarts de trame couvrent 2 trames : la position réelle a 2 trames d'avance
                externalFrameReceived (f.toSeconds() + 2.0 / std::round (rate), rate);
            }
        }
        else if (m.isFullFrame())
        {
            int h, mi, s, fr;
            juce::MidiMessage::SmpteTimecodeType type;
            m.getFullFrameParameters (h, mi, s, fr, type);
            const double rate = rates[juce::jlimit (0, 3, (int) type)];
            TimecodeFrame f { h, mi, s, fr, rate, type == juce::MidiMessage::fps30drop };
            extSeconds.store (f.toSeconds());
            extWallMs.store (juce::Time::getMillisecondCounterHiRes());
            extRunning.store (false); // full frame = repositionnement
            fps.store (rate);
        }
    }

    juce::ValueTree TimecodeManager::toValueTree() const
    {
        juce::ValueTree v ("TIMECODE");
        v.setProperty ("source", (int) source.load(), nullptr);
        v.setProperty ("ltcEngine", ltcEngineId.load(), nullptr);
        v.setProperty ("ltcChannel", ltcChannel.load(), nullptr);
        v.setProperty ("mtcInput", mtcDeviceId, nullptr);
        v.setProperty ("freewheel", freewheelFrames.load(), nullptr);
        v.setProperty ("offset", offsetSeconds.load(), nullptr);
        v.setProperty ("internalFps", internalFps, nullptr);
        return v;
    }

    void TimecodeManager::fromValueTree (const juce::ValueTree& v)
    {
        if (! v.isValid()) return;
        ltcEngineId.store ((int) v.getProperty ("ltcEngine", 0));
        ltcChannel.store ((int) v.getProperty ("ltcChannel", 0));
        freewheelFrames.store (juce::jlimit (0, 1000, (int) v.getProperty ("freewheel", 12)));
        const double off = v.getProperty ("offset", 0.0), rate = v.getProperty ("internalFps", 25.0);
        offsetSeconds.store (std::isfinite (off) ? off : 0.0);
        internalFps = rate >= 1.0 && rate <= 120.0 ? rate : 25.0;
        setMtcInput (v.getProperty ("mtcInput", "").toString());
        setSource ((Source) juce::jlimit (0, 2, (int) v.getProperty ("source", 0)));
    }
}
