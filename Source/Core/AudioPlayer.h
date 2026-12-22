#pragma once

#include "AudioEngine.h"

namespace bal
{
    class Session;

    /** Fichier audio chargé : les 3 premières secondes en RAM (départ instantané),
        la suite lue en flux par un lecteur tamponné (aucune lecture disque dans le thread audio). */
    class CueMedia
    {
    public:
        /** Charge le fichier ; les 3 s qui suivent `headStartSeconds` (point d'entrée) sont gardées en RAM. */
        static std::shared_ptr<CueMedia> load (juce::AudioFormatManager& fm, std::shared_ptr<juce::TimeSliceThread> thread,
                                               const juce::File& f, double headStartSeconds, juce::String& error);

        /** Thread audio, non bloquant : remplit `numSamples` à partir de `start` (zéros au-delà de la fin). */
        void read (float* const* dest, int numChannels, juce::int64 start, int numSamples);
        /** Demande au tampon de se positionner sur la fin de la tête (appelé avant chaque départ). */
        void prime();
        /** Lecteur indépendant du même fichier (tête en RAM partagée, flux disque séparé) : indispensable quand
            deux voix lisent ce fichier en même temps, un flux ne pouvant suivre qu'une seule position. */
        std::shared_ptr<CueMedia> openSecondReader (juce::AudioFormatManager& fm, std::shared_ptr<juce::TimeSliceThread> thread) const;

        juce::File file;
        double sampleRate = 48000.0;
        int numChannels = 2;
        juce::int64 length = 0;
        double durationSeconds() const { return length / juce::jmax (1.0, sampleRate); }

        juce::int64 headStart = 0;

    private:
        std::shared_ptr<juce::AudioBuffer<float>> head;
        juce::int64 headLength = 0;
        // le thread de lecture reste vivant tant qu'un média l'utilise (déclaré AVANT stream :
        // le flux est détruit en premier, puis la référence au thread est rendue)
        std::shared_ptr<juce::TimeSliceThread> threadRef;
        std::unique_ptr<juce::BufferingAudioReader> stream;
    };

    /** Sorties d'un cue : modifiées par l'interface pendant que le thread audio les lit (sans verrou). */
    class CueOutputs
    {
    public:
        static constexpr int maxOutputs = 64;
        CueOutputs() = default;
        CueOutputs (std::initializer_list<int> l)        { *this = l; }
        CueOutputs (const CueOutputs& o)                 { *this = o; }
        CueOutputs& operator= (const CueOutputs& o)      { int k = 0; const int n = o.size(); for (; k < n; ++k) list[(size_t) k].store (o[k]); count.store (n); return *this; }
        CueOutputs& operator= (std::initializer_list<int> l)
        {
            int k = 0;
            for (int x : l) if (k < maxOutputs) list[(size_t) k++].store (x);
            count.store (k);
            return *this;
        }
        int size() const noexcept                        { return juce::jlimit (0, maxOutputs, count.load (std::memory_order_acquire)); }
        bool isEmpty() const noexcept                    { return size() == 0; }
        int operator[] (int i) const noexcept            { return juce::isPositiveAndBelow (i, maxOutputs) ? list[(size_t) i].load (std::memory_order_relaxed) : -1; }
        void clear() noexcept                            { count.store (0); }
        void add (int o)                                 { const int n = size(); if (n < maxOutputs) { list[(size_t) n].store (o); count.store (n + 1, std::memory_order_release); } }
        bool operator== (const juce::Array<int>& a) const
        {
            if (a.size() != size()) return false;
            for (int k = 0; k < a.size(); ++k) if (a[k] != (*this)[k]) return false;
            return true;
        }
        struct Iterator
        {
            const CueOutputs* o; int i;
            int operator*() const noexcept               { return (*o)[i]; }
            Iterator& operator++() noexcept              { ++i; return *this; }
            bool operator!= (const Iterator& x) const noexcept { return i != x.i; }
        };
        Iterator begin() const noexcept                  { return { this, 0 }; }
        Iterator end() const noexcept                    { return { this, size() }; }
    private:
        std::array<std::atomic<int>, maxOutputs> list {};
        std::atomic<int> count { 0 };
    };

    /** Un cue audio (liste ou pad). */
    struct AudioCue
    {
        enum class Follow { none = 0, autoContinue, autoFollow };
        enum class PadMode { toggle = 0, oneShot, retrigger };
        /** Fichier unique ou playlist (plusieurs fichiers lus dans un seul cue). */
        enum class Kind { file = 0, playlist };
        enum class PlaylistMode { sequence = 0, shuffleOnce, loopAll };
        Kind kind = Kind::file;
        bool isPlaylist() const  { return kind == Kind::playlist; }

        // Playlist : fichiers et mode (à la suite / aléatoire, chaque titre une fois / toute la liste en boucle)
        juce::Array<juce::File> playlist;
        PlaylistMode playlistMode = PlaylistMode::sequence;
        // état de lecture de la playlist (thread message)
        std::vector<int> order;                  // ordre de lecture (indices dans playlist)
        int orderPos = -1;                       // position dans order (-1 : arrêtée)
        bool playlistRunning = false;
        int currentTrack() const                 { return juce::isPositiveAndBelow (orderPos, (int) order.size()) ? order[(size_t) orderPos] : -1; }
        std::shared_ptr<CueMedia> nextMedia;     // titre suivant préchargé
        int nextMediaTrack = -1;
        int revision = 0;                        // change quand les réglages sont rétablis d'un bloc (annulation)
        int unreadableTracks = 0;                // titres illisibles d'affilée (playlist en boucle : on s'arrête)
        juce::File currentTrackFile;             // titre en cours (retrouvé si la liste est modifiée pendant la lecture)

        int id = nextObjectId();
        juce::String name;
        juce::File file;
        int engineId = 0;
        CueOutputs outputs { 0, 1 };            // sortie physique (index) pour chaque canal du fichier
        std::atomic<float> gainDb { 0.0f };
        double fadeIn = 0.0, fadeOut = 0.0;
        double inPoint = 0.0, outPoint = 0.0;      // secondes ; outPoint = 0 : fin du fichier
        bool loop = false;

        /** Bornes de lecture en échantillons du fichier. */
        juce::int64 inSample() const  { return media ? juce::jlimit ((juce::int64) 0, juce::jmax ((juce::int64) 0, media->length - 1), (juce::int64) (inPoint * media->sampleRate)) : 0; }
        juce::int64 outSample() const
        {
            if (! media) return 0;
            const auto o = outPoint > 0.0 ? (juce::int64) (outPoint * media->sampleRate) : media->length;
            return juce::jlimit (inSample() + 1, media->length, o);
        }
        double playDuration() const   { return media ? (double) (outSample() - inSample()) / media->sampleRate : 0.0; }
        Follow follow = Follow::none;
        PadMode padMode = PadMode::toggle;
        int padIndex = -1;                       // >= 0 : pad
        int snapshotId = 0;                      // snapshot rappelé au GO (0 = aucun)
        juce::Colour colour { 0xff4fc3f7 };
        juce::String notes;
        /** Touche clavier qui déclenche ce cue / pad (description JUCE, vide = aucune). */
        juce::String hotkey;

        /** Traitement par cue : passe-haut + égaliseur paramétrique 5 bandes, compresseur. */
        struct Processing
        {
            enum BandType { bell = 0, lowShelf, highShelf, lowCut, highCut };
            struct Band { bool on = true; int type = bell; float freq = 1000.0f, gainDb = 0.0f, q = 0.9f; };
            static constexpr int numBands = 5;
            bool eqOn = false;
            float hpfHz = 20.0f;                     // 20 Hz = coupé
            std::array<Band, numBands> bands { { { true, lowShelf, 100.0f, 0.0f, 0.707f }, { true, bell, 250.0f, 0.0f, 0.9f },
                                                 { true, bell, 1000.0f, 0.0f, 0.9f }, { true, bell, 3500.0f, 0.0f, 0.9f },
                                                 { true, highShelf, 10000.0f, 0.0f, 0.707f } } };
            bool compOn = false;
            float threshDb = -18.0f, ratio = 3.0f, attackMs = 10.0f, releaseMs = 150.0f, makeupDb = 0.0f, kneeDb = 6.0f;

            /** Réponse de l'égaliseur (dB) à la fréquence f, passe-haut compris. */
            double responseDb (double f, double sr) const;
            /** Courbe du compresseur : niveau de sortie (dB) pour un niveau d'entrée donné, gain compris. */
            float compOutDb (float inDb) const;
            bool sameEq (const Processing& o) const;
        } fx;
        /** Mesures du traitement en lecture (thread audio -> interface). */
        std::atomic<float> fxInDb { -100.0f }, fxGrDb { 0.0f }, fxOutDb { -100.0f };

        /** EQ dynamique BAL (DynEQ4) du cue, après l'EQ et le compresseur. Créé à la première activation. */
        std::atomic<bool> dynEqOn { false };
        std::shared_ptr<juce::AudioProcessor> dynEq;
        std::atomic<juce::AudioProcessor*> dynEqPtr { nullptr };   // lu par le thread audio une fois prêt
        juce::MemoryBlock dynEqState;            // état sauvegardé tant que le processeur n'est pas créé
        double dynEqRate = 0.0;
        /** Crée / prépare l'EQ dynamique (thread message). */
        juce::AudioProcessor* ensureDynEq (double sampleRate);
        std::unique_ptr<juce::DocumentWindow> dynEqWindow;

        /** Automation de volume : points (temps dans le fichier en s, dB), interpolés en dB.
            Aucun point = pas d'automation. Lecture sans verrou par le thread audio (double tampon). */
        struct VolPoint { float t = 0.0f, db = 0.0f; };
        static constexpr int maxVolPoints = 64;
        static constexpr float volFloorDb = -48.0f;     // en dessous : silence
        std::vector<VolPoint> volPoints;                 // copie de l'interface (thread message)
        void setVolumePoints (std::vector<VolPoint> pts);
        bool hasVolumeAutomation() const                 { return volBuf[(size_t) volActive.load (std::memory_order_acquire)].n > 0; }
        /** Gain linéaire de l'automation au temps t (s, dans le fichier). Thread audio. */
        float volumeGainAt (double t) const;
        static float volumeDbAt (const std::vector<VolPoint>& pts, double t);

        std::shared_ptr<CueMedia> media;         // fichier chargé
        juce::String loadError;

    private:
        struct VolBuf { std::array<VolPoint, maxVolPoints> p {}; int n = 0; };
        std::array<VolBuf, 2> volBuf {};
        std::atomic<int> volActive { 0 };

    public:

        juce::String outputsToString() const;
        void outputsFromString (const juce::String& s);
        juce::ValueTree toValueTree() const;
        static std::shared_ptr<AudioCue> fromValueTree (const juce::ValueTree& v);
        /** Applique les réglages d'un ValueTree (tout sauf l'identifiant) à ce cue. */
        void readFrom (const juce::ValueTree& v);
    };

    /** Source audio supplémentaire mixée par un moteur après ses racks. */
    struct AudioOutputSource
    {
        virtual ~AudioOutputSource() = default;
        virtual void renderOutput (int engineId, float* const* out, int numOut, int numSamples, double sampleRate) = 0;
    };

    //==========================================================================
    /** Lecteur type QLab : cue list avec GO / standby / enchaînements, et 16 pads. */
    class AudioPlayer : public AudioOutputSource,
                        public juce::ChangeBroadcaster,
                        private juce::Timer
    {
    public:
        /** Capacité maximale de pads (grille jusqu'à 8 x 8). */
        static constexpr int numPads = 64;
        /** Grille affichée (colonnes x lignes) : seuls les pads de cette grille sont visibles et pilotables. */
        int padCols = 4, padRows = 4;
        int getNumActivePads() const { return juce::jlimit (1, numPads, padCols * padRows); }
        void setPadGrid (int cols, int rows);
        static constexpr int maxVoices = 64;

        explicit AudioPlayer (Session& s);
        ~AudioPlayer() override;

        // Liste
        std::vector<std::shared_ptr<AudioCue>> cues;
        int standby = 0;
        std::array<std::shared_ptr<AudioCue>, numPads> pads;

        std::shared_ptr<AudioCue> addCue (const juce::File& f, int insertIndex = -1);
        std::shared_ptr<AudioCue> assignPad (int padIndex, const juce::File& f);
        void removeCue (int cueId);
        /** Annuler : remplace cues et pads par ceux de v, en gardant les sons déjà chargés et la lecture en cours. */
        void applyUndoState (const juce::ValueTree& v);

        /** Cue list en tableur (CSV ; UTF-8, compatible Excel / LibreOffice / Google Sheets).
            Chemins des fichiers relatifs au dossier du CSV quand c'est possible. */
        bool exportCsv (const juce::File& f, juce::String& error) const;
        /** Importe un CSV exporté par BAL ou préparé à la main (en-têtes FR ou EN, séparateur ; , ou tabulation).
            replace = remplace la liste, sinon ajoute à la fin. Renvoie le nombre de cues importés (-1 = illisible). */
        int importCsv (const juce::File& f, bool replace, juce::StringArray& warnings);
        void moveCue (int from, int to);
        /** Glisser-déposer : copie d'un cue de la liste sur un pad (réglages, EQ, couleur ; raccourci clavier non repris). */
        std::shared_ptr<AudioCue> copyCueToPad (int cueId, int padIndex);
        /** Glisser-déposer : copie d'un pad dans la cue list, insérée à `insertIndex` (-1 = à la fin). */
        std::shared_ptr<AudioCue> copyPadToList (int padIndex, int insertIndex);
        /** Glisser-déposer d'un pad sur un autre : les deux pads s'échangent. */
        void swapPads (int a, int b);
        std::shared_ptr<AudioCue> findCue (int cueId) const;
        void reload (AudioCue& c);

        // Transport
        /** Lance le cue en standby et avance. manual = GO de l'opérateur (bouton, touche, MIDI, OSC) ;
            false = enchaînement automatique à la fin d'un cue. */
        void go (bool manual = true);
        /** Cue list : un GO (ou l'envoi d'un cue de la liste) coupe en fondu le cue de la liste en cours.
            Les PADS ne sont jamais concernés. false = les cues se superposent (ancien comportement). */
        bool goStopsPrevious = true;
        /** Lance un cue de la liste comme un GO de l'opérateur (respecte goStopsPrevious). */
        void playListCue (int cueId);
        void playCue (int cueId);
        void stopCue (int cueId, bool withFade = true);
        void stopAll (double fadeSeconds = 1.0);       // panique
        /** Pause : fige tous les sons en cours (fondu de 20 ms) ; reprise au même endroit. */
        void pauseAll();
        void resumeAll();
        void togglePause()                            { if (isPaused()) resumeAll(); else pauseAll(); }
        bool isPaused() const;
        /** GO / lecture : reprend si le lecteur est en pause, sinon lance le cue en standby. */
        void playOrResume()                           { if (isPaused()) resumeAll(); else go(); }
        void triggerPad (int padIndex, bool pressed);
        void setStandby (int index);

        /** Playlist : titre suivant (+1) ou précédent (-1). */
        void skipTrack (int cueId, int delta);
        /** Nouveau cue playlist (fichiers déjà choisis, liste vide permise), ajouté à la liste. */
        std::shared_ptr<AudioCue> addPlaylistCue (const juce::Array<juce::File>& files, int insertIndex = -1);
        /** Playlist modifiée dans l'inspecteur : recharge le premier titre si besoin. */
        void playlistChanged (AudioCue& c);

        bool isPlaying (int cueId) const;
        double getPositionSeconds (int cueId) const;
        /** Arrête seulement les cues de la liste / seulement les PADS (fondu). */
        void stopList (double fadeSeconds);
        void stopPads (double fadeSeconds);
        /** Déplace la tête de lecture d'un cue en cours (temps dans le fichier, borné à la zone E..S). */
        bool seekCue (int cueId, double fileSeconds);
        /** Lance le cue depuis un endroit du fichier (aperçu depuis la forme d'onde). */
        void playCueFrom (int cueId, double fileSeconds);
        float getLevel (int cueId) const;
        int getNumPlaying() const;

        /** Charge CPU du lecteur par moteur (0..1). */
        float getCpuLoad (int engineId) const;

        void renderOutput (int engineId, float* const* out, int numOut, int numSamples, double sampleRate) override;

        juce::ValueTree toValueTree() const;
        void fromValueTree (const juce::ValueTree& v);
        void clear();

        juce::AudioFormatManager& getFormats() { return formats; }
        void collectGarbage() { voices.collect(); }

    private:
        struct Voice
        {
            std::shared_ptr<CueMedia> media;
            std::shared_ptr<AudioCue> cue;
            int engineId = 0;
            juce::int64 srcPos = 0, startSample = 0, endSample = 0;
            std::array<juce::LagrangeInterpolator, maxRackChannels> interp;
            juce::AudioBuffer<float> in, out;
            float env = 0.0f, envStep = 0.0f;
            std::atomic<bool> fadingOut { false };       // lu aussi par le thread message
            int stuckTicks = 0;                          // thread message : arrêt demandé mais carte son arrêtée
            std::atomic<int> stopRequestSamples { -1 };  // >= 0 : demande d'arrêt avec fondu de n échantillons
            std::atomic<bool> finished { false };
            std::atomic<double> positionSeconds { 0.0 };
            std::atomic<juce::int64> seekTo { -1 };      // demande de déplacement de la tête (échantillon du fichier)
            std::atomic<float> level { 0.0f };
            bool restart = false;
            std::atomic<bool> paused { false };
            float pauseEnv = 1.0f;
            float volGain = -1.0f;                       // gain d'automation au début du bloc (-1 : pas encore calculé)
            juce::MidiBuffer noMidi;
            int fadeInSamples = 0;
            // traitement du cue (EQ + compresseur), état temps réel
            struct Bq { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; double z1 = 0, z2 = 0; };
            std::array<std::array<Bq, 1 + AudioCue::Processing::numBands>, maxRackChannels> eq {};
            double compEnv = 0.0, compGrDb = 0.0;
            AudioCue::Processing fxState;
            double fxRate = 0.0;
            bool fxInit = false;
        };
        void stopWhere (double fadeSeconds, bool padsOnly);
        void stopListForGo();
        void processCueFx (Voice& v, int nch, int n, double sr);

        void timerCallback() override;
        void startVoice (const std::shared_ptr<AudioCue>& cue);
        std::shared_ptr<Voice> findVoice (int cueId) const;
        void renderVoice (Voice& v, float* const* out, int numOut, int n, double sr);
        void loadAsync (std::shared_ptr<AudioCue> cue);
        /** Insère un cue dans la liste sans changer le cue en standby. */
        void insertCue (const std::shared_ptr<AudioCue>& c, int insertIndex);
        std::vector<int> cueIds() const;
        /** Les commandes MIDI / OSC / clavier liées à un cue suivent ce cue (ids = ordre avant modification). */
        void followCues (const std::vector<int>& idsBefore);
        /** Playlist : charge le titre `track` ; start = lancer la lecture dès qu'il est prêt, sinon préchargement. */
        void loadTrack (std::shared_ptr<AudioCue> cue, int track, bool start);
        void startPlaylist (const std::shared_ptr<AudioCue>& cue);
        void advancePlaylist (const std::shared_ptr<AudioCue>& cue, int delta, bool fromNaturalEnd);

        Session& session;
        juce::AudioFormatManager formats;
        std::shared_ptr<juce::TimeSliceThread> readThread;
        juce::ThreadPool loader { 2 };

        /** Voix en cours : lues sans verrou par chaque moteur audio (une voix = un moteur). */
        RcuList<Voice> voices;

        struct EngineLoad { std::atomic<int> engineId { 0 }; std::atomic<float> load { 0.0f }; };
        std::array<EngineLoad, 8> loads;
        std::shared_ptr<int> aliveToken = std::make_shared<int> (0);
    };
}
