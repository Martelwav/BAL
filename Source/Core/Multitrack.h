#pragma once

#include "Rcu.h"

namespace bal
{
    class Session;

    /** Point d'accroche dans le callback d'un moteur audio, juste après la réception des entrées :
        enregistrement des entrées brutes, ou remplacement des entrées par une relecture (balance virtuelle). */
    struct InputStage
    {
        virtual ~InputStage() = default;
        /** Retourne true si `virtualIn` (numIn canaux) doit remplacer les entrées du périphérique pour ce bloc. */
        virtual bool processInputs (int engineId, const float* const* in, int numIn,
                                    float* const* virtualIn, int numVirtual,
                                    float* const* out, int numOut, int numSamples) = 0;
    };

    /** Enregistreur / lecteur multipiste pour la balance virtuelle (« virtual sound check »).

        - Enregistrement : chaque piste armée écrit un WAV mono (24 bits ou 32 bits flottants) nommé
          « 01 - Grosse caisse.wav », avec le nom de la piste inscrit dans le fichier (INFO/INAM + BWF).
          L'écriture disque se fait sur un thread séparé (tampon de plusieurs secondes) : le thread audio
          ne touche jamais le disque.
        - Lecture : les fichiers d'une prise sont relus en flux et renvoyés vers les SORTIES de la carte son
          (retour vers la console : balance virtuelle). Boucle sur une portion, marqueurs, aperçu global. */
    class MultitrackRecorder : public InputStage,
                               public juce::ChangeBroadcaster,
                               private juce::Timer
    {
    public:
        static constexpr int maxTracks = 64;
        enum class State { stopped, recording, playing };
        struct Marker { double time = 0.0; juce::String name; };

        struct Track
        {
            juce::String name;
            int input = 0;              // canal d'entrée du périphérique (enregistrement)
            int output = 0;             // canal de destination en lecture (entrée virtuelle ou sortie)
            /** Sorties supplémentaires (grille de patch) : un bit par canal de sortie 0..63, en plus de `output`. */
            std::atomic<juce::uint64> extraOutputs { 0 };
            bool armed = true;
            std::atomic<bool> mute { false }, solo { false };
            std::atomic<float> level { 0.0f };
            Track() = default;
            Track (const Track& o) : name (o.name), input (o.input), output (o.output), extraOutputs (o.extraOutputs.load()), armed (o.armed), mute (o.mute.load()), solo (o.solo.load()) {}
            Track& operator= (const Track& o) { name = o.name; input = o.input; output = o.output; extraOutputs.store (o.extraOutputs.load()); armed = o.armed; mute = o.mute.load(); solo = o.solo.load(); return *this; }

            bool hasOutput (int o) const
            {
                return o >= 0 && (o == output || (o < 64 && ((extraOutputs.load() >> o) & 1u)));
            }
            /** Ajoute / retire une sortie (la grille de patch permet plusieurs sorties par piste). */
            void toggleOutput (int o)
            {
                if (o < 0 || o >= 64) return;
                auto extra = extraOutputs.load();
                if (o == output)
                {
                    // la sortie principale est retirée : la plus basse des sorties supplémentaires la remplace
                    output = -1;
                    for (int k = 0; k < 64; ++k) if ((extra >> k) & 1u) { output = k; extra &= ~((juce::uint64) 1 << k); break; }
                }
                else if (output < 0) output = o;
                else extra ^= (juce::uint64) 1 << o;
                extraOutputs.store (extra);
            }
            int numOutputs() const { return (output >= 0 ? 1 : 0) + juce::countNumberOfBits ((juce::uint64) (extraOutputs.load() & ~(output >= 0 && output < 64 ? (juce::uint64) 1 << output : 0))); }
        };

        explicit MultitrackRecorder (Session& s);
        ~MultitrackRecorder() override;

        //======================================================================
        // Configuration (thread message)
        std::atomic<int> engineId { 0 };
        int bitDepth = 24;                         // 24 ou 32 (flottant)
        juce::File folder;                         // dossier racine des prises
        juce::String takeName;
        std::array<Track, maxTracks> tracks;

        /** Une sortie ne reçoit qu'une piste : la donner à `track` la retire de toutes les autres pistes. */
        void releaseOutputFromOthers (int track, int o)
        {
            for (int u = 0; u < getNumTracks(); ++u)
                if (u != track && tracks[(size_t) u].hasOutput (o)) tracks[(size_t) u].toggleOutput (o);
        }
        int getNumTracks() const                   { return numTracks; }
        void setNumTracks (int n);
        /** Remet le multipiste à l'état d'origine : arrêt, fichiers glissés retirés, 32 pistes nommées
            « Piste n », entrées / sorties 1 -> 1, pas de boucle ni de marqueurs, curseur à 0. Les fichiers
            enregistrés sur le disque ne sont pas touchés. */
        void resetToDefaults();
        juce::String defaultTrackName (int i) const { return BAL_TR ("Piste ") + juce::String (i + 1); }

        //======================================================================
        // Transport
        bool startRecording (juce::String& error);
        /** Démarre l'enregistrement pour une fréquence / un nombre d'entrées donnés (utilisé aussi par les tests). */
        bool startRecordingWith (double sampleRate, int numInputs, juce::String& error);
        bool startPlayback (const juce::File& takeFolder, juce::String& error);
        /** Relit les fichiers glissés-déposés sur les pistes (multipiste enregistré ailleurs). */
        bool startPlaybackAssigned (juce::String& error);

        /** Fichiers audio glissés-déposés sur les pistes : un fichier (et un canal de ce fichier) par piste.
            Un fichier stéréo ou multicanal occupe autant de pistes que de canaux. */
        struct AssignedFile { juce::File file; int channel = 0; };
        std::array<AssignedFile, maxTracks> assigned;
        bool hasAssignedFiles() const;
        int numAssignedFiles() const;
        void clearAssignedFiles();
        /** Place les fichiers (ou le contenu des dossiers) à partir de la piste `firstTrack`. Retourne le
            nombre de pistes remplies ; `skipped` reçoit les fichiers illisibles. */
        int assignFiles (const juce::StringArray& paths, int firstTrack, juce::StringArray& skipped);
        /** Vrai si la lecture en cours vient des fichiers glissés-déposés. */
        bool isPlayingAssigned() const             { return playingAssigned; }
        static bool isAudioFile (const juce::File& f);
        void stop();
        State getState() const                     { return state.load(); }
        double getPositionSeconds() const;
        double getTakeLengthSeconds() const;
        void locate (double seconds);
        juce::File getCurrentTake() const          { return currentTake; }
        juce::File getLastRecordedTake() const     { return lastRecorded; }

        /** Prises existantes (sous-dossiers contenant des WAV), les plus récentes d'abord. */
        juce::Array<juce::File> listTakes() const;
        /** Pistes d'une prise (fichiers WAV triés par numéro) et leurs noms. */
        static juce::Array<juce::File> takeFiles (const juce::File& take);
        /** Recharge les noms de piste depuis une prise (nom inscrit dans le WAV, sinon nom du fichier). */
        void loadNamesFromTake (const juce::File& take);
        static juce::String readTrackName (const juce::File& wav);

        //======================================================================
        // Marqueurs, boucle, aperçu (thread message)
        std::vector<Marker> markers;
        void addMarker (double t, const juce::String& name = {});
        void saveMarkers();                       // dans le dossier de la prise courante
        void loadMarkers (const juce::File& take);
        void setLoop (double startSeconds, double endSeconds, bool enabled);
        double getLoopStart() const               { return loopStartS; }
        double getLoopEnd() const                 { return loopEndS; }
        bool isLoopEnabled() const                { return loopOn.load(); }
        /** Crête globale de la prise, 20 valeurs par seconde (pendant l'enregistrement : construit en direct). */
        const std::vector<float>& getOverview() const { return overview; }
        static constexpr double overviewRate = 20.0;
        bool isOverviewBuilding() const           { return overviewJobRunning.load(); }

        /** Piste choisie dans la liste : la forme d'onde affichée est alors celle de son fichier (-1 = toutes). */
        void selectTrack (int track);
        int getSelectedTrack() const              { return selectedTrack; }
        /** Crêtes du fichier de la piste choisie (20 valeurs par seconde), vide tant qu'elles se calculent. */
        const std::vector<float>& getTrackOverview() const { return trackOverview; }
        bool isTrackOverviewReady() const         { return trackOverviewTrack == selectedTrack && selectedTrack >= 0; }
        /** Fichier lu sur une piste (fichier glissé, sinon fichier de la prise courante) et canal lu. */
        juce::File fileForTrack (int track, int& channel) const;
        bool fileForTrackExists (int track) const { int ch = 0; return fileForTrack (track, ch).existsAsFile(); }
        /** Résolution de la forme d'onde d'une piste (valeurs par seconde) : fine, pour zoomer et choisir un point précis. */
        static constexpr double trackOverviewRate = 200.0;
        /** Point de départ de la prochaine lecture (choisi sur la forme d'onde, même à l'arrêt). */
        double getStartPointSeconds() const       { return startPoint; }

        juce::String lastError;
        std::atomic<int> droppedBlocks { 0 };
        juce::int64 getFreeDiskBytes() const;

        juce::ValueTree toValueTree() const;
        void fromValueTree (const juce::ValueTree& v);
        static juce::File defaultFolder();

        // InputStage (thread audio)
        bool processInputs (int engineId, const float* const* in, int numIn,
                            float* const* virtualIn, int numVirtual,
                            float* const* out, int numOut, int numSamples) override;

    private:
        void timerCallback() override;
        void buildOverviewAsync (const juce::File& take, const juce::Array<juce::File>& files);
        struct Source { int track; juce::File file; int channel; };
        bool startPlaybackSources (const std::vector<Source>& sources, const juce::File& take, juce::String& error);
        bool playingAssigned = false;
        int selectedTrack = -1, trackOverviewTrack = -1;
        std::vector<float> trackOverview;
        double startPoint = 0.0;
        void loadLoopHeads();

        struct Recording
        {
            std::vector<std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter>> writers;
            std::vector<int> inputs;
            double sampleRate = 48000.0;
        };
        struct Playback
        {
            std::vector<std::unique_ptr<juce::AudioFormatReader>> readers;   // BufferingAudioReader
            std::vector<int> trackIndex;                                      // piste correspondante
            std::vector<juce::File> files;                                    // fichier source de chaque lecteur
            std::vector<int> channels;                                        // canal lu dans ce fichier
            juce::int64 length = 0;
            double sampleRate = 48000.0;
            juce::AudioBuffer<float> scratch { 1, 8192 };
            // fichiers à une autre fréquence que le moteur : rééchantillonnage à la lecture
            juce::AudioBuffer<float> srcScratch { 1, 8192 * 4 + 16 };
            std::vector<juce::LagrangeInterpolator> interp;
            // début de boucle gardé en RAM : le retour en début de boucle est instantané
            std::vector<juce::AudioBuffer<float>> loopHeads;
            std::atomic<juce::int64> loopHeadStart { -1 };
            std::atomic<int> loopHeadLength { 0 };
        };

        Session& session;
        int numTracks = 32;
        std::atomic<State> state { State::stopped };
        std::atomic<Recording*> rec { nullptr };
        std::atomic<Playback*> play { nullptr };
        std::atomic<int> inCallback { 0 };
        std::atomic<juce::int64> position { 0 }, pendingLocate { -1 };
        std::atomic<double> rate { 48000.0 };
        /** Fréquence du moteur de lecture (mise à jour par le thread message) : les fichiers à une autre
            fréquence sont rééchantillonnés, sinon un fichier 48 kHz sur un moteur 96 kHz joue 2x trop vite. */
        void refreshEngineRate();
    public:
        std::atomic<double> playEngineRate { 48000.0 };
    private:
        std::unique_ptr<Recording> recOwned;
        std::unique_ptr<Playback> playOwned;
        juce::TimeSliceThread diskThread { "BAL multipiste" };
        juce::AudioFormatManager formats;
        juce::File currentTake, lastRecorded;
        void waitForCallback();

        std::atomic<bool> loopOn { false };
        std::atomic<juce::int64> loopStartSmp { 0 }, loopEndSmp { 0 };
        double loopStartS = 0.0, loopEndS = 0.0;
        std::vector<float> overview;
        juce::AbstractFifo peakFifo { 4096 };
        std::array<float, 4096> peakData {};
        float binPeak = 0.0f;
        juce::int64 binSamples = 0;
        std::atomic<bool> overviewJobRunning { false };
        juce::ThreadPool jobs { 1 };
        std::shared_ptr<int> alive = std::make_shared<int> (0);
    };
}
