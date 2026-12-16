#include "Automation.h"
#include "Session.h"

namespace bal
{
    float AutomationLane::valueAt (double t) const
    {
        if (points.empty()) return 0.0f;
        if (t <= points.front().time) return points.front().value;
        if (t >= points.back().time) return points.back().value;
        auto it = std::upper_bound (points.begin(), points.end(), t, [] (double tt, const AutomationPoint& p) { return tt < p.time; });
        const auto& b = *it;
        const auto& a = *(it - 1);
        if (target.isToggle()) return a.value;   // marches d'escalier pour les interrupteurs
        const double f = (t - a.time) / juce::jmax (1.0e-9, b.time - a.time);
        return (float) (a.value + (b.value - a.value) * f);
    }

    void AutomationLane::addPoint (double t, float v)
    {
        for (auto& p : points)
            if (std::abs (p.time - t) < 0.005) { p.value = v; return; }
        auto it = std::upper_bound (points.begin(), points.end(), t, [] (double tt, const AutomationPoint& p) { return tt < p.time; });
        points.insert (it, { t, v });
    }

    void AutomationLane::removePointNear (double t, double tol)
    {
        points.erase (std::remove_if (points.begin(), points.end(), [&] (auto& p) { return std::abs (p.time - t) < tol; }), points.end());
    }

    juce::ValueTree AutomationLane::toValueTree() const
    {
        juce::ValueTree v ("LANE");
        v.setProperty ("enabled", enabled, nullptr);
        v.appendChild (target.toValueTree(), nullptr);
        juce::String pts;
        for (auto& p : points) pts << juce::String (p.time, 4) << ":" << juce::String (p.value, 5) << " ";
        v.setProperty ("points", pts.trim(), nullptr);
        return v;
    }

    AutomationLane AutomationLane::fromValueTree (const juce::ValueTree& v)
    {
        AutomationLane l;
        l.enabled = v.getProperty ("enabled", true);
        l.target = ControlTarget::fromValueTree (v.getChildWithName ("TARGET"));
        for (auto& tok : juce::StringArray::fromTokens (v["points"].toString(), " ", ""))
            if (tok.contains (":"))
                l.points.push_back ({ tok.upToFirstOccurrenceOf (":", false, false).getDoubleValue(),
                                      tok.fromFirstOccurrenceOf (":", false, false).getFloatValue() });
        std::sort (l.points.begin(), l.points.end(), [] (auto& a, auto& b) { return a.time < b.time; });
        return l;
    }

    juce::ValueTree Cue::toValueTree() const
    {
        juce::ValueTree v ("CUE");
        v.setProperty ("time", time, nullptr);
        v.setProperty ("snapshot", snapshotId, nullptr);
        v.setProperty ("name", name, nullptr);
        v.setProperty ("enabled", enabled, nullptr);
        return v;
    }

    Cue Cue::fromValueTree (const juce::ValueTree& v)
    {
        Cue c;
        c.time = v.getProperty ("time", 0.0);
        c.snapshotId = v.getProperty ("snapshot", 0);
        c.name = v["name"].toString();
        c.enabled = v.getProperty ("enabled", true);
        return c;
    }

    //==========================================================================
    AutomationPlayer::AutomationPlayer (Session& s) : session (s)
    {
        startTimer (5);
    }

    AutomationPlayer::~AutomationPlayer()
    {
        stopTimer();
    }

    AutomationLane* AutomationPlayer::findLane (const ControlTarget& t)
    {
        for (auto& l : lanes) if (l.target == t) return &l;
        return nullptr;
    }

    void AutomationPlayer::sortCues()
    {
        const juce::ScopedLock sl (lock);
        std::sort (cues.begin(), cues.end(), [] (auto& a, auto& b) { return a.time < b.time; });
    }

    void AutomationPlayer::removeTargetsForSlot (int slotId)
    {
        const juce::ScopedLock sl (lock);
        lanes.erase (std::remove_if (lanes.begin(), lanes.end(), [&] (auto& l) { return l.target.slotId == slotId; }), lanes.end());
    }

    void AutomationPlayer::targetChanged (const ControlTarget& t, float value)
    {
        targetChangedAt (t, value, session.timecode.getPositionSeconds());
    }

    void AutomationPlayer::targetChangedAt (const ControlTarget& t, float value, double now)
    {
        if (! recordArmed.load() || t.isTrigger() || ! session.timecode.isRunning()) return;
        const juce::ScopedLock sl (lock);
        auto* lane = findLane (t);
        if (lane == nullptr) { lanes.push_back ({}); lane = &lanes.back(); lane->target = t; }
        auto& last = lastRecordTime[lane->id];
        if (now - last < 0.02 && ! t.isToggle())   // décimation à 50 points/s : on garde la dernière valeur
        {
            if (! lane->points.empty() && std::abs (lane->points.back().time - last) < 1.0e-9) lane->points.back().value = value;
            return;
        }
        last = now;
        lane->addPoint (now, value);
        lastApplied[lane->id] = value;
    }

    void AutomationPlayer::hiResTimerCallback()
    {
        tickAt (session.timecode.getPositionSeconds(), session.timecode.isRunning());
    }

    void AutomationPlayer::tickAt (double pos, bool running)
    {
        if (! playbackEnabled.load()) { lastPosition = pos; return; }

        std::vector<int> cuesToFire;
        std::vector<std::pair<ControlTarget, float>> toApply;
        {
            const juce::ScopedLock sl (lock);
            if (running)
            {
                // Cues : déclenchés au franchissement en avant (pas lors d'un saut)
                if (wasRunning && lastPosition >= 0.0 && pos > lastPosition && pos - lastPosition < 1.0)
                    for (auto& c : cues)
                        if (c.enabled && c.time > lastPosition && c.time <= pos)
                            cuesToFire.push_back (c.snapshotId);

                const bool recording = recordArmed.load();
                for (auto& l : lanes)
                {
                    if (! l.enabled || l.points.empty()) continue;
                    if (recording && session.wasTouchedRecently (l.target)) continue; // l'opérateur a la main
                    const float v = l.valueAt (pos);
                    auto it = lastApplied.find (l.id);
                    if (it != lastApplied.end() && std::abs (it->second - v) < 1.0e-4f) continue;
                    lastApplied[l.id] = v;
                    toApply.push_back ({ l.target, v });
                }
            }
            else lastApplied.clear();
            lastPosition = pos;
            wasRunning = running;
        }

        for (auto& [t, v] : toApply)
            session.setTargetValue (t, v, Session::ChangeSource::automation);

        for (int snapId : cuesToFire)
            juce::MessageManager::callAsync ([&s = session, snapId, alive = std::weak_ptr<int> (session.aliveToken)]
            {
                if (! alive.expired()) s.recallSnapshotById (snapId);
            });
    }

    juce::ValueTree AutomationPlayer::toValueTree() const
    {
        const juce::ScopedLock sl (lock);
        juce::ValueTree v ("AUTOMATION");
        for (auto& l : lanes) v.appendChild (l.toValueTree(), nullptr);
        for (auto& c : cues) v.appendChild (c.toValueTree(), nullptr);
        return v;
    }

    void AutomationPlayer::fromValueTree (const juce::ValueTree& v)
    {
        const juce::ScopedLock sl (lock);
        lanes.clear(); cues.clear(); lastApplied.clear();
        for (auto c : v)
        {
            if (c.hasType ("LANE")) lanes.push_back (AutomationLane::fromValueTree (c));
            else if (c.hasType ("CUE")) cues.push_back (Cue::fromValueTree (c));
        }
        std::sort (cues.begin(), cues.end(), [] (auto& a, auto& b) { return a.time < b.time; });
    }
}
