#include "RemoteServer.h"
#include "Session.h"
#include "AudioPlayer.h"
#include "PluginRunner.h"
#include <BalFonts.h>

namespace bal
{
    RemoteServer::RemoteServer (Session& s) : juce::Thread ("BAL telecommande"), session (s) {}

    RemoteServer::~RemoteServer()
    {
        alive->store (false);
        stop();
    }

    juce::String RemoteServer::start (int p, const juce::String& code)
    {
        stop();
        port = juce::jlimit (1024, 65535, p);
        pin = code.retainCharacters ("0123456789");
        listener = std::make_unique<juce::StreamingSocket>();
        if (! listener->createListener (port))
        {
            listener.reset();
            return BAL_TR ("Port ") + juce::String (port) + BAL_TR (" déjà utilisé ou refusé par le système");
        }
        listening.store (true);
        startThread (juce::Thread::Priority::low);
        return {};
    }

    void RemoteServer::stop()
    {
        listening.store (false);
        signalThreadShouldExit();
        if (listener != nullptr) listener->close();
        stopThread (3000);
        workers.removeAllJobs (true, 3000);
        listener.reset();
    }

    juce::StringArray RemoteServer::getUrls() const
    {
        juce::StringArray urls;
        for (auto& a : juce::IPAddress::getAllAddresses (false))
        {
            const auto t = a.toString();
            if (t.startsWith ("127.") || t.startsWith ("169.254.") || t == "0.0.0.0") continue;
            urls.addIfNotAlreadyThere ("http://" + t + (port == 80 ? juce::String() : ":" + juce::String (port)));
        }
        return urls;
    }

    int RemoteServer::getNumRecentClients() const
    {
        const juce::ScopedLock sl (clientsLock);
        const double now = juce::Time::getMillisecondCounterHiRes();
        int n = 0;
        for (auto& c : clients) if (now - c.second < 10000.0) ++n;
        return n;
    }

    //==========================================================================
    void RemoteServer::run()
    {
        while (! threadShouldExit() && listener != nullptr)
        {
            std::unique_ptr<juce::StreamingSocket> client (listener->waitForNextConnection());
            if (threadShouldExit()) break;
            if (client == nullptr) { wait (50); continue; }
            struct Job : juce::ThreadPoolJob
            {
                Job (RemoteServer& o, std::unique_ptr<juce::StreamingSocket> s) : ThreadPoolJob ("BAL http"), owner (o), sock (std::move (s)) {}
                JobStatus runJob() override { owner.serveConnection (std::move (sock)); return jobHasFinished; }
                RemoteServer& owner;
                std::unique_ptr<juce::StreamingSocket> sock;
            };
            workers.addJob (new Job (*this, std::move (client)), true);
        }
        listening.store (false);
    }

    void RemoteServer::serveConnection (std::unique_ptr<juce::StreamingSocket> sock)
    {
        // lecture de l'en-tête HTTP (≤ 8 Ko, 3 s max)
        juce::MemoryBlock data;
        char buf[2048];
        const double t0 = juce::Time::getMillisecondCounterHiRes();
        while (data.getSize() < 8192 && juce::Time::getMillisecondCounterHiRes() - t0 < 3000.0)
        {
            if (sock->waitUntilReady (true, 500) <= 0) { if (! sock->isConnected()) return; continue; }
            const int n = sock->read (buf, (int) sizeof (buf), false);
            if (n <= 0) break;
            data.append (buf, (size_t) n);
            if (data.toString().contains ("\r\n\r\n")) break;
        }
        const auto req = data.toString();
        const auto line = req.upToFirstOccurrenceOf ("\r\n", false, false);
        const auto method = line.upToFirstOccurrenceOf (" ", false, false);
        const auto path = line.fromFirstOccurrenceOf (" ", false, false).upToLastOccurrenceOf (" ", false, false);
        if (method.isEmpty() || path.isEmpty()) return;

        const auto r = handle (method, path, sock->getHostName());
        const juce::String statusText = r.status == 200 ? "OK" : r.status == 401 ? "Unauthorized" : r.status == 404 ? "Not Found" : "Error";
        juce::MemoryOutputStream body;
        body.writeString (r.body);   // UTF-8
        const size_t len = body.getDataSize() > 0 ? body.getDataSize() - 1 : 0;   // sans le zéro final
        juce::String head;
        head << "HTTP/1.1 " << r.status << " " << statusText << "\r\n"
             << "Content-Type: " << r.contentType << "\r\n"
             << "Content-Length: " << (int) len << "\r\n"
             << "Cache-Control: no-store\r\n"
             << "Connection: close\r\n\r\n";
        sock->write (head.toRawUTF8(), (int) head.getNumBytesAsUTF8());
        if (len > 0) sock->write (body.getData(), (int) len);
        sock->close();
    }

    bool RemoteServer::onMessageThread (std::function<void()> f, int timeoutMs)
    {
        if (juce::MessageManager::getInstance()->isThisTheMessageThread()) { f(); return true; }
        auto done = std::make_shared<juce::WaitableEvent>();
        juce::MessageManager::callAsync ([f, done, a = alive] { if (a->load()) f(); done->signal(); });
        return done->wait (timeoutMs);
    }

    //==========================================================================
    RemoteServer::Response RemoteServer::handle (const juce::String& method, const juce::String& fullPath, const juce::String& clientAddress)
    {
        juce::ignoreUnused (method);
        Response r;
        const auto path = fullPath.upToFirstOccurrenceOf ("?", false, false);
        juce::StringPairArray q;
        for (auto& kv : juce::StringArray::fromTokens (fullPath.fromFirstOccurrenceOf ("?", false, false), "&", ""))
            if (kv.isNotEmpty())
                q.set (juce::URL::removeEscapeChars (kv.upToFirstOccurrenceOf ("=", false, false)),
                       juce::URL::removeEscapeChars (kv.fromFirstOccurrenceOf ("=", false, false).replaceCharacter ('+', ' ')));

        if (path == "/" || path == "/index.html" || path == "/pads")
        {
            r.contentType = "text/html; charset=utf-8";
            r.body = getPageHtml();
            return r;
        }
        if (path == "/favicon.png" || path == "/icon.png")
        {
            r.contentType = "image/png";
            r.status = 404;   // icône servie en base64 dans la page
            return r;
        }
        if (! path.startsWith ("/api/")) { r.status = 404; r.contentType = "text/plain"; r.body = "404"; return r; }

        r.contentType = "application/json; charset=utf-8";
        if (pin.isNotEmpty() && q["pin"] != pin)
        {
            r.status = 401;
            r.body = "{\"error\":\"pin\"}";
            return r;
        }
        {
            const juce::ScopedLock sl (clientsLock);
            clients[clientAddress] = juce::Time::getMillisecondCounterHiRes();
        }

        if (path == "/api/state")
        {
            juce::String json;
            if (! onMessageThread ([&] { json = buildStateJson(); })) { r.status = 503; r.body = "{\"error\":\"busy\"}"; return r; }
            r.body = json;
            return r;
        }
        if (path == "/api/cmd")
        {
            juce::String err;
            bool ok = false;
            if (! onMessageThread ([&] { ok = runCommand (q, err); })) { r.status = 503; r.body = "{\"error\":\"busy\"}"; return r; }
            r.status = ok ? 200 : 400;
            r.body = ok ? juce::String ("{\"ok\":true}") : "{\"error\":" + juce::JSON::toString (err) + "}";
            return r;
        }
        r.status = 404;
        r.body = "{\"error\":\"404\"}";
        return r;
    }

    juce::String RemoteServer::buildStateJson()
    {
        auto& pl = *session.player;
        auto* root = new juce::DynamicObject();
        juce::var rootVar (root);
        root->setProperty ("app", "BAL " BAL_VERSION_STRING);
        root->setProperty ("lang", isEnglish() ? "en" : "fr");
        root->setProperty ("session", session.currentFile.existsAsFile() ? session.currentFile.getFileNameWithoutExtension() : BAL_TR ("Sans titre"));
        root->setProperty ("timecode", session.timecode.getDisplayString());
        root->setProperty ("live", PluginWindow::editLocked.load());

        auto cueVar = [&] (const AudioCue& c, int n)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("n", n);
            o->setProperty ("name", c.name);
            o->setProperty ("note", c.notes);
            o->setProperty ("colour", "#" + c.colour.toDisplayString (false));
            const bool playing = pl.isPlaying (c.id);
            o->setProperty ("playing", playing);
            const double dur = c.playDuration();
            o->setProperty ("dur", dur);
            o->setProperty ("pos", playing ? std::fmod (pl.getPositionSeconds (c.id), juce::jmax (0.001, dur)) : 0.0);
            o->setProperty ("ok", c.media != nullptr);
            return juce::var (o);
        };

        juce::Array<juce::var> cues;
        for (size_t i = 0; i < pl.cues.size(); ++i) cues.add (cueVar (*pl.cues[i], (int) i + 1));
        root->setProperty ("cues", cues);
        root->setProperty ("standby", pl.standby);

        juce::Array<juce::var> pads;
        for (int i = 0; i < AudioPlayer::numPads; ++i)
        {
            if (auto& p = pl.pads[(size_t) i])
            {
                auto v = cueVar (*p, i + 1);
                v.getDynamicObject()->setProperty ("mode", (int) p->padMode);
                pads.add (v);
            }
            else pads.add (juce::var());
        }
        root->setProperty ("pads", pads);

        juce::Array<juce::var> snaps;
        for (size_t i = 0; i < session.snapshots.size(); ++i)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("n", (int) i + 1);
            o->setProperty ("name", session.snapshots[i].name);
            o->setProperty ("note", session.snapshots[i].notes);
            snaps.add (juce::var (o));
        }
        root->setProperty ("snapshots", snaps);
        root->setProperty ("currentSnapshot", session.currentSnapshot);

        juce::Array<juce::var> racks;
        for (auto& rk : session.getAllRacksOrdered())
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("id", rk->getId());
            o->setProperty ("name", rk->name);
            o->setProperty ("mute", rk->mute.load());
            float lvl = 0.0f;
            for (int c = 0; c < rk->getNumChannels(); ++c) lvl = juce::jmax (lvl, rk->outMeters[c].peak.load());
            o->setProperty ("level", juce::jlimit (0.0, 1.0, (juce::Decibels::gainToDecibels (lvl, -60.0f) + 60.0) / 60.0));
            racks.add (juce::var (o));
        }
        root->setProperty ("racks", racks);

        juce::Array<juce::var> alerts;
        bool onlyPreparation = true;
        for (auto& a : session.getEngineAlerts())
        {
            alerts.add (a.engineName + " : " + a.message);
            if (a.kind != Session::EngineAlert::Kind::preparation) onlyPreparation = false;
        }
        root->setProperty ("alertLevel", alerts.isEmpty() ? "none" : onlyPreparation ? "info" : "warn");
        root->setProperty ("alerts", alerts);
        return juce::JSON::toString (rootVar, true);
    }

    bool RemoteServer::runCommand (const juce::StringPairArray& q, juce::String& error)
    {
        using T = ControlTarget::Type;
        const auto action = q["action"];
        const int i = q["i"].getIntValue();
        auto fire = [&] (T type, int index = 0, int rackId = 0, float v = 1.0f)
        {
            ControlTarget t; t.type = type; t.index = index; t.rackId = rackId;
            session.setTargetValue (t, v, Session::ChangeSource::controller);
        };
        auto& pl = *session.player;
        if (action == "go")            fire (T::cueGo);
        else if (action == "stopall")  fire (T::cueStopAll);
        else if (action == "standby")  { if (! juce::isPositiveAndBelow (i, (int) pl.cues.size() + 1)) { error = "index"; return false; } pl.setStandby (i); }
        else if (action == "playcue")  { if (! juce::isPositiveAndBelow (i, (int) pl.cues.size())) { error = "index"; return false; } fire (T::cuePlay, i); }
        else if (action == "stopcue")  { if (! juce::isPositiveAndBelow (i, (int) pl.cues.size())) { error = "index"; return false; } pl.stopCue (pl.cues[(size_t) i]->id); }
        else if (action == "pad")      { if (! juce::isPositiveAndBelow (i, AudioPlayer::numPads)) { error = "index"; return false; } fire (T::padTrigger, i); fire (T::padTrigger, i, 0, 0.0f); }
        else if (action == "snapnext") fire (T::snapshotNext);
        else if (action == "snapprev") fire (T::snapshotPrev);
        else if (action == "snap")     { if (! juce::isPositiveAndBelow (i, (int) session.snapshots.size())) { error = "index"; return false; } fire (T::snapshotRecall, i); }
        else if (action == "mute")
        {
            const int rackId = q["rack"].getIntValue();
            if (session.findRack (rackId) == nullptr) { error = "rack"; return false; }
            fire (T::rackMute, 0, rackId, q["on"] == "1" ? 1.0f : 0.0f);
        }
        else { error = "action"; return false; }
        return true;
    }

    juce::String RemoteServer::getPageHtml()
    {
        return juce::String::fromUTF8 (BalFonts::remote_html, BalFonts::remote_htmlSize);
    }
}
