#pragma once

#include "../BalCommon.h"

namespace bal
{
    class Session;

    /** Télécommande web : petit serveur HTTP sur le réseau local (Wi-Fi de la régie).
        Un téléphone ou une tablette ouvre http://<adresse de l'ordinateur>:<port> dans son navigateur :
        GO, STOP TOUT, cue list, pads, snapshots, mutes des racks, notes en gros.
        Aucune application à installer. Code PIN facultatif.

        Le réseau est servi sur un thread à part ; toute lecture / action sur la session passe
        par le thread message (jamais par le thread audio). */
    class RemoteServer : private juce::Thread
    {
    public:
        explicit RemoteServer (Session& s);
        ~RemoteServer() override;

        /** Démarre l'écoute (port 1024..65535). Renvoie un message d'erreur, vide si OK. */
        juce::String start (int port, const juce::String& pin);
        void stop();
        bool isRunning() const                  { return isThreadRunning() && listening.load(); }
        int getPort() const                     { return port; }

        /** Adresses à taper sur le téléphone (IPv4 du réseau local). */
        juce::StringArray getUrls() const;
        /** Essai depuis l'ordinateur lui-même (page complète). Vide = OK, sinon la raison. Bloquant : hors thread message. */
        juce::String selfTest (int timeoutMs = 3000);
        static juce::String testPort (int port, int timeoutMs);
        /** Diagnostic : connexions reçues, et dernier appareil (adresse) vu. */
        std::atomic<int> connectionsReceived { 0 }, pagesServed { 0 };
        juce::String getLastClient() const { const juce::ScopedLock sl (clientsLock); return lastClient; }
        /** Appareils vus dans les 10 dernières secondes. */
        int getNumRecentClients() const;

        /** Construit la réponse à une requête (utilisé aussi par les tests, sans réseau).
            path = chemin + paramètres (« /api/state?pin=1234 »). */
        struct Response { int status = 200; juce::String contentType, body; };
        Response handle (const juce::String& method, const juce::String& path, const juce::String& clientAddress);

        /** Page web de la télécommande (HTML + CSS + JS autonomes). */
        static juce::String getPageHtml();

    private:
        void run() override;
        void serveConnection (std::unique_ptr<juce::StreamingSocket> socket);
        juce::String buildStateJson();
        bool runCommand (const juce::StringPairArray& q, juce::String& error);
        /** Exécute f sur le thread message et attend (au plus timeoutMs). f peut encore s'exécuter après un
            délai dépassé : elle ne doit capturer que des copies ou des shared_ptr, jamais une variable locale. */
        bool onMessageThread (std::function<void()> f, int timeoutMs = 1500);

        Session& session;
        std::unique_ptr<juce::StreamingSocket> listener;
        juce::ThreadPool workers { 4 };
        std::atomic<bool> listening { false };
        int port = 8080;
        juce::String pin;
        mutable juce::CriticalSection clientsLock;
        std::map<juce::String, double> clients;
        struct PinFailures { int count = 0; double firstMs = 0.0; };
        std::map<juce::String, PinFailures> pinFailures;     // essais de code faux, par appareil
        juce::String lastClient;
        std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
    };
}
