#include "RemoteServer.h"
#include "Session.h"
#include "AudioPlayer.h"
#include "PluginRunner.h"
#include <BalFonts.h>
#if ! JUCE_WINDOWS
 #include <sys/socket.h>
#endif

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
        pin = code.retainCharacters ("0123456789");
        // port demandé, sinon les suivants (8080 est souvent déjà pris sous Windows)
        const int wanted = juce::jlimit (1024, 65525, p);
        for (int candidate = wanted; candidate < wanted + 10; ++candidate)
        {
            listener = std::make_unique<juce::StreamingSocket>();
            if (listener->createListener (candidate))
            {
                port = candidate;
                listening.store (true);
                startThread (juce::Thread::Priority::low);
                return {};
            }
            listener.reset();
        }
        port = wanted;
        return BAL_TR ("Ports ") + juce::String (wanted) + "-" + juce::String (wanted + 9) + BAL_TR (" déjà utilisés ou refusés par le système");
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
        // Adresses du réseau local, la plus probable d'abord (box / routeur Wi-Fi : 192.168.x.x, puis 10.x,
        // puis 172.16-31.x, souvent des cartes virtuelles : Hyper-V, WSL, VPN…).
        std::vector<std::pair<int, juce::String>> found;
        for (auto& a : juce::IPAddress::getAllAddresses (false))
        {
            const auto t = a.toString();
            if (t.startsWith ("127.") || t.startsWith ("169.254.") || t == "0.0.0.0" || t.isEmpty()) continue;
            int rank = 3;
            if (t.startsWith ("192.168.")) rank = t.startsWith ("192.168.56.") ? 4 : 0;   // .56 = VirtualBox
            else if (t.startsWith ("10.")) rank = 1;
            else if (t.startsWith ("172.")) rank = 2;
            found.push_back ({ rank, t });
        }
        std::stable_sort (found.begin(), found.end(), [] (auto& a, auto& b) { return a.first < b.first; });
        juce::StringArray urls;
        for (auto& f : found) urls.addIfNotAlreadyThere ("http://" + f.second + (port == 80 ? juce::String() : ":" + juce::String (port)));
        return urls;
    }

    juce::String RemoteServer::selfTest (int timeoutMs)
    {
        // l'ordinateur se connecte à sa propre télécommande, comme le ferait un téléphone
        return isRunning() ? testPort (port, timeoutMs) : BAL_TR ("arrêtée");
    }

    juce::String RemoteServer::testPort (int port, int timeoutMs)
    {
        juce::StreamingSocket s;
        if (! s.connect ("127.0.0.1", port, timeoutMs)) return BAL_TR ("connexion refusée sur le port ") + juce::String (port);
        const juce::String req = "GET / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
        s.write (req.toRawUTF8(), (int) req.getNumBytesAsUTF8());
        juce::MemoryBlock got;
        char b[8192];
        const double start = juce::Time::getMillisecondCounterHiRes();
        while (juce::Time::getMillisecondCounterHiRes() - start < timeoutMs)
        {
            if (s.waitUntilReady (true, 500) <= 0) { if (! s.isConnected()) break; continue; }
            const int n = s.read (b, (int) sizeof (b), false);
            if (n <= 0) break;
            got.append (b, (size_t) n);
        }
        const auto text = got.toString();
        if (! text.startsWith ("HTTP/1.1 200")) return BAL_TR ("pas de réponse correcte");
        const int expected = text.fromFirstOccurrenceOf ("Content-Length: ", false, true).getIntValue();
        const int bodyLen = (int) got.getSize() - (text.indexOf ("\r\n\r\n") + 4);
        if (expected <= 0 || bodyLen < expected) return BAL_TR ("page incomplète (") + juce::String (bodyLen) + " / " + juce::String (expected) + ")";
        return {};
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
        ++connectionsReceived;
        {
            const juce::ScopedLock sl (clientsLock);
            lastClient = sock->getHostName();
        }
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
        const juce::String statusText = r.status == 200 ? "OK" : r.status == 401 ? "Unauthorized" : r.status == 404 ? "Not Found" : r.status == 429 ? "Too Many Requests" : "Error";
        juce::MemoryOutputStream body;
        body.writeString (r.body);   // UTF-8
        const size_t len = body.getDataSize() > 0 ? body.getDataSize() - 1 : 0;   // sans le zéro final
        juce::String head;
        head << "HTTP/1.1 " << r.status << " " << statusText << "\r\n"
             << "Content-Type: " << r.contentType << "\r\n"
             << "Content-Length: " << (int) len << "\r\n"
             << "Cache-Control: no-store\r\n"
             << "Access-Control-Allow-Origin: *\r\n"
             << "Connection: close\r\n\r\n";

        // La lecture ci-dessus a mis la connexion en mode non bloquant (JUCE). Sous Windows, un envoi
        // dans ce mode ne part qu'en partie (tampon réseau plus petit) : la page arrivait tronquée.
        // On repasse en mode bloquant (lecture de 0 octet) et on envoie tout, morceau par morceau.
        sock->read (buf, 0, true);
       #if ! JUCE_WINDOWS
        // essais : simuler le petit tampon d'envoi de Windows (BAL_REMOTE_SMALL_SNDBUF=1)
        if (std::getenv ("BAL_REMOTE_SMALL_SNDBUF") != nullptr)
        {
            int sz = 2048;
            setsockopt (sock->getRawSocketHandle(), SOL_SOCKET, SO_SNDBUF, &sz, sizeof (sz));
        }
       #endif
        auto writeAll = [&] (const char* p, size_t n)
        {
            const double start = juce::Time::getMillisecondCounterHiRes();
            while (n > 0 && juce::Time::getMillisecondCounterHiRes() - start < 8000.0)
            {
                if (sock->waitUntilReady (false, 1000) <= 0) { if (! sock->isConnected()) return false; continue; }
                const int w = sock->write (p, (int) juce::jmin (n, (size_t) 16384));
                if (w <= 0) { juce::Thread::sleep (3); continue; }
                p += w; n -= (size_t) w;
            }
            return n == 0;
        };
        if (writeAll (head.toRawUTF8(), head.getNumBytesAsUTF8()) && len > 0)
            writeAll (static_cast<const char*> (body.getData()), len);
        // fermeture propre : laisser le temps au navigateur de tout recevoir avant de couper
        juce::Thread::sleep (20);
        sock->close();
    }

    bool RemoteServer::onMessageThread (std::function<void()> f, int timeoutMs)
    {
        if (juce::MessageManager::getInstance()->isThisTheMessageThread()) { f(); return true; }
        struct Call { juce::WaitableEvent done; std::atomic<int> state { 0 }; };   // 0 en attente, 1 pris, 2 abandonné
        auto call = std::make_shared<Call>();
        juce::MessageManager::callAsync ([f, call, a = alive]
        {
            int expected = 0;
            if (! call->state.compare_exchange_strong (expected, 1)) return;   // le téléphone a déjà reçu « occupé » : rien ne part en retard
            if (a->load()) f();
            call->done.signal();
        });
        if (call->done.wait (timeoutMs)) return true;
        int expected = 0;
        if (call->state.compare_exchange_strong (expected, 2)) return false;
        return call->done.wait (timeoutMs);    // commencé juste à temps : on attend sa fin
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
            ++pagesServed;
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
        if (pin.isNotEmpty())
        {
            // code PIN : 10 essais faux par minute et par appareil (sinon 4 chiffres se devinent en quelques secondes)
            const juce::ScopedLock sl (clientsLock);
            const double now = juce::Time::getMillisecondCounterHiRes();
            auto& fail = pinFailures[clientAddress];
            if (fail.count > 0 && now - fail.firstMs > 60000.0) fail = {};
            const bool blocked = fail.count >= 10, good = q["pin"] == pin;
            if (blocked || ! good)
            {
                if (! blocked && q["pin"].isNotEmpty()) { if (fail.count++ == 0) fail.firstMs = now; }
                r.status = blocked ? 429 : 401;
                r.body = "{\"error\":\"pin\"}";
                return r;
            }
            pinFailures.erase (clientAddress);
        }
        {
            const juce::ScopedLock sl (clientsLock);
            clients[clientAddress] = juce::Time::getMillisecondCounterHiRes();
        }

        if (path == "/api/state")
        {
            auto json = std::make_shared<juce::String>();
            if (! onMessageThread ([this, json] { *json = buildStateJson(); })) { r.status = 503; r.body = "{\"error\":\"busy\"}"; return r; }
            r.body = *json;
            return r;
        }
        if (path == "/api/cmd")
        {
            struct Result { juce::String err; bool ok = false; };
            auto res = std::make_shared<Result>();
            if (! onMessageThread ([this, q, res] { res->ok = runCommand (q, res->err); })) { r.status = 503; r.body = "{\"error\":\"busy\"}"; return r; }
            r.status = res->ok ? 200 : 400;
            r.body = res->ok ? juce::String ("{\"ok\":true}") : "{\"error\":" + juce::JSON::toString (res->err) + "}";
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
        root->setProperty ("padCols", pl.padCols);
        for (int i = 0; i < pl.getNumActivePads(); ++i)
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
        else if (action == "stoplist") fire (T::cueStopList);
        else if (action == "stoppads") fire (T::cueStopPads);
        else if (action == "pause")    fire (T::cuePause);
        else if (action == "panic")    fire (T::panic);
        else if (action == "standby")  { if (! juce::isPositiveAndBelow (i, (int) pl.cues.size() + 1)) { error = "index"; return false; } pl.setStandby (i); }
        else if (action == "playcue")  { if (! juce::isPositiveAndBelow (i, (int) pl.cues.size())) { error = "index"; return false; } fire (T::cuePlay, i); }
        else if (action == "stopcue")  { if (! juce::isPositiveAndBelow (i, (int) pl.cues.size())) { error = "index"; return false; } pl.stopCue (pl.cues[(size_t) i]->id); }
        else if (action == "pad")      { if (! juce::isPositiveAndBelow (i, AudioPlayer::numPads)) { error = "index"; return false; } fire (T::padTrigger, i); fire (T::padTrigger, i, 0, 0.0f); }
        else if (action == "cueprev")  { if (pl.standby > 0) pl.setStandby (pl.standby - 1); }
        else if (action == "cuenext")  { if (pl.standby < (int) pl.cues.size()) pl.setStandby (pl.standby + 1); }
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
