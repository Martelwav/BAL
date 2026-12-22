#pragma once

#include "Rack.h"
#include "ClockBridge.h"
#include "Multitrack.h"
#include "RackWorkerPool.h"

namespace bal
{
    /** Écouteur des entrées brutes d'un moteur (lecture LTC, etc.). Appelé sur le thread audio. */
    struct AudioInputTap
    {
        virtual ~AudioInputTap() = default;
        virtual void audioInputReceived (int engineId, const float* const* in, int numIn, int numSamples, double sampleRate) = 0;
    };

    struct AudioOutputSource;

    /** Un moteur audio = un périphérique (ASIO, CoreAudio, WASAPI, DirectSound, JACK, ALSA…)
        qui fait tourner ses propres racks. BAL peut faire tourner plusieurs moteurs en parallèle. */
    class AudioEngine : public juce::AudioIODeviceCallback,
                        public juce::ChangeBroadcaster,
                        private juce::ChangeListener
    {
    public:
        explicit AudioEngine (int id = 0);
        ~AudioEngine() override;

        int getId() const                                   { return id; }
        juce::String name { "Moteur A" };
        juce::AudioDeviceManager& getDeviceManager()        { return deviceManager; }

        /** Ouvre le périphérique (état XML sauvegardé, ou périphérique par défaut). */
        juce::String initialise (const juce::XmlElement* savedState);
        std::unique_ptr<juce::XmlElement> saveDeviceState() const;

        void addRack (std::shared_ptr<Rack> rack);
        void removeRack (int rackId);
        std::vector<std::shared_ptr<Rack>> getRacks() const;
        bool hasRack (int rackId) const;

        /** Ponts d'horloge : sortants (ce moteur écrit ses entrées) et entrants (ce moteur les relit). */
        RcuList<ClockBridge> outBridges, inBridges;
        /** Thread message : libère les anciennes listes. */
        void collectGarbage();
        /** Taille de bloc nominale du périphérique. */
        int getDeviceBlockSize() const                      { return blockSize.load(); }

        double getSampleRate() const                        { return sampleRate.load(); }
        int getBlockSize() const                            { return blockSize.load(); }
        int getNumInputChannels() const;
        int getNumOutputChannels() const;
        juce::StringArray getInputChannelNames() const;
        juce::StringArray getOutputChannelNames() const;
        juce::String getDeviceDescription() const;
        double getCpuUsage() const                          { return deviceManager.getCpuUsage(); }
        int getXRunCount() const;

        std::atomic<AudioInputTap*> inputTap { nullptr };
        std::atomic<AudioOutputSource*> outputSource { nullptr };
        /** Enregistreur / lecteur multipiste (balance virtuelle). */
        std::atomic<InputStage*> inputStage { nullptr };

        /** Latence d'entrée + sortie du périphérique (inclut les buffers), en échantillons. */
        int getDeviceLatencySamples() const;
        /** Charge temps réel totale des racks de ce moteur (0..1). */
        float getRacksCpuLoad() const;
        PeakMeter deviceInMeters[64], deviceOutMeters[64];

        // AudioIODeviceCallback
        void audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const* out, int numOut,
                                               int numSamples, const juce::AudioIODeviceCallbackContext&) override;
        void audioDeviceAboutToStart (juce::AudioIODevice*) override;
        void audioDeviceStopped() override;
        void audioDeviceError (const juce::String& message) override;

        juce::String lastError;

        //======================================================================
        /** Carte son prévue (préparation sans carte) : dernière carte réellement ouverte avec ses canaux,
            gardée dans la session pour que le routage reste éditable et lisible hors du lieu du spectacle. */
        juce::String expectedDevice;
        juce::StringArray expectedIns, expectedOuts;
        /** État XML de la carte tel que chargé depuis la session (réécrit tel quel si la carte est absente). */
        juce::String loadedDeviceState;
        bool isDeviceOpen() const;
        bool hasEverOpened() const                          { return hasGoodSetup; }

        //======================================================================
        /** Santé du moteur, évaluée sur le thread message (≈ 3 fois par seconde). */
        enum class Health { ok = 0, unstable, disconnected };
        struct HealthReport { Health state = Health::ok; juce::String message; };
        HealthReport checkHealth();
        HealthReport getLastHealth() const { return lastHealth; }
        /** Tentative automatique de réouverture du dernier périphérique valide. */
        bool autoReconnect = true;

    private:
        void changeListenerCallback (juce::ChangeBroadcaster*) override;
        void prepareRacksOnMessageThread();
    public:
        /** Ouvre un périphérique en essayant des variantes si le réglage exact échoue (pause puis
            nouvel essai, fréquence/buffer par défaut, sortie seule). Thread message uniquement. */
        juce::String openDeviceRobust (const juce::String& type, juce::AudioDeviceManager::AudioDeviceSetup setup);
        /** Remarque laissée par la dernière ouverture de repli (vide si le réglage exact a marché). */
        juce::String lastOpenNote;

        /** Caler automatiquement la fréquence du moteur sur celle du driver (réglage de l'application). */
        static inline std::atomic<bool> matchDriverRate { true };
        /** Nom de la carte physique d'un point de terminaison Windows (« Haut-parleurs (Realtek Audio) » -> « realtek audio »). */
        static juce::String hardwareNameOf (const juce::String& endpointName);
        /** Vrai si deux points de terminaison sont sur la même carte (même horloge). */
        static bool sameHardware (const juce::String& a, const juce::String& b);
        /** Fréquence réellement utilisée par le pilote / le mélangeur du système pour ce périphérique
            (Windows : DirectSound et Windows Audio partagé suivent la fréquence du panneau Son).
            0 si inconnue (ASIO, CoreAudio, ALSA… : le moteur impose déjà sa fréquence au matériel). */
        double probeDriverSampleRate();
        /** « Synchroniser » : ferme et rouvre le périphérique, calé sur la fréquence du driver si elle est
            connue. Remet à zéro les tampons et la dérive. Retourne un message pour le journal. */
        juce::String syncToDriver();
        /** Entrée et sortie ouvertes sur deux cartes différentes en DirectSound / Windows Audio : leurs
            horloges dérivent et JUCE n'a pas de rééchantillonnage, d'où des décrochages en continu. */
        bool inputOnOtherClock() const;
        /** Idem, et des décrochages ont été entendus ces 20 dernières secondes (pas d'alerte si tout va bien). */
        bool clockMismatchAudible() const;
        /** Windows Audio : passe en mode faible latence (IAudioClient3) avec un buffer ~5 ms si le pilote l'accepte. */
        juce::String lowerWindowsAudioLatency();
        /** Pilotes « mélangeur Windows » (DirectSound, Windows Audio partagé) : buffer trop court = clics. */
        static bool isSharedWindowsDriver (const juce::String& typeName);
        /** Buffer minimum imposé en DirectSound (Realtek & co cliquent en dessous). */
        static constexpr int directSoundMinBuffer = 512;
        /** Buffer suivant (environ x1,5) parmi ceux du périphérique, plafonné à 2048 ; 0 si déjà au maximum. */
        static int nextSaferBufferSize (const juce::Array<int>& available, int current);
        /** Augmenter tout seul le buffer quand les décrochages s'accumulent (DirectSound / Windows Audio). */
        static inline std::atomic<bool> autoRaiseBuffer { true };
        /** Traitement multicœur : threads de travail et blocs traités en parallèle (statistiques). */
        void refreshRackPool()                              { prepareRackPool(); }
        int getRackWorkers() const                         { return rackPool.getNumWorkers(); }
        juce::uint64 getParallelBlocks() const             { return rackPool.getParallelBlocks(); }
        /** Message à publier dans le journal (calage automatique…), vidé à la lecture. */
        juce::String takeNotice()                           { auto n = notice; notice = {}; return n; }
    private:
        std::unique_ptr<juce::AudioIODeviceType> probeType;   // sonde WASAPI (fréquence du mélangeur), gardée vivante

        const int id;
       #if BAL_TESTS
        /** Tests : aucune carte n'est ouverte, sinon son callback traiterait les mêmes racks en même temps que le test. */
        struct NoDeviceManager : juce::AudioDeviceManager
        {
            void createAudioDeviceTypes (juce::OwnedArray<juce::AudioIODeviceType>&) override {}
        };
        NoDeviceManager deviceManager;
       #else
        juce::AudioDeviceManager deviceManager;
       #endif
        RcuList<Rack> racks;
        RackWorkerPool rackPool;               // racks en parallèle sur plusieurs cœurs
        void prepareRackPool();
        juce::AudioBuffer<float> virtualInputs { 64, 8192 };
        std::array<float*, 64> virtualPtrs {};
        std::atomic<double> sampleRate { 48000.0 };
        std::atomic<int> blockSize { 512 };
        std::atomic<int> numInputs { 0 }, numOutputs { 0 };
        std::shared_ptr<int> aliveToken = std::make_shared<int> (0);

        // surveillance
        std::atomic<juce::uint64> callbackCount { 0 };
        std::atomic<bool> deviceErrorFlag { false };
        juce::uint64 lastSeenCallbacks = 0;
        double lastCallbackProgressMs = 0.0, lastReconnectMs = 0.0, lastUserChangeMs = 0.0, lastAutoOpenMs = 0.0;
        std::atomic<double> deviceStartMs { 0.0 };
        bool reconnecting = false;
        double autoMatchAtMs = 0.0, lastAutoSyncMs = 0.0, lastBufferRaiseMs = 0.0;
        juce::String openSafeDefaultDriver();
        juce::String notice;
        int lastXruns = -1, reconnectAttempts = 0;
        std::vector<double> xrunTimes;
        std::atomic<double> lastXrunMs { -1.0e9 };
        bool hasGoodSetup = false;
        juce::String goodType;
        juce::AudioDeviceManager::AudioDeviceSetup goodSetup;
        HealthReport lastHealth;
    };
}
