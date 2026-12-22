#include "ControlRouter.h"
#include "Session.h"

namespace bal
{
    //==========================================================================
    juce::ValueTree ControlTarget::toValueTree() const
    {
        juce::ValueTree v ("TARGET");
        v.setProperty ("type", (int) type, nullptr);
        v.setProperty ("rack", rackId, nullptr);
        v.setProperty ("slot", slotId, nullptr);
        v.setProperty ("param", param, nullptr);
        v.setProperty ("index", index, nullptr);
        return v;
    }

    ControlTarget ControlTarget::fromValueTree (const juce::ValueTree& v)
    {
        ControlTarget t;
        t.type = (Type) (int) v.getProperty ("type", 0);
        t.rackId = v.getProperty ("rack", 0);
        t.slotId = v.getProperty ("slot", 0);
        t.param = v.getProperty ("param", 0);
        t.index = v.getProperty ("index", 0);
        return t;
    }

    juce::ValueTree KeyMapping::toValueTree() const
    {
        juce::ValueTree v ("KEYMAP");
        v.setProperty ("key", key, nullptr);
        v.appendChild (target.toValueTree(), nullptr);
        return v;
    }

    KeyMapping KeyMapping::fromValueTree (const juce::ValueTree& v)
    {
        KeyMapping m;
        m.key = v.getProperty ("key").toString();
        m.target = ControlTarget::fromValueTree (v.getChildWithName ("TARGET"));
        return m;
    }

    juce::String MidiMapping::describeSource() const
    {
        const auto ch = channel == 0 ? juce::String ("omni") : "ch" + juce::String (channel);
        switch (kind)
        {
            case Kind::cc:        return "CC " + juce::String (number) + " (" + ch + ")";
            case Kind::note:      return "Note " + juce::MidiMessage::getMidiNoteName (number, true, true, 3) + " (" + ch + ")";
            case Kind::pitchBend: return "Pitch bend (" + ch + ")";
        }
        return {};
    }

    juce::ValueTree MidiMapping::toValueTree() const
    {
        juce::ValueTree v ("MIDIMAP");
        v.setProperty ("channel", channel, nullptr);
        v.setProperty ("kind", (int) kind, nullptr);
        v.setProperty ("number", number, nullptr);
        v.setProperty ("min", minValue, nullptr);
        v.setProperty ("max", maxValue, nullptr);
        v.setProperty ("toggle", toggle, nullptr);
        v.appendChild (target.toValueTree(), nullptr);
        return v;
    }

    MidiMapping MidiMapping::fromValueTree (const juce::ValueTree& v)
    {
        MidiMapping m;
        m.channel = v.getProperty ("channel", 0);
        m.kind = (Kind) (int) v.getProperty ("kind", 0);
        m.number = v.getProperty ("number", 0);
        m.minValue = v.getProperty ("min", 0.0f);
        m.maxValue = v.getProperty ("max", 1.0f);
        m.toggle = v.getProperty ("toggle", false);
        m.target = ControlTarget::fromValueTree (v.getChildWithName ("TARGET"));
        return m;
    }

    juce::ValueTree OscMapping::toValueTree() const
    {
        juce::ValueTree v ("OSCMAP");
        v.setProperty ("address", address, nullptr);
        v.setProperty ("min", minValue, nullptr);
        v.setProperty ("max", maxValue, nullptr);
        v.appendChild (target.toValueTree(), nullptr);
        return v;
    }

    OscMapping OscMapping::fromValueTree (const juce::ValueTree& v)
    {
        OscMapping m;
        m.address = v["address"].toString();
        m.minValue = v.getProperty ("min", 0.0f);
        m.maxValue = v.getProperty ("max", 1.0f);
        m.target = ControlTarget::fromValueTree (v.getChildWithName ("TARGET"));
        return m;
    }

    //==========================================================================
    ControlRouter::ControlRouter (Session& s) : session (s)
    {
        juce::OSCReceiver::addListener (this);
        // Par défaut : toutes les entrées MIDI, OSC sur le port 9000
        juce::StringArray all;
        for (auto& d : juce::MidiInput::getAvailableDevices()) all.add (d.identifier);
        setMidiInputsEnabled (all);
        midiInputsChosen = false;
        midiWatch = juce::MidiDeviceListConnection::make ([this] { midiDevicesChanged(); });
        setOscReceivePort (oscPort);
        startTimerHz (20);
    }

    ControlRouter::~ControlRouter()
    {
        stopTimer();
        for (auto& m : midiInputs) m->stop();
        midiInputs.clear();
        disconnect();
        oscSender.disconnect();
    }

    void ControlRouter::setMidiInputsEnabled (const juce::StringArray& ids)
    {
        for (auto& m : midiInputs) m->stop();
        midiInputs.clear();
        enabledMidiInputs = ids;
        midiInputsChosen = true;
        openMidiInputs();
    }

    void ControlRouter::openMidiInputs()
    {
        for (auto& id : enabledMidiInputs)
        {
            bool open = false;
            for (auto& m : midiInputs) open |= m->getIdentifier() == id;
            if (open) continue;
            if (auto in = juce::MidiInput::openDevice (id, this))
            {
                in->start();
                midiInputs.push_back (std::move (in));
            }
        }
    }

    void ControlRouter::midiDevicesChanged()
    {
        // contrôleur débranché puis rebranché pendant le spectacle : il refonctionne sans rien faire
        juce::StringArray available;
        for (auto& d : juce::MidiInput::getAvailableDevices()) available.add (d.identifier);
        for (auto it = midiInputs.begin(); it != midiInputs.end();)
            if (! available.contains ((*it)->getIdentifier())) { (*it)->stop(); it = midiInputs.erase (it); } else ++it;
        if (! midiInputsChosen) for (auto& id : available) enabledMidiInputs.addIfNotAlreadyThere (id);
        openMidiInputs();
        if (feedbackOutputId.isNotEmpty())
        {
            bool present = false;
            for (auto& d : juce::MidiOutput::getAvailableDevices()) present |= d.identifier == feedbackOutputId;
            if (! present) feedbackOutput.reset();
            else if (feedbackOutput == nullptr) setMidiFeedbackOutput (juce::String (feedbackOutputId));
        }
        sendChangeMessage();
    }

    void ControlRouter::setMidiFeedbackOutput (const juce::String& id)
    {
        feedbackOutput.reset();
        feedbackOutputId = id;
        if (id.isNotEmpty()) feedbackOutput = juce::MidiOutput::openDevice (id);
        feedbackCache.clear();
    }

    bool ControlRouter::setOscReceivePort (int port)
    {
        disconnect();
        oscPort = port;
        return port > 0 && connect (port);
    }

    void ControlRouter::setOscFeedback (const juce::String& host, int port, bool enabled)
    {
        oscFeedbackHost = host; oscFeedbackPort = port; oscFeedbackEnabled = enabled;
        oscSender.disconnect();
        if (enabled) oscSender.connect (host, port);
        feedbackCache.clear();
    }

    void ControlRouter::startLearn (const ControlTarget& t)
    {
        learnTarget = t;
        lastLearnMessage = "Learn : " + session.describeTarget (t) + BAL_TR (" — appuyez sur une touche, bougez un contrôleur MIDI ou envoyez un message OSC");
        sendChangeMessage();
    }

    void ControlRouter::cancelLearn()
    {
        learnTarget = {};
        lastLearnMessage = {};
        sendChangeMessage();
    }

    void ControlRouter::removeMappingsFor (const ControlTarget& t)
    {
        midiMappings.erase (std::remove_if (midiMappings.begin(), midiMappings.end(), [&] (auto& m) { return m.target == t; }), midiMappings.end());
        oscMappings.erase (std::remove_if (oscMappings.begin(), oscMappings.end(), [&] (auto& m) { return m.target == t; }), oscMappings.end());
        keyMappings.erase (std::remove_if (keyMappings.begin(), keyMappings.end(), [&] (auto& m) { return m.target == t; }), keyMappings.end());
        sendChangeMessage();
    }

    bool ControlRouter::learnKey (const juce::KeyPress& k)
    {
        if (! learnTarget.isValid() || ! k.isValid()) return false;
        if (k.isKeyCode (juce::KeyPress::escapeKey)) return false;   // Échap reste « annuler le learn »
        KeyMapping km;
        km.key = k.getTextDescription();
        km.target = learnTarget;
        keyMappings.erase (std::remove_if (keyMappings.begin(), keyMappings.end(), [&] (auto& x) { return x.key == km.key; }), keyMappings.end());
        keyMappings.push_back (km);
        lastLearnMessage = BAL_TR ("Touche ") + k.getTextDescriptionWithIcons() + " -> " + session.describeTarget (learnTarget);
        learnTarget = {};
        sendChangeMessage();
        return true;
    }

    bool ControlRouter::handleKey (const juce::KeyPress& k)
    {
        const auto d = k.getTextDescription();
        bool found = false;
        for (auto km : keyMappings)   // copie : un bouton déclenché peut modifier la liste
            if (km.key == d)
            {
                applyMapped (km.target, 1.0f, 0.0f, 1.0f, true, true);
                lastActivity = BAL_TR ("Touche ") + k.getTextDescriptionWithIcons();
                found = true;
            }
        return found;
    }

    juce::String ControlRouter::describeKeysFor (const ControlTarget& t) const
    {
        juce::StringArray s;
        for (auto& km : keyMappings)
            if (km.target == t) s.add (juce::KeyPress::createFromDescription (km.key).getTextDescriptionWithIcons());
        return s.joinIntoString (", ");
    }

    void ControlRouter::removeMappingsForSlot (int slotId)
    {
        if (slotId == 0) return;
        forEachMappingList ([&] (auto& list, auto& stash)
        {
            for (auto it = list.begin(); it != list.end();)
                if (it->target.slotId == slotId) { stash.push_back ({ *it, 0 }); it = list.erase (it); } else ++it;
        });
        if (learnTarget.slotId == slotId) cancelLearn();
    }

    void ControlRouter::removeMappingsForRack (int rackId)
    {
        if (rackId == 0) return;
        forEachMappingList ([&] (auto& list, auto& stash)
        {
            for (auto it = list.begin(); it != list.end();)
                if (it->target.rackId == rackId) { stash.push_back ({ *it, 0 }); it = list.erase (it); } else ++it;
        });
        if (learnTarget.rackId == rackId) cancelLearn();
    }

    void ControlRouter::followObjects (ControlTarget::Type type, const std::vector<int>& before, const std::vector<int>& after)
    {
        if (before == after) return;
        auto indexIn = [] (const std::vector<int>& ids, int id)
        {
            const auto it = std::find (ids.begin(), ids.end(), id);
            return it == ids.end() ? -1 : (int) (it - ids.begin());
        };
        // liste entièrement remplacée (import) : aucun élément commun, les numéros restent la seule référence
        bool common = before.empty() || after.empty();
        for (int id : before) common = common || indexIn (after, id) >= 0;
        if (! common) return;

        forEachMappingList ([&] (auto& list, auto& stash)
        {
            for (auto it = list.begin(); it != list.end();)
            {
                if (it->target.type != type || ! juce::isPositiveAndBelow (it->target.index, (int) before.size())) { ++it; continue; }
                const int id = before[(size_t) it->target.index], now = indexIn (after, id);
                if (now >= 0) { it->target.index = now; ++it; }
                else { stash.push_back ({ *it, id }); it = list.erase (it); }
            }
            for (auto it = stash.begin(); it != stash.end();)
            {
                const int now = it->mapping.target.type == type && it->objectId != 0 ? indexIn (after, it->objectId) : -1;
                if (now < 0) { ++it; continue; }
                it->mapping.target.index = now;
                list.push_back (it->mapping);
                it = stash.erase (it);
            }
        });
        if (learnTarget.type == type && juce::isPositiveAndBelow (learnTarget.index, (int) before.size()))
        {
            const int now = indexIn (after, before[(size_t) learnTarget.index]);
            if (now >= 0) learnTarget.index = now; else cancelLearn();
        }
        sendChangeMessage();
    }

    void ControlRouter::reconcileTargets()
    {
        auto alive = [&] (const ControlTarget& t)
        {
            if (t.slotId != 0) return session.findSlot (t.slotId) != nullptr;
            return t.rackId == 0 || session.findRack (t.rackId) != nullptr;
        };
        forEachMappingList ([&] (auto& list, auto& stash)
        {
            auto lost = std::move (stash);
            stash.clear();
            for (auto it = list.begin(); it != list.end();)
                if (! alive (it->target)) { stash.push_back ({ *it, 0 }); it = list.erase (it); } else ++it;
            for (auto& s : lost)
                if (s.objectId == 0 && alive (s.mapping.target)) list.push_back (s.mapping); else stash.push_back (s);
        });
        sendChangeMessage();
    }

    //==========================================================================
    void ControlRouter::handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& m)
    {
        if (m.isActiveSense() || m.isMidiClock() || m.isQuarterFrame() || m.isFullFrame()) return; // MTC traité par le timecode
        juce::MessageManager::callAsync ([this, m, alive = std::weak_ptr<int> (aliveToken)] { if (! alive.expired()) handleMidi (m); });
    }

    void ControlRouter::applyMapped (const ControlTarget& t, float v, float minV, float maxV, bool toggle, bool pressed)
    {
        if (t.type == ControlTarget::Type::uiButton)
        {
            if (pressed && onUiButton) onUiButton (t.index);
            return;
        }
        if (t.isTrigger())
        {
            if (pressed) session.setTargetValue (t, 1.0f, Session::ChangeSource::controller);
            return;
        }
        if (toggle)
        {
            if (! pressed) return;
            const float cur = session.getTargetValue (t);
            session.setTargetValue (t, cur >= 0.5f ? 0.0f : 1.0f, Session::ChangeSource::controller);
            return;
        }
        session.setTargetValue (t, minV + v * (maxV - minV), Session::ChangeSource::controller);
    }

    void ControlRouter::handleMidi (const juce::MidiMessage& m)
    {
        const int ch = m.getChannel();

        // Learn
        if (learnTarget.isValid() && (m.isController() || m.isNoteOn() || m.isPitchWheel()))
        {
            MidiMapping mm;
            mm.channel = ch;
            mm.kind = m.isController() ? MidiMapping::Kind::cc : m.isNoteOn() ? MidiMapping::Kind::note : MidiMapping::Kind::pitchBend;
            mm.number = m.isController() ? m.getControllerNumber() : m.isNoteOn() ? m.getNoteNumber() : 0;
            mm.target = learnTarget;
            mm.toggle = mm.kind == MidiMapping::Kind::note && learnTarget.isToggle();
            // une source ne pilote qu'une cible
            midiMappings.erase (std::remove_if (midiMappings.begin(), midiMappings.end(), [&] (auto& x)
                { return x.channel == mm.channel && x.kind == mm.kind && x.number == mm.number; }), midiMappings.end());
            midiMappings.push_back (mm);
            lastLearnMessage = mm.describeSource() + " -> " + session.describeTarget (learnTarget);
            learnTarget = {};
            sendChangeMessage();
            return;
        }

        if (m.isProgramChange() && programChangeRecallsSnapshot)
        {
            ControlTarget t; t.type = ControlTarget::Type::snapshotRecall; t.index = m.getProgramChangeNumber();
            session.setTargetValue (t, 1.0f, Session::ChangeSource::controller);
            lastActivity = "PC " + juce::String (m.getProgramChangeNumber() + 1) + " -> snapshot";
            return;
        }

        // Commandes (GO, snapshot suivant, bascule…) sur un CC : un appui = passage au-dessus de la moitié.
        // Un potard ou un fader envoie des dizaines de valeurs par geste ; un bouton sans relâchement renvoie
        // toujours la même valeur.
        bool ccPressed = false;
        if (m.isController())
        {
            const int key = ch * 128 + m.getControllerNumber(), v = m.getControllerValue();
            const auto it = lastCcValue.find (key);
            ccPressed = v >= 64 && (it == lastCcValue.end() || it->second < 64 || it->second == v);
            lastCcValue[key] = v;
        }

        const auto mappings = midiMappings;   // copie : une commande peut modifier la liste
        for (auto& mm : mappings)
        {
            if (mm.channel != 0 && mm.channel != ch) continue;
            if (mm.kind == MidiMapping::Kind::cc && m.isController() && m.getControllerNumber() == mm.number)
            {
                const float v = m.getControllerValue() / 127.0f;
                applyMapped (mm.target, v, mm.minValue, mm.maxValue, mm.toggle, ccPressed);
                lastActivity = mm.describeSource() + " = " + juce::String (m.getControllerValue());
            }
            else if (mm.kind == MidiMapping::Kind::note && (m.isNoteOn() || m.isNoteOff()) && m.getNoteNumber() == mm.number)
            {
                const bool on = m.isNoteOn();
                if (mm.toggle || mm.target.isTrigger()) applyMapped (mm.target, on ? 1.0f : 0.0f, mm.minValue, mm.maxValue, true, on);
                else applyMapped (mm.target, on ? m.getFloatVelocity() : 0.0f, mm.minValue, mm.maxValue, false, on);
                lastActivity = mm.describeSource();
            }
            else if (mm.kind == MidiMapping::Kind::pitchBend && m.isPitchWheel())
            {
                applyMapped (mm.target, m.getPitchWheelValue() / 16383.0f, mm.minValue, mm.maxValue, false, true);
                lastActivity = mm.describeSource();
            }
        }
    }

    //==========================================================================
    float ControlRouter::oscArgToFloat (const juce::OSCArgument& a)
    {
        if (a.isFloat32()) return a.getFloat32();
        if (a.isInt32()) return (float) a.getInt32();
        if (a.isString()) return a.getString().getFloatValue();
        return 0.0f;
    }

    void ControlRouter::oscMessageReceived (const juce::OSCMessage& m) { handleOsc (m); }

    void ControlRouter::oscBundleReceived (const juce::OSCBundle& b)
    {
        for (auto& e : b)
        {
            if (e.isMessage()) handleOsc (e.getMessage());
            else if (e.isBundle()) oscBundleReceived (e.getBundle());
        }
    }

    void ControlRouter::handleOsc (const juce::OSCMessage& m)
    {
        const auto addr = m.getAddressPattern().toString();
        lastActivity = "OSC " + addr;

        if (learnTarget.isValid() && ! addr.startsWith ("/bal/"))
        {
            OscMapping om;
            om.address = addr;
            om.target = learnTarget;
            oscMappings.erase (std::remove_if (oscMappings.begin(), oscMappings.end(), [&] (auto& x) { return x.address == addr; }), oscMappings.end());
            oscMappings.push_back (om);
            lastLearnMessage = addr + " -> " + session.describeTarget (learnTarget);
            learnTarget = {};
            sendChangeMessage();
            return;
        }

        if (addr.startsWith ("/bal/") && handleBuiltInOsc (m)) return;

        const auto mappings = oscMappings;    // copie : une commande peut modifier la liste
        for (auto& om : mappings)
            if (om.address == addr)
            {
                const float v = m.size() > 0 ? oscArgToFloat (m[0]) : 1.0f;
                applyMapped (om.target, juce::jlimit (0.0f, 1.0f, v), om.minValue, om.maxValue, false, v >= 0.5f);
            }
    }

    /*  Schéma OSC intégré (index à partir de 1) :
          /bal/snapshot/recall <int index | string nom>     /bal/snapshot/next     /bal/snapshot/prev
          /bal/rack/<r>/mute <0|1>   /bal/rack/<r>/ingain <dB>   /bal/rack/<r>/outgain <dB>
          /bal/rack/<r>/slot/<s>/bypass|mute|solo <0|1>
          /bal/rack/<r>/slot/<s>/ingain|outgain <dB>    /bal/rack/<r>/slot/<s>/mix <0..1>
          /bal/rack/<r>/slot/<s>/param/<p> <0..1>
          /bal/transport/play   /bal/transport/stop   /bal/transport/locate <"hh:mm:ss:ff" | secondes>
          /bal/cue/go   /bal/cue/stop   /bal/cue/<n>/go   /bal/pad/<n> [1]                                   */
    bool ControlRouter::handleBuiltInOsc (const juce::OSCMessage& m)
    {
        auto parts = juce::StringArray::fromTokens (m.getAddressPattern().toString().substring (5), "/", "");
        parts.removeEmptyStrings();
        if (parts.isEmpty()) return false;
        const float arg = m.size() > 0 ? oscArgToFloat (m[0]) : 1.0f;
        ControlTarget t;

        if (parts[0] == "snapshot" && parts.size() >= 2)
        {
            if (parts[1] == "next") t.type = ControlTarget::Type::snapshotNext;
            else if (parts[1] == "prev") t.type = ControlTarget::Type::snapshotPrev;
            else if (parts[1] == "recall")
            {
                t.type = ControlTarget::Type::snapshotRecall;
                if (m.size() > 0 && m[0].isString()) t.index = session.findSnapshotByName (m[0].getString());
                else t.index = (int) arg - 1;
                if (t.index < 0) return true;
            }
            else return false;
            session.setTargetValue (t, 1.0f, Session::ChangeSource::controller);
            return true;
        }

        if (parts[0] == "panic")
        {
            t.type = ControlTarget::Type::panic;
            session.setTargetValue (t, 1.0f, Session::ChangeSource::controller);
            return true;
        }

        if (parts[0] == "cue" && parts.size() >= 2)
        {
            if (parts[1] == "go") t.type = ControlTarget::Type::cueGo;
            else if (parts[1] == "stop") t.type = ControlTarget::Type::cueStopAll;
            else if (parts[1] == "stoplist") t.type = ControlTarget::Type::cueStopList;
            else if (parts[1] == "stoppads") t.type = ControlTarget::Type::cueStopPads;
            else if (parts[1] == "pause") t.type = ControlTarget::Type::cuePause;
            else if (parts.size() >= 3 && parts[2] == "go") { t.type = ControlTarget::Type::cuePlay; t.index = parts[1].getIntValue() - 1; }
            else return false;
            session.setTargetValue (t, 1.0f, Session::ChangeSource::controller);
            return true;
        }

        if (parts[0] == "pad" && parts.size() >= 2)
        {
            t.type = ControlTarget::Type::padTrigger;
            t.index = parts[1].getIntValue() - 1;
            if (m.size() == 0 || arg >= 0.5f) session.setTargetValue (t, 1.0f, Session::ChangeSource::controller);
            return true;
        }

        if (parts[0] == "transport" && parts.size() >= 2)
        {
            if (parts[1] == "play") session.timecode.play();
            else if (parts[1] == "stop") session.timecode.stop();
            else if (parts[1] == "locate")
            {
                double secs = arg;
                if (m.size() > 0 && m[0].isString()) TimecodeFrame::parse (m[0].getString(), session.timecode.internalFps, secs);
                session.timecode.locate (secs);
            }
            return true;
        }

        if (parts[0] == "rack" && parts.size() >= 3)
        {
            auto rack = session.getRackAtPosition (parts[1].getIntValue() - 1);
            if (rack == nullptr) return true;
            t.rackId = rack->getId();
            if (parts[2] == "mute")    { t.type = ControlTarget::Type::rackMute; session.setTargetValue (t, arg, Session::ChangeSource::controller); return true; }
            if (parts[2] == "ingain")  { t.type = ControlTarget::Type::rackInGain; session.setTargetValue (t, ControlTarget::gainDbToNorm (arg), Session::ChangeSource::controller); return true; }
            if (parts[2] == "outgain") { t.type = ControlTarget::Type::rackOutGain; session.setTargetValue (t, ControlTarget::gainDbToNorm (arg), Session::ChangeSource::controller); return true; }

            if (parts[2] == "slot" && parts.size() >= 5)
            {
                auto slot = rack->getSlot (parts[3].getIntValue() - 1);
                if (slot == nullptr) return true;
                t.slotId = slot->getId();
                const auto& what = parts[4];
                float v = arg;
                if (what == "bypass") t.type = ControlTarget::Type::slotBypass;
                else if (what == "mute") t.type = ControlTarget::Type::slotMute;
                else if (what == "solo") t.type = ControlTarget::Type::slotSolo;
                else if (what == "mix") t.type = ControlTarget::Type::slotMix;
                else if (what == "ingain")  { t.type = ControlTarget::Type::slotInGain;  v = ControlTarget::gainDbToNorm (arg); }
                else if (what == "outgain") { t.type = ControlTarget::Type::slotOutGain; v = ControlTarget::gainDbToNorm (arg); }
                else if (what == "param" && parts.size() >= 6) { t.type = ControlTarget::Type::slotParam; t.param = parts[5].getIntValue() - 1; }
                else return false;
                session.setTargetValue (t, v, Session::ChangeSource::controller);
                return true;
            }
        }
        return false;
    }

    //==========================================================================
    void ControlRouter::timerCallback()
    {
        // Retour d'état : contrôleurs motorisés / LED et surfaces OSC
        if (feedbackOutput == nullptr && ! oscFeedbackEnabled) return;

        for (auto& mm : midiMappings)
        {
            if (mm.target.isTrigger() || feedbackOutput == nullptr) continue;
            const float v = session.getTargetValue (mm.target);
            const auto key = "m" + mm.describeSource();
            auto it = feedbackCache.find (key);
            if (it != feedbackCache.end() && std::abs (it->second - v) < 0.004f) continue;
            feedbackCache[key] = v;
            const int ch = mm.channel == 0 ? 1 : mm.channel;
            const float norm = juce::jlimit (0.0f, 1.0f, (v - mm.minValue) / juce::jmax (1.0e-6f, mm.maxValue - mm.minValue));
            if (mm.kind == MidiMapping::Kind::cc)
                feedbackOutput->sendMessageNow (juce::MidiMessage::controllerEvent (ch, mm.number, juce::roundToInt (norm * 127.0f)));
            else if (mm.kind == MidiMapping::Kind::note)
                feedbackOutput->sendMessageNow (norm >= 0.5f ? juce::MidiMessage::noteOn (ch, mm.number, (juce::uint8) 127)
                                                             : juce::MidiMessage::noteOff (ch, mm.number));
        }

        if (oscFeedbackEnabled)
        {
            auto racks = session.getAllRacksOrdered();
            for (size_t r = 0; r < racks.size(); ++r)
            {
                auto slots = racks[r]->getSlots();
                for (size_t s = 0; s < slots.size(); ++s)
                {
                    const auto base = "/bal/rack/" + juce::String ((int) r + 1) + "/slot/" + juce::String ((int) s + 1);
                    auto send = [&] (const juce::String& a, float v)
                    {
                        auto it = feedbackCache.find (a);
                        if (it != feedbackCache.end() && std::abs (it->second - v) < 1.0e-4f) return;
                        feedbackCache[a] = v;
                        oscSender.send (juce::OSCMessage (juce::OSCAddressPattern (a), v));
                    };
                    send (base + "/bypass", slots[s]->bypass.load() ? 1.0f : 0.0f);
                    send (base + "/mute", slots[s]->mute.load() ? 1.0f : 0.0f);
                    send (base + "/solo", slots[s]->solo.load() ? 1.0f : 0.0f);
                }
            }
        }
    }

    //==========================================================================
    juce::ValueTree ControlRouter::toValueTree() const
    {
        juce::ValueTree v ("CONTROL");
        v.setProperty ("oscPort", oscPort, nullptr);
        v.setProperty ("oscFbHost", oscFeedbackHost, nullptr);
        v.setProperty ("oscFbPort", oscFeedbackPort, nullptr);
        v.setProperty ("oscFb", oscFeedbackEnabled, nullptr);
        v.setProperty ("pcSnapshots", programChangeRecallsSnapshot, nullptr);
        v.setProperty ("midiIn", enabledMidiInputs.joinIntoString ("\n"), nullptr);
        v.setProperty ("midiFb", feedbackOutputId, nullptr);
        for (auto& m : midiMappings) v.appendChild (m.toValueTree(), nullptr);
        for (auto& m : oscMappings) v.appendChild (m.toValueTree(), nullptr);
        for (auto& m : keyMappings) v.appendChild (m.toValueTree(), nullptr);
        for (auto& [h, nm] : uiButtonNames)
        {
            juce::ValueTree u ("UIBUTTON");
            u.setProperty ("hash", h, nullptr);
            u.setProperty ("id", nm, nullptr);
            v.appendChild (u, nullptr);
        }
        return v;
    }

    void ControlRouter::fromValueTree (const juce::ValueTree& v)
    {
        // les commandes appartiennent à la session (elles visent ses racks, ses cues…) ; les réglages des
        // périphériques sont gardés quand la session n'en contient pas (nouvelle session)
        midiMappings.clear();
        oscMappings.clear();
        keyMappings.clear();
        uiButtonNames.clear();
        stashedMidi.clear(); stashedOsc.clear(); stashedKeys.clear();
        learnTarget = {};
        if (! v.isValid()) { sendChangeMessage(); return; }
        for (auto c : v)
        {
            if (c.hasType ("KEYMAP")) keyMappings.push_back (KeyMapping::fromValueTree (c));
            if (c.hasType ("UIBUTTON")) uiButtonNames[(int) c.getProperty ("hash")] = c.getProperty ("id").toString();
            if (c.hasType ("MIDIMAP")) midiMappings.push_back (MidiMapping::fromValueTree (c));
            else if (c.hasType ("OSCMAP")) oscMappings.push_back (OscMapping::fromValueTree (c));
        }
        programChangeRecallsSnapshot = v.getProperty ("pcSnapshots", true);
        if (v.hasProperty ("midiIn"))
        {
            auto ids = juce::StringArray::fromLines (v["midiIn"].toString());
            ids.removeEmptyStrings();
            setMidiInputsEnabled (ids);
        }
        setMidiFeedbackOutput (v.getProperty ("midiFb", "").toString());
        setOscReceivePort ((int) v.getProperty ("oscPort", 9000));
        setOscFeedback (v.getProperty ("oscFbHost", "127.0.0.1").toString(), (int) v.getProperty ("oscFbPort", 9001), (bool) v.getProperty ("oscFb", false));
        sendChangeMessage();
    }
}
